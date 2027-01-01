#ifndef DATA_LOGGER_H
#define DATA_LOGGER_H

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <SPIFFS.h>
#include <WiFiUdp.h>
#include <functional>
#include <memory>
#include <vector>
#include "config.h"
#include "file_store.h"
#include "json_fields.h"
#include "loop_task.h"

class NeatoSerial;
class SystemManager;


// Log file metadata for API listing
struct LogFileInfo : public JsonSerializable {
    String name;
    size_t size = 0;
    bool compressed = false;

    void writeFields(JsonObject& obj) const override;
};

class DataLogger : public LoopTask {
public:
    DataLogger(NeatoSerial& neato, SystemManager& sys);

    void begin();

    // -- Public logging methods (called by other modules) --------------------
    // These are safe to call from any context (request handlers, callbacks,
    // event handlers). They only append to an in-memory buffer; actual
    // filesystem I/O is deferred to loop().

    void logRequest(WebRequestMethodComposite method, const String& path, int status, unsigned long ms);
    void logWifi(const String& event, const JsonObject& extra = JsonObject());
    void logOta(const String& event, const JsonObject& extra = JsonObject());
    void logNtp(const String& event, const JsonObject& extra = JsonObject());
    void logGenericEvent(const String& category, const JsonObject& extra = JsonObject());
    void logNotification(const String& category, const String& message, bool success);

    // Log level check — returns current log level from SettingsManager.
    // 0=off (no logging), 1=info (events only), 2=debug (all commands + raw responses).
    // Wired by main.cpp to SettingsManager.
    using LogLevelCheck = std::function<int()>;
    void setLogLevelCheck(LogLevelCheck check) { logLevelCheck = check; }

    // Syslog check — returns whether syslog is enabled and the target host.
    // When enabled, log output goes to UDP instead of flash.
    struct SyslogConfig {
        bool enabled = false;
        String ip;
    };
    using SyslogCheck = std::function<SyslogConfig()>;
    void setSyslogCheck(SyslogCheck check) { syslogCheck = check; }

    // -- Log file management (for API) --------------------------------------

    std::vector<LogFileInfo> listLogs();
    std::shared_ptr<LogReader> readLog(const String& filename);
    bool deleteLog(const String& filename);
    void deleteAllLogs();

private:
    void tick() override; // Runs every 50ms — flush buffer, compression step, limit enforcement

    NeatoSerial& neato;
    SystemManager& sysMgr;
    LogLevelCheck logLevelCheck;
    SyslogCheck syslogCheck;

    // UDP syslog sender — fire-and-forget, no ack
    WiFiUDP syslogUdp;
    void sendSyslog(const String& line);

    void logEvent(const char *type, const JsonObject& data);
    void logTagged(const char *type, const char *tagKey, const String& tag, const JsonObject& extra);

    // Filesystem state
    bool fsReady = false;

    // -- Write buffer (non-blocking log writes) ------------------------------
    // Log lines accumulate in memory; loop() flushes them to filesystem.
    LineBuffer writeBuffer;
    unsigned long lastFlushMs = 0;
    size_t currentFileSize = 0; // Tracked in memory to avoid filesystem stat on every write

    void bufferLine(const String& jsonLine);
    void flushBuffer();

    // -- Deferred rotation ---------------------------------------------------
    // After flush detects file too large, it renames current.jsonl to a temp
    // uncompressed archive. Compression happens incrementally in loop().
    bool rotationPending = false;
    String pendingSrcPath;
    FileCompressor compressor;

    Ticker enforceLimitsTicker; // Throttle limit enforcement to once per 30s instead of every 50ms tick

    // -- Deferred bulk delete ------------------------------------------------
    bool bulkDeletePending = false;
    std::vector<String> bulkDeletePaths;

    // Boot tasks
    void logBootEvent();

    // NeatoSerial logger hook (enhanced with status, queue depth, response size, cache info)
    // cacheAgeMs: 0 = fresh serial fetch, >0 = served from cache (age in ms)
    void onCommand(const String& cmd, CommandStatus status, unsigned long ms, const String& raw, int queueDepth,
                   size_t respBytes, unsigned long cacheAgeMs);
};

#endif // DATA_LOGGER_H
