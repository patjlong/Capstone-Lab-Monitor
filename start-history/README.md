# Start history for registered systemd services

From this directory on Ubuntu with Python 3.10 or newer, run as the authorized non-root account. Use the SprintForge account's own authorized session for its user services. Redirect the single JSON line to a local file if needed.

```sh
umask 077
python3 -B start_history.py --registry registry.example.json --hours 24 --limit 50 > history.json
```

Use the [example registry](registry.example.json) as a template. The [snapshot collector](../collector/README.md) accepts the same registry. Use the exact canonical `.service` name. Set the optional per-unit `manager` to `"user"` for the caller's user services or `"system"` for system services. Omission selects the system manager. Service names must be unique within a manager and IDs must be unique across both managers. Use opaque service IDs containing no personal information. Only those IDs appear in the export. Keep the ID-to-service mapping in the local registry.

The query covers visible journal history across boots within the requested UTC interval. Repeat `--boot-id` for up to eight exact lowercase 32-hex boot IDs to restrict the results. Limits are 1 to 720 hours (default 168), eight registered services and 1 to 100 candidate records per manager (default 50), newest first in journal order. Each manager query probes one extra candidate to report clipping. Each query has a three-second deadline plus up to one second to reap a killed child, with a 256 KiB combined pipe ceiling. The export ceiling is 64 KiB.

## Read the export

- [Example export](history.example.json) uses invented units and boot IDs. A row records a systemd start job beginning, succeeding or failing, based on the manager's structured message ID. Repeated rows survive, including identical exported timestamps. Beginnings and outcomes are separate events. A job success does not establish process launch, service readiness, health or uptime. The initiating person or trigger is unknown. A failed start job can include a dependency failure before execution.
- Each manager exposes `query_status` and `visibility`. Completed queries can report matching records visible or no matching records visible. Errors, timeouts and diagnostics leave visibility unknown. Valid complete rows can survive a partially read query. Any stderr sets `journal_diagnostic` without exposing its contents. The CLI emits JSON even when a manager query fails, so inspect manager status before using the results.
- Retention is unknown. Journal rotation, volatile storage, skipped or suppressed records and file permissions can all hide events or entire boots. Missing rows establish only what the query observed. `truncated` signals the candidate cap, timeout or pipe byte cap. `rejected_candidates` counts ambiguous, malformed or out-of-scope rows discarded inside the candidate window. Rejections also consume that window.
- System queries rely on the caller's existing access to the system journal. User queries use `journalctl --user` and the caller's UID, with no fallback to other user journals. A missing private journal or a different manager executable or cgroup layout can leave user events unavailable. The system sender must be PID 1 with UID 0. The user sender must be in the calling UID's `user@UID.service` and `init.scope`. Both must have the journal's trusted executable field identifying a standard Ubuntu systemd path. Only the exact registered target and the three start-job message IDs qualify. The export omits raw messages, diagnostics, usernames, UIDs, hostnames, executable paths and journal cursors. Its scope is limited to registered systemd services.
- Run where the intended local journal and manager records are visible. A container can have a different journal, PID namespace or cgroup view. The current registry supplies the service ID for historical rows. A name or UID can be reused across boots, so historical team or account ownership remains unverified.

References for the event meanings, field trust and journal selection. [systemd message catalog](https://github.com/systemd/systemd/blob/v255/catalog/systemd.catalog.in#L333-L357), [journal fields](https://www.freedesktop.org/software/systemd/man/latest/systemd.journal-fields.html), [journalctl](https://www.freedesktop.org/software/systemd/man/latest/journalctl.html).

Run the synthetic tests with `python3 -B -m unittest -v` from this directory. The pipe and deadline tests require Linux.
