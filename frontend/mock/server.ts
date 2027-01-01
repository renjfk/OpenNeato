// Mock API server for Neato web UI development.
// Runs as a Vite plugin and delegates route behavior to shared-api.ts so the
// Cloudflare demo Worker and local dev server stay aligned.

import { execSync } from "node:child_process";
import { createHash } from "node:crypto";
import { readdirSync, readFileSync } from "node:fs";
import type { IncomingMessage, ServerResponse } from "node:http";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import type { Logger, Plugin } from "vite";
import type { LidarScan } from "../src/types.generated.ts";
import lidarScan1 from "./lidar-scan1.json" with { type: "json" };
import lidarScan2 from "./lidar-scan2.json" with { type: "json" };
import lidarScan3 from "./lidar-scan3.json" with { type: "json" };
import lidarScan4 from "./lidar-scan4.json" with { type: "json" };
import lidarScan5 from "./lidar-scan5.json" with { type: "json" };
import lidarScan6 from "./lidar-scan6.json" with { type: "json" };
import { createMockApi, parsePose } from "./shared-api.ts";
import type { MockContext, MockRequest, MockResponse } from "./shared-api.ts";
import { createScenarioState, scenarioFromRequest } from "./shared-state.ts";
import { DEFAULT_MOCK_VERSION, mockVersionFromHash } from "./shared-version.ts";

const __dirname = dirname(fileURLToPath(import.meta.url));
const mockSourceFiles = new Set([join(__dirname, "shared-api.ts"), join(__dirname, "shared-state.ts")]);

const rand = (min: number, max: number) => Math.floor(Math.random() * (max - min + 1)) + min;

const getVersion = () => {
    try {
        const hash = execSync("git rev-parse --short=7 HEAD", { encoding: "utf8" }).trim();
        return mockVersionFromHash(hash);
    } catch {
        return DEFAULT_MOCK_VERSION;
    }
};

const sendResponse = (res: ServerResponse, response: MockResponse) => {
    const headers: Record<string, string | number> = { ...response.headers };
    if (!headers["Content-Length"]) {
        headers["Content-Length"] = Buffer.byteLength(response.body);
    }
    res.writeHead(response.status, headers);
    res.end(response.body);
};

// Request logging - captures original writeHead to log via Vite's logger.
let viteLogger: Logger | null = null;

const logRequest = (req: IncomingMessage, res: ServerResponse) => {
    const logger = viteLogger;
    if (!logger) return;
    const start = Date.now();
    // "finish" fires once the response is sent; destroyed (offline scenario) requests never log, as before.
    res.on("finish", () => {
        const status = res.statusCode;
        const msg = `${req.method} ${req.url} \x1b[90m${status} ${Date.now() - start}ms\x1b[0m`;
        if (status >= 500) logger.error(msg, { timestamp: true });
        else if (status >= 400) logger.warn(msg, { timestamp: true });
        else logger.info(msg, { timestamp: true });
    });
};

const readBodyBytes = (req: IncomingMessage) =>
    new Promise<Buffer>((resolve) => {
        const chunks: Buffer[] = [];
        req.on("data", (chunk: Buffer) => chunks.push(chunk));
        req.on("end", () => resolve(Buffer.concat(chunks)));
    });

const createRequestAdapter = (req: IncomingMessage, parsed: URL): MockRequest => {
    let cachedBody: Buffer | null = null;
    const bytes = async () => {
        cachedBody ??= await readBodyBytes(req);
        return cachedBody;
    };
    return {
        method: req.method ?? "GET",
        path: parsed.pathname,
        query: Object.fromEntries(parsed.searchParams),
        bytes,
        text: async () => (await bytes()).toString("utf8"),
    };
};

// Select scenarios with ?scenario=err|fa. The page stores it in a cookie so
// subsequent SPA API calls keep using the selected mock state.
let initializedScenario: string | null = null;
let bootTime = Date.now();

// Typed JSON imports: tsc checks every fixture against the LidarScan schema from openapi.yaml.
const lidarScans: LidarScan[] = [lidarScan1, lidarScan2, lidarScan3, lidarScan4, lidarScan5, lidarScan6];
let lidarScanIndex = 0;

const getLidarScan = () => {
    const scan = lidarScans[lidarScanIndex];
    lidarScanIndex = (lidarScanIndex + 1) % lidarScans.length;
    return scan;
};

const loadHistorySessions = () => {
    const sessions = new Map<string, string[]>();

    for (const f of readdirSync(__dirname)
        .filter((n) => n.startsWith("mapdata-") && n.endsWith(".jsonl"))
        .sort()) {
        const lines = readFileSync(join(__dirname, f), "utf8")
            .trim()
            .split("\n")
            .filter((line) => line.length > 0);
        sessions.set(f, lines);
    }

    return sessions;
};

const context: MockContext = {
    ...createScenarioState("ok"),
    historySessions: loadHistorySessions(),
    rand,
    getVersion,
    getLidarScan,
    getBootTime: () => bootTime,
    reboot: () => {
        setTimeout(() => {
            bootTime = Date.now();
        }, 2000);
    },
    shutdown: () => setTimeout(() => process.exit(0), 500),
    md5Hex: (bytes: Uint8Array) => createHash("md5").update(Buffer.from(bytes)).digest("hex"),
};

const initScenario = (scenario: string) => {
    if (scenario === initializedScenario) return;
    const scenarioState = createScenarioState(scenario);
    context.state = scenarioState.state;
    context.faults = scenarioState.faults;
    context.historySessions = loadHistorySessions();
    bootTime = Date.now();
    initializedScenario = scenario;
};

initScenario("ok");

const recordingFile = [...context.historySessions.entries()].find(
    ([, lines]) => !lines.some((line) => line.includes('"type":"summary"')),
);

if (recordingFile) {
    const [recordingName, recordingLines] = recordingFile;
    const lastPose = [...recordingLines].reverse().find((line) => line.includes('"x":'));
    const pos = parsePose(lastPose) ?? { x: 0, y: 0, t: 0, ts: 7244 };
    let simX = pos.x;
    let simY = pos.y;
    let simT = pos.t;
    let simTs = pos.ts;

    setInterval(() => {
        simT += (Math.random() - 0.5) * 30;
        if (simT < 0) simT += 360;
        if (simT >= 360) simT -= 360;
        const rad = (simT * Math.PI) / 180;
        const step = 0.08 + Math.random() * 0.12;
        simX += Math.cos(rad) * step;
        simY -= Math.sin(rad) * step;
        simTs += 2.0 + Math.random() * 0.3;
        const lines = context.historySessions.get(recordingName);
        if (!lines) return;
        if (lines.length > 1) lines.splice(1, 1);
        lines.push(`{"x":${simX.toFixed(3)},"y":${simY.toFixed(3)},"t":${simT.toFixed(1)},"ts":${simTs.toFixed(1)}}`);
    }, 2000);
}

const api = createMockApi(context);

const handleRequest = async (req: IncomingMessage, res: ServerResponse): Promise<boolean> => {
    const parsed = new URL(req.url ?? "/", "http://localhost");
    initScenario(scenarioFromRequest(parsed.searchParams, req.headers.cookie));
    const response = await api.handle(createRequestAdapter(req, parsed));
    if (response === false) return false;
    if ("offline" in response) {
        req.destroy();
        return true;
    }
    sendResponse(res, response);
    return true;
};

function mockApiPlugin(): Plugin {
    return {
        name: "mock-api",
        configureServer(server) {
            viteLogger = server.config.logger;
            server.watcher.on("change", (file: string) => {
                if (!mockSourceFiles.has(file)) return;
                viteLogger?.info(`mock source changed, restarting dev server: ${file}`, { timestamp: true });
                void server.restart();
            });
            server.middlewares.use(async (req, res, next) => {
                const url = req.url ?? "";
                if (!url.startsWith("/api") && !url.startsWith("/repos")) return next();

                logRequest(req, res);
                await new Promise<void>((resolve) => setTimeout(resolve, rand(50, 200)));

                const handled = await handleRequest(req, res);
                if (!handled) next();
            });
        },
    };
}

export { mockApiPlugin };
