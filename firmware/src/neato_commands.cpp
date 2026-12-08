#include "neato_commands.h"
#include "config.h"

// -- Human-readable error/alert messages -------------------------------------

struct ErrorMessage {
    const char *token;
    const char *message;
};

// Errors (UI_ERROR_*) - action required
static const ErrorMessage ERROR_MESSAGES[] = {
        {"UI_ERROR_CHECK_BATTERY_SWITCH", "Check the battery switch"},
        {"UI_ERROR_DISCONNECT_CHRG_CABLE", "Disconnect the charging cable"},
        {"UI_ERROR_DISCONNECT_USB_CABLE", "Disconnect the USB cable"},
        {"UI_ERROR_SCHED_OFF", "Schedule is disabled"},
        {"UI_ERROR_TIME_NOT_SET", "Clock is not set"},
        {"UI_ERROR_DUST_BIN_EMPTIED", "Dust bin removed during cleaning"},
        {"UI_ERROR_DUST_BIN_MISSING", "Dust bin is missing"},
        {"UI_ERROR_DUST_BIN_FULL", "Dust bin is full"},
        {"UI_ERROR_BATTERY_OVERTEMP", "Battery is too hot"},
        {"UI_ERROR_UNABLE_TO_RETURN_TO_BASE", "Could not return to base"},
        {"UI_ERROR_QA_FAIL", "Quality assurance test failed"},
        {"UI_ERROR_BUMPER_STUCK", "Bumper is stuck"},
        {"UI_ERROR_PICKED_UP", "Robot is picked up or tilted"},
        {"UI_ERROR_RECONNECT_FAILED", "Failed to reconnect"},
        {"UI_ERROR_LWHEEL_STUCK", "Left wheel is stuck"},
        {"UI_ERROR_RWHEEL_STUCK", "Right wheel is stuck"},
        {"UI_ERROR_LDS_JAMMED", "LIDAR turret is jammed"},
        {"UI_ERROR_LDS_DISCONNECTED", "LIDAR is disconnected"},
        {"UI_ERROR_LDS_MISSED_PACKETS", "LIDAR missed packets"},
        {"UI_ERROR_LDS_BAD_PACKETS", "LIDAR bad packets"},
        {"UI_ERROR_LDS_LASER_OVER_POWER", "LIDAR laser over power"},
        {"UI_ERROR_LDS_LASER_UNDER_POWER", "LIDAR laser under power"},
        {"UI_ERROR_BRUSH_STUCK", "Main brush is stuck"},
        {"UI_ERROR_BRUSH_OVERLOAD", "Main brush is overloaded"},
        {"UI_ERROR_VACUUM_STUCK", "Vacuum motor is stuck"},
        {"UI_ERROR_VACUUM_SLIP", "Vacuum motor is slipping"},
        {"UI_ERROR_BATTERY_CRITICAL", "Battery critically low"},
        {"UI_ERROR_BATTERY_OverVolt", "Battery over-voltage"},
        {"UI_ERROR_BATTERY_UnderVolt", "Battery under-voltage"},
        {"UI_ERROR_BATTERY_UnderCurrent", "Battery under-current"},
        {"UI_ERROR_BATTERY_Mismatch", "Battery mismatch detected"},
        {"UI_ERROR_BATTERY_LithiumAdapterFailure", "Lithium battery adapter failure"},
        {"UI_ERROR_BATTERY_UnderTemp", "Battery is too cold"},
        {"UI_ERROR_BATTERY_Unplugged", "Battery is unplugged"},
        {"UI_ERROR_BATTERY_NoThermistor", "Battery thermistor missing"},
        {"UI_ERROR_BATTERY_BattUnderVoltLithiumSafety", "Battery under-voltage safety cutoff"},
        {"UI_ERROR_BATTERY_InvalidSensor", "Battery sensor is invalid"},
        {"UI_ERROR_BATTERY_PermanentError", "Permanent battery error"},
        {"UI_ERROR_BATTERY_Fault", "Battery fault"},
        {"UI_ERROR_NAVIGATION_UndockingFailed", "Failed to undock from base"},
        {"UI_ERROR_NAVIGATION_Falling", "Robot detected a cliff"},
        {"UI_ERROR_NAVIGATION_PinkyCommsFail", "Navigation sensor communication failure"},
        {"UI_ERROR_NAVIGATION_NoMotionCommands", "No motion commands received"},
        {"UI_ERROR_NAVIGATION_BackDrop_LeftBump", "Rear drop sensor triggered with left bump"},
        {"UI_ERROR_NAVIGATION_BackDrop_FrontBump", "Rear drop sensor triggered with front bump"},
        {"UI_ERROR_NAVIGATION_BackDrop_WheelExtended", "Rear drop sensor triggered with wheel extended"},
        {"UI_ERROR_NAVIGATION_RightDrop_LeftBump", "Right drop sensor triggered with left bump"},
        {"UI_ERROR_NAVIGATION_NoExitsToGo", "No exits available to continue"},
        {"UI_ERROR_NAVIGATION_PathProblems_ReturningHome", "Path problems while returning home"},
        {"UI_ERROR_NAVIGATION_NoProgress", "Robot is stuck"},
        {"UI_ERROR_NAVIGATION_BadMagSensor", "Magnetic sensor error"},
        {"UI_ERROR_NAVIGATION_Origin_Unclean", "Could not clean starting area"},
        {"UI_ERROR_NAVIGATION_PathBlocked_GoingToZone", "Path to zone is blocked"},
        {"UI_ERROR_SHUTDOWN", "Robot is shutting down"},
        {"UI_ERROR_DFLT_APP", "Default application error"},
        {"UI_ERROR_CORRUPT_SCB", "Corrupt system configuration"},
        {"UI_ERROR_SCB_FLASH_READ", "System config flash read error"},
        {"UI_ERROR_SCB_SIGNATURE", "System config signature error"},
        {"UI_ERROR_SCB_LENGTH_MISMATCH", "System config length mismatch"},
        {"UI_ERROR_SCB_CHECKSUM", "System config checksum error"},
        {"UI_ERROR_SCB_VALIDATION", "System config validation error"},
        {"UI_ERROR_SCB_INTERFACE", "System config interface error"},
        {"UI_ERROR_HARDWARE_FAILURE", "Hardware failure"},
        {"UI_ERROR_DECK_DEBRIS", "Clear debris from brush deck"},
        {"UI_ERROR_RDROP_STUCK", "Right drop sensor is stuck"},
        {"UI_ERROR_LDROP_STUCK", "Left drop sensor is stuck"},
        {"UI_ERROR_UNABLE_TO_SEE", "Navigation sensors blocked"},
        {"UI_ERROR_TILTED_ON_CLEANING_STARTUP", "Robot was tilted at cleaning start"},
        {"UI_ERROR_SWUPDATE_FILEMISSING", "Firmware update file missing"},
        {"UI_ERROR_FLIGHT_SENSOR_DISCONNECTED", "Floor sensor disconnected"},
        {"UI_ERROR_WIFIPSWDORROUTERISSUE", "WiFi password or router issue"},
        {"UI_ERROR_CONNECTINGTOSERVER", "Could not connect to server"},
        {"UI_ERROR_TIMEDOUTCONNECTROUTER", "Timed out connecting to router"},
};

// Alerts (UI_ALERT_*) - informational
static const ErrorMessage ALERT_MESSAGES[] = {
        {"UI_ALERT_RETURN_TO_BASE_PWR", "Returning to base (low power)"},
        {"UI_ALERT_RETURN_TO_BASE", "Returning to base"},
        {"UI_ALERT_RETURN_TO_START", "Returning to start"},
        {"UI_ALERT_RETURN_TO_CHARGE", "Returning to charge"},
        {"UI_ALERT_DUST_BIN_FULL", "Dust bin full"},
        {"UI_ALERT_BUSY_CHARGING", "Busy charging"},
        {"UI_ALERT_OLD_ERROR", "Previous error cleared"},
        {"UI_ALERT_RECOVERING_LOCATION", "Recovering location"},
        {"UI_ALERT_INFO_THANK_YOU", "Cleaning complete"},
        {"UI_ALERT_LOG_READ_FAIL", "Failed to read log"},
        {"UI_ALERT_LOG_WRITE_FAIL", "Failed to write log"},
        {"UI_ALERT_USB_DISCONNECTED", "USB disconnected"},
        {"UI_ALERT_SWUPDATE_SUCCESS", "Firmware update successful"},
        {"UI_ALERT_SWUPDATE_FAIL", "Firmware update failed"},
        {"UI_ALERT_LOG_WRITE_SUCCESS", "Log saved successfully"},
        {"UI_ALERT_TIME_NOT_SET", "Clock is not set"},
        {"UI_ALERT_TIME_SET", "Clock has been set"},
        {"UI_ALERT_TIMER_SET", "Schedule timer set"},
        {"UI_ALERT_TIMER_REMOVED", "Schedule timer removed"},
        {"UI_ALERT_ENABLE_TIMER", "Schedule timer enabled"},
        {"UI_ALERT_CHARGING_POWER", "Charging via power adapter"},
        {"UI_ALERT_CHARGING_BASE", "Charging on base"},
        {"UI_ALERT_BATTERY_ChargeBaseCommErr", "Charge base communication error"},
        {"UI_ALERT_CONNECT_CHRG_CABLE", "Connect charging cable"},
        {"UI_ALERT_WAIT_FOR_POWER_SWITCH_DETECT", "Waiting for power switch"},
        {"UI_ALERT_LINKEDAPP", "App linked"},
        {"UI_ALERT_ORIGIN_UNCLEAN", "Could not clean starting area"},
        {"UI_ALERT_LOGUPLOAD_FAIL", "Log upload failed"},
        {"UI_ALERT_BRUSH_CHANGE", "Time to replace the brush"},
        {"UI_ALERT_FILTER_CHANGE", "Time to replace the filter"},
        {"UI_ALERT_PERSISTENT_RELOCALIZATION_FAIL", "Failed to relocalize on saved map"},
        {"UI_ALERT_TRAINING_MULTIPLE_FLOORPLANS_VALID", "Multiple floor plans found during training"},
        {"UI_ALERT_MULTIPLE_FLOORPLANS_VALID", "Multiple floor plans detected"},
        {"UI_ALERT_PM_LOAD_FAIL", "Failed to load persistent map"},
        {"UI_ALERT_PM_SETUP_FAIL", "Failed to set up persistent map"},
        {"UI_ALERT_ACQUIRING_PERSISTENT_MAP_IDS", "Acquiring map data"},
        {"UI_ALERT_CREATING_AND_UPLOADING_MAP", "Creating and saving map"},
        {"UI_ALERT_PM_START_CLEAN_FAIL", "Failed to start cleaning with map"},
        {"UI_ALERT_NAV_FLOORPLAN_NOT_CREATED", "Floor plan not yet created"},
        {"UI_ALERT_NAV_FLOORPLAN_ZONE_UNREACHABLE", "Zone is unreachable"},
        {"UI_ALERT_NAV_FLOORPLAN_ZONE_WRONG_FLOOR", "Zone is on a different floor"},
        {"UI_ALERT_TRAINING_MAP_SPARSE", "Training map is too sparse"},
};

// Look up a human-readable message for a UI_ERROR_* or UI_ALERT_* token.
// Returns empty string if not found.
static String lookupDisplayMessage(const String& raw) {
    // Search for all known error tokens first (higher priority)
    for (const auto& entry: ERROR_MESSAGES) {
        if (raw.indexOf(entry.token) >= 0)
            return entry.message;
    }
    // Then alert tokens
    for (const auto& entry: ALERT_MESSAGES) {
        if (raw.indexOf(entry.token) >= 0)
            return entry.message;
    }
    return "";
}

// -- CSV parsing helpers -----------------------------------------------------

// How a "Label,Value" line's value is converted into its target field.
enum CsvKind : uint8_t {
    CSV_STR, // String
    CSV_INT, // int
    CSV_BOOL, // bool, non-zero integer = true
    CSV_FLOAT, // float
    CSV_HEX, // int, hexadecimal
    CSV_ON, // bool, "ON" = true (case-insensitive)
    CSV_OFF, // bool, "OFF" = true (case-insensitive)
    CSV_LAST_INT, // int from the last comma-separated column
    CSV_LAST_MILLI, // float from the last column, divided by 1000 (mV -> V, m°C -> °C)
};

struct CsvField {
    const char *label;
    CsvKind kind;
    void *target;
};

static String csvLastField(const String& value) {
    int comma = value.lastIndexOf(',');
    if (comma < 0)
        return value;
    String last = value.substring(comma + 1);
    last.trim();
    return last;
}

static void storeCsvValue(const CsvField& field, const String& value) {
    switch (field.kind) {
        case CSV_STR:
            *static_cast<String *>(field.target) = value;
            break;
        case CSV_INT:
            *static_cast<int *>(field.target) = value.toInt();
            break;
        case CSV_BOOL:
            *static_cast<bool *>(field.target) = value.toInt() != 0;
            break;
        case CSV_FLOAT:
            *static_cast<float *>(field.target) = value.toFloat();
            break;
        case CSV_HEX:
            *static_cast<int *>(field.target) = static_cast<int>(strtol(value.c_str(), nullptr, 16));
            break;
        case CSV_ON:
        case CSV_OFF:
            *static_cast<bool *>(field.target) = value.equalsIgnoreCase(field.kind == CSV_ON ? "ON" : "OFF");
            break;
        case CSV_LAST_INT:
        case CSV_LAST_MILLI: {
            String last = csvLastField(value);
            if (field.kind == CSV_LAST_INT)
                *static_cast<int *>(field.target) = last.toInt();
            else
                *static_cast<float *>(field.target) = last.toFloat() / 1000.0f;
            break;
        }
    }
}

// Parse a "Label,Value\r\n" formatted response in a single pass, storing each
// labelled value into its field. Labels match exactly (case-sensitive); the first
// occurrence wins. Returns a bitmask of the fields that were found (bit i = fields[i]).
template<size_t N>
static uint32_t parseCsvFields(const String& raw, const CsvField (&fields)[N]) {
    static_assert(N <= 32, "too many fields for the match mask");
    uint32_t found = 0;
    int pos = 0;
    int len = static_cast<int>(raw.length());
    while (pos < len) {
        int lineEnd = raw.indexOf('\n', pos);
        if (lineEnd < 0)
            lineEnd = len;
        String line = raw.substring(pos, lineEnd);
        pos = lineEnd + 1;

        line.trim();
        int comma = line.indexOf(',');
        if (comma <= 0)
            continue;
        String key = line.substring(0, comma);
        key.trim();
        for (size_t i = 0; i < N; i++) {
            if ((found & (1UL << i)) || key != fields[i].label)
                continue;
            String value = line.substring(comma + 1);
            value.trim();
            // GetAnalogSensors and GetVersion may have trailing commas for empty fields
            while (value.endsWith(","))
                value.remove(value.length() - 1);
            storeCsvValue(fields[i], value);
            found |= 1UL << i;
            break;
        }
    }
    return found;
}

// -- JSON serialization ------------------------------------------------------

void VersionData::writeFields(JsonObject& obj) const {
    obj.str("modelName", modelName)
            .str("serialNumber", serialNumber)
            .str("softwareVersion", softwareVersion)
            .str("ldsVersion", ldsVersion)
            .str("ldsSerial", ldsSerial)
            .str("mainBoardVersion", mainBoardVersion)
            .num("smartBatteryAuthorization", smartBatteryAuthorization)
            .num("smartBatteryDataVersion", smartBatteryDataVersion)
            .str("smartBatteryChemistry", smartBatteryChemistry)
            .str("smartBatteryDeviceName", smartBatteryDeviceName)
            .str("smartBatteryManufacturerName", smartBatteryManufacturerName)
            .str("smartBatteryMfgDate", smartBatteryMfgDate)
            .str("smartBatterySerialNumber", smartBatterySerialNumber)
            .str("smartBatterySoftwareVersion", smartBatterySoftwareVersion);
}

void ChargerData::writeFields(JsonObject& obj) const {
    obj.num("fuelPercent", fuelPercent)
            .flag("batteryOverTemp", batteryOverTemp)
            .flag("chargingActive", chargingActive)
            .flag("chargingEnabled", chargingEnabled)
            .flag("confidOnFuel", confidOnFuel)
            .flag("onReservedFuel", onReservedFuel)
            .flag("emptyFuel", emptyFuel)
            .flag("batteryFailure", batteryFailure)
            .flag("extPwrPresent", extPwrPresent)
            .real("vBattV", vBattV, 2)
            .real("vExtV", vExtV, 2)
            .num("chargerMAH", chargerMAH)
            .num("dischargeMAH", dischargeMAH);
}

void BatteryAnalogData::writeFields(JsonObject& obj) const {
    obj.real("batteryVoltageV", batteryVoltageV, 3)
            .num("batteryCurrentMA", batteryCurrentMA)
            .real("batteryTemperatureC", batteryTemperatureC, 2)
            .real("externalVoltageV", externalVoltageV, 3);
}

void BatteryWarrantyData::writeFields(JsonObject& obj) const {
    obj.num("cumulativeCleaningTimeSeconds", cumulativeCleaningTimeSeconds)
            .num("cumulativeBatteryCycles", cumulativeBatteryCycles)
            .str("validationCode", validationCode);
}

void DigitalSensorData::writeFields(JsonObject& obj) const {
    obj.flag("dcJackIn", dcJackIn)
            .flag("dustbinIn", dustbinIn)
            .flag("leftWheelExtended", leftWheelExtended)
            .flag("rightWheelExtended", rightWheelExtended)
            .flag("lSideBit", lSideBit)
            .flag("lFrontBit", lFrontBit)
            .flag("lLdsBit", lLdsBit)
            .flag("rSideBit", rSideBit)
            .flag("rFrontBit", rFrontBit)
            .flag("rLdsBit", rLdsBit);
}

void MotorData::writeFields(JsonObject& obj) const {
    obj.num("brushRPM", brushRPM)
            .num("brushMA", brushMA)
            .num("vacuumRPM", vacuumRPM)
            .num("vacuumMA", vacuumMA)
            .num("leftWheelRPM", leftWheelRPM)
            .num("leftWheelLoad", leftWheelLoad)
            .num("leftWheelPositionMM", leftWheelPositionMM)
            .num("leftWheelSpeed", leftWheelSpeed)
            .num("rightWheelRPM", rightWheelRPM)
            .num("rightWheelLoad", rightWheelLoad)
            .num("rightWheelPositionMM", rightWheelPositionMM)
            .num("rightWheelSpeed", rightWheelSpeed)
            .num("sideBrushMA", sideBrushMA)
            .num("laserRPM", laserRPM);
}

void RobotState::writeFields(JsonObject& obj) const {
    obj.str("uiState", uiState).str("robotState", robotState);
}

void ErrorData::writeFields(JsonObject& obj) const {
    obj.flag("hasError", hasError)
            .str("kind", kind)
            .num("errorCode", errorCode)
            .str("errorMessage", errorMessage)
            .str("displayMessage", displayMessage);
}

// -- LDS scan special serializers --------------------------------------------

String LdsScanData::toJson() const {
    String json = "{\"rotationSpeed\":" + String(rotationSpeed, 2) + ",\"validPoints\":" + String(validPoints) +
                  ",\"points\":[";
    for (int i = 0; i < 360; i++) {
        if (i > 0)
            json += ",";
        json += "{\"angle\":" + String(points[i].angleDeg) + ",\"dist\":" + String(points[i].distMM) +
                ",\"intensity\":" + String(points[i].intensity) + ",\"error\":" + String(points[i].errorCode) + "}";
    }
    json += "]}";
    return json;
}

// -- Response parsers --------------------------------------------------------

// Parse "Time UTC" value, format: "Sat Apr 11 19:26:13 2026". Leaves out untouched if invalid.
static void parseVersionTime(const String& val, time_t& out) {
    // Skip day-of-week prefix (e.g. "Sat ")
    int space = val.indexOf(' ');
    if (space <= 0)
        return;
    String rest = val.substring(space + 1);
    static const char *months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    // Parse "Apr 11 19:26:13 2026"
    String monStr = rest.substring(0, 3);
    int mon = -1;
    for (int i = 0; i < 12; i++) {
        if (monStr.equalsIgnoreCase(months[i])) {
            mon = i;
            break;
        }
    }
    int day = 0, hour = 0, min = 0, sec = 0, year = 0;
    if (mon < 0 || sscanf(rest.c_str() + 4, "%d %d:%d:%d %d", &day, &hour, &min, &sec, &year) != 5 || year < 2020)
        return;
    // Compute UTC epoch directly (avoids mktime which applies local TZ)
    static const int cumDays[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int y = year - 1;
    long days = 365L * (year - 1970) + (y / 4 - y / 100 + y / 400) - (1969 / 4 - 1969 / 100 + 1969 / 400);
    days += cumDays[mon] + day - 1;
    if (mon > 1 && (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)))
        days++; // leap year adjustment
    out = static_cast<time_t>(days) * 86400 + hour * 3600 + min * 60 + sec;
}

bool parseVersionData(const String& raw, VersionData& out) {
    // Model label differs by generation: "Model" (D3-D7), "Product Model" (older), "ModelID" (XV-series)
    String model, productModel, modelId, timeUtc;
    const CsvField fields[] = {
            {"Model", CSV_STR, &model},
            {"Product Model", CSV_STR, &productModel},
            {"ModelID", CSV_STR, &modelId},
            {"Serial Number", CSV_STR, &out.serialNumber},
            {"Software", CSV_STR, &out.softwareVersion},
            {"LDS Software", CSV_STR, &out.ldsVersion},
            {"LDS Serial", CSV_STR, &out.ldsSerial},
            {"MainBoard Version", CSV_STR, &out.mainBoardVersion},
            {"SmartBatt Authorization", CSV_INT, &out.smartBatteryAuthorization},
            {"SmartBatt Data Version", CSV_INT, &out.smartBatteryDataVersion},
            {"SmartBatt Device Chemistry", CSV_STR, &out.smartBatteryChemistry},
            {"SmartBatt Device Name", CSV_STR, &out.smartBatteryDeviceName},
            {"SmartBatt Manufacturer Name", CSV_STR, &out.smartBatteryManufacturerName},
            {"SmartBatt Mfg Year/Month/Day", CSV_STR, &out.smartBatteryMfgDate},
            {"SmartBatt Serial Number", CSV_STR, &out.smartBatterySerialNumber},
            {"SmartBatt Software Version", CSV_STR, &out.smartBatterySoftwareVersion},
            {"Time UTC", CSV_STR, &timeUtc},
    };
    uint32_t found = parseCsvFields(raw, fields);

    if (found & 0x7) {
        String val = (found & 0x1) ? model : (found & 0x2) ? productModel : modelId;
        // Value may have a trailing part number: "BotVacD7Connected,905-0415"
        // or a leading index: "0,XV11"
        int comma = val.indexOf(',');
        if (comma > 0) {
            String prefix = val.substring(0, comma);
            bool numericPrefix = true;
            for (unsigned int i = 0; i < prefix.length(); i++) {
                if (!isDigit(prefix.charAt(i))) {
                    numericPrefix = false;
                    break;
                }
            }
            val = numericPrefix ? val.substring(comma + 1) : prefix;
            val.trim();
            if (val.endsWith(","))
                val.remove(val.length() - 1);
        }
        out.modelName = val;
    }
    // Commas to dots: "6,1,13328" -> "6.1.13328"
    out.softwareVersion.replace(",", ".");
    out.mainBoardVersion.replace(",", ".");
    out.smartBatteryMfgDate.replace(",", "-");
    if (!timeUtc.isEmpty())
        parseVersionTime(timeUtc, out.timeUtc);
    return out.modelName.length() > 0 || out.softwareVersion.length() > 0;
}

bool parseBatteryAnalogData(const String& raw, BatteryAnalogData& out) {
    const CsvField fields[] = {
            {"BatteryVoltage", CSV_LAST_MILLI, &out.batteryVoltageV},
            {"BatteryCurrent", CSV_LAST_INT, &out.batteryCurrentMA},
            {"BatteryTemperature", CSV_LAST_MILLI, &out.batteryTemperatureC},
            {"ExternalVoltage", CSV_LAST_MILLI, &out.externalVoltageV},
    };
    return parseCsvFields(raw, fields) != 0;
}

bool parseBatteryWarrantyData(const String& raw, BatteryWarrantyData& out) {
    const CsvField fields[] = {
            {"CumulativeCleaningTimeInSecs", CSV_HEX, &out.cumulativeCleaningTimeSeconds},
            {"CumulativeBatteryCycles", CSV_HEX, &out.cumulativeBatteryCycles},
            {"ValidationCode", CSV_STR, &out.validationCode},
    };
    return parseCsvFields(raw, fields) != 0;
}

bool parseChargerData(const String& raw, ChargerData& out) {
    const CsvField fields[] = {
            {"FuelPercent", CSV_INT, &out.fuelPercent},
            {"BatteryOverTemp", CSV_BOOL, &out.batteryOverTemp},
            {"ChargingActive", CSV_BOOL, &out.chargingActive},
            {"ChargingEnabled", CSV_BOOL, &out.chargingEnabled},
            {"ConfidentOnFuel", CSV_BOOL, &out.confidOnFuel},
            {"OnReservedFuel", CSV_BOOL, &out.onReservedFuel},
            {"EmptyFuel", CSV_BOOL, &out.emptyFuel},
            {"BatteryFailure", CSV_BOOL, &out.batteryFailure},
            {"ExtPwrPresent", CSV_BOOL, &out.extPwrPresent},
            {"VBattV", CSV_FLOAT, &out.vBattV},
            {"VExtV", CSV_FLOAT, &out.vExtV},
            {"Charger_mAH", CSV_INT, &out.chargerMAH},
            {"Discharge_mAH", CSV_INT, &out.dischargeMAH},
    };
    parseCsvFields(raw, fields);
    return out.fuelPercent >= 0;
}

bool parseDigitalSensorData(const String& raw, DigitalSensorData& out) {
    const CsvField fields[] = {
            // DC jack label differs between firmware versions
            {"SNSR_DC_JACK_IS_IN", CSV_BOOL, &out.dcJackIn},
            {"SNSR_DC_JACK_CONNECT", CSV_BOOL, &out.dcJackIn},
            {"SNSR_DUSTBIN_IS_IN", CSV_BOOL, &out.dustbinIn},
            {"SNSR_LEFT_WHEEL_EXTENDED", CSV_BOOL, &out.leftWheelExtended},
            {"SNSR_RIGHT_WHEEL_EXTENDED", CSV_BOOL, &out.rightWheelExtended},
            {"LSIDEBIT", CSV_BOOL, &out.lSideBit},
            {"LFRONTBIT", CSV_BOOL, &out.lFrontBit},
            {"LLDSBIT", CSV_BOOL, &out.lLdsBit},
            {"RSIDEBIT", CSV_BOOL, &out.rSideBit},
            {"RFRONTBIT", CSV_BOOL, &out.rFrontBit},
            {"RLDSBIT", CSV_BOOL, &out.rLdsBit},
    };
    return (parseCsvFields(raw, fields) & 0x3) != 0;
}

bool parseMotorData(const String& raw, MotorData& out) {
    const CsvField fields[] = {
            {"Brush_RPM", CSV_INT, &out.brushRPM},
            {"Brush_mA", CSV_INT, &out.brushMA},
            {"Brush_MaxPWM", CSV_INT, &out.brushMaxPWM},
            {"Vacuum_RPM", CSV_INT, &out.vacuumRPM},
            {"Vacuum_CurrentInMA", CSV_INT, &out.vacuumMA},
            {"LeftWheel_RPM", CSV_INT, &out.leftWheelRPM},
            {"LeftWheel_Load%", CSV_INT, &out.leftWheelLoad},
            {"LeftWheel_PositionInMM", CSV_INT, &out.leftWheelPositionMM},
            {"LeftWheel_Speed", CSV_INT, &out.leftWheelSpeed},
            {"RightWheel_RPM", CSV_INT, &out.rightWheelRPM},
            {"RightWheel_Load%", CSV_INT, &out.rightWheelLoad},
            {"RightWheel_PositionInMM", CSV_INT, &out.rightWheelPositionMM},
            {"RightWheel_Speed", CSV_INT, &out.rightWheelSpeed},
            {"SideBrush_mA", CSV_INT, &out.sideBrushMA},
            {"Laser_RPM", CSV_INT, &out.laserRPM},
    };
    return (parseCsvFields(raw, fields) & 0x1) != 0;
}

bool RobotState::isIdle() const {
    if (robotState.length() > 0) {
        return robotState == "ST_C_Standby" || robotState == "ST_C_Idle" || robotState == "ST_M2_Charging_StdBy";
    }
    return uiState == "UIMGR_STATE_IDLE" || uiState == "UIMGR_STATE_STANDBY";
}

bool parseRobotState(const String& raw, RobotState& out) {
    // Format: "Current UI State is: UIMGR_STATE_STANDBY\r\n"
    //         "Current Robot State is: ST_C_Standby\r\n"
    int uiPos = raw.indexOf("Current UI State is:");
    if (uiPos >= 0) {
        int start = uiPos + 20; // length of "Current UI State is:"
        int end = raw.indexOf('\n', start);
        if (end < 0)
            end = raw.length();
        out.uiState = raw.substring(start, end);
        out.uiState.trim();
    }
    int robotPos = raw.indexOf("Current Robot State is:");
    if (robotPos >= 0) {
        int start = robotPos + 23; // length of "Current Robot State is:"
        int end = raw.indexOf('\n', start);
        if (end < 0)
            end = raw.length();
        out.robotState = raw.substring(start, end);
        out.robotState.trim();
    }
    return out.uiState.length() > 0;
}

bool parseErrorData(const String& raw, ErrorData& out) {
    // Empty or whitespace-only response = no error
    String trimmed = raw;
    trimmed.trim();
    if (trimmed.length() == 0) {
        out.hasError = false;
        out.errorCode = 200;
        out.errorMessage = "";
        return true;
    }
    // Look for error/alert code lines (e.g. "200 -  (UI_ALERT_INVALID)")
    // The response may contain Error and Alert sections, each with a numeric code.
    // Code 200 = UI_ALERT_INVALID = no error; skip it and keep scanning for real codes.
    // Return the first non-200 code found, with the full raw response as errorMessage
    // so the frontend can extract all UI_ERROR_*/UI_ALERT_* tokens.
    out.hasError = false;
    out.errorCode = 200;
    out.errorMessage = "";

    // Search all lines for code patterns "NNN - ..."
    int searchFrom = 0;
    while (searchFrom < static_cast<int>(trimmed.length())) {
        int dashPos = trimmed.indexOf(" - ", searchFrom);
        if (dashPos < 0)
            break;

        // Walk backwards from dash to find the start of the number
        int numStart = dashPos - 1;
        while (numStart >= 0 && trimmed[numStart] >= '0' && trimmed[numStart] <= '9')
            numStart--;
        numStart++; // Move back to first digit

        if (numStart < dashPos) {
            int code = trimmed.substring(numStart, dashPos).toInt();
            if (code > 0 && code != 200) {
                out.hasError = true;
                out.errorCode = code;
                out.kind = (code >= 201 && code <= 242) ? "warning" : "error";
                out.errorMessage = trimmed;
                out.displayMessage = lookupDisplayMessage(trimmed);
                if (out.displayMessage.isEmpty()) {
                    out.displayMessage = "Robot reported error " + String(code);
                }
                return true;
            }
        }
        searchFrom = dashPos + 3;
    }
    return true;
}

bool parseLdsScanData(const String& raw, LdsScanData& out) {
    out.validPoints = 0;
    out.rotationSpeed = 0.0f;

    // Initialize all points
    for (int i = 0; i < 360; i++) {
        out.points[i].angleDeg = i;
        out.points[i].distMM = 0;
        out.points[i].intensity = 0;
        out.points[i].errorCode = 0;
    }

    int pos = 0;
    bool foundData = false;

    while (pos < static_cast<int>(raw.length())) {
        int lineEnd = raw.indexOf('\n', pos);
        if (lineEnd < 0)
            lineEnd = raw.length();

        String line = raw.substring(pos, lineEnd);
        line.trim();
        pos = lineEnd + 1;

        // Skip header line
        if (line.startsWith("AngleInDegrees") || line.startsWith("AngleDeg")) {
            continue;
        }

        // Check for ROTATION_SPEED line
        if (line.startsWith("ROTATION_SPEED")) {
            int comma = line.indexOf(',');
            if (comma > 0) {
                String val = line.substring(comma + 1);
                val.trim();
                out.rotationSpeed = val.toFloat();
            }
            continue;
        }

        // Skip empty lines
        if (line.length() == 0)
            continue;

        // Parse data line: "angle,dist,intensity,error"
        int c1 = line.indexOf(',');
        if (c1 < 0)
            continue;
        int c2 = line.indexOf(',', c1 + 1);
        if (c2 < 0)
            continue;
        int c3 = line.indexOf(',', c2 + 1);
        if (c3 < 0)
            continue;

        int angle = line.substring(0, c1).toInt();
        if (angle < 0 || angle >= 360)
            continue;

        out.points[angle].angleDeg = angle;
        out.points[angle].distMM = line.substring(c1 + 1, c2).toInt();
        out.points[angle].intensity = line.substring(c2 + 1, c3).toInt();
        out.points[angle].errorCode = line.substring(c3 + 1).toInt();

        if (out.points[angle].errorCode == 0 && out.points[angle].distMM > 0) {
            out.validPoints++;
        }
        foundData = true;
    }
    return foundData;
}


// -- User settings -----------------------------------------------------------

void UserSettingsData::writeFields(JsonObject& obj) const {
    obj.flag("buttonClick", buttonClick)
            .flag("melodies", melodies)
            .flag("warnings", warnings)
            .flag("ecoMode", ecoMode)
            .flag("intenseClean", intenseClean)
            .flag("binFullDetect", binFullDetect)
            .flag("wallEnable", wallEnable)
            .flag("wifi", wifi)
            .flag("stealthLed", stealthLed)
            .num("filterChange", filterChange)
            .num("brushChange", brushChange)
            .num("dirtBin", dirtBin);
}

bool UserSettingsData::fromFields(const std::vector<Field>& fields) {
    bool applied = false;
    const Field *f;
    if ((f = findField(fields, "buttonClick"))) {
        buttonClick = f->value == "true";
        applied = true;
    }
    if ((f = findField(fields, "melodies"))) {
        melodies = f->value == "true";
        applied = true;
    }
    if ((f = findField(fields, "warnings"))) {
        warnings = f->value == "true";
        applied = true;
    }
    if ((f = findField(fields, "ecoMode"))) {
        ecoMode = f->value == "true";
        applied = true;
    }
    if ((f = findField(fields, "intenseClean"))) {
        intenseClean = f->value == "true";
        applied = true;
    }
    if ((f = findField(fields, "binFullDetect"))) {
        binFullDetect = f->value == "true";
        applied = true;
    }
    if ((f = findField(fields, "wallEnable"))) {
        wallEnable = f->value == "true";
        applied = true;
    }
    if ((f = findField(fields, "wifi"))) {
        wifi = f->value == "true";
        applied = true;
    }
    if ((f = findField(fields, "stealthLed"))) {
        stealthLed = f->value == "true";
        applied = true;
    }
    if ((f = findField(fields, "filterChange"))) {
        filterChange = f->value.toInt();
        applied = true;
    }
    if ((f = findField(fields, "brushChange"))) {
        brushChange = f->value.toInt();
        applied = true;
    }
    if ((f = findField(fields, "dirtBin"))) {
        dirtBin = f->value.toInt();
        applied = true;
    }
    return applied;
}

// GetUserSettings response format: "Label, Value\r\n" pairs (note space after comma).
// Labels use descriptive names with spaces, e.g. "ClickSounds, OFF", "Eco Mode, ON",
// "Filter Change Time (seconds), 43200". Labels are matched exactly as the robot sends them.
bool parseUserSettingsData(const String& raw, UserSettingsData& out) {
    const CsvField fields[] = {
            {"ClickSounds", CSV_ON, &out.buttonClick},
            {"Melody Sounds", CSV_ON, &out.melodies},
            {"Warning Sounds", CSV_ON, &out.warnings},
            {"Eco Mode", CSV_ON, &out.ecoMode},
            {"IntenseClean", CSV_ON, &out.intenseClean},
            {"Bin Full Detect", CSV_ON, &out.binFullDetect},
            {"Wall Enable", CSV_ON, &out.wallEnable},
            {"WiFi", CSV_ON, &out.wifi},
            // "LED" controls standby indicator lights (StealthLED in Neato app terms).
            // ON = LEDs visible, OFF = LEDs hidden: stealthLed=true means LEDs are off.
            {"LED", CSV_OFF, &out.stealthLed},
            {"Filter Change Time (seconds)", CSV_INT, &out.filterChange},
            {"Brush Change Time (seconds)", CSV_INT, &out.brushChange},
            {"Dirt Bin Alert Reminder Interval (minutes)", CSV_INT, &out.dirtBin},
    };
    // Any of the ON/OFF flags marks a valid response
    return (parseCsvFields(raw, fields) & 0x1FF) != 0;
}

// -- Robot position ----------------------------------------------------------

void RobotPosData::writeFields(JsonObject& obj) const {
    obj.str("raw", raw);
}

bool parseRobotPosData(const String& raw, RobotPosData& out) {
    // Response format unknown — just capture the raw response verbatim.
    out.raw = raw;
    out.raw.trim();
    return out.raw.length() > 0;
}

// -- Model support -----------------------------------------------------------

bool isSupportedModel(const String& modelName) {
    // Supported: Botvac D3-D7 only (and Connected variants)
    // Raw values from robot: "BotVacD7Connected", "BotVacD5", etc.
    String lower = modelName;
    lower.toLowerCase();
    if (lower.startsWith("botvacd")) {
        char digit = lower.charAt(7);
        return digit >= '3' && digit <= '7';
    }
    return false;
}

// -- SKey computation --------------------------------------------------------

String computeSKey(const String& serialNumber) {
    // Extract 12-char MAC from serial number (format: "XXX,MAC,X")
    int comma = serialNumber.indexOf(',');
    if (comma < 0)
        return "";
    String mac = serialNumber.substring(comma + 1, comma + 13);
    if (mac.length() != 12)
        return "";

    // RC4 key schedule with Neato's fixed seed
    static const uint8_t seed[] = {0x68, 0x36, 0x43, 0x58, 0x09, 0x09, 0x3A, 0x3C, 0x2A, 0x7B, 0x59};
    uint8_t s[256];
    for (int i = 0; i < 256; i++)
        s[i] = i;

    int j = 0;
    for (int i = 0; i < 256; i++) {
        j = (j + s[i] + seed[i % 11]) & 0xFF;
        uint8_t tmp = s[i];
        s[i] = s[j];
        s[j] = tmp;
    }

    // RC4 PRGA — generate 12 keystream bytes
    uint8_t ks[12];
    int ii = 0;
    j = 0;
    for (int k = 0; k < 12; k++) {
        ii = (ii + 1) & 0xFF;
        j = (j + s[ii]) & 0xFF;
        uint8_t tmp = s[ii];
        s[ii] = s[j];
        s[j] = tmp;
        ks[k] = s[(s[ii] + s[j]) & 0xFF];
    }

    // XOR keystream with MAC characters, hex-encode
    char result[26]; // 12 * 2 + 1 trailing char + null
    for (int k = 0; k < 12; k++) {
        snprintf(&result[k * 2], 3, "%02x", ks[k] ^ (uint8_t) mac.charAt(k));
    }
    // Brainslug quirk: append result[len/2] at the end
    result[24] = result[6];
    result[25] = '\0';

    return String(result);
}
