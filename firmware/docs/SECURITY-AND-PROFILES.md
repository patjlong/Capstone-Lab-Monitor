# Security Architecture & Lab Profiles

## Two-Profile Provisioning (`Lab A` / `Lab B`)

Two shared-password (WPA2-PSK) lab profile slots are provided without any pre-seeded SSIDs, URLs, or secrets:

| Profile Index | Label | Default SSID | Auth Mode | Source Credentials |
|---|---|---|---|---|
| `0` | `Lab A` | `(unset)` — set via `profile set-ssid 0 <SSID>` | WPA2-PSK (Shared Password) | **None in source** |
| `1` | `Lab B` | `(unset)` — set via `profile set-ssid 1 <SSID>` | WPA2-PSK (Shared Password) | **None in source** |

### Enterprise Wi-Fi (802.1X / PEAP / EAP-TLS) Limits

- Enterprise 802.1X authentication is **explicitly unsupported** in these shared-password profiles (`AUTH_ENTERPRISE_UNSUPPORTED`).
- Institutional 802.1X requires per-identity EAP credentials, RADIUS CA validation, and institutional network onboarding outside this standalone device.
- Attempting to use an enterprise profile produces an explicit diagnostic error (`Enterprise 802.1X unsupported without EAP certs`) and keeps the device safely in error / `OFFLINE_DEMO` state.

## Credential Vault, Passphrase Requirement & RAM-Only Mode

1. **Zero embedded secrets or classroom SSIDs:** No Wi-Fi SSIDs, PSKs, API tokens, or private keys exist in source code or staged firmware binaries.
2. **No MAC-derived NVS encryption:** Device MAC addresses are public/readable and are **never** used alone to protect persisted secrets in NVS.
3. **Passphrase required before persistent NVS provisioning:**
   - Persistent secret sealing in NVS (`llm_vault`) requires establishing a strong user-supplied passphrase first (`vault set-pin <passphrase>`, 12..63 printable ASCII chars without spaces, >=4 distinct chars).
   - Once established, secrets (`psk`, `tok`) are sealed in NVS using **AES-256-GCM** with a **PBKDF2-HMAC-SHA256** (10,000 iterations) key derived from the user passphrase and a hardware-RNG 16-byte salt (`salt(16B) || iv(12B) || tag(16B) || ciphertext`).
   - Successful passphrase setup (`vault set-pin`) promotes RAM-only secrets into encrypted NVS. Successful rotation (`vault change-pin <old> <new>`) reseals stored secrets and leaves profile metadata in place.
   - `vault set-pin` and `vault change-pin` stage verifier + re-encrypted secret blobs into an inactive NVS vault slot (`hdr_0`/`hdr_1` and slot-scoped keys), verify every NVS write return code, and commit atomically via a single `active_slot` key write. Host tests inject failures in staged writes and in the active-slot write. Power-loss recovery on hardware remains unverified.
   - On reboot with a passphrase set, `CredVault` boots locked (`OFFLINE_DEMO`) until `vault unlock <passphrase>` is entered.
   - **Trusted-device mode (opt-in):** `vault trust-device CONFIRM [current-passphrase]` re-keys the vault with a 40-character hardware-RNG passphrase and stores that passphrase in this stick's NVS (`auto_pin`). The vault then unlocks itself at boot, so a stick with a saved live profile reconnects and resumes live sync after power loss with no USB session. Trade-off: anyone holding the physical stick can recover its Wi-Fi PSK and bearer token, so use it only for a monitor that stays in a controlled room. Re-running the command rotates the passphrase. `vault untrust-device` removes `auto_pin` (the vault then boots LOCKED with a passphrase nobody knows, so recover with `vault factory-reset CONFIRM` and re-provision); `vault wipe CONFIRM` and `vault factory-reset CONFIRM` also remove it. `vault status` reports `Trusted device: YES/NO`.
4. **RAM-Only Mode (When No Passphrase Is Set):**
   - If `profile set-psk` or `profile set-token` is run before a passphrase is set, credentials are held in **RAM ONLY** for the current power session (`RAM-ONLY`), are never written to NVS flash, and are cleared on reboot, `vault lock`, or `vault wipe CONFIRM`.
5. **ESP-IDF Wi-Fi NVS Disabled:** `WiFi.persistent(false)` is called unconditionally before `WiFi.begin(...)` to select RAM-backed Wi-Fi settings.
6. **Credential command redaction and buffer scrubbing:**
   - Interactive ANSI HUD redraws redact secret-bearing commands (`[REDACTED]`), command buffers are scrubbed immediately with `secure_zero(...)`, and `profile list` reports only `SEALED(NVS)`, `RAM-ONLY`, or `UNSET`. Use a terminal with local echo and capture disabled when entering credentials.

## Bounded Async HTTPS GET & Action Boundaries

- **Single Explicit Endpoint per Profile:** `validate_https_endpoint()` and `split_https_url()` share the same URL parser and buffer limits (`<= 255`-char URL, `<= 128`-char hostname, `256`-byte path buffer, port `1..65535`), enforce `https://` only, reject embedded `user:pass@`, fragments (`#`), backslashes, whitespace, and wildcards (`*`), and reject any path or request truncation.
- **Strict TLS Verification Before Auth Transmission:**
  - Profiles require either a stored **Root CA PEM** (`mbedtls_ssl_conf_authmode(MBEDTLS_SSL_VERIFY_REQUIRED)`) or a pinned **64-hex SHA-256 peer certificate fingerprint** (or both).
  - Certificate verification completes **before any HTTP request line or `Authorization: Bearer` header is sent**.
- **Bounded Non-Blocking Worker & Framing Checks:**
  - Runs on a single persistent FreeRTOS task (`llm_net_fetch`, 24 KiB stack) outside the UI loop, with large request/result/body/parser buffers kept off the stack in owned heap/persistent storage and monotonic request-generation tracking so stale/cross-profile late results are discarded.
  - Executes a single bounded polling state machine (`DNS -> TCP -> TLS handshake -> TLS verify -> HTTP write -> HTTP read`) sharing one 10s total transaction deadline: non-blocking lwIP async DNS (`tcpip_callback` + `dns_gethostbyname_addrtype` with 8 static slots), non-blocking `lwip_socket`/`select`, and non-blocking `mbedtls` I/O in <=20 ms poll slices.
  - The lifecycle checks deadlines and cancellation between poll slices and releases the socket and TLS context on exit. A pending DNS lookup can finish asynchronously in one of eight reserved slots. Each poll wait is at most 20 ms. Device timing still depends on task scheduling and the execution time of an individual transport step.
  - Enforces 512B header line / 48-line / 4096B header caps, no redirects (`3xx` / `Location:` rejected), no duplicate framing headers, no chunked `Transfer-Encoding`, no compressed `Content-Encoding`, exact `Content-Length` match, and 8192B maximum payload.
- **Offline Stack Diagnostic:** `diag stack` exercises the actual `llm_net_fetch` worker task parsing a bundled synthetic max-capacity snapshot (8 units x 4 ports) offline and reports stack high-water mark (bytes) over USB without any network or lab calls.
- **Read-Only / No Port Scanning:** Never probes declared unit TCP ports or sends mutating host requests; `sim reboot` and `sim config` are strictly local animations.

## Serial output and public fixtures

- Provisioned devices display the active SSID, collector host and device IP in the serial HUD. The `profile list` and activation commands also print profile metadata, including the configured URL or SSID. Use the bearer-token field for authentication. Keep secrets out of URLs and redact identifying metadata before sharing provisioning logs.
- [The host test](../test/test_monitor_state.cpp#L282) supplies an invented SSID, collector URL, repeated hex fingerprint, and dummy PSK, token and passphrases to mock NVS and serial redaction tests. [The schema ID](../schema/telemetry.v1.schema.json#L3) is a schema identifier. These literals describe test data or metadata, and the host shims and tests are outside the PlatformIO firmware source directory.
- The private-data strings in the [staging verifier](../scripts/verify_staging.py#L17) and [Python tests](../tests/test_schema_and_staging.py#L24) are detection patterns. Review any other match in context before publishing.
