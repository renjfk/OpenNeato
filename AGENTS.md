# AGENTS.md — OpenNeato

Guidelines for AI agents working in this repository. Keep this file concise —
only document constraints and rules an agent would get wrong without being told.
Implementation details belong in code comments, not here.

## Project Overview

**OpenNeato** is an open-source replacement for Neato's discontinued cloud and
mobile app. An ESP32-C3 bridge communicates with Botvac robots (D3-D7) over UART
and exposes a local web UI over WiFi — no cloud, no app, no account required.

**Standalone system** — no Home Assistant, no cloud, no external dependencies.

Robot serial protocol reference (commands, response formats, error codes, state
machines) is in [`docs/neato-serial-protocol.md`](docs/neato-serial-protocol.md).

## Architecture

Three top-level components: `firmware/` (ESP32 C/C++), `frontend/` (Preact SPA),
`flash/` (Go CLI), plus `workers/update/` (Cloudflare Worker serving the signed
release feed). `platformio.ini` at root.

- Firmware: non-blocking `loop()`, managers wired via dependency injection in `main.cpp`
- Frontend: hash-based routing, polling hooks, dark/light theme, mobile-first, embedded in firmware via PROGMEM
- Flash tool: Go CLI, cross-compiled via GoReleaser, uses esptool subprocess
- Mock server: `frontend/mock/server.js` Vite plugin, `SCENARIO` constant for state switching. Reset to `"ok"` before
  committing.
- Build pipeline: `npm run build` -> lint -> `jscpd` duplicate check -> `openapi-typescript` regenerates `src/types.generated.ts` from
  `frontend/api/openapi.yaml` -> `check_api_paths.js` enforces firmware↔spec route parity -> tsc -> vite ->
  `embed_frontend.js` generates `web_assets.h`. `frontend/api/openapi.yaml` ships as a release asset.

### Data Logging

Logging is controlled by `logLevel` in settings (0=off, 1=info, 2=debug). Default
is **off** - nothing written to SPIFFS. Both info and debug auto-revert to off
after a timeout (1 hour / 10 minutes) to prevent forgotten logging from degrading
serial performance. When remote syslog is enabled (`syslogEnabled`), logs are sent
over UDP (port 514, BSD syslog format) instead of flash, and the auto-expire timer
is disabled.

All significant events must be logged via `DataLogger` (injected by reference).
`logEvent` is private — use typed public helpers (`logRequest`, `logWifi`, `logOta`,
`logNtp`, `logGenericEvent`, `logNotification`). When adding a new manager that
needs logging, add a new typed helper following the existing pattern. Log both
success and failure outcomes. At info level, only failures and state transitions
are logged; at debug level, all serial commands including raw responses are included.

### Firmware Updates

Two install paths share one flasher, and both must keep working:

- **Manual upload** (`POST /api/firmware/update?hash=<md5>`, no token) for custom
  builds, offline installs and recovery. Never gate this behind signing.
- **Signed release** (`?token=<token>`) used by the web UI and by automatic
  updates. The token binds board, version, size and SHA-256 and is verified with
  ECDSA P-256 against keys compiled into the firmware, because the device has no
  TLS stack and fetches over plain HTTP.

Invariants: release builds regenerate `firmware/src/ota_public_keys.h` from the
`OTA_SIGNING_KEY` secret (the committed key is a development key, marked
non-release); `BOARD_ID` must match the release artifact name; prereleases are
never installed automatically; automatic installs only run while the robot is
docked and idle. The signing key must only ever be handled by jobs checked out
from the default branch — never by jobs that build a PR or branch ref.
Details: [`docs/firmware-signing.md`](docs/firmware-signing.md).

### API Documentation

`frontend/api/openapi.yaml` is the single source of truth for the HTTP API.
When adding/changing a route, edit it alongside `web_server.cpp` (the build
fails if paths drift). Frontend types are generated from it; frontend-only
types live in `frontend/src/types.ts`.

### Filesystem and Flash Wear

SPIFFS (not LittleFS). Buffer writes in RAM, never write to flash in a loop.
NVS writes are user-triggered only (settings save, WiFi provisioning).

## Build Commands

### Firmware

```bash
pio run -e c3-debug                        # Build
pio run -e c3-debug -t upload              # Upload via USB
pio run -e c3-debug -t upload -t monitor   # Upload + serial monitor
pio run -e c3-release                      # Release build (no serial logging)
./scripts/check_format.py                  # clang-format check (--fix to auto-fix)
pio check -e c3-debug                      # Static analysis (clang-tidy)
```

Verify firmware changes: `pio run -e c3-debug` + `./scripts/check_format.py` +
`pio check -e c3-debug` with zero defects. Also run `pio run -e c6-debug`, which
builds against Arduino core 3.x (see Hardware).

Verify frontend changes: `npm run check` + `npm run build` in `frontend/`.

Verify flash tool changes: `golangci-lint run ./...` + `go build` in `flash/`.

Verify update host changes: `npm test` in `workers/update/`.

Verify signing script changes: `./scripts/ota_sign.py sign ... --print` then
`./scripts/ota_sign.py verify ...` with a throwaway key under `openssl`.

Verify GitHub Actions workflow changes: install `actionlint` if missing, then run
`actionlint` from the repository root.

### Frontend

```bash
cd frontend
npm run dev          # Vite dev server with mock API
npm run build        # Lint + duplicate check + type check + build + embed into firmware header
npm run check        # Oxfmt/Oxlint and i18n checks
npm run dupes        # Duplicate code check via jscpd
npm run fix          # Auto-fix safe issues
```

### Flash tool

```bash
cd flash
go build -o openneato-flash .    # Build
golangci-lint run ./...          # Lint
```

## Zero-Dependency Policy

The ESP32-C3 has 320KB RAM and 1600KB per OTA slot — every kilobyte counts.

**Firmware:** No external libraries beyond what's in `platformio.ini`. No JSON
libraries (use `json_fields.h/cpp`), no HTTP client/MQTT/WebSocket.

**Frontend:** No npm runtime dependencies beyond Preact. No state management,
CSS frameworks, routing, or HTTP wrapper libraries.

## Code Style

### Firmware

- `snake_case` files, PascalCase classes, camelCase methods, UPPER_SNAKE macros
- 4-space indent, K&R braces, 120-col (`.clang-format`)
- Arduino `String`, `//` comments only, `#ifndef` guards
- No exceptions — return-value error handling, early returns

### Frontend

- 4-space indent, double quotes, semicolons, 120-col (Oxfmt)
- Named `interface`/`type` only, never inline object type literals
- Reuse existing CSS utilities and component classes before adding new ones.
  When two rules share a body, consolidate via a shared selector list, a
  shared class, or a CSS custom property.

## Hardware

- **Board**: ESP32-C3-DevKitM-1 (RISC-V, 160MHz, 320KB RAM, 4MB flash)
- **Flash layout**: Dual OTA slots (1600KB each), 768KB SPIFFS, 20KB NVS
- **ESP32-C6**: Builds on `espressif32 @ 8.0.0` (Arduino core 3.x / ESP-IDF 5), all
  other boards on 7.0.1 (Arduino core 2.x / ESP-IDF 4.4). Firmware must compile on both;
  guard API differences with `ESP_IDF_VERSION_MAJOR`. C6 uses `firmware/partition_c6.csv`
  (1728KB OTA slots, 512KB SPIFFS) because Arduino core 3.x images are ~200KB larger.
  Check real image size with `firmware.bin`, not the PlatformIO "Flash:" figure, which omits ~85KB.
- **NVS**: Single `"neato"` namespace, opened once, passed by reference
- **Reset**: GPIO9, hold 5s for factory reset
