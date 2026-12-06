# StickS3 live field test

Use the instructor-authorized non-root Ubuntu account with Python 3.10 or newer. Review the private team-range registry, this helper and the matching repository collector before starting. Confirm the host namespace, exact HTTPS URL, bind IPv4 and TCP port, certificate, and who may hold the bearer. Live mode accepts a registry with a host label and a `teams` list, with no service units. Keep all class values and the TLS key private.

## Start live capture

From the trusted checkout, enter the paths and values approved by the instructor. Use the approved certificate and key. The certificate's IP SAN must match the bind IPv4 used in the URL. Use port 1024 through 65535. Compute the hashes from the same collector and registry you just reviewed.

```bash
read -r -p 'Reviewed private registry path: ' registry
read -r -p 'Approved bind IPv4: ' bind
read -r -p 'Approved TCP port: ' port
read -r -p 'Approved certificate PEM path: ' cert
read -r -p 'Approved key PEM path: ' key
registry_sha=$(sha256sum < "$registry" | cut -d ' ' -f1)
collector_sha=$(sha256sum < collector/collector.py | cut -d ' ' -f1)
python3 -B field-test/serve_snapshot.py --registry "$registry" \
  --registry-sha256 "$registry_sha" --collector-sha256 "$collector_sha" \
  --interval 5 --bind "$bind" --port "$port" --cert "$cert" --key "$key"
```

Enter the approved random bearer once at the hidden prompt, or inject it privately via `LOUGHLAB_SNAPSHOT_TOKEN`. It must be 24 to 128 letters, digits, underscores or hyphens. Keep it out of URLs, shell arguments, and output. The only data route is `GET https://<bind>:<port>/snapshot.json`, with the exact IPv4 and port in the HTTP Host header. Every bearer holder is in the authorized audience. Press **Ctrl+C** to stop.

The first capture starts immediately. Each attempt waits 5 to 3600 seconds after completion before the next capture starts. The default is 30 seconds. Authenticated requests reuse the same v1 bytes within an interval. The helper checks the pinned inputs and validates the complete body against the v1 field and team allowlists before sending. A source change, invalid capture, or unavailable capture returns an empty HTTP 503. A failed capture does not advance the timestamp or reissue the old body. Review and restart with fresh pins to adopt a change. Server output contains no request details or snapshot values.

## See the first live result

From a second authorized terminal, use the approved public CA PEM (or the public leaf PEM for an approved self-signed certificate). Keep the result on the private terminal. The subshell prompts for the same bearer once, shows the HTTP result, and fetches twice for the five-second interval above.

```bash
(
  set -o pipefail
  read -r -p 'Approved HTTPS URL: ' url
  read -r -p 'Approved public CA or self-signed leaf PEM: ' ca
  read -rs -p 'Bearer: ' bearer; printf '\n' >&2
  fetch() {
    printf 'Authorization: Bearer %s\n' "$bearer" |
      curl -q --proto '=https' --noproxy '*' --cacert "$ca" -fsS --max-time 8 \
        --header @- --write-out '%{stderr}HTTP %{http_code}\n' "$url" |
      python3 -m json.tool
  }
  fetch && sleep 7 && fetch
)
```

Verify HTTP 200, the expected host and team ranges, and two increasing `captured_at` values close to the current Unix time. `observed_tcp` comes from local Linux LISTEN tables and represents inclusive port runs. `tcp_visibility` describes table coverage. Use these values as local listener observations. `temperatures.cpu_c` and `temperatures.gpu_c` are Celsius, with `null` for unavailable readings. `cpu.busy_pct` is host CPU utilization.

## Verify both StickS3 profiles

Use the [Serial HUD](../firmware/README.md) at 115200 baud with LF endings. Check `vault status` and `profile list` privately. Unlock a configured vault or use RAM-only provisioning. Disable local echo and capture before entering passwords and the bearer. For a self-signed leaf, derive the pin from the approved public leaf using `openssl x509 -in "$cert" -noout -fingerprint -sha256 | cut -d= -f2 | tr -d ':'`.

```text
profile set-ssid 0 <SSID>
profile set-psk 0 <WPA2-PSK>
profile set-url 0 https://<APPROVED-IPV4>:<APPROVED-PORT>/snapshot.json
profile set-sha256 0 <VERIFIED-LEAF-SHA256>
profile set-token 0 <BEARER>
profile use 0
sync
```

For CA trust, use `profile set-ca 0` with the approved root PEM per the [trust guide](../firmware/docs/SECURITY-AND-PROFILES.md). Use matching trust material when repurposing a slot. Repeat with slot `1` for the second approved WLAN. On each WLAN, verify the expected SSID and successful HTTPS fetch, then sync again after the interval to check that the source timestamp advances. In the HUD, `GET` is receipt age and `SRC` is capture age. If the build omits team ports or temperatures, inspect the authenticated JSON in the private terminal. Run `demo` when finished.

## Serve a reviewed static snapshot

For static rehearsal or a single reviewed capture, start the same helper with `--snapshot "$snapshot" --sha256 "$digest"` in place of the registry, collector hash and interval arguments. Capture to a private file, inspect the full body, confirm its destination and audience, and pin the exact bytes with `sha256sum < "$snapshot"`. HTTP 503 indicates missing or changed bytes. Compare the full authenticated response to the reviewed file. To rehearse with synthetic data, use `collector/samples/teams.json` or the StickS3's `demo` command.

## Run offline tests

From the checkout as a non-root Linux user with OpenSSL, run:

```bash
python3 -B -m unittest discover -s field-test -v
```

The integration tests use a temporary loopback certificate, bearer, and a local listener in a synthetic team's assigned range. They check full TLS responses through listener open and close under one server process, increasing timestamps, byte reuse, denials, pin failures, and static byte identity.
