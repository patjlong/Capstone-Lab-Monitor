# Linux telemetry collector

An optional, on-demand snapshot for Professor Lough's lab monitor proof of concept. Use Python 3.9 or newer and its standard library. On Linux the collector reads `/proc`, the root filesystem counters, and the selected local systemd managers if available. It works as an ordinary user. A valid snapshot can contain unavailable values when the OS restricts visibility. Run in the intended host PID, network and mount namespaces. A container can see different processes, listeners, filesystem counters or systemd sockets.

## Try the synthetic profiles

From this directory, run either command on Linux, macOS or Windows with the local Python launcher. The sample mode only reads its bundled file and works without systemd or Linux telemetry access.

```sh
python3 collector.py --sample mixed
python3 collector.py --sample unavailable
```

`mixed` shows measurements, an attributed listener, unavailable attribution for a shared declared port and a port with no listener. `unavailable` exercises missing measurements and unknown listen state. [`PROTOCOL.md`](PROTOCOL.md) is the firmware contract. The sample files are ready to give to a JSON parser.

## Collect locally

Copy [`samples/registry.json`](samples/registry.json) to a private working directory as `registry.json`. Use operator-approved display labels and enter only units and port numbers in scope for this snapshot. Each unit entry uses its stable `id`, a `team` display label, a canonical `.service` name in `unit`, and a `tcp_ports` array of TCP declarations. Both tools accept the [same registry](../start-history/registry.example.json). Set the optional `manager` to `"user"` for services managed by the calling account, including SprintForge user services. Omit it or set `"system"` for system services. Run user-manager collection from the authorized service account itself. The collector uses its standard `/run/user/<UID>` runtime directory and leaves unit state, activation and TCP attribution unavailable when that manager cannot supply them. It only queries the selected scope. On a system without systemd, host metrics and the TCP table can still be read independently. Use an empty `units` array for host metrics only.

The UTF-8 registry must fit within 8192 bytes. It accepts up to eight units with four distinct ports each. IDs must be unique across the registry. A service name must be unique within each manager. Display labels start with an ASCII letter or digit and can then contain letters, digits, spaces, periods, underscores, or hyphens up to 32 characters. IDs start with a lowercase ASCII letter or digit, followed by lowercase letters, digits, underscores or hyphens up to 24 characters. Service names start with an ASCII letter or digit and use letters, digits, periods, underscores or hyphens. One nonempty `@instance` with those characters is allowed before `.service`. The complete service name may have up to 64 characters. Entries with the same port across different units are valid. Ports are integers from 1 to 65535. Each JSON key must occur once. The only optional key is the per-unit manager.

Run this from a private working directory with `collector.py` and your registry in it. Check the command's exit status before using the snapshot. This stages a complete file before updating a previous snapshot in the same directory.

```sh
umask 077
staged=$(mktemp ./snapshot.XXXXXXXX) || exit 1
if python3 collector.py --registry ./registry.json > "$staged"; then
    mv -- "$staged" ./snapshot.json
else
    printf 'Capture failed. Inspect the exit error and staged path %s\n' "$staged" >&2
    exit 1
fi
```

One invocation produces one JSON line. Missing measurements appear as `null` or `unknown` on successful captures. Invalid input exits with an error on stderr and leaves stdout empty. Registry entries cannot supply commands or environment variables. The collector uses the installed `systemctl` at `/usr/bin/systemctl` or `/bin/systemctl` with fixed `show` arguments and a one-second timeout per configured unit. The selected service properties support unit state, the latest retained activation and optional socket attribution. Team and port declarations describe assignments. Attribution only confirms matching socket descriptors in the selected unit's main process. The collector emits display labels and declared names from the registry. It does not emit account names, PIDs, socket addresses, command lines, credentials, or journal content.

## Make a snapshot available over existing HTTPS

If you choose to make a snapshot available, review the complete generated JSON and confirm the exact destination URL and audience under the endpoint's existing access rules. Recheck if the file or destination changes. The team labels, service names and declared ports are visible in the file, including for services with unavailable observations. Put the reviewed bytes at a single static path, for example `/snapshot.json`, using the endpoint's existing authorized publication method. If updating a file on the server, stage it with the endpoint's existing permissions on the same filesystem and use an atomic replacement so clients see a complete snapshot. Serve only the intended snapshot file. Verify the endpoint returns the matching complete body under the intended access rules, as `application/json` over HTTPS. Configure the reader with that exact URL. Refreshes are separate, operator-initiated captures. The firmware can use `captured_at` to show snapshot age.

## Offline verification

```sh
python3 -B -m unittest discover -s tests -v
```

The fixtures under [`tests/fixtures/`](tests/fixtures/) are invented `/proc` and `systemctl show` inputs. The suite replaces the clock, filesystem counters, local systemd command and process descriptor access where collection is exercised. It includes established versus listening TCP sockets, repeated port declarations, missing IPv6 visibility, cgroup checks, same-name unit isolation across managers, unavailable user-manager behavior, retained activation coverage, malformed registry rejection and byte comparisons against both sample profiles. Running the suite does not query hosts or require a running systemd manager.
