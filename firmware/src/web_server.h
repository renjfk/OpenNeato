#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <ESPAsyncWebServer.h>
#include <functional>
#include "config.h"
#include "neato_commands.h"
#include "data_logger.h"

class NeatoSerial;
class SystemManager;
class FirmwareManager;
class SettingsManager;
class ManualCleanManager;
class NotificationManager;
class CleaningHistory;
class WiFiManager;
class Scheduler;

class WebServer {
public:
    WebServer(AsyncWebServer& server, NeatoSerial& neato, DataLogger& logger, SystemManager& sys, FirmwareManager& fw,
              SettingsManager& settings, ManualCleanManager& manual, NotificationManager& notif,
              CleaningHistory& history, WiFiManager& wifi, Scheduler& scheduler);
    void begin();

    // Last time any API request was received (millis()). Any module can check
    // this to detect frontend connectivity without dedicated heartbeat calls.
    static unsigned long lastApiActivity;

private:
    AsyncWebServer& server;
    NeatoSerial& neato;
    DataLogger& logger;
    SystemManager& sysMgr;
    FirmwareManager& fwMgr;
    SettingsManager& settingsMgr;
    ManualCleanManager& manualMgr;
    NotificationManager& notifMgr;
    CleaningHistory& historyMgr;
    WiFiManager& wifiMgr;
    Scheduler& scheduler;

    void registerCrossSiteGuard();
    void registerApiRoutes();
    void registerManualRoutes();
    void registerLogRoutes();
    void registerSystemRoutes();
    void registerSettingsRoutes();
    void registerFirmwareRoutes();
    void registerMapRoutes();
    void registerWiFiRoutes();
    static void sendGzipAsset(AsyncWebServerRequest *request, const uint8_t *data, size_t len, const char *contentType);
    static void sendError(AsyncWebServerRequest *request, int code, const String& msg);
    static void sendOk(AsyncWebServerRequest *request);

    // Wrap server.on() with automatic request timing and logging.
    // Handler returns the HTTP status code it sent; the wrapper logs it.
    using SyncHandler = std::function<int(AsyncWebServerRequest *)>;
    void loggedRoute(const char *path, WebRequestMethodComposite httpMethod, SyncHandler handler);

    using BodyHandler = std::function<int(AsyncWebServerRequest *, uint8_t *data, size_t len)>;
    void loggedBodyRoute(const char *path, WebRequestMethodComposite httpMethod, BodyHandler handler);

    // Async GET returning JSON: the handler starts the request and calls done(ok, data)
    // when the result arrives (504 on failure).
    using JsonDone = std::function<void(bool, const JsonSerializable&)>;
    using AsyncJsonHandler = std::function<void(AsyncWebServerRequest *, const JsonDone&)>;
    void asyncJsonRoute(const char *path, AsyncJsonHandler handler);

    // Async POST action: the handler returns false if the action could not be
    // started (503), otherwise calls done(ok) when it completes (200 or 504).
    using ActionDone = std::function<void(bool)>;
    using AsyncActionHandler = std::function<bool(AsyncWebServerRequest *, const ActionDone&)>;
    void asyncActionRoute(const char *path, AsyncActionHandler handler);

    // Synchronous JSON GET and synchronous action (responds {"ok":true}).
    void jsonRoute(const char *path, std::function<String()> json);
    void actionRoute(const char *path, WebRequestMethodComposite httpMethod, std::function<void()> action);

    // Query parameter value, or empty string when absent.
    static String param(AsyncWebServerRequest *request, const char *name);
    static int intParam(AsyncWebServerRequest *request, const char *name) { return param(request, name).toInt(); }
    static bool boolParam(AsyncWebServerRequest *request, const char *name) { return intParam(request, name) != 0; }

    // Stream a file as a chunked download (decompressing .hs transparently).
    static void sendDownload(AsyncWebServerRequest *request, std::shared_ptr<LogReader> reader, const String& filename);
};

#endif // WEB_SERVER_H
