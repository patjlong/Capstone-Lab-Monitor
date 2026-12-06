#!/usr/bin/env python3
"""Refresh a private local v1 snapshot in the foreground on Linux."""

import argparse
import os
from pathlib import Path
import signal
import stat
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "collector"))
from collector import collect, encode_snapshot, load_registry


def default_output():
    directory = Path.home() / ".local" / "state" / "lough-lab-monitor"
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    info = directory.lstat()
    if (not stat.S_ISDIR(info.st_mode) or info.st_uid != os.getuid()
            or info.st_mode & 0o077):
        raise ValueError("default snapshot directory must be private and owned by the sampler account")
    return directory / "snapshot.json"


def replace_snapshot(output, payload):
    with tempfile.NamedTemporaryFile(dir=output.parent, prefix=".snapshot-", delete=False) as stream:
        staged = Path(stream.name)
        try:
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
            stream.close()
            os.replace(staged, output)
        finally:
            staged.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--registry", type=Path, required=True, help="local collector registry JSON")
    parser.add_argument("--output", type=Path, help="snapshot path in an existing directory")
    parser.add_argument("--interval", type=int, default=30,
                        help="seconds between the end of one attempt and the next (5-3600, default 30)")
    args = parser.parse_args()
    if not 5 <= args.interval <= 3600:
        parser.error("--interval must be between 5 and 3600 seconds")
    if sys.platform != "linux" or os.geteuid() == 0:
        parser.error("run on Linux as a non-root account")
    try:
        output = args.output if args.output is not None else default_output()
        if output.resolve() == args.registry.resolve():
            raise ValueError("output and registry must use different paths")
        if not output.parent.is_dir():
            raise ValueError("output directory must exist")
    except (OSError, ValueError, RuntimeError) as error:
        parser.error(str(error))

    stopping = False

    def stop(_signal_number, _frame):
        nonlocal stopping
        stopping = True

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)

    while not stopping:
        try:
            payload = encode_snapshot(collect(load_registry(args.registry)))
            if not stopping:
                replace_snapshot(output, payload)
        except (OSError, ValueError) as error:
            print(f"{time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())} capture failed: {error}",
                  file=sys.stderr, flush=True)

        deadline = time.monotonic() + args.interval
        while not stopping:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            time.sleep(min(remaining, 0.25))


if __name__ == "__main__":
    main()
