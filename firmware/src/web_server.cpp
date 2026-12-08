#include "web_server.h"
#include "web_assets.h"
#include "neato_serial.h"
#include "data_logger.h"
#include "system_manager.h"
#include "settings_manager.h"
#include "firmware_manager.h"
#include "manual_clean_manager.h"
#include "notification_manager.h"
#include "cleaning_history.h"
#include "wifi_manager.h"
#include "scheduler.h"
#include <SPIFFS.h>

unsigned long WebServer::lastApiActivity = 0;

WebServer::WebServer(AsyncWebServer& server, NeatoSerial& neato, DataLogger& logger, SystemManager& sys,
                     FirmwareManager& fw, SettingsManager& settings, ManualCleanManager& manual,
                     NotificationManager& notif, CleaningHistory& history, WiFiManager& wifi, Scheduler& scheduler) :
    server(server), neato(neato), logger(logger), sysMgr(sys), fwMgr(fw), settingsMgr(settings), manualMgr(manual),
    notifMgr(notif), historyMgr(history), wifiMgr(wifi), scheduler(scheduler) {}

void WebServer::loggedRoute(const char *path, WebRequestMethodComposite httpMethod, SyncHandler handler) {
    server.on(path, httpMethod, [this, handler](AsyncWebServerRequest *request) {
        lastApiActivity = millis();
        unsigned long startMs = lastApiActivity;
        int status = handler(request);
        logger.logRequest(request->method(), request->url().c_str(), status, millis() - startMs);
    });
}

void WebServer::loggedBodyRoute(const char *path, WebRequestMethodComposite httpMethod, BodyHandler handler) {
    server.on(
            path, httpMethod, [](AsyncWebServerRequest *request) { /* handled in body callback */ }, nullptr,
            [this, handler](AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t, size_t) {
                lastApiActivity = millis();
                unsigned long startMs = lastApiActivity;
                int status = handler(request, data, len);
                logger.logRequest(request->method(), request->url().c_str(), status, millis() - startMs);
            });
}

void WebServer::asyncJsonRoute(const char *path, AsyncJsonHandler handler) {
    server.on(path, HTTP_GET, [this, path, handler](AsyncWebServerRequest *request) {
        lastApiActivity = millis();
        unsigned long startMs = lastApiActivity;
        auto weak = request->pause();
        handler(request, [this, weak, path, startMs](bool ok, const JsonSerializable& data) {
            auto req = weak.lock();
            if (!req)
                return;
            int status = ok ? 200 : 504;
            logger.logRequest(HTTP_GET, path, status, millis() - startMs);
            if (ok)
                req->send(200, "application/json", data.toJson());
            else
                sendError(req.get(), 504, "timeout");
        });
    });
}

void WebServer::asyncActionRoute(const char *path, AsyncActionHandler handler) {
    server.on(path, HTTP_POST, [this, path, handler](AsyncWebServerRequest *request) {
        lastApiActivity = millis();
        unsigned long startMs = lastApiActivity;
        auto weak = request->pause();
        bool started = handler(request, [this, weak, path, startMs](bool ok) {
            auto req = weak.lock();
            if (!req)
                return;
            int status = ok ? 200 : 504;
            logger.logRequest(HTTP_POST, path, status, millis() - startMs);
            if (ok)
                sendOk(req.get());
            else
                sendError(req.get(), 504, "timeout");
        });
        if (!started) {
            logger.logRequest(HTTP_POST, path, 503, 0);
            sendError(request, 503, "unavailable");
        }
    });
}

void WebServer::jsonRoute(const char *path, std::function<String()> json) {
    loggedRoute(path, HTTP_GET, [json](AsyncWebServerRequest *request) {
        request->send(200, "application/json", json());
        return 200;
    });
}

void WebServer::actionRoute(const char *path, WebRequestMethodComposite httpMethod, std::function<void()> action) {
    loggedRoute(path, httpMethod, [action](AsyncWebServerRequest *request) {
        action();
        sendOk(request);
        return 200;
    });
}

String WebServer::param(AsyncWebServerRequest *request, const char *name) {
    const AsyncWebParameter *p = request->getParam(name);
    return p ? p->value() : String();
}

// Strip .hs extension so browser saves a plain .jsonl file
static String downloadName(const String& filename) {
    if (filename.endsWith(".hs"))
        return filename.substring(0, filename.length() - 3);
    return filename;
}

void WebServer::sendDownload(AsyncWebServerRequest *request, std::shared_ptr<LogReader> reader,
                             const String& filename) {
    // Chunked response never blocks; the reader handles decompression
    AsyncWebServerResponse *response = request->beginChunkedResponse(
            "application/x-ndjson",
            [reader](uint8_t *buffer, size_t maxLen, size_t) -> size_t { return reader->read(buffer, maxLen); });
    response->addHeader("Content-Disposition", "attachment; filename=\"" + downloadName(filename) + "\"");
    request->send(response);
}

void WebServer::sendGzipAsset(AsyncWebServerRequest *request, const uint8_t *data, size_t len,
                              const char *contentType) {
    AsyncWebServerResponse *response = request->beginResponse(200, contentType, data, len);
    response->addHeader("Content-Encoding", "gzip");
    request->send(response);
}

void WebServer::sendError(AsyncWebServerRequest *request, int code, const String& msg) {
    request->send(code, "application/json", JsonObject().str("error", msg).toString());
}

void WebServer::sendOk(AsyncWebServerRequest *request) {
    request->send(200, "application/json", JsonObject().flag("ok", true).toString());
}

void WebServer::begin() {
    // Must be registered before any state-changing route (first match wins)
    registerCrossSiteGuard();

    // Register all embedded frontend assets from the auto-generated registry
    for (size_t i = 0; i < WEB_ASSETS_COUNT; i++) {
        const WebAsset& asset = WEB_ASSETS[i];
        server.on(asset.path, HTTP_GET, [&asset](AsyncWebServerRequest *request) {
            sendGzipAsset(request, asset.data, asset.length, asset.contentType);
        });
    }

    LOG("WEB", "Registered %u embedded assets", WEB_ASSETS_COUNT);

    registerApiRoutes();
    registerManualRoutes();
    registerLogRoutes();
    registerSystemRoutes();
    registerSettingsRoutes();
    registerFirmwareRoutes();
    registerMapRoutes();
    registerWiFiRoutes();

    LOG("WEB", "Frontend and API routes registered");
}

// Sec-Fetch-Site is only appended to requests whose URL is a potentially
// trustworthy one (HTTPS or localhost), and the bridge is normally reached over
// plain HTTP on the LAN. Requests without it fall back to comparing the Origin
// the browser reports with the Host it addressed.
static bool isSameOriginRequest(AsyncWebServerRequest *request) {
    if (const AsyncWebHeader *site = request->getHeader("Sec-Fetch-Site")) {
        String value = site->value();
        return value.equalsIgnoreCase("same-origin") || value.equalsIgnoreCase("none");
    }

    const AsyncWebHeader *origin = request->getHeader("Origin");
    if (!origin) {
        return true; // Not a browser, e.g. curl, Home Assistant or a script
    }

    // "Origin: null" (sandboxed iframe, file:// page) has no scheme separator
    String value = origin->value();
    int schemeEnd = value.indexOf("://");
    return schemeEnd >= 0 && value.substring(schemeEnd + 3).equalsIgnoreCase(request->host());
}

void WebServer::registerCrossSiteGuard() {
    // Browsers send cross-site form posts and multipart uploads without a CORS
    // preflight, so any web page opened on the LAN could otherwise call
    // state-changing endpoints (including a firmware upload). Handler filters
    // run as soon as the headers are parsed, so a matching request lands here
    // before any body or upload chunk reaches the real route. Only requests that
    // are neither same-origin nor non-browser are rejected, because the bundled
    // UI sends same-origin requests and tools such as curl send no origin at all.
    server.on(AsyncURIMatcher::prefix("/api"), HTTP_POST | HTTP_PUT | HTTP_DELETE | HTTP_PATCH,
              [this](AsyncWebServerRequest *request) {
                  logger.logRequest(request->method(), request->url(), 403, 0);
                  sendError(request, 403, "cross-site request rejected");
              })
            .setFilter([](AsyncWebServerRequest *request) { return !isSameOriginRequest(request); });
}

void WebServer::registerApiRoutes() {
    // -- Sensor query endpoints ----------------------------------------------

    asyncJsonRoute("/api/version", [this](AsyncWebServerRequest *, const JsonDone& done) { neato.getVersion(done); });
    asyncJsonRoute("/api/charger", [this](AsyncWebServerRequest *, const JsonDone& done) { neato.getCharger(done); });
    asyncJsonRoute("/api/analog",
                   [this](AsyncWebServerRequest *, const JsonDone& done) { neato.getBatteryAnalog(done); });
    asyncJsonRoute("/api/warranty",
                   [this](AsyncWebServerRequest *, const JsonDone& done) { neato.getBatteryWarranty(done); });
    asyncJsonRoute("/api/motors", [this](AsyncWebServerRequest *, const JsonDone& done) { neato.getMotors(done); });
    asyncJsonRoute("/api/state", [this](AsyncWebServerRequest *, const JsonDone& done) { neato.getState(done); });
    asyncJsonRoute("/api/error", [this](AsyncWebServerRequest *, const JsonDone& done) { neato.getErr(done); });
    asyncJsonRoute("/api/lidar", [this](AsyncWebServerRequest *, const JsonDone& done) { neato.getLdsScan(done); });
    asyncJsonRoute("/api/user-settings",
                   [this](AsyncWebServerRequest *, const JsonDone& done) { neato.getUserSettings(done); });

    // -- Action endpoints ----------------------------------------------------
    // All parameterized actions use query strings: resource URL identifies the
    // command, query params carry arguments (mirrors Neato serial protocol).

    asyncActionRoute("/api/clean", [this](AsyncWebServerRequest *r, const ActionDone& done) {
        return neato.clean(param(r, "action"), done);
    });
    asyncActionRoute("/api/sound", [this](AsyncWebServerRequest *r, const ActionDone& done) {
        return neato.playSound(static_cast<SoundId>(intParam(r, "id")), done);
    });
    asyncActionRoute("/api/power", [this](AsyncWebServerRequest *r, const ActionDone& done) {
        return neato.powerControl(param(r, "action"), done);
    });
    asyncActionRoute("/api/lidar/rotate", [this](AsyncWebServerRequest *r, const ActionDone& done) {
        return neato.setLdsRotation(boolParam(r, "enable"), done);
    });
    asyncActionRoute("/api/user-settings", [this](AsyncWebServerRequest *r, const ActionDone& done) {
        return neato.setUserSetting(param(r, "key"), param(r, "value"), done);
    });
    asyncActionRoute("/api/clear-errors",
                     [this](AsyncWebServerRequest *, const ActionDone& done) { return neato.clearErrors(done); });
    asyncActionRoute("/api/battery/new",
                     [this](AsyncWebServerRequest *, const ActionDone& done) { return neato.newBattery(done); });
    jsonRoute("/api/schedule/next", [this]() { return scheduler.getNextScheduleJson(); });
    actionRoute("/api/schedule/next", HTTP_POST, [this]() { scheduler.requestSkipNextClean(); });
    actionRoute("/api/schedule/next", HTTP_DELETE, [this]() { scheduler.cancelSkipNextClean(); });

    // Serial endpoint — send arbitrary serial command, returns raw response.
    // Always available (no debug gate — useful for diagnostics without enabling verbose logging).
    // Excluded from public API docs (diagnostics-only passthrough).
    server.on("/api/serial", HTTP_POST, [this](AsyncWebServerRequest *request) {
        lastApiActivity = millis();
        unsigned long startMs = lastApiActivity;

        if (!request->hasParam("cmd")) {
            logger.logRequest(HTTP_POST, "/api/serial", 400, millis() - startMs);
            sendError(request, 400, "missing cmd");
            return;
        }
        String cmd = request->getParam("cmd")->value();
        if (cmd.isEmpty()) {
            logger.logRequest(HTTP_POST, "/api/serial", 400, millis() - startMs);
            sendError(request, 400, "empty cmd");
            return;
        }

        auto weak = request->pause();
        bool ok = neato.sendRaw(cmd, [this, weak, startMs](bool /*success*/, const String& response) {
            if (auto req = weak.lock()) {
                unsigned long elapsed = millis() - startMs;
                logger.logRequest(HTTP_POST, "/api/serial", 200, elapsed);
                req->send(200, "text/plain", response);
            }
        });
        if (!ok) {
            logger.logRequest(HTTP_POST, "/api/serial", 503, millis() - startMs);
            sendError(request, 503, "unavailable");
        }
    });

    LOG("WEB", "API routes registered");
}

// -- Manual clean endpoints ---------------------------------------------------

void WebServer::registerManualRoutes() {
    // Register longer paths first — ESPAsyncWebServer matches routes by prefix,
    // so /api/manual would swallow /api/manual/move and /api/manual/motors.

    jsonRoute("/api/manual/status", [this]() { return manualMgr.getStatusJson(); });
    asyncActionRoute("/api/manual/move", [this](AsyncWebServerRequest *r, const ActionDone& done) {
        return manualMgr.move(intParam(r, "left"), intParam(r, "right"), intParam(r, "speed"), done);
    });
    asyncActionRoute("/api/manual/motors", [this](AsyncWebServerRequest *r, const ActionDone& done) {
        return manualMgr.setMotors(boolParam(r, "brush"), boolParam(r, "vacuum"), boolParam(r, "sideBrush"), done);
    });
    asyncActionRoute("/api/manual", [this](AsyncWebServerRequest *r, const ActionDone& done) {
        return manualMgr.enable(boolParam(r, "enable"), done);
    });

    LOG("WEB", "Manual clean routes registered");
}

// -- Log file endpoints ------------------------------------------------------


static String logListJson(const std::vector<LogFileInfo>& files) {
    String json = "[";
    for (size_t i = 0; i < files.size(); i++) {
        if (i > 0)
            json += ",";
        json += files[i].toJson();
    }
    json += "]";
    return json;
}

void WebServer::registerLogRoutes() {

    // GET /api/logs[/filename] — list logs or download a specific file
    // A single BackwardCompatible handler matches both "/api/logs" and "/api/logs/..."
    // This route uses server.on() directly instead of loggedRoute() because
    // compressed log downloads use chunked streaming (beginChunkedResponse) which
    // must not block — loggedRoute's sync wrapper would block until completion.
    server.on("/api/logs", HTTP_GET, [this](AsyncWebServerRequest *request) {
        unsigned long startMs = millis();
        String filename = request->url().substring(String("/api/logs/").length());

        if (filename.isEmpty()) {
            String json = logListJson(logger.listLogs());
            logger.logRequest(HTTP_GET, "/api/logs", 200, millis() - startMs);
            request->send(200, "application/json", json);
            return;
        }

        // Open log via DataLogger — handles path resolution and transparent decompression
        auto reader = logger.readLog(filename);
        if (!reader) {
            logger.logRequest(HTTP_GET, request->url().c_str(), 404, millis() - startMs);
            sendError(request, 404, "log not found");
            return;
        }

        logger.logRequest(HTTP_GET, request->url().c_str(), 200, millis() - startMs);
        sendDownload(request, reader, filename);
    });

    // DELETE /api/logs[/filename] — delete all logs or a specific file
    loggedRoute("/api/logs", HTTP_DELETE, [this](AsyncWebServerRequest *request) -> int {
        String filename = request->url().substring(String("/api/logs/").length());

        if (filename.isEmpty()) {
            logger.deleteAllLogs();
            sendOk(request);
            return 200;
        }

        if (logger.deleteLog(filename)) {
            sendOk(request);
            return 200;
        }

        sendError(request, 404, "log not found");
        return 404;
    });

    LOG("WEB", "Log routes registered");
}

// -- System health endpoint ---------------------------------------------------

void WebServer::registerSystemRoutes() {

    // GET /api/system — live system health (heap, uptime, RSSI, storage, NTP)
    loggedRoute("/api/system", HTTP_GET, [this](AsyncWebServerRequest *request) -> int {
        request->send(200, "application/json", sysMgr.getSystemHealth(settingsMgr.get().tz).toJson());
        return 200;
    });

    // Actions defer their reboot for 500ms, allowing the response to flush.
    actionRoute("/api/system/restart", HTTP_POST, [this]() { sysMgr.restart(); });
    actionRoute("/api/system/reset", HTTP_POST, [this]() { sysMgr.factoryReset(); });
    actionRoute("/api/system/format-fs", HTTP_POST, [this]() { sysMgr.formatFs(); });

    LOG("WEB", "System routes registered");
}

// -- Settings endpoint -------------------------------------------------------

void WebServer::registerSettingsRoutes() {

    // GET /api/settings — all user-configurable settings
    jsonRoute("/api/settings", [this]() { return settingsMgr.get().toJson(); });

    // PUT /api/settings — partial update (only fields present are written)
    loggedBodyRoute("/api/settings", HTTP_PUT,
                    [this](AsyncWebServerRequest *request, uint8_t *data, size_t len) -> int {
                        String body = String(reinterpret_cast<const char *>(data), len);
                        ApplyResult result = settingsMgr.apply(body);
                        if (result == APPLY_INVALID) {
                            sendError(request, 400, "Invalid settings");
                            return 400;
                        }
                        if (result == APPLY_CHANGED) {
                            // Push manual clean settings to manager (no reboot needed)
                            const auto& s = settingsMgr.get();
                            manualMgr.setStallThreshold(s.stallThreshold);
                            manualMgr.setBrushRpm(s.brushRpm);
                            manualMgr.setVacuumSpeed(s.vacuumSpeed);
                            manualMgr.setSideBrushPower(s.sideBrushPower);
                        }
                        request->send(200, "application/json", settingsMgr.get().toJson());
                        return 200;
                    });

    // POST /api/notifications/test?topic=<topic> — send a test notification
    loggedRoute("/api/notifications/test", HTTP_POST, [this](AsyncWebServerRequest *request) -> int {
        if (!request->hasParam("topic")) {
            sendError(request, 400, "missing topic");
            return 400;
        }
        String topic = request->getParam("topic")->value();
        if (topic.isEmpty()) {
            sendError(request, 400, "topic cannot be empty");
            return 400;
        }
        notifMgr.sendTestNotification(topic);
        sendOk(request);
        return 200;
    });

    LOG("WEB", "Settings routes registered");
}

// -- Firmware endpoints -------------------------------------------------------

void WebServer::registerFirmwareRoutes() {

    // GET /api/firmware/version — current ESP32 firmware version + chip model + robot support status
    loggedRoute("/api/firmware/version", HTTP_GET, [this](AsyncWebServerRequest *request) -> int {
        JsonObject obj;
        obj.str("name", "OpenNeato")
                .str("version", fwMgr.getFirmwareVersion())
                .str("chip", fwMgr.getChipModel())
                .str("model", neato.getModelName())
                .str("hostname", settingsMgr.get().hostname)
                .flag("supported", isSupportedModel(neato.getModelName()))
                .flag("identifying", neato.isIdentifying())
                .str("repositoryUrl", "https://github.com/renjfk/OpenNeato")
                .str("license", "MIT");
        request->send(200, "application/json", obj.toString());
        return 200;
    });

    // POST /api/firmware/update?hash=<md5> — single-request firmware upload
    server.on(
            "/api/firmware/update", HTTP_POST,
            // Response handler (called after upload completes)
            [this](AsyncWebServerRequest *request) {
                unsigned long startMs = millis();
                bool ok = fwMgr.getError().isEmpty();

                if (ok) {
                    ok = fwMgr.endUpdate();
                }

                if (!ok) {
                    logger.logRequest(HTTP_POST, "/api/firmware/update", 400, millis() - startMs);
                    sendError(request, 400, fwMgr.getError());
                } else {
                    logger.logRequest(HTTP_POST, "/api/firmware/update", 200, millis() - startMs);
                    AsyncWebServerResponse *response = request->beginResponse(200, "text/plain", "OK");
                    response->addHeader("Connection", "close");
                    request->send(response);
                }
            },
            // Upload handler (called per chunk)
            [this](AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len,
                   bool final) {
                // First chunk: initialize update session
                if (!index) {
                    String md5 = request->hasParam("hash") ? request->getParam("hash")->value() : "";
                    if (!fwMgr.beginUpdate(md5)) {
                        return;
                    }
                }

                if (len) {
                    fwMgr.writeChunk(data, len);

                    // Report progress at most once per second
                    static unsigned long lastProgressMs = 0;
                    unsigned long now = millis();
                    if (now - lastProgressMs >= 1000) {
                        auto percent = static_cast<uint8_t>(
                                request->contentLength() > 0 ? static_cast<float>(fwMgr.getProgress()) * 100.0f /
                                                                       static_cast<float>(request->contentLength())
                                                             : 0);
                        LOG("FW", "Progress: %u%% (%zu/%zu bytes)", percent, fwMgr.getProgress(),
                            request->contentLength());
                        lastProgressMs = now;
                    }
                }
            });

    LOG("WEB", "Firmware routes registered");
}

// -- Map data endpoints -------------------------------------------------------

void WebServer::registerMapRoutes() {

    // GET /api/history[/filename] — list sessions, collection status, or download a specific file
    server.on("/api/history", HTTP_GET, [this](AsyncWebServerRequest *request) {
        lastApiActivity = millis();
        unsigned long startMs = lastApiActivity;
        String suffix = request->url().substring(String("/api/history/").length());

        if (suffix.isEmpty()) {
            // List all session files with embedded session/summary metadata
            auto sessions = historyMgr.listSessions();
            String json = "[";
            for (size_t i = 0; i < sessions.size(); i++) {
                if (i > 0)
                    json += ",";
                const auto& s = sessions[i];
                json += JsonObject()
                                .str("name", s.name)
                                .num("size", s.size)
                                .flag("compressed", s.compressed)
                                .flag("recording", s.recording)
                                .raw("session", s.session.isEmpty() ? String("null") : s.session)
                                .raw("summary", s.summary.isEmpty() ? String("null") : s.summary)
                                .toString();
            }
            json += "]";
            logger.logRequest(HTTP_GET, "/api/history", 200, millis() - startMs);
            request->send(200, "application/json", json);
            return;
        }

        // Download specific session
        auto reader = historyMgr.readSession(suffix);
        if (!reader) {
            logger.logRequest(HTTP_GET, request->url().c_str(), 404, millis() - startMs);
            sendError(request, 404, "session not found");
            return;
        }

        logger.logRequest(HTTP_GET, request->url().c_str(), 200, millis() - startMs);
        sendDownload(request, reader, suffix);
    });

    // DELETE /api/history[/filename] — delete one or all sessions
    loggedRoute("/api/history", HTTP_DELETE, [this](AsyncWebServerRequest *request) -> int {
        String filename = request->url().substring(String("/api/history/").length());

        if (filename.isEmpty()) {
            historyMgr.deleteAllSessions();
            sendOk(request);
            return 200;
        }

        if (historyMgr.deleteSession(filename)) {
            sendOk(request);
            return 200;
        }

        sendError(request, 404, "session not found");
        return 404;
    });

    // POST /api/history/import — upload a .jsonl session file, compress and store
    server.on(
            "/api/history/import", HTTP_POST,
            // Response handler (called after upload completes)
            [this](AsyncWebServerRequest *request) {
                unsigned long startMs = millis();
                bool ok = historyMgr.getImportError().isEmpty();

                if (ok) {
                    ok = historyMgr.endImport();
                }

                if (!ok) {
                    logger.logRequest(HTTP_POST, "/api/history/import", 400, millis() - startMs);
                    sendError(request, 400, historyMgr.getImportError());
                } else {
                    logger.logRequest(HTTP_POST, "/api/history/import", 200, millis() - startMs);
                    sendOk(request);
                }
            },
            // Upload handler (called per chunk)
            [this](AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len,
                   bool final) {
                // First chunk: initialize import session
                if (!index) {
                    if (!historyMgr.beginImport(filename)) {
                        return;
                    }
                }

                if (len && historyMgr.isImporting()) {
                    historyMgr.writeImportChunk(data, len);
                }
            });

    LOG("WEB", "History routes registered");
}

// -- WiFi management endpoints -----------------------------------------------

void WebServer::registerWiFiRoutes() {
    // GET /api/wifi/status , STA + fallback AP snapshot
    asyncJsonRoute("/api/wifi/status",
                   [this](AsyncWebServerRequest *, const JsonDone& done) { wifiMgr.getStatus(done); });

    // GET /api/wifi/scan , list nearby networks
    asyncJsonRoute("/api/wifi/scan",
                   [this](AsyncWebServerRequest *, const JsonDone& done) { wifiMgr.scanNetworks(done); });

    // POST /api/wifi/connect?ssid=&password= , save credentials and connect.
    // On success the device reboots into normal STA mode; on failure the
    // fallback AP stays up so the user can retry.
    asyncActionRoute("/api/wifi/connect", [this](AsyncWebServerRequest *r, const ActionDone& done) {
        return wifiMgr.connect(param(r, "ssid"), param(r, "password"), done);
    });

    // POST /api/wifi/disconnect , clear credentials and drop the connection
    asyncActionRoute("/api/wifi/disconnect",
                     [this](AsyncWebServerRequest *, const ActionDone& done) { return wifiMgr.disconnect(done); });

    LOG("WEB", "WiFi routes registered");
}
