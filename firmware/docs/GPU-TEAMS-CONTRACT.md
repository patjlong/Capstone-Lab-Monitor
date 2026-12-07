# GPU and team activity fields (telemetry v1, additive)

Every field here is optional. A v1.0.0 stick ignores them, and a newer stick
treats a missing field as "not reported". Snapshots stay at or under 8192 bytes.

## Registry input (collector)

Each `teams[]` entry may add `"accounts": ["alice", "bob"]`: up to 4 Linux
usernames matching `[a-z_][a-z0-9_-]{0,31}`, unique across all teams. Teams
without `accounts` report no activity fields.

## Snapshot output

Top level:

```json
"gpus": [
  {"index": 0, "name": "NVIDIA RTX A4000", "util_pct": 63.0, "mem_used_bytes": 9663676416,
   "mem_total_bytes": 17171480576, "power_w": 112.4, "power_limit_w": 140.0,
   "temp_c": 71.0, "fan_pct": 48.0}
],
"gpu_procs_visible": true,
"gpu_other_mem_bytes": 268435456
```

- `gpus`: at most 4 items. `index` 0..15, `name` 1..32 printable ASCII. Every
  metric is a number (integer for bytes) or `null`.
- `gpu_procs_visible`: `true` only when the per-process GPU listing was read.
- `gpu_other_mem_bytes`: GPU memory held by processes not owned by any
  registered team account, or `null`.

Per team (only when the team has `accounts` in the registry):

```json
"accounts_total": 3,
"accounts_online": 2,
"online": ["alice", "bob"],
"sessions": 3,
"gpu_procs": 2,
"gpu_mem_bytes": 6442450944
```

- `accounts_total`: 0..4, the number of registry accounts.
- `accounts_online`: accounts with at least one login session, or `null` when sessions were unreadable.
- `online`: those usernames, at most 4, in registry order (empty when none or unknown).
- `sessions`: login sessions across the team's accounts, or `null`.
- `gpu_procs`, `gpu_mem_bytes`: GPU compute processes owned by the team's
  accounts and their summed GPU memory, or `null` when `gpu_procs_visible` is false.

The collector reads sessions from utmp `USER_PROCESS` records (or, on
distributions that no longer write utmp such as Ubuntu 25.04+, from
systemd-logind's `/run/systemd/sessions/*` `CLASS=user` entries) plus user-owned
`sshd: <user>@…` processes, which catch VS Code Remote-SSH (no remote
addresses are reported), GPU totals from `nvidia-smi --query-gpu`, and
per-process memory from `nvidia-smi --query-compute-apps=pid,used_memory`,
mapping each PID to its owner through `/proc/<pid>/status` `Uid:`.

## Stick behaviour

- The stick keeps the last 48 distinct captures of GPU 0 utilisation, GPU 0
  temperature, GPU 0 memory %, CPU busy % and RAM used % for charts.
- GPU page (B cycles): gauges, history chart, VRAM-by-team diagram, then each additional GPU.
- Teams page (B cycles per team): USAGE summary (when reported), online
  accounts, observed port ranges, DETAIL, next team.
- Host page (B cycles): host info, CPU/RAM history chart, stick power and profile.
