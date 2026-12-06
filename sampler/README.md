# Foreground snapshot sampler

On Ubuntu, run this from the project folder as the authorized non-root account
with Python 3.10 or newer. Use your private collector registry.

```sh
python3 -B sampler/sampler.py --registry "$HOME/private/registry.json"
```

The first capture starts immediately. Each attempt is followed by a 30-second
wait by default. Use `--interval SECONDS` to set a whole number from 5 through
3600. The sampler rereads the registry each attempt. Press Ctrl+C or send
SIGTERM to stop. An in-progress capture can finish before the sampler exits.

The default output is `~/.local/state/lough-lab-monitor/snapshot.json` in an
account-owned private directory (created with mode `0700`). To choose another
path, pass `--output PATH` in an existing directory you control. Each snapshot
has owner-only permissions (`0600` under a normal umask). The sampler writes the
collector's v1 bytes to a temporary file beside the output and atomically
replaces the snapshot. A failed attempt logs to stderr, retains the previous
snapshot if one exists, and retries at the usual interval. If the first attempt
fails, the output may be absent. A v1 snapshot can report individual readings
as unavailable while still representing a successful capture.

## Connect an existing HTTPS endpoint

The sampler only updates the local file. For any publication, verify the exact
HTTPS URL and authorized audience, then inspect the complete final JSON for
disclosure. Bind that check to those same bytes, and repeat it if the payload or
destination changes. Use the endpoint's existing authorized method to serve those
bytes at a fixed path such as `/snapshot.json`, as `application/json`. When that
method uses a static file, stage the verified bytes on the endpoint's filesystem
and replace the served file atomically. Keep the sampler's working directory
private and expose only the intended snapshot. Verify the full served body and
access rules after publication, then configure the ESP with the verified URL.
Directly serving each changing local file requires separate authorization for
that publication workflow and verification of each final payload before it is
exposed. Local sampling runs unattended regardless of publication.

Compare `captured_at` (Unix UTC seconds) with a trusted current clock. A successful
HTTPS response can carry the same old capture. For the default cadence, 70 seconds
is a starting stale threshold for a directly refreshed endpoint. Adjust it for
the collection interval, collection time, and any authorized publication delay.
If the timestamp stays fixed, check the sampler's stderr and compare the local
file's `captured_at` with the served timestamp.

## Verify locally

```sh
python3 -B -m unittest discover -s sampler -p 'test_*.py' -v
```
