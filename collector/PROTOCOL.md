# Snapshot protocol v1

A snapshot is a single compact ASCII JSON object with one trailing LF. ASCII is a subset of UTF-8. The complete body, including LF, is at most **8192 bytes**. An implementation using a C string needs one additional byte for its own NUL terminator. Values are JSON primitives and arrays or objects. Keys are case sensitive. Consume JSON numbers as numbers even when a zero is followed by `.0`. Integers fit within the JSON exact-integer range (`0` to `9007199254740991`). Use a 64-bit representation for byte counts and Unix timestamps. Fields are required unless marked optional. Array entries and fields may be empty or unavailable as specified.

Firmware can identify v1 using the integer `schema_version` and disregard unrecognized keys. Reject unsupported schema versions, malformed bodies and bodies exceeding the byte limit. Treat JSON `null` as unavailable and preserve measured zero. Process arrivals as whole snapshots. `captured_at` lets clients show the age of a local observation when their clock is set. A previously fetched snapshot is still an observation from its capture time even when an HTTPS request for it succeeds later.

## Top-level object

| Key | Type | Value and source |
| --- | --- | --- |
| `schema_version` | Integer | `1` |
| `profile` | String | `local` for an operator capture or `synthetic` for the bundled static examples. Label synthetic data as a demo and exclude it from live status and freshness decisions. |
| `captured_at` | Integer | Unix seconds UTC from the collector clock at completion. Fixture captures use a fixed timestamp. |
| `host` | String | Registry display label, at most 32 ASCII characters. |
| `uptime_s` | Integer or null | Whole seconds from the first value in `/proc/uptime`, which includes time spent suspended. |
| `boot_at` | Integer or null | Unix seconds UTC from `btime` in `/proc/stat`. |
| `cpu` | Object | CPU fields below. |
| `ram` | Object | `total_bytes` and `available_bytes`, each integer or null. From Linux `MemTotal` and `MemAvailable` in `/proc/meminfo`. `MemAvailable` is the kernel estimate of memory available for new applications without swapping. |
| `root_disk` | Object | `total_bytes`, `used_bytes`, `available_bytes`, each integer or null. `statvfs('/')` reports the filesystem containing `/`. Used excludes all free blocks. Available counts blocks available to an unprivileged account. Reserved space can leave used plus available below total. |
| `units` | Array | Zero to eight unit objects, in registry order. |
| `temperatures` | Optional object | Celsius readings with keys `cpu_c` and `gpu_c`. |
| `teams` | Optional array | Zero to eight team objects, in registry order, when the registry includes `teams`. |
| `gpus` | Optional array | Up to four NVIDIA GPU objects, present when `nvidia-smi` listed at least one GPU. |
| `gpu_procs_visible` | Optional boolean | Present with `gpus` or when any team lists `accounts`. `true` only when the per-process GPU listing was read. |
| `gpu_other_mem_bytes` | Optional integer or null | Present with `gpu_procs_visible`. GPU memory held by processes whose owner is not a registered team account, or null when unknown. |

### CPU object

| Key | Type | Value and source |
| --- | --- | --- |
| `load_1m` | Number or null | One-minute Linux load average from `/proc/loadavg`. |
| `load_5m` | Number or null | Five-minute Linux load average from `/proc/loadavg`. |
| `load_15m` | Number or null | Fifteen-minute Linux load average from `/proc/loadavg`. |
| `busy_pct` | Number or null | Host-wide busy percent, `0` to `100`, from two aggregate `/proc/stat` readings with a 250 ms requested interval. Counts idle and I/O wait as idle and excludes guest fields already counted in user/nice. Returns null for missing or regressing counters or zero elapsed ticks. |

Linux load averages count runnable and uninterruptible tasks. They can exceed the number of CPU cores and carry no percent sign. Use `busy_pct` for a utilization display.

### Temperatures object

| Key | Type | Value and source |
| --- | --- | --- |
| `cpu_c` | Number or null | Highest valid CPU package or die reading from Linux `coretemp` package, `k10temp` Tdie, and `x86_pkg_temp` thermal-zone sensors. |
| `gpu_c` | Number or null | Highest valid primary GPU hwmon reading (`temp1_input`) among supported GPU devices. If none is usable, the collector can use the highest valid `temperature.gpu` from a fixed NVIDIA query. |

The values are in Celsius. The collector accepts readings from −40 to 150 °C and preserves zero. Missing, unreadable, or invalid readings are null. Selection uses the maximum within the stated source set and is independent of device enumeration order. GPU hwmon describes the driver's primary on-die, core, or package channel and excludes additional junction and VRAM channels. NVIDIA's fallback reports GPU core temperature. A CPU core, AMD Tctl fan-control reading or generic chassis sensor is outside the CPU package source set. The samples are sequential and may cover only the devices that expose supported sensors.

### Team object

| Key | Type | Value and source |
| --- | --- | --- |
| `name` | String | Unique registry display label, at most 32 ASCII characters. |
| `port_first`, `port_last` | Integers | Inclusive TCP range endpoints in `1` to `65535`. Assignments contain at most 100 ports and cannot overlap one another. |
| `observed_tcp` | Array | Sorted, nonoverlapping inclusive `[first,last]` runs of contiguous TCP ports with at least one observed local LISTEN socket. A single port is `[port,port]`. |
| `tcp_visibility` | String | `complete` when both local TCP tables were read and all runs fit in the snapshot. `partial` when one table was unavailable or the byte limit omitted runs. `unknown` when neither table was usable. |

These observations use the same namespace and TCP tables as unit telemetry. Range assignments carry no socket ownership evidence. Docker Compose can publish a port through NAT without a host-visible LISTEN socket. An empty run list or an omitted port gives no evidence of published mappings, app readiness or reachability. A collector running inside a container or WSL reports its own network namespace.

If the payload would exceed 8192 bytes, the collector keeps every team assignment and all existing v1 fields. It trims the highest run from the team with the most remaining runs, using registry order to break ties, and repeats until the payload fits. Each affected team reports `partial`. If it still does not fit, it removes names from the longest `online` list (the counts stay), then GPUs after the first. With partial coverage, an observed run is positive evidence and unlisted slots are unknown.

### GPU object

| Key | Type | Value and source |
| --- | --- | --- |
| `index` | Integer | `nvidia-smi` GPU index, `0` to `15`. |
| `name` | String | Product name, 1 to 32 printable ASCII characters. |
| `util_pct`, `fan_pct` | Number or null | Percent, `0` to `100`. |
| `mem_used_bytes`, `mem_total_bytes` | Integer or null | Device memory, converted from MiB. |
| `power_w`, `power_limit_w` | Number or null | Board power draw and enforced limit in watts. |
| `temp_c` | Number or null | Core temperature in Celsius, −40 to 150. |

The collector runs two fixed queries, `--query-gpu=index,name,utilization.gpu,memory.used,memory.total,power.draw,power.limit,temperature.gpu,fan.speed` and, only when a team lists `accounts`, `--query-compute-apps=pid,used_memory`, each bounded to 4096 bytes and 3 seconds. It does not run as root. `[N/A]` and `[Not Supported]` become null. When the GPU query succeeds and no GPU hwmon reading exists, `temperatures.gpu_c` is the highest `temp_c` from the same query.

### Team activity fields

A registry team may list `"accounts"`: up to four Linux usernames (`[a-z_][a-z0-9_-]{0,31}`), unique across teams. Those teams add:

| Key | Type | Value and source |
| --- | --- | --- |
| `accounts_total` | Integer | Number of registry accounts, `0` to `4`. |
| `accounts_online` | Integer or null | Accounts with at least one login session. Null when neither utmp nor logind session state is readable. |
| `online` | Array | Those usernames, in registry order. Empty when none or unknown. |
| `sessions` | Integer or null | Per account, the larger of its login records (`USER_PROCESS` records in `/var/run/utmp`, or live `CLASS=user` logind sessions in `/run/systemd/sessions` where utmp no longer exists) and its user-owned `sshd: <user>@…` session processes, summed over the team's accounts. |
| `gpu_procs` | Integer or null | GPU compute processes owned by the team's accounts. Null when `gpu_procs_visible` is false. |
| `gpu_mem_bytes` | Integer or null | Their summed GPU memory. Null when unknown for any of them. |

Ownership is the real UID in `/proc/<pid>/status`, resolved to a username on the server. A process the collector cannot read counts toward `gpu_other_mem_bytes`. Sessions come from local login records only; remote hosts and addresses are never read into the snapshot. Non-interactive SSH, such as VS Code Remote-SSH, has no utmp record, so the collector also counts each user-owned `sshd: <user>@…` (or `sshd-session:`) process whose title names a registry account; the root-owned privileged monitor is ignored. Login records decide observability. Newer distributions such as Ubuntu 25.04+ no longer write utmp, so when utmp is absent the collector reads systemd-logind's world-readable session files instead, counting `CLASS=user` sessions that are not closing (the per-user `systemd --user` manager is not a login). When neither source is readable, every session field is null. A collector in a container or WSL sees its own utmp, process and GPU namespace.

### Unit object

| Key | Type | Value and source |
| --- | --- | --- |
| `id` | String | Unique registry identifier, at most 24 ASCII characters. |
| `team` | String | Registry team label, at most 32 ASCII characters. |
| `unit` | String | Explicit systemd service name, at most 64 ASCII characters. |
| `systemd_active_state` | String or null | `active`, `reloading`, `inactive`, `failed`, `activating`, `deactivating`, `maintenance`, or `refreshing`. Source is `ActiveState` from the manager selected in the registry for the loaded unit whose canonical `Id` exactly matches. Omitted `manager` selects the system manager. |
| `latest_activation_at` | Integer or null | UTC Unix seconds from systemd `ActiveEnterTimestamp`, gated by a positive `ActiveEnterTimestampMonotonic`. The unit can still retain this value after becoming inactive. |
| `activations_observed` | Integer or null | `1` means the manager exposed one retained active-enter record. `null` means the manager exposed no usable record. There is no zero value in v1. |
| `tcp` | Array | Zero to four declared TCP port objects in registry order. |

The activation fields cover the latest record retained by the selected systemd manager for this unit. The manager is registry input only. v1 continues to identify units by their unique registry `id`. They measure entry into systemd's active state. Failed launches, earlier activations and previous boots are outside this coverage. Records can disappear when the manager unloads a unit. The collector does not read the journal or maintain a history. A positive monotonic timestamp can support an observed count of `1` even if the corresponding wall timestamp is missing or unparseable. Use labels such as **Last recorded activation** and **Activation records observed** in the UI.

### TCP port object

| Key | Type | Value and source |
| --- | --- | --- |
| `port` | Integer | Declared TCP port, `1` to `65535`. Multiple units may declare the same port. |
| `listen` | String | `listening` if at least one IPv4 or IPv6 row is in kernel `LISTEN` state. `not_listening` if both tables were read and neither had a matching listener. `unknown` if at least one table was unavailable and no match was found in the other. |
| `attribution` | String | `unit_main_pid` if both tables were read and the configured service's systemd `MainPID` held a socket file descriptor for every observed listener inode for this port, with matching cgroup membership for that unit in the selected manager. Otherwise `unknown`. |

The TCP lookup uses `/proc/self/net/tcp` and `/proc/self/net/tcp6` in the collector's network namespace. It filters kernel rows to declared ports. It never connects to the ports. Team labels and declared ports describe registry assignments. Shared ports and sockets can have additional holders. A container or different namespace can have a different view of processes, ports, filesystem counters and manager sockets. `unit_main_pid` confirms the main process held descriptors at sampling time. Worker-only or socket-activated listeners, permission restrictions, and races can leave attribution unknown. The snapshot makes no claim about HTTP health, external reachability or successful transport. Individual sources are sampled sequentially.

## Optional HTTPS transport

Use a configured URL on the operator's existing authorized HTTPS endpoint. The collector writes the entire body to standard output. An HTTPS client can fetch the static snapshot with `GET`. A successful response is HTTP `200` with `Content-Type: application/json` and the raw body specified above. A charset parameter of `utf-8` is acceptable. Serve an uncompressed body with no content encoding or `Content-Encoding: identity`. TLS trust and access are controlled by the operator's existing endpoint. Treat a request or validation error as unavailable. The collector provides no HTTP routes.

[Mixed example](samples/mixed.json) · [Unavailable example](samples/unavailable.json) · [Six-team example](samples/teams.json)
