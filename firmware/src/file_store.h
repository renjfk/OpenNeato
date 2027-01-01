#ifndef FILE_STORE_H
#define FILE_STORE_H

#include <Arduino.h>
#include <SPIFFS.h>
#include <memory>
#include <vector>
#include <heatshrink_decoder.h>
#include <heatshrink_encoder.h>

// Shared building blocks for the JSONL file stores (DataLogger, CleaningHistory):
// streaming readers, heatshrink compression, line buffering and size limits.

// -- Readers -----------------------------------------------------------------

// Streaming file reader — abstracts both plain and compressed files.
// Caller just calls read() repeatedly until it returns 0.
struct LogReader {
    virtual ~LogReader() = default;
    // Fill buffer with up to maxLen bytes, return bytes written (0 = done)
    virtual size_t read(uint8_t *buffer, size_t maxLen) = 0;
};

// Plain text reader — thin wrapper around filesystem File
struct PlainLogReader : public LogReader {
    File file;
    explicit PlainLogReader(File f) : file(std::move(f)) {}
    ~PlainLogReader() override {
        if (file)
            file.close();
    }
    size_t read(uint8_t *buffer, size_t maxLen) override { return file.read(buffer, maxLen); }
};

// Buffered reader — serves file content followed by unflushed in-memory
// lines, so the API always returns complete data between flush intervals.
struct BufferedLogReader : public LogReader {
    File file;
    String tail; // Concatenated unflushed lines (with newlines)
    size_t tailOff = 0;

    BufferedLogReader(File f, String buffered) : file(std::move(f)), tail(std::move(buffered)) {}
    ~BufferedLogReader() override {
        if (file)
            file.close();
    }
    size_t read(uint8_t *buffer, size_t maxLen) override;
};

// Compressed reader — streaming heatshrink decompression
struct CompressedLogReader : public LogReader {
    File file;
    heatshrink_decoder hsd;
    uint8_t inBuf[512];
    size_t inBufLen = 0;
    size_t inBufOff = 0;
    bool inputDone = false;
    bool finished = false;

    explicit CompressedLogReader(File f) : file(std::move(f)) { heatshrink_decoder_reset(&hsd); }
    ~CompressedLogReader() override {
        if (file)
            file.close();
    }
    size_t read(uint8_t *buffer, size_t maxLen) override;
};

// Open path for streaming; ".hs" files are decompressed on the fly.
// Returns nullptr if the file does not exist.
std::shared_ptr<LogReader> openFileReader(const String& path);

// -- Compression -------------------------------------------------------------

// Heatshrink-compresses everything written to it into a destination file.
class HsWriter {
public:
    void begin(File dst);
    bool write(const uint8_t *data, size_t len); // false on encoder error
    bool finish(); // Flush the encoder and close the file; false on encoder error
    void abort(); // Close the file without finishing

    size_t bytesIn() const { return totalIn; }
    size_t bytesOut() const { return totalOut; }

private:
    File dst;
    heatshrink_encoder encoder;
    size_t totalIn = 0;
    size_t totalOut = 0;

    bool drain(); // Poll all pending output into dst
};

// Compresses srcPath into dstPath one chunk per step() so the main loop never blocks.
// On success the source is removed; on failure the partial destination is removed
// and the uncompressed source is kept.
class FileCompressor {
public:
    bool start(const String& srcPath, const String& dstPath);
    // Process one chunk. Returns true once compression has finished (or failed).
    bool step();

    bool isActive() const { return active; }
    bool succeeded() const { return ok; }
    const String& sourcePath() const { return srcPath; }
    const String& destPath() const { return dstPath; }
    size_t bytesIn() const { return writer.bytesIn(); }
    size_t bytesOut() const { return writer.bytesOut(); }

private:
    File src;
    HsWriter writer;
    String srcPath;
    String dstPath;
    bool active = false;
    bool ok = false;

    void complete(bool success);
};

// -- Line buffer -------------------------------------------------------------

// Accumulates JSONL lines in RAM so they can be written to flash in one batch.
class LineBuffer {
public:
    void push(const String& line) { lines.push_back(line); }
    bool empty() const { return lines.empty(); }
    size_t count() const { return lines.size(); }
    size_t bytes() const; // Total size including newlines
    String joined() const; // All lines, each terminated by '\n'
    // Append all lines to file in a single write and clear. Returns bytes written.
    size_t writeTo(File& file);
    void clear() { lines.clear(); }

private:
    std::vector<String> lines;
};

// -- Directory helpers -------------------------------------------------------

// True for "<name>.jsonl" and "<name>.jsonl.hs"
bool isJsonlFile(const String& name);

// Delete the oldest .jsonl/.jsonl.hs file in dir when the directory exceeds its
// share of the filesystem or holds more than maxFiles archives. The budget is
// maxPercent of the filesystem minus space used by everything else, but never
// less than minPercent. Files named `exclude` are never deleted or counted.
// Returns the deleted file name, or an empty string when nothing was removed.
String pruneOldest(const char *dir, int maxPercent, int minPercent, int maxFiles, const char *exclude = nullptr);

#endif // FILE_STORE_H
