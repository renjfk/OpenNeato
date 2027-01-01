import type {
    BatteryAnalogData,
    BatteryWarrantyData,
    ChargerData,
    Error as ApiError,
    ErrorData,
    FirmwareVersion,
    HistoryFileInfo,
    LidarScan,
    LogFileInfo,
    ManualStatus,
    MapSession,
    MapSummary,
    MotorData,
    Ok,
    ScheduleNextData,
    ScheduleTime,
    SettingsData,
    StateData,
    SystemData,
    UserSettingsData,
    VersionData,
    WiFiScanResult,
    WiFiStatus,
} from "../src/types.generated.ts";
import type { MockFaults, MockState } from "./shared-state.ts";

// Transport-neutral request/response shapes shared by the Vite dev server and the Cloudflare Worker.
interface MockRequest {
    method: string;
    path: string;
    query: Record<string, string>;
    bytes: () => Promise<Uint8Array>;
    text: () => Promise<string>;
}

interface MockResponse {
    status: number;
    headers: Record<string, string>;
    body: string;
}

interface OfflineResponse {
    offline: true;
}

// false means "not a mock route" so the host can fall through to its next handler.
type MockResult = MockResponse | OfflineResponse | false;

type RandFn = (min: number, max: number) => number;
type SleepFn = (ms: number) => Promise<void>;

interface MockContext {
    state: MockState;
    faults: MockFaults;
    historySessions: Map<string, string[]>;
    rand?: RandFn;
    sleep?: SleepFn;
    getVersion: () => string | Promise<string>;
    getBootTime: () => number;
    getLidarScan?: () => LidarScan;
    reboot?: () => void;
    shutdown?: () => void;
    md5Hex?: (bytes: Uint8Array) => string | Promise<string>;
}

// Firmware schedule slots are indexed Monday-first (sched0* = Monday).
const WEEKDAYS = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"] as const;
const SCHEDULE_DAYS = [0, 1, 2, 3, 4, 5, 6] as const;

type BooleanUserSetting = {
    [K in keyof UserSettingsData]: UserSettingsData[K] extends boolean ? K : never;
}[keyof UserSettingsData];
type NumericUserSetting = Exclude<keyof UserSettingsData, BooleanUserSetting>;

// Serial SetUserSettings keys accepted by POST /api/user-settings, split by value type.
const BOOLEAN_USER_SETTINGS = new Map<string, BooleanUserSetting>([
    ["ButtonClick", "buttonClick"],
    ["Melodies", "melodies"],
    ["Warnings", "warnings"],
    ["EcoMode", "ecoMode"],
    ["IntenseClean", "intenseClean"],
    ["BinFullDetect", "binFullDetect"],
    ["WallEnable", "wallEnable"],
    ["WiFi", "wifi"],
    ["StealthLED", "stealthLed"],
]);

const NUMERIC_USER_SETTINGS = new Map<string, NumericUserSetting>([
    ["FilterChange", "filterChange"],
    ["BrushChange", "brushChange"],
    ["DirtBin", "dirtBin"],
]);

interface LocalTime {
    localTime: string;
    isDst: boolean;
}

interface UploadError {
    error: string;
    status: number;
}

interface UploadedSession {
    filename: string;
    lines: string[];
}

// Robot pose record from a history session (.jsonl line).
interface Pose {
    x: number;
    y: number;
    t: number;
    ts: number;
}

const textEncoder = new TextEncoder();

const defaultRand: RandFn = (min, max) => Math.floor(Math.random() * (max - min + 1)) + min;
const defaultSleep: SleepFn = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

const TZ_TO_IANA: Record<string, string> = {
    UTC0: "UTC",
    HST10: "Pacific/Honolulu",
    "AKST9AKDT,M3.2.0,M11.1.0": "America/Anchorage",
    "PST8PDT,M3.2.0,M11.1.0": "America/Los_Angeles",
    "MST7MDT,M3.2.0,M11.1.0": "America/Denver",
    "CST6CDT,M3.2.0,M11.1.0": "America/Chicago",
    "EST5EDT,M3.2.0,M11.1.0": "America/New_York",
    "GMT0BST,M3.5.0/1,M10.5.0": "Europe/London",
    "CET-1CEST,M3.5.0,M10.5.0/3": "Europe/Berlin",
    "EET-2EEST,M3.5.0/3,M10.5.0/4": "Europe/Helsinki",
    "<+03>-3": "Europe/Istanbul",
    "IST-5:30": "Asia/Kolkata",
    "CST-8": "Asia/Shanghai",
    "JST-9": "Asia/Tokyo",
    "AEST-10AEDT,M10.1.0,M4.1.0/3": "Australia/Sydney",
    "NZST-12NZDT,M9.5.0,M4.1.0/3": "Pacific/Auckland",
};

function getZonedDateTimeParts(date: Date, timeZone: string): Record<string, string> {
    const formatter = new Intl.DateTimeFormat("en-US", {
        timeZone,
        weekday: "short",
        year: "numeric",
        month: "2-digit",
        day: "2-digit",
        hour: "2-digit",
        minute: "2-digit",
        second: "2-digit",
        hour12: false,
    });

    return Object.fromEntries(
        formatter
            .formatToParts(date)
            .filter((part) => part.type !== "literal")
            .map((part) => [part.type, part.value]),
    );
}

function getTimeZoneOffsetMinutes(date: Date, timeZone: string): number {
    const parts = getZonedDateTimeParts(date, timeZone);
    const utcMillis = Date.UTC(
        Number.parseInt(parts.year, 10),
        Number.parseInt(parts.month, 10) - 1,
        Number.parseInt(parts.day, 10),
        Number.parseInt(parts.hour, 10),
        Number.parseInt(parts.minute, 10),
        Number.parseInt(parts.second, 10),
    );
    return Math.round((utcMillis - date.getTime()) / 60000);
}

function buildLocalTime(tz: string): LocalTime {
    const now = new Date();
    const timeZone = TZ_TO_IANA[tz];
    if (!timeZone) {
        const days = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];
        const pad = (number: number) => number.toString().padStart(2, "0");
        return {
            localTime: `${days[now.getDay()]} ${pad(now.getHours())}:${pad(now.getMinutes())}:${pad(now.getSeconds())}`,
            isDst: now.getTimezoneOffset() !== new Date(now.getFullYear(), 0, 1).getTimezoneOffset(),
        };
    }

    const parts = getZonedDateTimeParts(now, timeZone);
    const currentOffset = getTimeZoneOffsetMinutes(now, timeZone);
    const janOffset = getTimeZoneOffsetMinutes(new Date(Date.UTC(now.getUTCFullYear(), 0, 1, 12, 0, 0)), timeZone);
    const julOffset = getTimeZoneOffsetMinutes(new Date(Date.UTC(now.getUTCFullYear(), 6, 1, 12, 0, 0)), timeZone);
    const standardOffset = Math.min(janOffset, julOffset);

    return {
        localTime: `${parts.weekday} ${parts.hour}:${parts.minute}:${parts.second}`,
        isDst: janOffset !== julOffset && currentOffset !== standardOffset,
    };
}

const jsonResponse = <T>(data: T, status = 200): MockResponse => ({
    status,
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(data),
});

const textResponse = (body: string, status = 200, headers: Record<string, string> = {}): MockResponse => ({
    status,
    headers,
    body,
});
const okResponse = () => jsonResponse<Ok>({ ok: true });
const errorResponse = (message: string, status = 500) => jsonResponse<ApiError>({ error: message }, status);

// JSON.parse yields `any`; parse into `unknown` and narrow with these guards instead of asserting a type.
const isRecord = (value: unknown): value is Record<string, unknown> =>
    typeof value === "object" && value !== null && !Array.isArray(value);

const hasNumbers = (record: Record<string, unknown>, keys: string[]) =>
    keys.every((key) => typeof record[key] === "number");

const isMapSession = (value: unknown): value is MapSession =>
    isRecord(value) &&
    value.type === "session" &&
    typeof value.mode === "string" &&
    hasNumbers(value, ["time", "battery"]);

const isMapSummary = (value: unknown): value is MapSummary =>
    isRecord(value) &&
    value.type === "summary" &&
    typeof value.mode === "string" &&
    hasNumbers(value, [
        "time",
        "duration",
        "recharges",
        "snapshots",
        "distanceTraveled",
        "maxDistFromOrigin",
        "totalRotation",
        "areaCovered",
        "errorsDuringClean",
    ]);

const isPose = (value: unknown): value is Pose => isRecord(value) && hasNumbers(value, ["x", "y", "t", "ts"]);

const parseJson = (text: string): unknown => {
    try {
        return JSON.parse(text);
    } catch {
        return undefined;
    }
};

const parsePose = (line: string | undefined): Pose | null => {
    const value = line === undefined ? undefined : parseJson(line);
    return isPose(value) ? value : null;
};

// Keeps only patch entries that exist on target with the same primitive type, mirroring how the
// firmware ignores unknown or mistyped settings fields.
const matchingFields = (target: object, patch: Record<string, unknown>): Record<string, unknown> => {
    const fieldTypes = new Map(Object.entries(target).map(([key, value]) => [key, typeof value]));
    return Object.fromEntries(Object.entries(patch).filter(([key, value]) => fieldTypes.get(key) === typeof value));
};

const byteLength = (value: string) => textEncoder.encode(value).length;
const vBattFromFuel = (fuel: number) => Number((12.0 + (fuel / 100) * 4.6).toFixed(2));
const isSafeFilename = (name: string) => /^[A-Za-z0-9._-]+$/.test(name) && !name.includes("..");

const mockLogs: LogFileInfo[] = [
    { name: "current.jsonl", size: 8192, compressed: false },
    { name: "1700000000.jsonl.hs", size: 4096, compressed: true },
    { name: "boot_2501.jsonl.hs", size: 1851, compressed: true },
];

const mockLogContent = [
    '{"t":1700000100,"typ":"boot","d":{"reason":"power_on","heap":195000}}',
    '{"t":1700000101,"typ":"wifi","d":{"event":"connected","rssi":-52}}',
    '{"t":1700000102,"typ":"ntp","d":{"event":"sync_ok","epoch":1700000102}}',
    '{"t":1700000200,"typ":"command","d":{"cmd":"GetCharger","status":"ok","ms":85,"q":0,"bytes":312,"resp":"GetCharger\\r\\nLabel,Value\\r\\nFuelPercent,85\\r\\nBatteryOverTemp,0\\r\\nChargingActive,0\\r\\nChargingEnabled,1\\r\\n"}}',
    '{"t":1700000202,"typ":"command","d":{"cmd":"GetState","status":"ok","ms":42,"q":0,"bytes":95,"resp":"GetState\\r\\nCurrent UI State is: UIMGR_STATE_IDLE\\nCurrent Robot State is: ST_C_Idle\\n"}}',
    '{"t":1700000203,"typ":"command","d":{"cmd":"GetState","status":"ok","ms":0,"q":0,"bytes":0,"age":1}}',
    '{"t":1700000210,"typ":"request","d":{"method":"GET","path":"/api/charger","status":200,"ms":92}}',
    '{"t":1700000215,"typ":"command","d":{"cmd":"GetErr","status":"ok","ms":38,"q":0,"bytes":64,"resp":"GetErr\\r\\nError\\r\\n200 -  (UI_ALERT_INVALID)\\r\\nAlert\\r\\n200 -  (UI_ALERT_INVALID)\\r\\n"}}',
    '{"t":1700000216,"typ":"command","d":{"cmd":"GetErr","status":"ok","ms":0,"q":0,"bytes":0,"age":1}}',
    '{"t":1700000220,"typ":"request","d":{"method":"GET","path":"/api/state","status":200,"ms":48}}',
    '{"t":1700000300,"typ":"command","d":{"cmd":"GetAnalogSensors","status":"ok","ms":120,"q":1,"bytes":480}}',
    '{"t":1700000305,"typ":"request","d":{"method":"POST","path":"/api/clean?action=house","status":200,"ms":210}}',
    '{"t":1700000306,"typ":"command","d":{"cmd":"Clean House","status":"ok","ms":95,"q":0,"bytes":28}}',
    '{"t":1700000400,"typ":"event","d":{"msg":"cleaning_started","mode":"house"}}',
    '{"t":1700000500,"typ":"command","d":{"cmd":"GetMotors","status":"ok","ms":110,"q":2,"bytes":520}}',
    '{"t":1700000600,"typ":"command","d":{"cmd":"GetLDSScan","status":"ok","ms":450,"q":0,"bytes":8200}}',
    '{"t":1700000601,"typ":"command","d":{"cmd":"GetCharger","status":"ok","ms":0,"q":0,"bytes":0,"age":401}}',
    '{"t":1700000615,"typ":"request","d":{"method":"GET","path":"/api/lidar","status":200,"ms":460}}',
    '{"t":1700000620,"typ":"command","d":{"cmd":"GetLDSScan","status":"ok","ms":440,"q":1,"bytes":8140}}',
    '{"t":1700000621,"typ":"command","d":{"cmd":"GetLDSScan","status":"ok","ms":0,"q":0,"bytes":0,"age":1}}',
    '{"t":1700000700,"typ":"event","d":{"msg":"cleaning_completed","duration":600}}',
].join("\n");

const syntheticLidarScan = (rand: RandFn): LidarScan => {
    const points: LidarScan["points"] = [];
    for (let i = 0; i < 360; i++) {
        const rad = (i * Math.PI) / 180;
        const base = 1500 + Math.round(Math.sin(rad * 2) * 250) + rand(-40, 40);
        points.push({ angle: i, dist: Math.max(0, base), intensity: rand(20, 70), error: 0 });
    }
    return { rotationSpeed: 5, validPoints: points.length, points };
};

const deriveStates = (state: MockState): void => {
    if (state.manualClean) {
        state.uiState = "UIMGR_STATE_MANUALCLEANING";
        state.robotState = "ST_C_ManualCleaning";
    } else if (state.midCleanRecharge) {
        state.uiState = "UIMGR_STATE_CLEANINGSUSPENDED";
        state.robotState = "ST_M1_Charging_Cleaning";
    } else if (state.docking) {
        state.uiState = "UIMGR_STATE_DOCKINGRUNNING";
        state.robotState = "ST_C_Docking";
    } else if (state.cleaning && !state.paused) {
        state.uiState = "UIMGR_STATE_HOUSECLEANINGRUNNING";
        state.robotState = "ST_C_HouseCleaning";
    } else if (state.cleaning && state.paused) {
        state.uiState = "UIMGR_STATE_HOUSECLEANINGPAUSED";
        state.robotState = "ST_C_Standby";
    } else if (state.spotCleaning && !state.paused) {
        state.uiState = "UIMGR_STATE_SPOTCLEANINGRUNNING";
        state.robotState = "ST_C_SpotCleaning";
    } else if (state.spotCleaning && state.paused) {
        state.uiState = "UIMGR_STATE_SPOTCLEANINGPAUSED";
        state.robotState = "ST_C_Standby";
    } else {
        state.uiState = "UIMGR_STATE_IDLE";
        state.robotState = "ST_C_Idle";
    }
};

const nextSchedule = (settings: SettingsData): ScheduleTime | null => {
    if (!settings.scheduleEnabled) return null;

    const { localTime } = buildLocalTime(settings.tz);
    const [dayName, time] = localTime.split(" ");
    const currentDay = WEEKDAYS.findIndex((day) => day === dayName);
    const [hour, minute] = time.split(":").map((part) => Number.parseInt(part, 10));
    const currentMinutes = hour * 60 + minute;

    for (let dayOffset = 0; dayOffset <= 7; dayOffset++) {
        const day = SCHEDULE_DAYS[(currentDay + dayOffset) % 7];
        const slots = [
            { hour: settings[`sched${day}Hour`], minute: settings[`sched${day}Min`], on: settings[`sched${day}On`] },
            {
                hour: settings[`sched${day}Slot1Hour`],
                minute: settings[`sched${day}Slot1Min`],
                on: settings[`sched${day}Slot1On`],
            },
        ].sort((a, b) => a.hour * 60 + a.minute - (b.hour * 60 + b.minute));
        const slot = slots.find((item) => item.on && (dayOffset > 0 || item.hour * 60 + item.minute >= currentMinutes));
        if (slot) return { day: WEEKDAYS[day], dayOffset, hour: slot.hour, minute: slot.minute };
    }

    return null;
};

const injectCorruptedPoses = (lines: string[]): string[] => {
    const corruptions = [
        '{"x":-0.798,"y":3.459,"t":100:5,"ts":8203.4}',
        '{"x":-0.785,"y":4.192,"t":100:3,"ts":8208.1}',
        '{"x":-1.286,"y":4.007,"t":177:5,"ts":8215.6}',
        '{"x":-1.8"3,"y":2.254,"t":181.0,"ts":8288.6}',
        '{"x":-1.946,"y":2.0"3,"t":181.9,"ts":8312.8}',
        '{"x":-4.793,"y":-1.6t2,"t":356.5,"ts":9182.5}',
        '{"x":-1.740,"y":3.510,"t":1.6,"ts":8242:0}',
    ];
    const result = [lines[0]];
    for (let i = 1; i < lines.length; i++) {
        result.push(lines[i]);
        if (!lines[i].includes('"type"') && i % 20 === 0) result.push(corruptions[i % corruptions.length]);
    }
    return result;
};

const listHistory = (historySessions: Map<string, string[]>, faults: MockFaults): MockResponse => {
    const list: HistoryFileInfo[] = [...historySessions.entries()].map(([name, lines]) => {
        const first = lines.length > 0 ? parseJson(lines[0]) : undefined;
        const last = lines.length > 1 ? parseJson(lines[lines.length - 1]) : undefined;
        const session = isMapSession(first) ? first : null;
        const summary = isMapSummary(last) ? last : null;
        const raw = `${lines.join("\n")}\n`;
        return {
            name,
            size: byteLength(raw),
            compressed: name.endsWith(".hs"),
            recording: summary === null,
            session,
            summary,
        };
    });

    if (faults.historyListCorrupt && list.length > 0) {
        const target = list[Math.min(1, list.length - 1)];
        const summaryJson = target.summary ? JSON.stringify(target.summary) : '{"type":"summary"}';
        const corruptedSummary = `{"x":-0.218,"y":0.007,"t":35${summaryJson.slice(1)}`;
        return textResponse(
            JSON.stringify(list).replace(JSON.stringify(target.summary ?? null), corruptedSummary),
            200,
            {
                "Content-Type": "application/json",
            },
        );
    }

    return jsonResponse<HistoryFileInfo[]>(list);
};

const parseMultipartJsonlUpload = (bodyBytes: Uint8Array): UploadError | UploadedSession => {
    const bodyStr = new TextDecoder("latin1").decode(bodyBytes);
    const nameMatch = bodyStr.match(/filename="([^"]+)"/);
    if (!nameMatch?.[1].endsWith(".jsonl") || !isSafeFilename(nameMatch[1])) {
        return { error: "Invalid file: expected a .jsonl session file", status: 400 };
    }
    const headerEnd = bodyStr.indexOf("\r\n\r\n");
    const boundaryEnd = bodyStr.lastIndexOf("\r\n--");
    if (headerEnd < 0 || boundaryEnd < 0) return { error: "Malformed multipart body", status: 400 };

    const filename = nameMatch[1];
    const content = new TextDecoder().decode(bodyBytes.slice(headerEnd + 4, boundaryEnd));
    const lines = content
        .trim()
        .split("\n")
        .filter((line) => line.length > 0);
    if (lines.length === 0) return { error: "Empty session file", status: 400 };

    // parseJson returns undefined only for malformed JSON (valid JSON never decodes to undefined).
    const header = parseJson(lines[0]);
    if (header === undefined) return { error: "Invalid JSON in session header", status: 400 };
    if (!isRecord(header) || header.type !== "session") {
        return { error: "First line must be a session header", status: 400 };
    }
    const fileEpoch = filename.replace(".jsonl", "");
    if (header.time !== undefined && String(header.time) !== fileEpoch) {
        return { error: "Session timestamp does not match filename", status: 400 };
    }

    return { filename, lines };
};

const extractFirmwarePayload = (bodyBytes: Uint8Array): Uint8Array | null => {
    const bodyStr = new TextDecoder("latin1").decode(bodyBytes);
    const headerEnd = bodyStr.indexOf("\r\n\r\n");
    const boundaryEnd = bodyStr.lastIndexOf("\r\n--");
    const fileStart = headerEnd !== -1 ? headerEnd + 4 : -1;
    const fileEnd = boundaryEnd > fileStart ? boundaryEnd : bodyBytes.length;
    if (fileStart === -1) return null;
    return bodyBytes.slice(fileStart, fileEnd);
};

function createMockApi(context: MockContext) {
    const rand = context.rand ?? defaultRand;
    const sleep = context.sleep ?? defaultSleep;

    const getState = () => context.state;
    const getFaults = () => context.faults;

    const handle = async (request: MockRequest): Promise<MockResult> => {
        const state = getState();
        const faults = getFaults();
        const method = request.method;
        const path = request.path;
        const query = request.query;

        if (state.offline) return { offline: true };

        if (method === "GET" && path === "/api/version") {
            return jsonResponse<VersionData>({
                modelName: "BotVacD7",
                serialNumber: "OPS01234AA,0000001,D",
                softwareVersion: "4.5.3-142",
                ldsVersion: "V2.6.15295",
                ldsSerial: "KSH-V5F4",
                mainBoardVersion: "15.0",
                smartBatteryAuthorization: 1,
                smartBatteryDataVersion: 512,
                smartBatteryChemistry: "LION1",
                smartBatteryDeviceName: "F164A10288",
                smartBatteryManufacturerName: "Panasonic",
                smartBatteryMfgDate: "2089-02-18",
                smartBatterySerialNumber: "34832",
                smartBatterySoftwareVersion: "2048",
            });
        }

        if (method === "GET" && path === "/api/charger") {
            if (faults.pollCharger) return errorResponse("UART timeout reading charger", 500);
            const fuel = Math.round(state.fuelPercent);
            return jsonResponse<ChargerData>({
                fuelPercent: fuel,
                batteryOverTemp: false,
                chargingActive: state.chargingActive,
                chargingEnabled: true,
                confidOnFuel: fuel > 20,
                onReservedFuel: fuel < 10,
                emptyFuel: fuel === 0,
                batteryFailure: false,
                extPwrPresent: state.extPwrPresent,
                vBattV: vBattFromFuel(fuel),
                vExtV: state.extPwrPresent ? 22.3 : 0.0,
                chargerMAH: state.chargingActive ? 1200 : 0,
                dischargeMAH: Math.round(((100 - fuel) / 100) * 2800),
            });
        }

        if (method === "GET" && path === "/api/analog") {
            if (faults.pollCharger) return errorResponse("UART timeout reading battery diagnostics", 500);
            const fuel = Math.round(state.fuelPercent);
            const batteryCurrentMA = state.chargingActive
                ? rand(180, 720)
                : state.extPwrPresent
                  ? rand(-20, 20)
                  : -rand(80, 420);
            return jsonResponse<BatteryAnalogData>({
                batteryVoltageV: vBattFromFuel(fuel),
                batteryCurrentMA,
                batteryTemperatureC: Number((24 + (state.chargingActive ? 1.8 : 0) + Math.random()).toFixed(1)),
                externalVoltageV: state.extPwrPresent ? 18.66 : 0.0,
            });
        }

        if (method === "GET" && path === "/api/warranty") {
            return jsonResponse<BatteryWarrantyData>({
                cumulativeBatteryCycles: 728,
                cumulativeCleaningTimeSeconds: 885884,
                validationCode: "b40b2e9a",
            });
        }

        if (method === "POST" && path === "/api/battery/new") return okResponse();

        if (method === "GET" && path === "/api/motors") {
            const cleaning = state.cleaning || state.spotCleaning;
            return jsonResponse<MotorData>({
                brushRPM: cleaning ? rand(1100, 1300) : 0,
                brushMA: cleaning ? rand(200, 400) : 0,
                vacuumRPM: cleaning ? rand(2200, 2600) : 0,
                vacuumMA: cleaning ? rand(400, 700) : 0,
                leftWheelRPM: cleaning ? rand(60, 120) : 0,
                leftWheelLoad: cleaning ? rand(10, 40) : 0,
                leftWheelPositionMM: state.leftWheelPos,
                leftWheelSpeed: cleaning ? rand(150, 300) : 0,
                rightWheelRPM: cleaning ? rand(60, 120) : 0,
                rightWheelLoad: cleaning ? rand(10, 40) : 0,
                rightWheelPositionMM: state.rightWheelPos,
                rightWheelSpeed: cleaning ? rand(150, 300) : 0,
                sideBrushMA: cleaning ? rand(50, 200) : 0,
                laserRPM: cleaning ? rand(290, 310) : 0,
            });
        }

        if (method === "GET" && path === "/api/state") {
            if (faults.pollState) return errorResponse("UART timeout reading state", 500);
            deriveStates(state);
            return jsonResponse<StateData>({ uiState: state.uiState, robotState: state.robotState });
        }

        if (method === "GET" && path === "/api/error") {
            if (faults.pollError) return errorResponse("UART timeout reading error", 500);
            return jsonResponse<ErrorData>({
                hasError: state.hasError,
                kind: state.kind,
                errorCode: state.errorCode,
                errorMessage: state.errorMessage,
                displayMessage: state.displayMessage,
            });
        }

        if (method === "GET" && path === "/api/lidar") {
            if (state.lidarUnavailable) return errorResponse("UART timeout reading LDS scan", 500);
            const scan = context.getLidarScan ? context.getLidarScan() : syntheticLidarScan(rand);
            if (state.lidarLowQuality || state.lidarSlowRotation) {
                const degraded = { ...scan };
                if (state.lidarSlowRotation) degraded.rotationSpeed = 2.8;
                if (state.lidarLowQuality) {
                    degraded.points = scan.points.map((point, index) =>
                        index % 5 === 0 ? point : { ...point, dist: 0, intensity: 0, error: 8035 },
                    );
                    degraded.validPoints = degraded.points.filter((point) => point.dist > 0).length;
                }
                return jsonResponse<LidarScan>(degraded);
            }
            return jsonResponse<LidarScan>(scan);
        }

        if (method === "POST" && path === "/api/clean") {
            if (faults.actions) return errorResponse("UART timeout: robot not responding", 500);
            const action = query.action || "house";
            if (action === "dock") {
                if (state.cleaning || state.spotCleaning) {
                    state.docking = true;
                    state.cleaning = false;
                    state.spotCleaning = false;
                    state.paused = false;
                }
            } else if (action === "pause") {
                if ((state.cleaning || state.spotCleaning) && !state.paused) state.paused = true;
            } else if (action === "stop") {
                state.cleaning = false;
                state.spotCleaning = false;
                state.docking = false;
                state.paused = false;
            } else if (action === "spot") {
                state.spotCleaning = true;
                state.cleaning = false;
                state.docking = false;
                state.paused = false;
            } else {
                state.cleaning = true;
                state.spotCleaning = false;
                state.docking = false;
                state.paused = false;
            }
            deriveStates(state);
            return okResponse();
        }

        if (method === "GET" && path === "/api/manual/status") {
            return jsonResponse<ManualStatus>({
                active: state.manualClean,
                brush: state.manualBrush,
                vacuum: state.manualVacuum,
                sideBrush: state.manualSideBrush,
                lifted: state.manualLifted,
                bumperFrontLeft: state.manualBumperFrontLeft,
                bumperFrontRight: state.manualBumperFrontRight,
                bumperSideLeft: state.manualBumperSideLeft,
                bumperSideRight: state.manualBumperSideRight,
                stallFront: state.manualStallFront,
                stallRear: state.manualStallRear,
            });
        }

        if (method === "POST" && path === "/api/manual/move") {
            if (faults.actions) return errorResponse("UART timeout: robot not responding", 500);
            if (!state.manualClean) return errorResponse("Not in manual mode", 400);
            return okResponse();
        }

        if (method === "POST" && path === "/api/manual/motors") {
            if (faults.actions) return errorResponse("UART timeout: robot not responding", 500);
            if (!state.manualClean) return errorResponse("Not in manual mode", 400);
            state.manualBrush = query.brush === "1";
            state.manualVacuum = query.vacuum === "1";
            state.manualSideBrush = query.sideBrush === "1";
            await sleep(600);
            return okResponse();
        }

        if (method === "POST" && path === "/api/power") {
            if (faults.actions) return errorResponse("UART timeout: robot not responding", 500);
            if (query.action === "restart") return okResponse();
            if (query.action === "shutdown") {
                context.shutdown?.();
                return okResponse();
            }
            return errorResponse("unknown action", 400);
        }

        if (method === "POST" && path === "/api/clear-errors") {
            if (faults.actions) return errorResponse("UART timeout: robot not responding", 500);
            return okResponse();
        }

        if (method === "POST" && path === "/api/sound") return okResponse();

        if (method === "POST" && path === "/api/manual") {
            if (faults.actions) return errorResponse("UART timeout: robot not responding", 500);
            const enable = query.enable === "1";
            state.manualClean = enable;
            if (enable) {
                state.cleaning = false;
                state.spotCleaning = false;
                state.paused = false;
            }
            state.manualBrush = false;
            state.manualVacuum = false;
            state.manualSideBrush = false;
            if (!enable) {
                state.manualLifted = false;
                state.manualBumperFrontLeft = false;
                state.manualBumperFrontRight = false;
                state.manualBumperSideLeft = false;
                state.manualBumperSideRight = false;
                state.manualStallFront = false;
                state.manualStallRear = false;
            }
            deriveStates(state);
            return okResponse();
        }

        if (method === "POST" && path === "/api/lidar/rotate") {
            if (faults.actions) return errorResponse("UART timeout: robot not responding", 500);
            return okResponse();
        }

        if (method === "GET" && path === "/api/logs") {
            if (faults.logsRead) return errorResponse("SPIFFS read failed", 500);
            return jsonResponse(mockLogs);
        }

        if (method === "DELETE" && path === "/api/logs") {
            if (faults.logsDelete) return errorResponse("SPIFFS busy, try again later", 503);
            return okResponse();
        }

        const logFileMatch = path.match(/^\/api\/logs\/(.+)$/);
        if (logFileMatch) {
            const filename = decodeURIComponent(logFileMatch[1]);
            if (!isSafeFilename(filename)) return errorResponse("invalid filename", 400);
            if (method === "GET") {
                if (faults.logsRead) return errorResponse("SPIFFS read failed", 500);
                return textResponse(mockLogContent, 200, {
                    "Content-Type": "application/x-ndjson",
                    "Content-Disposition": `attachment; filename="${filename.replace(/\.hs$/, "")}"`,
                });
            }
            if (method === "DELETE") {
                if (faults.logsDelete) return errorResponse("SPIFFS busy, try again later", 503);
                return okResponse();
            }
            return errorResponse("method not allowed", 405);
        }

        if (method === "GET" && path === "/api/system") {
            const { localTime, isDst } = buildLocalTime(state.settings.tz);
            return jsonResponse<SystemData>({
                heap: rand(160000, 200000),
                heapTotal: 327680,
                uptime: Date.now() - context.getBootTime(),
                rssi: rand(-65, -40),
                fsUsed: rand(10000, 50000),
                fsTotal: 262144,
                ntpSynced: true,
                time: Math.floor(Date.now() / 1000),
                timeSource: "ntp",
                tz: state.settings.tz,
                localTime,
                isDst,
            });
        }

        if (method === "POST" && ["/api/system/restart", "/api/system/format-fs", "/api/system/reset"].includes(path)) {
            context.reboot?.();
            return okResponse();
        }

        if (method === "GET" && path === "/api/settings") return jsonResponse<SettingsData>(state.settings);

        if (method === "GET" && path === "/api/schedule/next") {
            return jsonResponse<ScheduleNextData>({
                enabled: state.settings.scheduleEnabled,
                skipNextClean: state.skipNextClean,
                next: nextSchedule(state.settings),
            });
        }

        if (method === "POST" && path === "/api/schedule/next") {
            if (faults.settings) return errorResponse("NVS write failed: flash error", 500);
            state.skipNextClean = true;
            return okResponse();
        }

        if (method === "DELETE" && path === "/api/schedule/next") {
            if (faults.settings) return errorResponse("NVS write failed: flash error", 500);
            state.skipNextClean = false;
            return okResponse();
        }

        if (method === "PUT" && path === "/api/settings") {
            if (faults.settings) {
                await sleep(rand(200, 400));
                return errorResponse("NVS write failed: flash error", 500);
            }
            let data: unknown;
            try {
                data = JSON.parse(await request.text());
            } catch {
                return errorResponse("invalid JSON", 400);
            }
            if (!isRecord(data)) return errorResponse("invalid JSON", 400);
            await sleep(rand(300, 600));
            const settings = state.settings;
            const { uartTxPin: oldTx, uartRxPin: oldRx, hostname: oldHostname } = settings;
            Object.assign(settings, matchingFields(settings, data));
            if (settings.uartTxPin !== oldTx || settings.uartRxPin !== oldRx || settings.hostname !== oldHostname)
                context.reboot?.();
            // The firmware's PUT response omits navMode.
            const { navMode: _navMode, ...saved } = settings;
            return jsonResponse<Omit<SettingsData, "navMode">>(saved);
        }

        if (method === "GET" && path === "/api/wifi/status") {
            const hasCreds = !state.wifiNoCredentials;
            const apOn = !!state.wifiDisconnected || !hasCreds;
            return jsonResponse<WiFiStatus>({
                staConnected: !state.wifiDisconnected && hasCreds,
                ssid: hasCreds ? "HomeWiFi" : "",
                ip: state.wifiDisconnected || !hasCreds ? "" : "192.168.1.42",
                rssi: state.wifiDisconnected || !hasCreds ? 0 : -52,
                apActive: apOn,
                apSsid: apOn ? `${state.settings.hostname}-ap` : "",
                apIp: apOn ? "192.168.4.1" : "",
                apClients: apOn ? (hasCreds ? 1 : 0) : 0,
                apFallbackOnDisconnect: state.settings.apFallbackOnDisconnect,
                lastError: state.wifiDisconnected && hasCreds ? "wrong password or authentication rejected" : "",
            });
        }

        if (method === "GET" && path === "/api/wifi/scan") {
            await sleep(rand(800, 1500));
            if (faults.wifiScan) return errorResponse("WiFi scan failed: radio busy", 500);
            if (faults.wifiScanEmpty) return jsonResponse<WiFiScanResult>({ networks: [] });
            return jsonResponse<WiFiScanResult>({
                networks: [
                    { ssid: "HomeWiFi", rssi: -52, open: false },
                    { ssid: "Neighbour-5G", rssi: -68, open: false },
                    { ssid: "GuestNet", rssi: -71, open: true },
                    { ssid: "FritzBox-2", rssi: -78, open: false },
                    { ssid: "TP-Link-Guest", rssi: -82, open: true },
                ],
            });
        }

        if (method === "POST" && path === "/api/wifi/connect") {
            if (!query.ssid) return errorResponse("missing ssid", 400);
            await sleep(rand(500, 1500));
            if (faults.wifiConnect) return errorResponse("wrong password or authentication rejected", 500);
            state.wifiDisconnected = false;
            state.wifiNoCredentials = false;
            return okResponse();
        }

        if (method === "POST" && path === "/api/wifi/disconnect") {
            state.wifiDisconnected = true;
            state.wifiNoCredentials = true;
            return okResponse();
        }

        if (method === "POST" && path === "/api/notifications/test") {
            if (!query.topic) return errorResponse("missing topic", 400);
            return okResponse();
        }

        if (method === "GET" && path === "/repos/renjfk/OpenNeato/releases/latest")
            return jsonResponse({ tag_name: "v1.0" });

        if (method === "GET" && path === "/api/user-settings") {
            return jsonResponse<UserSettingsData>(state.userSettings);
        }

        if (method === "POST" && path === "/api/user-settings") {
            const serialKey = query.key;
            const value = query.value;
            if (!serialKey || !value) return errorResponse("missing key or value", 400);
            const booleanKey = BOOLEAN_USER_SETTINGS.get(serialKey);
            const numericKey = NUMERIC_USER_SETTINGS.get(serialKey);
            if (booleanKey) state.userSettings[booleanKey] = value.toUpperCase() === "ON";
            else if (numericKey) state.userSettings[numericKey] = Number.parseInt(value, 10);
            else return errorResponse("unknown key", 400);
            return okResponse();
        }

        if (method === "GET" && path === "/api/firmware/version") {
            const version = state.firmwareVersion ?? (await context.getVersion());
            return jsonResponse<FirmwareVersion>({
                name: "OpenNeato",
                version,
                chip: "ESP32-C3",
                model: state.identifying ? "" : state.unsupported ? "Botvac Connected" : "Botvac D7",
                hostname: "neato-kitchen",
                supported: !state.unsupported && !state.identifying,
                identifying: state.identifying,
                repositoryUrl: "https://github.com/renjfk/OpenNeato",
                license: "MIT",
            });
        }

        if (method === "POST" && path === "/api/firmware/update") {
            const expectedMd5 = query.hash || "";
            if (!expectedMd5) return errorResponse("MD5 hash required", 400);
            const bodyBytes = await request.bytes();
            const fileBytes = extractFirmwarePayload(bodyBytes);
            if (fileBytes) {
                const mockChipId = 5;
                if (fileBytes.length >= 16 && fileBytes[12] !== mockChipId) {
                    return errorResponse("Firmware chip mismatch: file targets a different ESP32 variant", 400);
                }
                if (!context.md5Hex) return errorResponse("MD5 verification unavailable", 500);
                const actualMd5 = await context.md5Hex(fileBytes);
                if (actualMd5 !== expectedMd5.toLowerCase())
                    return errorResponse("MD5 mismatch: firmware integrity check failed", 400);
            }
            await sleep(rand(3000, 5000));
            context.reboot?.();
            return okResponse();
        }

        if (method === "POST" && path === "/api/serial") {
            const cmd = query.cmd;
            if (!cmd) return errorResponse("missing cmd", 400);
            await sleep(rand(50, 150));
            return textResponse(`${cmd}\r\nMock response for: ${cmd}\r\n\x1a`, 200, { "Content-Type": "text/plain" });
        }

        if (method === "GET" && path === "/api/history") return listHistory(context.historySessions, faults);

        if (method === "DELETE" && path === "/api/history") {
            context.historySessions.clear();
            return okResponse();
        }

        if (method === "POST" && path === "/api/history/import") {
            const parsed = parseMultipartJsonlUpload(await request.bytes());
            if ("error" in parsed) return errorResponse(parsed.error, parsed.status);
            const storedName = `${parsed.filename}.hs`;
            if (context.historySessions.has(storedName) || context.historySessions.has(parsed.filename)) {
                return errorResponse("Session already exists", 409);
            }
            context.historySessions.set(storedName, parsed.lines);
            await sleep(rand(200, 500));
            return okResponse();
        }

        const historyMatch = path.match(/^\/api\/history\/(.+)$/);
        if (historyMatch) {
            const filename = decodeURIComponent(historyMatch[1]);
            if (method === "GET") {
                const lines = context.historySessions.get(filename);
                if (!lines) return errorResponse("session not found", 404);
                const served = faults.historyCorrupt ? injectCorruptedPoses(lines) : lines;
                return textResponse(`${served.join("\n")}\n`, 200, { "Content-Type": "application/x-ndjson" });
            }
            if (method === "DELETE") {
                context.historySessions.delete(filename);
                return okResponse();
            }
            return errorResponse("method not allowed", 405);
        }

        return false;
    };

    return { handle };
}

export type { MockContext, MockRequest, MockResponse, MockResult, Pose };
export { createMockApi, parsePose };
