# Linux telemetry collector

An optional, on-demand snapshot for the lab monitor proof of concept. Use Python 3.9 or newer and its standard library. On Linux the collector reads `/proc`, root filesystem counters, supported temperature sensors, and selected local systemd managers if available. It works as an ordinary user. A valid snapshot can contain unavailable values when the OS restricts visibility. Run in the intended host PID, network and mount namespaces. A container can see different processes, listeners, filesystem counters or systemd sockets.

## Try the synthetic profiles

From this directory, run either command on Linux, macOS or Windows with the local Python launcher. The sample mode only reads its bundled file and works without systemd or Linux telemetry access.

```sh
python3 collector.py --sample mixed
python3 collector.py --sample unavailable
python3 collector.py --sample teams
```

`mixed` shows measurements, an attributed listener, unavailable attribution for a shared declared port and a port with no listener. `unavailable` exercises missing measurements and unknown listen state. `teams` shows six 100-port assignments with GPU use and logged-in accounts per team, a dense run, sparse runs and empty assignments whose unobserved slots are unknown because one TCP family was unavailable. [`PROTOCOL.md`](PROTOCOL.md) defines the snapshot contract.

## Collect locally

Copy [`samples/registry.json`](samples/registry.json) to a private working directory as `registry.json`. Use operator-approved display labels and enter only units and port numbers in scope for this snapshot. Each unit entry uses its stable `id`, a `team` display label, a canonical `.service` name in `unit`, and a `tcp_ports` array of TCP declarations. Both tools accept the [same registry](../start-history/registry.example.json). Set the optional `manager` to `"user"` for services managed by the calling account, including SprintForge user services. Omit it or set `"system"` for system services. Run user-manager collection from the authorized service account itself. The collector uses its standard `/run/user/<UID>` runtime directory and leaves unit state, activation and TCP attribution unavailable when that manager cannot supply them. It only queries the selected scope. On a system without systemd, host metrics and the TCP table can still be read independently. Use an empty `units` array for host metrics only.

The UTF-8 registry must fit within 8192 bytes. It accepts up to eight units with four distinct ports each. IDs must be unique across the registry. A service name must be unique within each manager. Display labels start with an ASCII letter or digit and can then contain letters, digits, spaces, periods, underscores, or hyphens up to 32 characters. IDs start with a lowercase ASCII letter or digit, followed by lowercase letters, digits, underscores or hyphens up to 24 characters. Service names start with an ASCII letter or digit and use letters, digits, periods, underscores or hyphens. One nonempty `@instance` with those characters is allowed before `.service`. The complete service name may have up to 64 characters. Entries with the same port across different units are valid. Ports are integers from 1 to 65535. Each JSON key must occur once.

The optional `teams` registry field accepts up to eight entries with `name`, `port_first` and `port_last`. Names must be unique and follow the display label rules. Ranges are inclusive, nonoverlapping and at most 100 ports each. See the [six-team ranges-only registry](samples/teams-registry.json). With `teams` present, omit `units` or pass `"units": []` if there are no systemd services to monitor. The sampler accepts the same registry. Start history uses only units and produces an empty manager map when there are none.

To follow who is using the server and its GPU, add `"accounts"` to a team: up to four Linux usernames, each listed by only one team, for example `{"name": "Team Alpha", "port_first": 8100, "port_last": 8199, "accounts": ["alpha1", "alpha2"]}`. The snapshot then reports how many of those accounts have a login session, which ones, how many GPU compute processes they own and how much GPU memory those use. With an NVIDIA driver installed, it also reports each GPU's load, memory, power, temperature and fan speed. See [GPU object](PROTOCOL.md#gpu-object) and [team activity fields](PROTOCOL.md#team-activity-fields). Get the instructor's approval before listing accounts, and list only the capstone accounts in scope.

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

One invocation produces one JSON line. Missing measurements appear as `null` or `unknown` on successful captures. Invalid input exits with an error on stderr and leaves stdout empty. Registry entries cannot supply commands or environment variables. The collector uses the installed `systemctl` at `/usr/bin/systemctl` or `/bin/systemctl` with fixed `show` arguments and a one-second timeout per configured unit. The selected service properties support unit state, the latest retained activation and optional socket attribution. Team and port declarations describe assignments. Attribution only confirms matching socket descriptors in the selected unit's main process. The collector emits display labels and declared names from the registry. It emits a username only when that account is listed in the registry and currently has a login session. It does not emit other account names, PIDs, socket addresses, remote login hosts, command lines, credentials, or journal content. It runs `nvidia-smi` only from `/usr/bin`, `/bin` or the WSL driver path, with fixed queries and time and size bounds.

Team ranges work with Compose or user and system services wherever their sockets appear in the collector's local TCP tables. The collector never contacts the apps or Docker, and it reports no published mappings. A NAT-published Compose port may work with no observable host listener. Read `tcp_visibility` before interpreting gaps in `observed_tcp`.

Temperature collection reads Linux sysfs under `/sys/class/hwmon` and `/sys/class/thermal`. CPU sources are Intel package, AMD Tdie and x86 package thermal zones. Primary GPU sources are the `amdgpu`, `nouveau` and `i915` hwmon drivers. [Intel coretemp](https://docs.kernel.org/hwmon/coretemp.html), [AMD k10temp](https://docs.kernel.org/hwmon/k10temp.html), [x86 thermal zone](https://docs.kernel.org/driver-api/thermal/x86_pkg_temperature_thermal.html), [AMD GPU](https://docs.kernel.org/gpu/amdgpu/thermal.html), [Nouveau](https://docs.kernel.org/6.2/driver-api/thermal/nouveau_thermal.html), [i915 ABI](https://docs.kernel.org/admin-guide/abi-testing.html).

When no usable GPU hwmon reading exists, an ordinary user can get the GPU core temperature from the installed `nvidia-smi` under `/usr/bin`, `/bin` or `/usr/lib/wsl/lib`. The collector queries only `temperature.gpu` with `--format=csv,noheader,nounits` and limits the query to one second and 1024 stdout bytes. Each Celsius value is the highest available valid reading in its source set. Missing or inaccessible sensors remain null, including on WSL systems without sensor passthrough. [NVIDIA SMI](https://docs.nvidia.com/deploy/nvidia-smi/).

## Make a snapshot available over existing HTTPS

If you choose to make a snapshot available, review the complete generated JSON and confirm the exact destination URL and audience under the endpoint's existing access rules. Recheck if the file or destination changes. The team labels, service names and declared ports are visible in the file, including for services with unavailable observations. Put the reviewed bytes at a single static path, for example `/snapshot.json`, using the endpoint's existing authorized publication method. If updating a file on the server, stage it with the endpoint's existing permissions on the same filesystem and use an atomic replacement so clients see a complete snapshot. Serve only the intended snapshot file. Verify the endpoint returns the matching complete body under the intended access rules, as `application/json` over HTTPS. Configure the reader with that exact URL. Refreshes are separate, operator-initiated captures. The firmware can use `captured_at` to show snapshot age.

## Offline verification

```sh
python3 -B -m unittest discover -s tests -v
```

The fixtures under [`tests/fixtures/`](tests/fixtures/) are invented `/proc` and `systemctl show` inputs. Tests cover established versus listening TCP sockets, port ownership limits, same-name unit isolation across managers, retained activation, the 100-port range edge, namespace visibility, payload truncation, unavailable temperature readings, malformed registries and exact bytes for the sample profiles. Running the suite does not query hosts or require a running systemd manager or GPU.
