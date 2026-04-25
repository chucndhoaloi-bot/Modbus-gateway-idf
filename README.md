# Modbus RTU ↔ TCP/UDP Gateway (WT32-ETH01)

ESP-IDF project assembled from all 13 phases (0.0 → 1.1) of the
"Giáo trình Modbus RTU Gateway" course material.

## Hardware

* Board: **WT32-ETH01** (ESP32 + LAN8720 RMII Ethernet)
* RS-485 transceiver wired to UART2: GPIO4 (TX) / GPIO5 (RX)
* Ethernet PHY: address 1, MDC=GPIO23, MDIO=GPIO18,
  external 50 MHz clock on GPIO0

## Features

* Modbus TCP server on port 502 (configurable) — up to 4 concurrent clients
* Modbus UDP server on port 502 (configurable, optional)
* Modbus RTU master on RS-485 with retries, queueing, per-slave statistics
* NVS-backed configuration with serial console (115200 8N1)
* Embedded HTTP server with JSON API + web UI:
  status, config, statistics, diagnostics, OTA upload
* HTTP Basic Auth (default `admin` / `admin`, can be disabled)
* Task watchdog, health monitor (heap / stack), OTA + rollback

## Default configuration

| Field              | Value          |
| ------------------ | -------------- |
| DHCP               | enabled        |
| Static fallback IP | 192.168.1.50   |
| TCP / UDP port     | 502            |
| Baud rate          | 9600 8N1       |
| RTU response TO    | 1000 ms        |
| Inter-byte TO      | 5 ms           |
| Max retries        | 2              |
| Max TCP clients    | 4              |
| Queue depth        | 8              |
| Auth user/pass     | `admin`/`admin`|
| Watchdog           | 10 s           |

## Build & flash

Requires ESP-IDF v5.x.

```bash
idf.py set-target esp32
idf.py menuconfig          # optional, defaults are in sdkconfig.defaults
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

The partition table (`partitions.csv`) is OTA-capable with two 1.94 MB app
slots in 4 MB flash. First boot runs from `ota_0`.

## Source layout (Phase A — ESP-IDF components)

```
modbus_gateway/
├── CMakeLists.txt
├── partitions.csv
├── sdkconfig.defaults
├── main/
│   ├── CMakeLists.txt
│   └── main.c                          ─ entry point only
└── components/
    ├── gw_util/                        ─ helpers, log/hex
    ├── gw_config/                      ─ NVS persistence + serial console
    ├── net_eth/                        ─ LAN8720 RMII bring-up
    ├── rs485/                          ─ UART2 RS-485 driver
    ├── modbus_proto/                   ─ RTU + TCP framing, CRC, MBAP
    ├── modbus_gateway_core/            ─ RTU worker, queue, TCP/UDP listener
    ├── gw_diag/                        ─ per-slave stats, scan, error log
    ├── gw_health/                      ─ heap / stack monitor
    ├── gw_auth/                        ─ HTTP Basic Auth (mbedTLS base64)
    ├── gw_ota/                         ─ OTA POST handler + rollback
    └── gw_web/                         ─ HTTP server + JSON API + UI
        └── web/{index.html,style.css,app.js}
```

Each component has its own `CMakeLists.txt` declaring `REQUIRES` /
`PRIV_REQUIRES` / `INCLUDE_DIRS`, so dependency boundaries are explicit
and changes to one module don't ripple into unrelated ones.

## HTTP / JSON API

| Method | Path                  | Purpose                          |
| ------ | --------------------- | -------------------------------- |
| GET    | `/` (port 443, HTTPS) | Web UI                           |
| any    | `*` (port 80)         | 301 redirect to HTTPS            |
| GET    | `/api/status`         | Live system status               |
| GET    | `/api/config`         | Read configuration               |
| POST   | `/api/config`         | Update + persist configuration   |
| POST   | `/api/reboot`         | Reboot device                    |
| GET    | `/api/stats`          | Aggregate Modbus statistics      |
| POST   | `/api/stats/reset`    | Reset counters                   |
| GET    | `/api/diag/slaves`    | Per-slave statistics             |
| GET    | `/api/diag/errors`    | Recent errors                    |
| POST   | `/api/ota`            | Upload firmware binary           |
| GET    | `/api/ota/status`     | OTA progress                     |

All `/api/*` endpoints honor HTTP Basic Auth when `auth_enabled=true`.

## Production hardening — phase docs

| Phase | Doc                              | Status   |
| ----- | -------------------------------- | -------- |
| A     | (refactor only, no doc)          | merged   |
| B.1   | [docs/phase_B1_https.md](docs/phase_B1_https.md) | in review |
| B.2   | [docs/phase_B2_signed_ota.md](docs/phase_B2_signed_ota.md) | in review |
| B.3   | [docs/phase_B3_force_change_password.md](docs/phase_B3_force_change_password.md) | in review |
| B.4   | IP allowlist                     | upcoming |
| B.5   | Per-IP rate limit                | upcoming |
| B.6   | CSRF token                       | upcoming |
| C…G   | reliability / industrial / ops   | upcoming |

Each phase ships a markdown document under `docs/` explaining the
theory, data structures, and algorithms — modeled after the original
"Giáo trình Modbus RTU Gateway".

## Notes

* Code was joined from the giáo trình; minor gluing was applied to make
  signatures consistent across phases. No business logic was changed.
* No ESP-IDF toolchain was available in the assembly environment, so the
  project has been validated only by static review. Run `idf.py build`
  on your host to surface any final include-path / API-version issues.
* TLS cert in `components/gw_web/certs/` is for development only. For
  production deployment, regenerate with `bash regen.sh` (and ideally
  switch to runtime per-device generation — see upcoming Phase E doc).
