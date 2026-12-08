#include "settings_manager.h"

// Day-name labels for log messages (Mon=0 .. Sun=6)
static const char *DAY_NAMES[SCHEDULE_DAYS] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};

// -- Settings table ----------------------------------------------------------
// Every scalar setting is described once here; load/save, JSON serialization,
// parsing and validation all iterate this table. Schedule slots are handled
// separately below because their keys are generated per day/slot.

enum SettingFlag : uint8_t {
    SF_CLAMP = 1, // Out-of-range value is clamped to [minVal, maxVal]
    SF_REJECT = 2, // Out-of-range value rejects the whole update
    SF_IGNORE = 4, // Out-of-range value is silently ignored (keeps current)
    SF_REBOOT = 8, // Change takes effect after reboot
};

struct SettingDef {
    const char *json;
    const char *nvs;
    String Settings::*str;
    int Settings::*num;
    bool Settings::*flag;
    int minVal;
    int maxVal;
    uint8_t flags;
};

static constexpr SettingDef strSetting(const char *json, const char *nvs, String Settings::*m, uint8_t flags = 0) {
    return {json, nvs, m, nullptr, nullptr, 0, 0, flags};
}

static constexpr SettingDef intSetting(const char *json, const char *nvs, int Settings::*m, int minVal, int maxVal,
                                       uint8_t flags) {
    return {json, nvs, nullptr, m, nullptr, minVal, maxVal, flags};
}

static constexpr SettingDef boolSetting(const char *json, const char *nvs, bool Settings::*m) {
    return {json, nvs, nullptr, nullptr, m, 0, 0, 0};
}

static constexpr SettingDef SETTINGS[] = {
        strSetting("hostname", NVS_KEY_HOSTNAME, &Settings::hostname, SF_REBOOT),
        strSetting("tz", NVS_KEY_TIMEZONE, &Settings::tz),
        intSetting("logLevel", NVS_KEY_LOG_LEVEL, &Settings::logLevel, LOG_LEVEL_OFF, LOG_LEVEL_DEBUG, SF_CLAMP),
        // 8 (2 dBm) .. 84 (21 dBm)
        intSetting("wifiTxPower", NVS_KEY_WIFI_TX_POWER, &Settings::wifiTxPower, 8, 84, SF_CLAMP),
        // Hardware UART can't be reconfigured at runtime
        intSetting("uartTxPin", NVS_KEY_UART_TX_PIN, &Settings::uartTxPin, 0, MAX_GPIO_PIN, SF_IGNORE | SF_REBOOT),
        intSetting("uartRxPin", NVS_KEY_UART_RX_PIN, &Settings::uartRxPin, 0, MAX_GPIO_PIN, SF_IGNORE | SF_REBOOT),
        strSetting("navMode", NVS_KEY_NAV_MODE, &Settings::navMode),
        // Manual clean motor settings — clamped to safe hardware ranges
        intSetting("stallThreshold", NVS_KEY_MC_STALL_THR, &Settings::stallThreshold, 30, 80, SF_CLAMP),
        intSetting("brushRpm", NVS_KEY_MC_BRUSH_RPM, &Settings::brushRpm, 500, 1600, SF_CLAMP),
        intSetting("vacuumSpeed", NVS_KEY_MC_VACUUM_PCT, &Settings::vacuumSpeed, 40, 100, SF_CLAMP),
        intSetting("sideBrushPower", NVS_KEY_MC_SBRUSH_MW, &Settings::sideBrushPower, 500, 1500, SF_CLAMP),
        boolSetting("apFallbackOnDisconnect", NVS_KEY_AP_FALLBACK, &Settings::apFallbackOnDisconnect),
        boolSetting("syslogEnabled", NVS_KEY_SYSLOG_ENABLED, &Settings::syslogEnabled),
        strSetting("syslogIp", NVS_KEY_SYSLOG_IP, &Settings::syslogIp),
        strSetting("ntfyTopic", NVS_KEY_NTFY_TOPIC, &Settings::ntfyTopic),
        boolSetting("ntfyEnabled", NVS_KEY_NTFY_ENABLED, &Settings::ntfyEnabled),
        boolSetting("ntfyOnDone", NVS_KEY_NTFY_ON_DONE, &Settings::ntfyOnDone),
        boolSetting("ntfyOnError", NVS_KEY_NTFY_ON_ERR, &Settings::ntfyOnError),
        boolSetting("ntfyOnAlert", NVS_KEY_NTFY_ON_ALERT, &Settings::ntfyOnAlert),
        boolSetting("ntfyOnDocking", NVS_KEY_NTFY_ON_DOCK, &Settings::ntfyOnDocking),
        boolSetting("scheduleEnabled", NVS_KEY_SCHED_ENABLED, &Settings::scheduleEnabled),
        boolSetting("autoRestartEnabled", NVS_KEY_AUTO_RESTART_ENABLED, &Settings::autoRestartEnabled),
        intSetting("autoRestartHour", NVS_KEY_AUTO_RESTART_HOUR, &Settings::autoRestartHour, 0, 23, SF_REJECT),
        intSetting("autoRestartMinute", NVS_KEY_AUTO_RESTART_MIN, &Settings::autoRestartMinute, 0, 59, SF_REJECT),
        boolSetting("restartBeforeClean", NVS_KEY_RESTART_BEFORE_CLEAN, &Settings::restartBeforeClean),
};

// -- Schedule slot keys ------------------------------------------------------

// NVS key for a per-day, per-slot schedule field.
// Slot 0 (legacy): "s0h", "s0m", "s0on" (backwards compatible with single-slot firmware)
// Slot 1: "s0h1", "s0m1", "s0on1"
static String schedNvsKey(int day, int slot, const char *suffix) {
    String key = "s" + String(day) + suffix;
    if (slot > 0)
        key += String(slot);
    return key;
}

// JSON key for a per-day, per-slot schedule field.
// Slot 0: "sched0Hour", "sched0Min", "sched0On" (backwards compatible)
// Slot 1: "sched0Slot1Hour", "sched0Slot1Min", "sched0Slot1On"
static String schedJsonKey(int day, int slot, const char *suffix) {
    String key = "sched" + String(day);
    if (slot > 0)
        key += "Slot" + String(slot);
    key += suffix;
    return key;
}

static bool isValidHostname(const String& h) {
    if (h.length() == 0 || h.length() > 32)
        return false;
    for (unsigned int i = 0; i < h.length(); i++) {
        char c = h.charAt(i);
        if (!isalnum(c) && c != '-')
            return false;
    }
    return true;
}

static bool isValidNavMode(const String& mode) {
    return mode == "Normal" || mode == "Gentle" || mode == "Deep" || mode == "Quick";
}

SettingsManager::SettingsManager(Preferences& prefs) : prefs(prefs) {}

// -- Lifecycle ---------------------------------------------------------------

static const char *logLevelStr(int level) {
    switch (level) {
        case LOG_LEVEL_INFO:
            return "info";
        case LOG_LEVEL_DEBUG:
            return "debug";
        default:
            return "off";
    }
}

void SettingsManager::begin() {
    load();
    LOG("SETTINGS", "Loaded: hostname=%s tz=%s logLevel=%s txPower=%d (%.1f dBm) uart=TX%d/RX%d sched=%s maint=%s",
        current.hostname.c_str(), current.tz.c_str(), logLevelStr(current.logLevel), current.wifiTxPower,
        current.wifiTxPower * 0.25f, current.uartTxPin, current.uartRxPin, current.scheduleEnabled ? "on" : "off",
        current.autoRestartEnabled ? "on" : "off");
}

// -- Persistence -------------------------------------------------------------

void SettingsManager::load() {
    // Struct member defaults double as NVS defaults
    for (const SettingDef& def: SETTINGS) {
        if (def.str)
            current.*def.str = prefs.getString(def.nvs, current.*def.str);
        else if (def.num)
            current.*def.num = prefs.getInt(def.nvs, current.*def.num);
        else
            current.*def.flag = prefs.getBool(def.nvs, current.*def.flag);
    }
    if (current.logLevel > LOG_LEVEL_OFF)
        logLevelEnabledAt = millis(); // Start auto-expire timer for persisted log level
    for (int d = 0; d < SCHEDULE_DAYS; d++) {
        for (int s = 0; s < SCHEDULE_SLOTS_PER_DAY; s++) {
            SchedSlot& slot = current.sched[d].slots[s];
            slot.hour = prefs.getInt(schedNvsKey(d, s, "h").c_str(), 0);
            slot.minute = prefs.getInt(schedNvsKey(d, s, "m").c_str(), 0);
            slot.on = prefs.getBool(schedNvsKey(d, s, "on").c_str(), false);
        }
    }
}

void SettingsManager::save() {
    for (const SettingDef& def: SETTINGS) {
        if (def.str)
            prefs.putString(def.nvs, current.*def.str);
        else if (def.num)
            prefs.putInt(def.nvs, current.*def.num);
        else
            prefs.putBool(def.nvs, current.*def.flag);
    }
    for (int d = 0; d < SCHEDULE_DAYS; d++) {
        for (int s = 0; s < SCHEDULE_SLOTS_PER_DAY; s++) {
            const SchedSlot& slot = current.sched[d].slots[s];
            prefs.putInt(schedNvsKey(d, s, "h").c_str(), slot.hour);
            prefs.putInt(schedNvsKey(d, s, "m").c_str(), slot.minute);
            prefs.putBool(schedNvsKey(d, s, "on").c_str(), slot.on);
        }
    }
}

// -- Debug auto-expire -------------------------------------------------------

const Settings& SettingsManager::get() {
    // Auto-revert log level to off after timeout to prevent forgotten verbose
    // logging that fills flash and degrades serial performance.
    // Skip auto-expire when syslog is enabled — syslog sends over UDP so there
    // is no flash wear concern, and the whole point is long-running capture.
    if (current.logLevel > LOG_LEVEL_OFF && logLevelEnabledAt > 0 && !current.syslogEnabled) {
        unsigned long timeout =
                (current.logLevel >= LOG_LEVEL_DEBUG) ? LOG_LEVEL_AUTO_OFF_DEBUG_MS : LOG_LEVEL_AUTO_OFF_INFO_MS;
        if (millis() - logLevelEnabledAt >= timeout) {
            LOG("SETTINGS", "Log level auto-reverted: %s -> off (after %lu ms)", logLevelStr(current.logLevel),
                timeout);
            current.logLevel = LOG_LEVEL_OFF;
            logLevelEnabledAt = 0;
            save();
        }
    }
    return current;
}

// -- Partial update ----------------------------------------------------------

ApplyResult SettingsManager::apply(const String& json) {
    Settings next = current; // start from current values
    if (!next.fromJson(json))
        return APPLY_INVALID;

    // Field-specific validation that the table can't express
    if (next.hostname != current.hostname && !isValidHostname(next.hostname))
        return APPLY_INVALID;
    if (!isValidNavMode(next.navMode))
        next.navMode = current.navMode; // Silently ignore unknown modes
    bool pinsChanged = next.uartTxPin != current.uartTxPin || next.uartRxPin != current.uartRxPin;
    if (pinsChanged && next.uartTxPin == next.uartRxPin) {
        LOG("SETTINGS", "Rejected: TX and RX cannot be the same pin (GPIO%d)", next.uartTxPin);
        return APPLY_INVALID;
    }

    bool changed = false;
    bool needReboot = false;
    for (const SettingDef& def: SETTINGS) {
        if (def.str) {
            if (next.*def.str == current.*def.str)
                continue;
            LOG("SETTINGS", "%s -> %s", def.json, (next.*def.str).c_str());
        } else if (def.num) {
            int& value = next.*def.num;
            if (value == current.*def.num)
                continue;
            if (value < def.minVal || value > def.maxVal) {
                if (def.flags & SF_REJECT)
                    return APPLY_INVALID;
                if (def.flags & SF_IGNORE) {
                    value = current.*def.num;
                    continue;
                }
                value = constrain(value, def.minVal, def.maxVal);
            }
            LOG("SETTINGS", "%s -> %d", def.json, value);
        } else {
            if (next.*def.flag == current.*def.flag)
                continue;
            LOG("SETTINGS", "%s -> %s", def.json, next.*def.flag ? "on" : "off");
        }
        changed = true;
        if (def.flags & SF_REBOOT)
            needReboot = true;
    }

    for (int d = 0; d < SCHEDULE_DAYS; d++) { // NOLINT(modernize-loop-convert) index needed for DAY_NAMES[d]
        for (int s = 0; s < SCHEDULE_SLOTS_PER_DAY; s++) {
            const SchedSlot& cur = current.sched[d].slots[s];
            const SchedSlot& slot = next.sched[d].slots[s];
            if (slot.hour == cur.hour && slot.minute == cur.minute && slot.on == cur.on)
                continue;
            if (slot.hour < 0 || slot.hour > 23 || slot.minute < 0 || slot.minute > 59)
                return APPLY_INVALID;
            changed = true;
            LOG("SETTINGS", "Sched %s slot %d -> %02d:%02d %s", DAY_NAMES[d], s, slot.hour, slot.minute,
                slot.on ? "on" : "off");
        }
    }

    if (!changed)
        return APPLY_UNCHANGED;

    Settings prev = current;
    current = next;
    if (current.logLevel != prev.logLevel)
        logLevelEnabledAt = (current.logLevel > LOG_LEVEL_OFF) ? millis() : 0;
    if (current.tz != prev.tz && tzChangeCb)
        tzChangeCb(current.tz);
    if (current.wifiTxPower != prev.wifiTxPower && txPowerChangeCb)
        txPowerChangeCb(current.wifiTxPower);
    if (current.apFallbackOnDisconnect != prev.apFallbackOnDisconnect && apFallbackChangeCb)
        apFallbackChangeCb(current.apFallbackOnDisconnect);
    save();

    // Trigger reboot after save so the new pin config takes effect on next boot
    if (needReboot && rebootCb)
        rebootCb();

    return APPLY_CHANGED;
}

// -- JSON serialization / deserialization ------------------------------------

void Settings::writeFields(JsonObject& obj) const {
    for (const SettingDef& def: SETTINGS) {
        if (def.str)
            obj.str(def.json, this->*def.str);
        else if (def.num)
            obj.num(def.json, this->*def.num);
        else
            obj.flag(def.json, this->*def.flag);
    }
    obj.num("maxGpioPin", MAX_GPIO_PIN);
    for (int d = 0; d < SCHEDULE_DAYS; d++) { // NOLINT(modernize-loop-convert) index needed for key names
        for (int s = 0; s < SCHEDULE_SLOTS_PER_DAY; s++) {
            const SchedSlot& slot = sched[d].slots[s];
            obj.num(schedJsonKey(d, s, "Hour").c_str(), slot.hour)
                    .num(schedJsonKey(d, s, "Min").c_str(), slot.minute)
                    .flag(schedJsonKey(d, s, "On").c_str(), slot.on);
        }
    }
}

static bool readInt(const std::vector<Field>& fields, const char *key, int& out) {
    const Field *f = findField(fields, key);
    if (!f || f->type != FIELD_INT)
        return false;
    out = f->value.toInt();
    return true;
}

static bool readBool(const std::vector<Field>& fields, const char *key, bool& out) {
    const Field *f = findField(fields, key);
    if (!f || f->type != FIELD_BOOL)
        return false;
    out = f->value == "true";
    return true;
}

bool Settings::fromFields(const std::vector<Field>& fields) {
    bool applied = false;
    for (const SettingDef& def: SETTINGS) {
        if (def.str) {
            const Field *f = findField(fields, def.json);
            if (f && f->type == FIELD_STRING) {
                this->*def.str = f->value;
                applied = true;
            }
        } else if (def.num) {
            applied |= readInt(fields, def.json, this->*def.num);
        } else {
            applied |= readBool(fields, def.json, this->*def.flag);
        }
    }
    for (int d = 0; d < SCHEDULE_DAYS; d++) { // NOLINT(modernize-loop-convert) index needed for key names
        for (int s = 0; s < SCHEDULE_SLOTS_PER_DAY; s++) {
            SchedSlot& slot = sched[d].slots[s];
            applied |= readInt(fields, schedJsonKey(d, s, "Hour").c_str(), slot.hour);
            applied |= readInt(fields, schedJsonKey(d, s, "Min").c_str(), slot.minute);
            applied |= readBool(fields, schedJsonKey(d, s, "On").c_str(), slot.on);
        }
    }
    return applied;
}
