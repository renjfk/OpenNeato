#include "cleaning_history.h"
#include "json_fields.h"
#include "neato_serial.h"
#include "system_manager.h"
#include <SPIFFS.h>
#include <cmath>

CleaningHistory::CleaningHistory(NeatoSerial& neato, DataLogger& logger, SystemManager& sysMgr) :
    LoopTask(HISTORY_INTERVAL_IDLE_MS), neato(neato), dataLogger(logger), systemManager(sysMgr) {
    TaskRegistry::add(this);
}

void CleaningHistory::notifyCleanStart() {
    if (collecting)
        return; // Already recording
    setInterval(HISTORY_INTERVAL_ACTIVE_MS);
}

void CleaningHistory::tick() {
    // Run incremental compression when a session just finished
    if (compressor.isActive()) {
        if (compressor.step()) {
            LOG("HIST", "Compression done: %s", compressor.destPath().c_str());
            // Cache session/summary from memory (avoids decompressing on next list request)
            if (compressor.succeeded() && !pendingSessionJson.isEmpty()) {
                String hsName = compressor.destPath();
                hsName = hsName.substring(hsName.lastIndexOf('/') + 1);
                metaCache[hsName] = {pendingSessionJson, pendingSummaryJson};
            }
            pendingSessionJson = "";
            pendingSummaryJson = "";
            setInterval(HISTORY_INTERVAL_IDLE_MS);
        }
        return;
    }

    if (fetchPending)
        return;

    if (collecting) {
        // Keep a recent battery reading from while the robot is on battery power.
        // The end-of-session read can return 0% right after docking.
        sampleBattery();

        // Periodically flush buffered pose snapshots to disk
        if (!writeBuffer.empty() && millis() - lastFlushMs >= HISTORY_FLUSH_INTERVAL_MS) {
            flushWriteBuffer();
        }
        collectSnapshot();
    } else {
        checkState();
        enforceLimits();
    }
}

// -- State watching (idle mode) ----------------------------------------------

void CleaningHistory::checkState() {
    fetchPending = true;
    neato.getState([this](bool ok, const RobotState& state) {
        fetchPending = false;
        if (!ok)
            return;

        bool wasCleaning = isCleaningState(prevUiState);
        bool nowCleaning = isCleaningState(state.uiState);

        // CLEANINGSUSPENDED + Charging_Cleaning means the robot is on the dock
        // recharging mid-clean and will resume automatically — treat as active
        bool isMidCleanRecharge = isSuspendedState(state.uiState) && state.robotState.indexOf("Charging_Cleaning") >= 0;

        // First poll after boot: if the robot is idle, finalize any orphan sessions
        // left by a previous crash/reboot so they don't get merged into the next clean
        if (prevUiState.isEmpty() && !nowCleaning && !isMidCleanRecharge && !recoveryAttempted) {
            recoveryAttempted = true;
            finalizeOrphanSessions();
        }

        if (!wasCleaning && (nowCleaning || isMidCleanRecharge) && !recoverCollection(state.uiState)) {
            startCollection(state.uiState);
        }

        prevUiState = state.uiState;
    });
}

bool CleaningHistory::isCleaningState(const String& uiState) {
    return uiState.indexOf("HOUSECLEANINGRUNNING") >= 0 || uiState.indexOf("HOUSECLEANINGPAUSED") >= 0 ||
           uiState.indexOf("SPOTCLEANINGRUNNING") >= 0 || uiState.indexOf("SPOTCLEANINGPAUSED") >= 0 ||
           uiState.indexOf("MANUALCLEANING") >= 0;
}

bool CleaningHistory::isPausedState(const String& uiState) {
    return uiState.indexOf("CLEANINGPAUSED") >= 0;
}

bool CleaningHistory::isDockingState(const String& uiState) {
    return uiState.indexOf("DOCKING") >= 0;
}

bool CleaningHistory::isSuspendedState(const String& uiState) {
    return uiState.indexOf("CLEANINGSUSPENDED") >= 0;
}

String CleaningHistory::cleanModeFromState(const String& uiState) {
    if (uiState.indexOf("HOUSECLEANING") >= 0)
        return "house";
    if (uiState.indexOf("SPOTCLEANING") >= 0)
        return "spot";
    if (uiState.indexOf("MANUALCLEANING") >= 0)
        return "manual";
    return "unknown";
}

void CleaningHistory::resetSession() {
    snapshotCount = 0;
    rechargeCount = 0;
    totalDistance = 0.0f;
    totalRotation = 0.0f;
    maxDistFromOrigin = 0.0f;
    errorsDuringClean = 0;
    prevHadError = false;
    hasPrevPose = false;
    prevX = 0.0f;
    prevY = 0.0f;
    prevTheta = 0.0f;
    originX = 0.0f;
    originY = 0.0f;
    visitedCells.clear();
    cleanMode = "";
    sessionStartTime = 0;
    batteryStart = -1;
    batteryLastValid = -1;
    batterySampleAt = 0;
    recharging = false;
    pendingSessionJson = "";
    pendingSummaryJson = "";
}

void CleaningHistory::startCollection(const String& uiState) {
    collecting = true;
    resetSession();

    cleanMode = cleanModeFromState(uiState);
    sessionStartTime = systemManager.now();

    // Create session file: /history/<epoch>.jsonl
    activeFilePath = String(HISTORY_DIR) + "/" + String(static_cast<long>(sessionStartTime)) + ".jsonl";
    activeFile = SPIFFS.open(activeFilePath, FILE_WRITE);
    if (!activeFile) {
        LOG("HIST", "Failed to create session file: %s", activeFilePath.c_str());
        collecting = false;
        return;
    }

    // Fetch battery level for session metadata, then write header
    neato.getCharger([this](bool ok, const ChargerData& charger) {
        if (ok && charger.fuelPercent > 0) {
            batteryStart = charger.fuelPercent;
            if (!charger.chargingActive)
                batteryLastValid = charger.fuelPercent;
        }
        writeSessionHeader();
    });

    batterySampleAt = millis();
    setInterval(HISTORY_INTERVAL_ACTIVE_MS);
    LOG("HIST", "Collection started (mode: %s, file: %s)", cleanMode.c_str(), activeFilePath.c_str());
    dataLogger.logGenericEvent("history_start", JsonObject().str("mode", cleanMode));
}

void CleaningHistory::stopCollection() {
    // Flush any buffered snapshots before writing summary
    flushWriteBuffer();

    // Discard sessions that are too short to produce a useful map
    if (snapshotCount < HISTORY_MIN_SNAPSHOTS) {
        if (activeFile) {
            activeFile.close();
        }
        SPIFFS.remove(activeFilePath);

        LOG("HIST", "Session discarded (%u snapshots < %d minimum)", snapshotCount, HISTORY_MIN_SNAPSHOTS);
        dataLogger.logGenericEvent("history_discard", JsonObject().num("snapshots", snapshotCount));

        collecting = false;
        recharging = false;
        setInterval(HISTORY_INTERVAL_IDLE_MS);
        return;
    }

    // Fetch final battery level for summary. While docked and charging the robot
    // can reset its fuel gauge to 0%, so prefer the last reading taken on battery power.
    neato.getCharger([this](bool ok, const ChargerData& charger) {
        int batteryEndRaw = ok ? charger.fuelPercent : -1;
        bool charging = ok && charger.chargingActive;
        int batteryEnd = batteryEndRaw;
        if ((!ok || charging || batteryEnd <= 0) && batteryLastValid > 0) {
            LOG("HIST", "End battery read %d%%, using last valid %d%%", batteryEnd, batteryLastValid);
            batteryEnd = batteryLastValid;
        }
        if (batteryEnd <= 0)
            batteryEnd = -1; // Unknown - omit instead of writing a misleading 0

        writeSessionSummary(batteryEnd);

        // Close the raw file
        if (activeFile) {
            activeFile.close();
        }

        collecting = false;
        recharging = false;
        setInterval(HISTORY_INTERVAL_IDLE_MS);

        float areaCovered = static_cast<float>(visitedCells.size()) * HISTORY_AREA_CELL_M * HISTORY_AREA_CELL_M;

        LOG("HIST", "Collection stopped (%u snapshots, %.1fm², %d recharges)", snapshotCount, areaCovered,
            rechargeCount);
        dataLogger.logGenericEvent("history_stop", JsonObject()
                                                           .num("snapshots", snapshotCount)
                                                           .real("area_m2", areaCovered, 1)
                                                           .num("recharges", rechargeCount)
                                                           .num("battery_end", batteryEnd)
                                                           .num("battery_end_raw", batteryEndRaw)
                                                           .flag("charging", charging));

        // Start non-blocking compression: raw .jsonl -> .jsonl.hs
        startCompression(activeFilePath);
    });
}

// -- Incremental compression (driven by tick) --------------------------------

void CleaningHistory::startCompression(const String& rawPath) {
    if (compressor.isActive())
        return;
    if (compressor.start(rawPath, rawPath + ".hs")) {
        setInterval(HISTORY_COMPRESS_INTERVAL_MS);
        LOG("HIST", "Starting compression: %s", rawPath.c_str());
    }
}

// -- Session header/summary --------------------------------------------------

String CleaningHistory::sessionHeaderJson() const {
    JsonObject obj;
    obj.str("type", "session").str("mode", cleanMode);
    if (sessionStartTime > 0)
        obj.num("time", sessionStartTime);
    if (batteryStart >= 0)
        obj.num("battery", batteryStart);
    return obj.toString();
}

void CleaningHistory::writeSessionHeader() {
    pendingSessionJson = sessionHeaderJson();
    writeLine(pendingSessionJson);
}

void CleaningHistory::writeSessionSummary(int batteryEnd) {
    time_t endTime = systemManager.now();
    long duration =
            (sessionStartTime > 0 && endTime > sessionStartTime) ? static_cast<long>(endTime - sessionStartTime) : 0;
    float areaCovered = static_cast<float>(visitedCells.size()) * HISTORY_AREA_CELL_M * HISTORY_AREA_CELL_M;
    JsonObject obj;
    obj.str("type", "summary");
    if (endTime > 0)
        obj.num("time", endTime);
    obj.num("duration", duration)
            .str("mode", cleanMode)
            .num("recharges", rechargeCount)
            .num("snapshots", snapshotCount)
            .real("distanceTraveled", totalDistance, 2)
            .real("maxDistFromOrigin", maxDistFromOrigin, 2)
            .real("totalRotation", totalRotation, 1)
            .real("areaCovered", areaCovered, 2)
            .num("errorsDuringClean", errorsDuringClean);
    if (batteryStart >= 0)
        obj.num("batteryStart", batteryStart);
    if (batteryEnd >= 0)
        obj.num("batteryEnd", batteryEnd);
    pendingSummaryJson = obj.toString();
    writeLine(pendingSummaryJson);
}

// -- Buffered file writing ---------------------------------------------------
// Pose snapshots accumulate in writeBuffer; flushed every HISTORY_FLUSH_INTERVAL_MS
// or when the session ends (stopCollection / recovery). This reduces flash wear
// from one write every 2s to one write every 30s during a cleaning session.
// Session header, summary, and recharge markers flush immediately since they
// are rare one-shot writes where crash safety matters.

void CleaningHistory::writeLine(const String& line) {
    if (!activeFile)
        return;
    activeFile.println(line);
    activeFile.flush();
}

void CleaningHistory::bufferLine(const String& line) {
    if (!activeFile)
        return;
    writeBuffer.push(line);
}

void CleaningHistory::flushWriteBuffer() {
    if (writeBuffer.empty() || !activeFile)
        return;
    writeBuffer.writeTo(activeFile);
    activeFile.flush();
    lastFlushMs = millis();
}

// -- Snapshot collection (active mode) ---------------------------------------

static bool parsePose(const String& raw, float& x, float& y, float& theta, float& time) {
    int xPos = raw.indexOf("X=");
    int yPos = raw.indexOf("Y=");
    int tPos = raw.indexOf("Theta=");
    int tmPos = raw.indexOf("Time=");
    if (xPos < 0 || yPos < 0 || tPos < 0 || tmPos < 0)
        return false;

    x = raw.substring(xPos + 2).toFloat();
    y = raw.substring(yPos + 2).toFloat();
    theta = raw.substring(tPos + 6).toFloat();
    time = raw.substring(tmPos + 5).toFloat();
    return true;
}

// Parse a single JSONL line and update session accumulators (header, recharge, pose).
// Returns true if the line was a session header.
bool CleaningHistory::replayLine(const String& line) {
    auto fields = fieldsFromJson(line);
    if (fields.empty())
        return false;

    const Field *typeField = findField(fields, "type");
    if (typeField && typeField->value == "session") {
        const Field *modeField = findField(fields, "mode");
        if (modeField && !modeField->value.isEmpty())
            cleanMode = modeField->value;

        const Field *timeField = findField(fields, "time");
        if (timeField) {
            long t = timeField->value.toInt();
            if (t > 0)
                sessionStartTime = static_cast<time_t>(t);
        }

        const Field *battField = findField(fields, "battery");
        if (battField)
            batteryStart = battField->value.toInt();
        return true;
    }

    if (typeField && typeField->value == "recharge") {
        rechargeCount++;
        return false;
    }

    // Pose snapshot line
    const Field *xf = findField(fields, "x");
    const Field *yf = findField(fields, "y");
    const Field *tf = findField(fields, "t");
    if (xf && yf && tf) {
        updateAccumulators(xf->value.toFloat(), yf->value.toFloat(), tf->value.toFloat());
        snapshotCount++;
    }
    return false;
}

bool CleaningHistory::recoverCollection(const String& uiState) {
    // Only attempt recovery once after boot — avoid scanning filesystem on every clean start
    if (recoveryAttempted)
        return false;
    recoveryAttempted = true;

    File root = SPIFFS.open(HISTORY_DIR);
    if (!root || !root.isDirectory())
        return false;

    // Collect all history filenames (both .jsonl and .jsonl.hs) and sort descending
    // (newest first). Then walk from newest to oldest: collect orphan .jsonl files
    // until we hit a compressed .jsonl.hs — that marks a completed session boundary,
    // so everything older belongs to previous cleans and should not be touched.
    // Also clean up any raw .jsonl that has a .jsonl.hs counterpart (stale leftover).
    std::vector<String> allFiles;
    File entry = root.openNextFile();
    while (entry) {
        String path = String(entry.path());
        if (path.endsWith(".jsonl") || path.endsWith(".jsonl.hs"))
            allFiles.push_back(path);
        entry = root.openNextFile();
    }

    std::sort(allFiles.begin(), allFiles.end(), [](const String& a, const String& b) { return a > b; });

    std::vector<String> orphans;
    for (const auto& path: allFiles) {
        if (path.endsWith(".jsonl.hs")) {
            // Hit a compressed file — this is the boundary of a completed session.
            // Stop collecting; everything older is from previous cleans.
            break;
        }
        // Raw .jsonl — check if a compressed copy exists (stale leftover)
        if (SPIFFS.exists(path + ".hs")) {
            SPIFFS.remove(path);
            LOG("HIST", "Removed stale raw file: %s (compressed copy exists)", path.c_str());
            continue;
        }
        // Check if it has a summary (completed but not yet compressed)
        String firstLine, lastLine;
        readFirstLastLines(path, false, firstLine, lastLine);
        if (lastLine.indexOf("\"type\":\"summary\"") >= 0)
            continue;
        orphans.push_back(path);
    }

    if (orphans.empty())
        return false;

    // orphans are newest-first; reverse to get chronological order (oldest first)
    std::reverse(orphans.begin(), orphans.end());

    // The oldest orphan becomes the target; newer ones are merged into it then deleted
    String targetPath = orphans[0];

    if (orphans.size() > 1) {
        File target = SPIFFS.open(targetPath, FILE_APPEND);
        if (target) {
            for (size_t i = 1; i < orphans.size(); i++) {
                File src = SPIFFS.open(orphans[i], FILE_READ);
                if (!src)
                    continue;
                while (src.available()) {
                    String line = src.readStringUntil('\n');
                    line.trim();
                    if (line.isEmpty())
                        continue;
                    // Skip duplicate session headers from newer orphans
                    if (line.indexOf("\"type\":\"session\"") >= 0)
                        continue;
                    target.println(line);
                }
                src.close();
                SPIFFS.remove(orphans[i]);
                LOG("HIST", "Merged orphan %s into %s", orphans[i].c_str(), targetPath.c_str());
            }
            target.flush();
            target.close();
        }
    }

    // Now replay the merged file to rebuild accumulators
    resetSession();
    cleanMode = cleanModeFromState(uiState);
    activeFilePath = targetPath;

    File recoveryFile = SPIFFS.open(targetPath, FILE_READ);
    if (!recoveryFile)
        return false;

    bool hasSessionHeader = false;
    while (recoveryFile.available()) {
        String line = recoveryFile.readStringUntil('\n');
        line.trim();
        if (line.isEmpty())
            continue;
        if (replayLine(line))
            hasSessionHeader = true;
    }
    recoveryFile.close();

    // Fall back to extracting start time from the filename
    if (sessionStartTime <= 0) {
        String name = targetPath;
        int slash = name.lastIndexOf('/');
        if (slash >= 0)
            name = name.substring(slash + 1);
        int dot = name.indexOf('.');
        if (dot > 0)
            sessionStartTime = static_cast<time_t>(name.substring(0, dot).toInt());
    }

    activeFile = SPIFFS.open(activeFilePath, FILE_APPEND);
    if (!activeFile) {
        activeFilePath = "";
        resetSession();
        return false;
    }

    collecting = true;
    setInterval(HISTORY_INTERVAL_ACTIVE_MS);
    LOG("HIST", "Recovered session: %s (%u snapshots, %zu orphans merged)", activeFilePath.c_str(), snapshotCount,
        orphans.size());
    dataLogger.logGenericEvent("history_recover", JsonObject()
                                                          .str("path", activeFilePath)
                                                          .num("snapshots", snapshotCount)
                                                          .num("orphans", static_cast<int>(orphans.size())));

    if (!hasSessionHeader) {
        writeSessionHeader();
    }
    return true;
}

void CleaningHistory::finalizeOrphanSessions() {
    // Called once at boot when the robot is idle. Finds orphan .jsonl files
    // (no summary line, no compressed counterpart) and finalizes them: replay
    // to compute summary stats, append summary line, then start compression.
    File root = SPIFFS.open(HISTORY_DIR);
    if (!root || !root.isDirectory())
        return;

    std::vector<String> allFiles;
    File entry = root.openNextFile();
    while (entry) {
        String path = String(entry.path());
        if (path.endsWith(".jsonl") || path.endsWith(".jsonl.hs"))
            allFiles.push_back(path);
        entry = root.openNextFile();
    }

    std::sort(allFiles.begin(), allFiles.end(), [](const String& a, const String& b) { return a > b; });

    std::vector<String> orphans;
    for (const auto& path: allFiles) {
        if (path.endsWith(".jsonl.hs"))
            break; // Completed session boundary
        if (SPIFFS.exists(path + ".hs")) {
            SPIFFS.remove(path);
            continue;
        }
        String firstLine, lastLine;
        readFirstLastLines(path, false, firstLine, lastLine);
        if (lastLine.indexOf("\"type\":\"summary\"") >= 0)
            continue;
        orphans.push_back(path);
    }

    if (orphans.empty())
        return;

    // Finalize each orphan: replay to rebuild stats, write summary, compress
    for (const auto& orphanPath: orphans) {
        resetSession();

        // Replay to rebuild accumulators
        File f = SPIFFS.open(orphanPath, FILE_READ);
        if (!f)
            continue;
        while (f.available()) {
            String line = f.readStringUntil('\n');
            line.trim();
            if (line.isEmpty())
                continue;
            replayLine(line);
        }
        f.close();

        // Extract start time from filename if not found in header
        if (sessionStartTime <= 0) {
            String name = orphanPath;
            int slash = name.lastIndexOf('/');
            if (slash >= 0)
                name = name.substring(slash + 1);
            int dot = name.indexOf('.');
            if (dot > 0)
                sessionStartTime = static_cast<time_t>(name.substring(0, dot).toInt());
        }

        // Open for append and write summary
        activeFilePath = orphanPath;
        activeFile = SPIFFS.open(orphanPath, FILE_APPEND);
        if (!activeFile)
            continue;

        writeSessionSummary(-1); // Battery end unknown for interrupted sessions
        activeFile.close();

        LOG("HIST", "Finalized orphan: %s (%u snapshots)", orphanPath.c_str(), snapshotCount);
        dataLogger.logGenericEvent("history_finalize",
                                   JsonObject().str("path", orphanPath).num("snapshots", snapshotCount));

        // Queue compression (only one at a time — first orphan wins, rest will
        // be picked up on next boot or left as uncompressed)
        startCompression(orphanPath);
    }

    activeFilePath = "";
    activeFile = File();
}

void CleaningHistory::sampleBattery() {
    if (recharging || millis() - batterySampleAt < HISTORY_BATTERY_SAMPLE_MS)
        return;
    batterySampleAt = millis();

    neato.getCharger([this](bool ok, const ChargerData& charger) {
        // Ignore readings taken while charging on the dock: FuelPercent can be 0
        // there even though the battery still holds a charge.
        if (ok && charger.fuelPercent > 0 && !charger.chargingActive && !recharging)
            batteryLastValid = charger.fuelPercent;
    });
}

void CleaningHistory::collectSnapshot() {
    fetchPending = true;

    neato.getState([this](bool stateOk, const RobotState& state) {
        if (stateOk) {
            prevUiState = state.uiState;

            bool isDocking = isDockingState(state.uiState);
            bool isCleaning = isCleaningState(state.uiState);
            bool isSuspended = isSuspendedState(state.uiState);
            bool isChargingMidClean = state.robotState.indexOf("Charging_Cleaning") >= 0;

            // Mid-clean recharge: robot returns to base to charge before resuming.
            // The UI state can be DOCKING (on the way back) or CLEANINGSUSPENDED
            // (already on the dock and charging). Both combined with the
            // Charging_Cleaning robot state indicate a recharge-and-resume cycle.
            if ((isDocking || isSuspended) && isChargingMidClean) {
                if (!recharging) {
                    recharging = true;
                    rechargeCount++;
                    LOG("HIST", "Recharge #%d detected — pausing collection", rechargeCount);
                    dataLogger.logGenericEvent("history_recharge_start", JsonObject().num("count", rechargeCount));

                    if (hasPrevPose) {
                        writeLine(JsonObject()
                                          .str("type", "recharge")
                                          .real("x", prevX, 3)
                                          .real("y", prevY, 3)
                                          .toString());
                    }
                }
                fetchPending = false;
                return;
            }

            if (recharging && isCleaning) {
                recharging = false;
                batteryLastValid = -1; // Resumed cleaning makes the pre-recharge level stale
                batterySampleAt = 0;
                LOG("HIST", "Recharge done — resuming collection");
                dataLogger.logGenericEvent("history_recharge_end");
            }

            if (!isCleaning && !isDocking && !isSuspended) {
                fetchPending = false;
                stopCollection();
                return;
            }

            // Paused — keep session open but skip snapshot collection
            if (isPausedState(state.uiState)) {
                fetchPending = false;
                return;
            }
        }

        neato.getErr([this](bool errOk, const ErrorData& err) {
            if (errOk) {
                if (err.hasError && !prevHadError) {
                    errorsDuringClean++;
                }
                prevHadError = err.hasError;
            }

            if (recharging) {
                fetchPending = false;
                return;
            }

            neato.getRobotPos(true, [this](bool posOk, const RobotPosData& pos) {
                fetchPending = false;
                if (!posOk)
                    return;

                float x, y, theta, time;
                if (!parsePose(pos.raw, x, y, theta, time)) {
                    LOG("HIST", "Failed to parse pose");
                    return;
                }

                writeSnapshot(x, y, theta, time);
            });
        });
    });
}

void CleaningHistory::updateAccumulators(float x, float y, float theta) {
    if (!hasPrevPose) {
        originX = x;
        originY = y;
        prevX = x;
        prevY = y;
        prevTheta = theta;
        hasPrevPose = true;
    } else {
        float dx = x - prevX;
        float dy = y - prevY;
        totalDistance += sqrtf(dx * dx + dy * dy);

        float dTheta = theta - prevTheta;
        if (dTheta > 180.0f)
            dTheta -= 360.0f;
        if (dTheta < -180.0f)
            dTheta += 360.0f;
        totalRotation += fabsf(dTheta);

        prevX = x;
        prevY = y;
        prevTheta = theta;
    }

    float dox = x - originX;
    float doy = y - originY;
    float distFromOrigin = sqrtf(dox * dox + doy * doy);
    if (distFromOrigin > maxDistFromOrigin) {
        maxDistFromOrigin = distFromOrigin;
    }

    int ix = static_cast<int>(floorf(x / HISTORY_AREA_CELL_M));
    int iy = static_cast<int>(floorf(y / HISTORY_AREA_CELL_M));
    uint32_t cellKey = (static_cast<uint32_t>(ix & 0xFFFF) << 16) | static_cast<uint32_t>(iy & 0xFFFF);
    visitedCells.insert(cellKey);
}

void CleaningHistory::writeSnapshot(float x, float y, float theta, float time) {
    // Localization resets to origin right before session ends — drop if the
    // robot was far from origin (genuine return-to-base passes through gradually)
    if (hasPrevPose && fabsf(x) < 0.001f && fabsf(y) < 0.001f && fabsf(theta) < 0.1f) {
        float prevDist = sqrtf(prevX * prevX + prevY * prevY);
        if (prevDist > 1.0f) {
            return;
        }
    }

    String line = "{\"x\":" + String(x, 3) + ",\"y\":" + String(y, 3) + ",\"t\":" + String(theta, 1) +
                  ",\"ts\":" + String(time, 1) + "}";

    updateAccumulators(x, y, theta);
    bufferLine(line);
    snapshotCount++;

    if (snapshotCount % 10 == 0) {
        LOG("HIST", "Snapshot #%u (%.1fm traveled, pose: %.2f,%.2f,%.0f)", snapshotCount, totalDistance, x, y, theta);
    }
}

// -- Storage enforcement (mirrors DataLogger::enforceLimits) -----------------

void CleaningHistory::enforceLimits() {
    String deleted = pruneOldest(HISTORY_DIR, HISTORY_MAX_FS_PERCENT, HISTORY_MIN_FS_PERCENT, HISTORY_MAX_FILES);
    if (!deleted.isEmpty())
        metaCache.erase(deleted);
}

// -- File management (for API) -----------------------------------------------

void CleaningHistory::readFirstLastLines(const String& path, bool compressed, String& firstLine, String& lastLine) {
    firstLine = "";
    lastLine = "";

    if (compressed) {
        // Stream-decompress keeping only the first and last lines in memory
        // to avoid buffering the entire file (large sessions can exceed 100KB
        // decompressed which exhausts ESP32-C3 heap).
        File f = SPIFFS.open(path, FILE_READ);
        if (!f)
            return;
        CompressedLogReader reader(std::move(f));
        uint8_t buf[256];
        size_t n;
        bool firstDone = false;
        // Current incomplete line being assembled from chunks
        String current;
        while ((n = reader.read(buf, sizeof(buf))) > 0) {
            for (size_t i = 0; i < n; i++) {
                char c = static_cast<char>(buf[i]);
                if (c == '\n') {
                    current.trim();
                    if (current.length() > 0) {
                        if (!firstDone) {
                            firstLine = current;
                            firstDone = true;
                        }
                        // Always overwrite lastLine with the most recent non-empty line
                        lastLine = current;
                    }
                    current = "";
                } else {
                    current += c;
                }
            }
        }
        // Handle final chunk without trailing newline
        current.trim();
        if (current.length() > 0) {
            if (!firstDone) {
                firstLine = current;
            }
            lastLine = current;
        }
    } else {
        // Plain .jsonl — read first line directly, seek backward for last line
        File f = SPIFFS.open(path, FILE_READ);
        if (!f)
            return;
        // Read first line
        firstLine = f.readStringUntil('\n');
        firstLine.trim();
        // Seek backward from end to find last line
        size_t fileSize = f.size();
        if (fileSize < 2) {
            f.close();
            return;
        }
        int pos = static_cast<int>(fileSize) - 2; // Skip trailing newline
        while (pos >= 0) {
            f.seek(pos);
            char c = static_cast<char>(f.read());
            if (c == '\n') {
                break;
            }
            pos--;
        }
        // pos is at the newline before last line, or -1 if only one line
        if (pos < 0) {
            f.close();
            return; // Only one line
        }
        f.seek(pos + 1);
        lastLine = f.readStringUntil('\n');
        lastLine.trim();
        f.close();
    }
}

std::vector<HistorySessionInfo> CleaningHistory::listSessions() {
    std::vector<HistorySessionInfo> result;

    File root = SPIFFS.open(HISTORY_DIR);
    if (!root || !root.isDirectory())
        return result;

    File entry = root.openNextFile();
    while (entry) {
        String fullPath = String(entry.path());
        String name = fullPath;
        int lastSlash = name.lastIndexOf('/');
        if (lastSlash >= 0)
            name = name.substring(lastSlash + 1);

        if (isJsonlFile(name)) {
            // During compression both raw .jsonl and partial .jsonl.hs exist —
            // skip both until compression finishes and the raw source is deleted
            if (isCompressing(fullPath)) {
                entry = root.openNextFile();
                continue;
            }

            // Skip the actively collecting file during disk enumeration.
            // We will manually append it at the end to avoid thread-safety /
            // concurrent modification issues with filesystem iterators.
            if (collecting && fullPath == activeFilePath) {
                entry = root.openNextFile();
                continue;
            }

            HistorySessionInfo info;
            info.name = name;
            info.size = entry.size();
            info.compressed = name.endsWith(".hs");

            // Use cached metadata if available (avoids decompressing .hs files)
            auto cached = metaCache.find(name);
            if (cached != metaCache.end()) {
                info.session = cached->second.session;
                info.summary = cached->second.summary;
            } else {
                String firstLine, lastLine;
                readFirstLastLines(fullPath, info.compressed, firstLine, lastLine);
                info.session = firstLine;
                if (lastLine.indexOf("\"type\":\"summary\"") >= 0) {
                    info.summary = lastLine;
                }
                // Cache for subsequent requests
                metaCache[name] = {info.session, info.summary};
            }

            result.push_back(info);
        }
        entry = root.openNextFile();
    }

    // Always append the active session from memory to ensure exactly one entry
    if (collecting && !activeFilePath.isEmpty()) {
        String name = activeFilePath;
        int lastSlash = name.lastIndexOf('/');
        if (lastSlash >= 0)
            name = name.substring(lastSlash + 1);

        HistorySessionInfo info;
        info.name = name;
        info.size = activeFile ? activeFile.size() : 0;
        info.compressed = false;
        info.recording = true;

        info.session = sessionHeaderJson();
        // No summary for active session

        result.push_back(info);
    }

    return result;
}

std::shared_ptr<LogReader> CleaningHistory::readSession(const String& filename) {
    String path = String(HISTORY_DIR) + "/" + filename;
    // Refuse to serve files involved in compression (partial .hs is corrupt)
    if (isCompressing(path))
        return nullptr;
    return openFileReader(path);
}

bool CleaningHistory::deleteSession(const String& filename) {
    String path = String(HISTORY_DIR) + "/" + filename;
    if (!SPIFFS.exists(path))
        return false;
    metaCache.erase(filename);
    return SPIFFS.remove(path);
}

void CleaningHistory::deleteAllSessions() {
    File root = SPIFFS.open(HISTORY_DIR);
    if (!root || !root.isDirectory())
        return;

    std::vector<String> paths;
    File entry = root.openNextFile();
    while (entry) {
        paths.push_back(String(entry.path()));
        entry = root.openNextFile();
    }

    for (const auto& p: paths) {
        SPIFFS.remove(p);
    }
    metaCache.clear();
    LOG("HIST", "Deleted %u session files", paths.size());
}

// -- Session import (compress-on-write from browser upload) -------------------

bool CleaningHistory::beginImport(const String& filename) {
    importError = "";

    if (importing) {
        importError = "Import already in progress";
        return false;
    }
    if (collecting) {
        importError = "Cannot import while recording";
        return false;
    }
    if (compressor.isActive()) {
        importError = "Cannot import while compressing";
        return false;
    }

    // Validate filename pattern: <digits>.jsonl
    if (!filename.endsWith(".jsonl")) {
        importError = "Invalid filename";
        return false;
    }

    // Check for duplicate (both raw and compressed)
    String rawPath = String(HISTORY_DIR) + "/" + filename;
    String hsPath = rawPath + ".hs";
    if (SPIFFS.exists(rawPath) || SPIFFS.exists(hsPath)) {
        importError = "Session already exists";
        return false;
    }

    // Open destination file for compressed output
    File f = SPIFFS.open(hsPath, FILE_WRITE);
    if (!f) {
        importError = "Failed to create file";
        return false;
    }
    importFilePath = hsPath;
    importWriter.begin(std::move(f));
    importing = true;
    LOG("HIST", "Import started: %s", importFilePath.c_str());
    return true;
}

void CleaningHistory::failImport(const char *error) {
    importError = error;
    importWriter.abort();
    SPIFFS.remove(importFilePath);
    importing = false;
}

bool CleaningHistory::writeImportChunk(const uint8_t *data, size_t len) {
    if (!importing) {
        importError = "No import in progress";
        return false;
    }
    if (importWriter.bytesIn() + len > HISTORY_IMPORT_MAX_BYTES) {
        failImport("File too large");
        return false;
    }
    if (!importWriter.write(data, len)) {
        failImport("Compression error");
        return false;
    }
    return true;
}

bool CleaningHistory::endImport() {
    if (!importing) {
        importError = "No import in progress";
        return false;
    }
    if (!importWriter.finish()) {
        failImport("Compression finish error");
        return false;
    }

    importing = false;
    LOG("HIST", "Import complete: %s", importFilePath.c_str());
    dataLogger.logGenericEvent("history_import", JsonObject().str("path", importFilePath));

    // Delete oldest sessions if storage budget exceeded
    enforceLimits();

    return true;
}
