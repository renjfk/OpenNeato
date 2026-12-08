#include "file_store.h"
#include "config.h"

// -- CompressedLogReader (streaming decompression) ---------------------------

size_t CompressedLogReader::read(uint8_t *buffer, size_t maxLen) {
    if (finished)
        return 0;

    size_t totalWritten = 0;

    while (totalWritten < maxLen) {
        // Try polling decompressed output first
        size_t polled = 0;
        HSD_poll_res pres = heatshrink_decoder_poll(&hsd, buffer + totalWritten, maxLen - totalWritten, &polled);
        if (pres < 0) {
            finished = true;
            return totalWritten;
        }
        totalWritten += polled;

        if (pres == HSDR_POLL_MORE)
            continue;

        // Decoder needs more input — refill from file if needed
        if (inBufOff >= inBufLen) {
            if (inputDone) {
                HSD_finish_res fres = heatshrink_decoder_finish(&hsd);
                if (fres == HSDR_FINISH_DONE) {
                    finished = true;
                    return totalWritten;
                }
                continue;
            }

            size_t bytesRead = file.read(inBuf, sizeof(inBuf));
            if (bytesRead == 0) {
                inputDone = true;
                continue;
            }
            inBufLen = bytesRead;
            inBufOff = 0;
        }

        // Sink input into decoder
        size_t sunk = 0;
        HSD_sink_res sres = heatshrink_decoder_sink(&hsd, inBuf + inBufOff, inBufLen - inBufOff, &sunk);
        if (sres < 0) {
            finished = true;
            return totalWritten;
        }
        inBufOff += sunk;
    }

    return totalWritten;
}

// -- BufferedLogReader (file + unflushed buffer) -----------------------------

size_t BufferedLogReader::read(uint8_t *buffer, size_t maxLen) {
    size_t total = 0;

    // Phase 1: drain the file
    if (file) {
        size_t n = file.read(buffer, maxLen);
        if (n > 0) {
            total += n;
            if (total >= maxLen)
                return total;
        }
        file.close();
    }

    // Phase 2: serve unflushed buffer tail
    size_t remaining = tail.length() - tailOff;
    if (remaining == 0)
        return total;
    size_t chunk = (maxLen - total < remaining) ? maxLen - total : remaining;
    memcpy(buffer + total, tail.c_str() + tailOff, chunk);
    tailOff += chunk;
    total += chunk;
    return total;
}

std::shared_ptr<LogReader> openFileReader(const String& path) {
    if (!SPIFFS.exists(path))
        return nullptr;
    File f = SPIFFS.open(path, FILE_READ);
    if (!f)
        return nullptr;
    if (path.endsWith(".hs"))
        return std::make_shared<CompressedLogReader>(std::move(f));
    return std::make_shared<PlainLogReader>(std::move(f));
}

// -- HsWriter ----------------------------------------------------------------

static const size_t HS_CHUNK_SIZE = 512;

void HsWriter::begin(File file) {
    dst = std::move(file);
    heatshrink_encoder_reset(&encoder);
    totalIn = 0;
    totalOut = 0;
}

bool HsWriter::drain() {
    uint8_t outBuf[HS_CHUNK_SIZE];
    HSE_poll_res pres;
    do {
        size_t outSz = 0;
        pres = heatshrink_encoder_poll(&encoder, outBuf, sizeof(outBuf), &outSz);
        if (pres < 0)
            return false;
        if (outSz > 0) {
            dst.write(outBuf, outSz);
            totalOut += outSz;
        }
    } while (pres == HSER_POLL_MORE);
    return true;
}

bool HsWriter::write(const uint8_t *data, size_t len) {
    size_t offset = 0;
    while (offset < len) {
        size_t sunk = 0;
        if (heatshrink_encoder_sink(&encoder, const_cast<uint8_t *>(data) + offset, len - offset, &sunk) < 0)
            return false;
        offset += sunk;
        totalIn += sunk;
        if (!drain())
            return false;
    }
    return true;
}

bool HsWriter::finish() {
    while (true) {
        HSE_finish_res fres = heatshrink_encoder_finish(&encoder);
        if (fres < 0 || !drain()) {
            abort();
            return false;
        }
        if (fres == HSER_FINISH_DONE)
            break;
    }
    dst.close();
    return true;
}

void HsWriter::abort() {
    if (dst)
        dst.close();
}

// -- FileCompressor ----------------------------------------------------------

bool FileCompressor::start(const String& from, const String& to) {
    srcPath = from;
    dstPath = to;
    ok = false;
    src = SPIFFS.open(srcPath, FILE_READ);
    File dst = SPIFFS.open(dstPath, FILE_WRITE);
    if (!src || !dst) {
        LOG("FS", "Compression setup failed: %s -> %s", srcPath.c_str(), dstPath.c_str());
        if (src)
            src.close();
        if (dst) {
            dst.close();
            SPIFFS.remove(dstPath);
        }
        return false;
    }
    writer.begin(std::move(dst));
    active = true;
    return true;
}

bool FileCompressor::step() {
    if (!active)
        return true;
    uint8_t inBuf[HS_CHUNK_SIZE];
    int bytesRead = src.read(inBuf, sizeof(inBuf));
    if (bytesRead > 0) {
        if (!writer.write(inBuf, bytesRead)) {
            complete(false);
            return true;
        }
        return false; // More input to process
    }
    complete(writer.finish());
    return true;
}

void FileCompressor::complete(bool success) {
    src.close();
    active = false;
    ok = success;
    if (!success) {
        LOG("FS", "Compression failed, keeping %s", srcPath.c_str());
        writer.abort();
    }
    // Keep exactly one complete copy: the archive on success, the source on failure
    SPIFFS.remove(success ? srcPath : dstPath);
}

// -- LineBuffer --------------------------------------------------------------

size_t LineBuffer::bytes() const {
    size_t total = 0;
    for (const auto& line: lines)
        total += line.length() + 1;
    return total;
}

String LineBuffer::joined() const {
    String result;
    result.reserve(bytes());
    for (const auto& line: lines) {
        result += line;
        result += '\n';
    }
    return result;
}

size_t LineBuffer::writeTo(File& file) {
    // Single write minimizes SPIFFS metadata updates
    String batch = joined();
    size_t written = file.write(reinterpret_cast<const uint8_t *>(batch.c_str()), batch.length());
    lines.clear();
    return written;
}

// -- Directory helpers -------------------------------------------------------

bool isJsonlFile(const String& name) {
    return name.endsWith(".jsonl") || name.endsWith(".jsonl.hs");
}

String pruneOldest(const char *dir, int maxPercent, int minPercent, int maxFiles, const char *exclude) {
    // Count files, sum directory size, and find the oldest in one pass
    int fileCount = 0;
    size_t dirBytes = 0;
    String oldest;
    File root = SPIFFS.open(dir);
    if (!root || !root.isDirectory())
        return "";

    File entry = root.openNextFile();
    while (entry) {
        String name = String(entry.name());
        dirBytes += entry.size();
        if (isJsonlFile(name) && !(exclude && name == exclude)) {
            fileCount++;
            if (oldest.isEmpty() || name < oldest)
                oldest = name;
        }
        entry = root.openNextFile();
    }

    if (oldest.isEmpty())
        return "";

    // Budget: share of the filesystem minus what other data uses, floored at the minimum reserve
    size_t total = SPIFFS.totalBytes();
    size_t used = SPIFFS.usedBytes();
    size_t cap = (total * maxPercent) / 100;
    size_t otherBytes = used > dirBytes ? used - dirBytes : 0;
    size_t available = cap > otherBytes ? cap - otherBytes : 0;
    size_t minReserved = (total * minPercent) / 100;
    size_t budget = available > minReserved ? available : minReserved;

    if (dirBytes <= budget && fileCount <= maxFiles)
        return "";

    String fullPath = String(dir) + "/" + oldest;
    LOG("FS", "Limit: deleting %s (files=%d, bytes=%u/%u)", fullPath.c_str(), fileCount, dirBytes, budget);
    SPIFFS.remove(fullPath);
    return oldest;
}
