#include "data_logger.h"
#include "neato_serial.h"
#include "system_manager.h"
#include <WiFi.h>
#include <ctime>
#include <esp_system.h>

// -- LogFileInfo -------------------------------------------------------------

void LogFileInfo::writeFields(JsonObject& obj) const {
    obj.str("name", name).num("size", size).flag("compressed", compressed);
}

// -- Constructor -------------------------------------------------------------

DataLogger::DataLogger(NeatoSerial& neato, SystemManager& sys) : LoopTask(50), neato(neato), sysMgr(sys) {
    TaskRegistry::add(this);
}

// -- Lifecycle ---------------------------------------------------------------

void DataLogger::begin() {
    if (!SPIFFS.begin(true)) {
        LOG("DLOG", "SPIFFS mount failed");
        return;
    }
    fsReady = true;
    LOG("DLOG", "SPIFFS mounted: %u / %u bytes used", SPIFFS.usedBytes(), SPIFFS.totalBytes());

    // Continue logging into existing current.jsonl across reboots — no need to
    // archive on boot. The file rotates naturally at LOG_MAX_FILE_SIZE and gets
    // a proper epoch-based name once NTP is synced.

    // Seed currentFileSize from existing file (if any)
    if (SPIFFS.exists(LOG_CURRENT_FILE)) {
        File f = SPIFFS.open(LOG_CURRENT_FILE, FILE_READ);
        if (f) {
            currentFileSize = f.size();
            f.close();
        }
    }

    // Register serial command logger hook with enhanced parameters
    neato.setLogger([this](const String& cmd, CommandStatus status, unsigned long ms, const String& raw, int qDepth,
                           size_t respBytes, unsigned long cacheAgeMs) {
        onCommand(cmd, status, ms, raw, qDepth, respBytes, cacheAgeMs);
    });

    // Log boot event
    logBootEvent();

    lastFlushMs = millis();
}

void DataLogger::tick() {
    // Flush write buffer to filesystem when interval elapsed or buffer full
    if (!writeBuffer.empty()) {
        bool intervalElapsed = millis() - lastFlushMs >= LOG_FLUSH_INTERVAL_MS;
        bool bufferFull = writeBuffer.count() >= LOG_FLUSH_MAX_LINES;
        if (intervalElapsed || bufferFull) {
            flushBuffer();
        }
    }

    // Incremental compression (one chunk per loop iteration)
    if (compressor.isActive() && compressor.step()) {
        LOG("DLOG", "Compressed %u -> %u bytes", compressor.bytesIn(), compressor.bytesOut());
    }

    // Enforce space and file count limits - throttled to once per 30s.
    // Previously ran every 50ms tick, causing constant directory scans
    // that block the main loop and degrade serial response times.
    if (!compressor.isActive() && !bulkDeletePending && enforceLimitsTicker.elapsed(LOG_ENFORCE_LIMITS_MS)) {
        pruneOldest(LOG_DIR, LOG_MAX_FS_PERCENT, LOG_MIN_FS_PERCENT, LOG_MAX_FILES, "current.jsonl");
    }

    // Deferred rotation: start compression if rotation was requested
    if (rotationPending && !compressor.isActive()) {
        compressor.start(pendingSrcPath, pendingSrcPath + ".hs");
        rotationPending = false;
    }

    // Deferred bulk delete: delete one file per loop iteration
    if (bulkDeletePending && !bulkDeletePaths.empty()) {
        String path = bulkDeletePaths.back();
        bulkDeletePaths.pop_back();
        SPIFFS.remove(path);
        LOG("DLOG", "Bulk delete: %s", path.c_str());

        if (bulkDeletePaths.empty()) {
            bulkDeletePending = false;
        }
    }
}

// -- Write buffer (non-blocking log writes) ----------------------------------

void DataLogger::bufferLine(const String& jsonLine) {
    // Accept entries even before filesystem is ready - they accumulate in memory
    // and get flushed once begin() mounts SPIFFS. This allows early-boot
    // events (WiFi connect, NTP) to be captured before dataLogger.begin().
    // Cap the buffer to prevent unbounded heap growth if filesystem init is delayed.
    if (writeBuffer.count() >= LOG_FLUSH_MAX_LINES * 4)
        return;
    writeBuffer.push(jsonLine);
}

void DataLogger::flushBuffer() {
    if (writeBuffer.empty() || !fsReady)
        return;

    File f = SPIFFS.open(LOG_CURRENT_FILE, FILE_APPEND);
    if (!f) {
        LOG("DLOG", "Failed to open log file for writing");
        writeBuffer.clear();
        return;
    }

    // A single write avoids per-line metadata updates that stall the UART state machine
    currentFileSize += writeBuffer.writeTo(f);
    f.close();
    lastFlushMs = millis();

    // Check if rotation is needed (deferred — actual compression happens in loop())
    if (currentFileSize >= LOG_MAX_FILE_SIZE && !rotationPending && !compressor.isActive()) {
        pendingSrcPath = String(LOG_DIR) + "/" + String(static_cast<long>(sysMgr.now())) + ".jsonl";
        LOG("DLOG", "Rotating log -> %s.hs (%u bytes)", pendingSrcPath.c_str(), currentFileSize);

        // Rename current log to uncompressed archive (fast, ~5ms)
        SPIFFS.rename(LOG_CURRENT_FILE, pendingSrcPath);
        currentFileSize = 0;
        rotationPending = true;
    }
}

// -- UDP syslog sender -------------------------------------------------------

void DataLogger::sendSyslog(const String& line) {
    if (!syslogCheck)
        return;
    auto cfg = syslogCheck();
    if (!cfg.enabled || cfg.ip.isEmpty())
        return;

    // BSD syslog format (RFC 3164): <PRI>HOSTNAME APP: MESSAGE
    // Keep it minimal — the JSON line is the message payload
    String packet = String(SYSLOG_PRI) + "openneato: " + line;
    syslogUdp.beginPacket(cfg.ip.c_str(), SYSLOG_DEFAULT_PORT);
    syslogUdp.write(reinterpret_cast<const uint8_t *>(packet.c_str()), packet.length());
    syslogUdp.endPacket();
}

// -- Public logging methods --------------------------------------------------

void DataLogger::logEvent(const char *type, const JsonObject& data) {
    // Skip if logging is off — no filesystem I/O, no buffer growth.
    // If logLevelCheck is not yet wired (null during early boot), default to off.
    if (!logLevelCheck || logLevelCheck() == LOG_LEVEL_OFF)
        return;

    String line = JsonObject().num("t", sysMgr.now()).str("typ", type).raw("d", data.toString()).toString();

    // Route to syslog (UDP) or flash buffer based on syslog setting.
    // When syslog is enabled, skip flash writes entirely to avoid wear.
    if (syslogCheck) {
        auto cfg = syslogCheck();
        if (cfg.enabled && !cfg.ip.isEmpty()) {
            sendSyslog(line);
            return;
        }
    }
    bufferLine(line);
}

// Log an event whose data starts with a tag field (e.g. {"event":"..."}) followed by extra fields.
void DataLogger::logTagged(const char *type, const char *tagKey, const String& tag, const JsonObject& extra) {
    JsonObject data;
    data.str(tagKey, tag).merge(extra);
    logEvent(type, data);
}

static const char *httpMethodStr(WebRequestMethodComposite method) {
    if (method == HTTP_GET)
        return "GET";
    if (method == HTTP_POST)
        return "POST";
    if (method == HTTP_DELETE)
        return "DELETE";
    if (method == HTTP_PUT)
        return "PUT";
    return "UNKNOWN";
}

void DataLogger::logRequest(WebRequestMethodComposite method, const String& path, int status, unsigned long ms) {
    logEvent("request",
             JsonObject().str("method", httpMethodStr(method)).str("path", path).num("status", status).num("ms", ms));
}

void DataLogger::logWifi(const String& event, const JsonObject& extra) {
    logTagged("wifi", "event", event, extra);
}

void DataLogger::logOta(const String& event, const JsonObject& extra) {
    logTagged("ota", "event", event, extra);
}

void DataLogger::logNtp(const String& event, const JsonObject& extra) {
    logTagged("ntp", "event", event, extra);
}

void DataLogger::logGenericEvent(const String& category, const JsonObject& extra) {
    logTagged("event", "category", category, extra);
}

void DataLogger::logNotification(const String& category, const String& message, bool success) {
    logEvent("event",
             JsonObject().str("category", category).str("msg", message).str("status", success ? "ok" : "fail"));
}

void DataLogger::logBootEvent() {
    int reason = static_cast<int>(esp_reset_reason());
    String reasonStr;
    switch (reason) {
        case 1:
            reasonStr = "POWERON";
            break;
        case 3:
            reasonStr = "SW_RESET";
            break;
        case 4:
            reasonStr = "PANIC";
            break;
        case 5:
            reasonStr = "INT_WDT";
            break;
        case 6:
            reasonStr = "TASK_WDT";
            break;
        case 7:
            reasonStr = "WDT";
            break;
        case 8:
            reasonStr = "DEEPSLEEP";
            break;
        case 9:
            reasonStr = "BROWNOUT";
            break;
        case 10:
            reasonStr = "SDIO";
            break;
        default:
            reasonStr = "UNKNOWN_" + String(reason);
            break;
    }

    logEvent("boot", JsonObject().str("reason", reasonStr).num("heap", ESP.getFreeHeap()));
}

// -- NeatoSerial logger hook -------------------------------------------------

void DataLogger::onCommand(const String& cmd, CommandStatus status, unsigned long ms, const String& raw, int queueDepth,
                           size_t respBytes, unsigned long cacheAgeMs) {
    int level = logLevelCheck ? logLevelCheck() : LOG_LEVEL_OFF;
    if (level == LOG_LEVEL_OFF)
        return;

    // Skip cache hits — they are memory lookups, not real serial I/O.
    if (cacheAgeMs > 0)
        return;

    // Info level: only log failures (timeouts, errors, queue_full, unsupported).
    // Successful routine polls are noise at info level.
    if (level == LOG_LEVEL_INFO && status == CMD_SUCCESS)
        return;

    // Convert status enum to string for JSON
    const char *statusStr;
    switch (status) {
        case CMD_SUCCESS:
            statusStr = "ok";
            break;
        case CMD_TIMEOUT:
            statusStr = "timeout";
            break;
        case CMD_PARSE_FAILED:
            statusStr = "parse_failed";
            break;
        case CMD_SERIAL_ERROR:
            statusStr = "serial_error";
            break;
        case CMD_UNSUPPORTED:
            statusStr = "unsupported";
            break;
        case CMD_QUEUE_FULL:
            statusStr = "queue_full";
            break;
        default:
            statusStr = "unknown";
            break;
    }

    // Log command metadata; include raw response only at debug level
    JsonObject data;
    data.str("cmd", cmd).str("status", statusStr).num("ms", ms).num("q", queueDepth).num("bytes", respBytes);
    if (level >= LOG_LEVEL_DEBUG)
        data.str("resp", raw);
    logEvent("command", data);
}

// -- Log file management -----------------------------------------------------

std::vector<LogFileInfo> DataLogger::listLogs() {
    std::vector<LogFileInfo> files;
    if (!fsReady)
        return files;

    // Add current log — always present when logging is active.
    // Size from tracked flushed bytes + unflushed buffer estimate (no filesystem I/O).
    LogFileInfo current;
    current.name = "current.jsonl";
    current.size = currentFileSize + writeBuffer.bytes();
    files.push_back(current);

    // List archived logs
    File root = SPIFFS.open(LOG_DIR);
    if (!root || !root.isDirectory())
        return files;

    File entry = root.openNextFile();
    while (entry) {
        String name = String(entry.name());
        if (isJsonlFile(name) && name != "current.jsonl") {
            LogFileInfo info;
            info.name = name;
            info.size = entry.size();
            info.compressed = name.endsWith(".hs");
            files.push_back(info);
        }
        entry = root.openNextFile();
    }

    return files;
}

std::shared_ptr<LogReader> DataLogger::readLog(const String& filename) {
    if (!fsReady)
        return nullptr;

    if (filename != "current.jsonl")
        return openFileReader(String(LOG_DIR) + "/" + filename);

    // current.jsonl: serve file content + unflushed buffer as a single stream.
    // The file may not exist yet if nothing has been flushed, but buffer may have data.
    String tail = writeBuffer.joined();
    File f;
    if (SPIFFS.exists(LOG_CURRENT_FILE))
        f = SPIFFS.open(LOG_CURRENT_FILE, FILE_READ);
    if (!f && tail.isEmpty())
        return nullptr;
    return std::make_shared<BufferedLogReader>(std::move(f), std::move(tail));
}

bool DataLogger::deleteLog(const String& filename) {
    if (!fsReady)
        return false;

    String path;
    if (filename == "current.jsonl") {
        path = LOG_CURRENT_FILE;
    } else {
        path = String(LOG_DIR) + "/" + filename;
    }

    return SPIFFS.remove(path);
}

void DataLogger::deleteAllLogs() {
    if (!fsReady)
        return;

    // Collect all paths — actual deletion is deferred to loop() (one per iteration)
    bulkDeletePaths.clear();

    // Current log
    if (SPIFFS.exists(LOG_CURRENT_FILE)) {
        bulkDeletePaths.push_back(LOG_CURRENT_FILE);
        currentFileSize = 0;
    }

    // Archived logs
    File root = SPIFFS.open(LOG_DIR);
    if (root && root.isDirectory()) {
        File entry = root.openNextFile();
        while (entry) {
            String name = String(entry.name());
            if (isJsonlFile(name)) {
                bulkDeletePaths.push_back(String(LOG_DIR) + "/" + name);
            }
            entry = root.openNextFile();
        }
    }

    if (!bulkDeletePaths.empty()) {
        bulkDeletePending = true;
    }
}

// -- Helpers -----------------------------------------------------------------
