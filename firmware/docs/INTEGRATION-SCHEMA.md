# Collector v1 Integration Contract

This firmware implements the **Collector Snapshot Protocol v1** (`schema_version: 1`) matching the collector protocol (`collector/PROTOCOL.md` in the full repository).

## Transport Requirements

- Method: `HTTPS GET` against the single explicitly configured profile URL (non-blocking worker task, 10s total transaction timeout covering DNS, TCP connect, TLS handshake/verify, HTTP write, and bounded HTTP read; exact accepted URL path without truncation).
- Status: `200 OK` (redirects prohibited).
- Headers:
  - `Content-Type: application/json` (optional `; charset=utf-8` or `us-ascii`)
  - Uncompressed body (`Content-Encoding` absent or `identity`, `Transfer-Encoding` absent or `identity`)
  - Bounded header line (<=512B), header count (<=48), and total header bytes (<=4096B); exact `Content-Length` verification when present.
- Payload cap: **<= 8192 bytes** single compact ASCII JSON object.

## Data Model, Freshness & UI Mapping

| Collector Field | Firmware Handling | UI Representation |
|---|---|---|
| `schema_version` (`1`) | Strict integer `== 1` required; others rejected (`HTTP_ERROR`). | Contract version check |
| `profile` (`local` \| `synthetic`) | `synthetic` is **labeled `DEMO/SYNTH` and excluded from live status and freshness checks**. | `SYNTH` vs `LOCAL` badge |
| `captured_at` (uint64 Unix UTC) | Source capture age (`SRC`) requires a trusted wall clock advancing with monotonic elapsed time; reports `UNK` if no trusted clock, `FUT+<skew>s` if future, never relabels repeated captures as fresh, and enforces a monotonic age floor across backwards clock resyncs for identical `captured_at`. Separate from successful fetch age (`GET`). | `SRC:<age\|UNK\|FUT>` & `GET:<age\|UNK>` |
| `host`, `uptime_s`, `boot_at` | Preserved with `null` vs `0` distinction (`NullableU64`); `null` renders `UNK`. | Header host label & uptime/boot |
| `cpu.busy_pct`, `load_1m..15m` | `busy_pct` drives animated CPU gauge; `null` renders `N/A` / `UNK` and marks host degraded. | Animated CPU bar (`N/A` if null) |
| `ram`, `root_disk` | 64-bit byte counts compute `% used`; `null` renders `N/A`. | Animated RAM & DISK bars (`N/A` if null) |
| `units[0..7]` | All registered units are paged/scrolled; separates **Team (registry)**, **Unit**, **Actual `systemd_active_state`** (`unknown` for `null`), `activations_observed`, and explicit **`latest_activation_at` (`ACT` on Unit Overview)**. Gauge `ACT` renders `N/A` / `UNK` when all unit states are unavailable or 0 units exist. | Radar blips, `ACT` gauge & Unit Registry pages |
| `units[i].tcp[0..3]` | All declared ports per unit are rendered (not only first), separating `listen` (`LST`/`OFF`/`UNK`) from `attribution` (`PID`/`UNK`). Never port-scanned by MCU. | `P1..P4: <port>=<LST\|OFF\|UNK>/<PID\|UNK>` |
| `temperatures` (optional) | `{cpu_c: number\|null, gpu_c: number\|null}` server temperatures. Demo/synthetic values are explicitly marked `SIM`; live values marked `MEAS`/`LOCAL`; `null`/absent renders `N/A`. Distinct from the local ESP32-S3 `MCU DIE` internal sensor (`MEAS`, labeled `NOT AMBIENT`, or `N/A` if invalid/unsupported). | Dedicated CPU / GPU / MCU DIE views (`P4..P6`) & USB status |
| `teams` (optional, max 8) | `[{name, port_first, port_last, observed_tcp:[[first,last],...], tcp_visibility:'complete'\|'partial'\|'unknown'}]`. Assigned blocks capped at <=100 ports (`1..65535`); observed ranges validated inside `[port_first, port_last]` and represent observed local TCP listeners in the assigned block (not proven ownership). | Dedicated manual `TEAMS` page (`P3`, 8?16 label cells and 10?17 range cells) stepped with `BtnB` |

## TCP visibility and team names

- An empty observed list displays `NONE` with complete visibility and `UNKNOWN` with partial or unknown visibility. With partial visibility, the status of unlisted ports remains unknown.
- The Teams page displays up to 48 name characters across two 24-character lines. The LCD bitmap glyphs cover printable ASCII.

## Bundled Schemas & Sample Fixtures

- JSON Schema: [telemetry.v1.schema.json](../schema/telemetry.v1.schema.json)
- Mixed Sample: [telemetry.v1.sample.json](../schema/telemetry.v1.sample.json)
- Unavailable Sample: [telemetry.v1.unavailable.sample.json](../schema/telemetry.v1.unavailable.sample.json)
- Teams & Temperatures Sample: [telemetry.v1.teams_temps.sample.json](../schema/telemetry.v1.teams_temps.sample.json)
