# Lough Lab Monitor server tools

These are two on-demand, read-only Ubuntu tools. Use Python 3.10 or newer
and run from this folder as the authorized non-root account. Copy the
[example registry](start-history/registry.example.json) to a private working
directory before entering real service assignments.

```sh
python3 -B collector/collector.py --registry start-history/registry.example.json
python3 -B start-history/start_history.py --registry start-history/registry.example.json --hours 24
```

Both tools accept the same registry. Set `"manager": "user"` for SprintForge
units and run from SprintForge's own authorized account. Omit the field or
use `"system"` for system units. A failed user lookup leaves unit evidence
unavailable. Each unit needs a distinct ID, including when both managers
contain the same service name.

The [snapshot collector](collector/README.md) emits the
[v1 snapshot](collector/PROTOCOL.md), including the latest retained
activation and TCP observations in the collector's namespace.
[Start history](start-history/README.md) exports bounded visible journal
events. Check each manager's query status. Missing events leave retention
and historical coverage unknown.

Team and port labels describe registry assignments. Socket attribution
means the registered unit's main process held the observed listener
descriptors at sampling time. Start-job records leave the initiator and
historical ownership unknown. Containers and separate namespaces can
change the visible processes, ports, filesystem, managers and journal.

For repeated ESP reads, the optional [foreground sampler](sampler/README.md)
refreshes a private local v1 snapshot. The guide covers connecting an existing,
separately authorized HTTPS endpoint and using `captured_at` to detect stale data.
