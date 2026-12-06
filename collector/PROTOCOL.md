# Snapshot protocol v1

A snapshot is a single compact ASCII JSON object with one trailing LF. ASCII is a subset of UTF-8. The complete body, including LF, is at most **8192 bytes**. An implementation using a C string needs one additional byte for its own NUL terminator. Values are JSON primitives and arrays or objects. Keys are case sensitive. Consume JSON numbers as numbers even when a zero is followed by `.0`. Integers fit within the JSON exact-integer range (`0` to `9007199254740991`). Use a 64-bit representation for byte counts and Unix timestamps. All fields below are present. Array entries and fields may be empty or unavailable as specified.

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

### CPU object

| Key | Type | Value and source |
| --- | --- | --- |
| `load_1m` | Number or null | One-minute Linux load average from `/proc/loadavg`. |
| `load_5m` | Number or null | Five-minute Linux load average from `/proc/loadavg`. |
| `load_15m` | Number or null | Fifteen-minute Linux load average from `/proc/loadavg`. |
| `busy_pct` | Number or null | Host-wide busy percent, `0` to `100`, from two aggregate `/proc/stat` readings with a 250 ms requested interval. Counts idle and I/O wait as idle and excludes guest fields already counted in user/nice. Returns null for missing or regressing counters or zero elapsed ticks. |

Linux load averages count runnable and uninterruptible tasks. They can exceed the number of CPU cores and carry no percent sign. Use `busy_pct` for a utilization display.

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

[Mixed example](samples/mixed.json) · [Unavailable example](samples/unavailable.json)
