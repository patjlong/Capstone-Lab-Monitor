"""Lough Lab Monitor StickS3 serial acceptance at 115200 baud."""
import argparse
import re
import time

# Exact bytes checked immediately before each write. No user-supplied command text.
COMMANDS = frozenset(
    b"help\n;demo\n;mode ansi\n;display status\n;status\n;page 1\n;page 0\n;"
    b"page 2\n;theme imperial\n;theme auto\n;sim reboot\n;sim config\n".split(b";")
)
HELP = re.compile(r"--- Lough Lab Monitor Commands ---")
STARTUP = "=== LOUGH LAB MONITOR v1.0 (ESP32-S3) ==="
ANSI = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]")
DISPLAY = re.compile(
    r"Display: preset=([\w-]{1,24}) variant=([\w-]{1,32}) "
    r"verified=(YES|NO) active=(YES|NO) \(([0-9]{1,4})x([0-9]{1,4})\)"
)
STATUS = re.compile(
    r"\[LOUGH\] state=([A-Z_]{1,24}) profile=(synthetic|local) host=.{1,80}?"
    r" cpu=(-?[0-9]{1,3}\.[0-9])% ram=(-?[0-9]{1,3}\.[0-9])%"
    r" disk=(-?[0-9]{1,3}\.[0-9])% units=[0-9]+/[0-9]+\(unk=[0-9]+\) pid=[0-9]+"
    r" src_age=\S{1,19} fetch_age=\S{1,15} disp=[\w-]{1,32}"
)
HUD = re.compile(
    r"\| (?:\(\*\) IMPERIAL TACTICAL|\(V\) REBEL RECON) +"
    r"// LOUGH LAB MONITOR v[\w.-]{1,20} +\[OFFLINE-DEMO *\]\|"
)
HUD_STATE = re.compile(r"\| STATE:OFFLINE_DEMO +PROF:SYNTH +HOST:.{1,14} SRC:DEMO +GET:UNK +\|")
UPTIME = re.compile(r"Up:([0-9]{1,12})s +BootAt:[0-9]{1,20} +SimRbt:([0-9]{1,10})\b")
OFFLINE = ("OFFLINE_DEMO", "synthetic")
CHECKS = (
    "identity", "offline synthetic", "StickS3 display enabled", "changing telemetry",
    "page selection", "theme change", "simulated reboot", "simulated config reload", "responsive",
    "uptime and no reset", "restore demo / radar / default palette",
)
ON, OFF, UNKNOWN = "PASS", "FAIL", "NOT-OBSERVABLE"


class MissingReply(Exception):
    """A command result could not be verified."""


class Probe:
    def __init__(self, serial_port, target, clock=time):
        self.io = serial_port
        self.target = target
        self.clock = clock
        self.buffer = bytearray()
        self.dropping = False
        self.identified = False
        self.reset_seen = False
        self.status_replies = 0
        self.max_status_latency = 0.0
        self.follow_up_count = 0

    def line(self, deadline):
        # One byte outside a backlog gives the adapter a short blocking timeout.
        while self.clock.monotonic() < deadline:
            byte = self.io.read(1)
            if byte == b"\n":
                if self.dropping:
                    self.dropping = False
                    continue
                line = ANSI.sub("", self.buffer.decode("ascii", errors="replace")).strip()
                self.buffer.clear()
                line = line.removeprefix("cmd> ").strip()
                if self.identified and line == STARTUP:
                    self.reset_seen = True
                    raise MissingReply("startup banner recurred during run")
                return line
            if byte and not self.dropping:
                if len(self.buffer) < 512:
                    self.buffer.extend(byte)
                else:
                    self.buffer.clear()
                    self.dropping = True
        return None

    def expect(self, pattern, seconds):
        deadline = self.clock.monotonic() + seconds
        while (line := self.line(deadline)) is not None:
            if (match := pattern.fullmatch(line)) is not None:
                return match
        return None

    def send(self, payload):
        if (self.io.port != self.target or not self.io.is_open or payload not in COMMANDS
                or (not self.identified and payload != b"help\n")):
            raise MissingReply("port, identity, or command verification failed")
        if self.io.write(payload) != len(payload):
            raise MissingReply("short serial write")

    def command(self, payload, pattern):
        started = self.clock.monotonic()
        self.send(payload)
        match = self.expect(pattern, 0.25 if self.identified else 1.25)
        if match is None and self.identified:
            # A Windows USB CDC reply can be released with the next request.
            # Use a different read-only request and drain both replies before continuing.
            witness, witness_pattern = ((b"display status\n", DISPLAY) if payload == b"status\n"
                                        else (b"status\n", STATUS))
            self.send(witness)
            self.follow_up_count += 1
            witnessed = False
            deadline = started + 1.25
            while (line := self.line(deadline)) is not None:
                match = match or pattern.fullmatch(line)
                witnessed = witnessed or witness_pattern.fullmatch(line) is not None
                if match and witnessed:
                    break
            if not witnessed:
                raise MissingReply(f"read-only follow-up absent after {payload.decode('ascii').strip()}")
        if payload == b"status\n" and match:
            self.status_replies += 1
            self.max_status_latency = max(self.max_status_latency, self.clock.monotonic() - started)
        return match

    def ack(self, payload, reply):
        if not self.command(payload, re.compile(re.escape(reply))):
            # Never repeat an unverified state-changing command.
            raise MissingReply(f"no acknowledgment for {payload.decode('ascii').strip()}")

    def status(self):
        match = self.command(b"status\n", STATUS)
        if not match:
            raise MissingReply("no status reply within 1.25 s")
        state, profile, *metrics = match.groups()
        return (state, profile), tuple(map(float, metrics))

    def hud(self):
        # This firmware suppresses ANSI redraws for 8 s after any input.
        deadline = self.clock.monotonic() + 10.5
        palette, offline = None, False
        while (line := self.line(deadline)) is not None:
            if HUD.fullmatch(line):
                palette = "IMPERIAL" if line.startswith("| (*)") else "REBEL"
                offline = False
            elif palette and HUD_STATE.fullmatch(line):
                offline = True
            elif offline and (match := UPTIME.search(line)):
                reported, count = map(int, match.groups())
                return palette, reported, count, self.clock.monotonic()
        return palette, None, None, self.clock.monotonic()


def observe_simulation(probe, command, reply, expected_state):
    probe.ack(command, reply)
    states = []
    deadline = probe.clock.monotonic() + 6.0
    for _ in range(15):
        if probe.clock.monotonic() >= deadline:
            break
        state, _ = probe.status()
        if not states or state[0] != states[-1]:
            states.append(state[0])
        if state == OFFLINE and expected_state in states:
            return True, " -> ".join(states[:5])
        probe.clock.sleep(0.4)
    return False, " -> ".join(states[:5])


def smoke(probe):
    results = dict.fromkeys(CHECKS, (UNKNOWN, "check not reached"))

    def record(check, ok, evidence):
        results[check] = (ON if ok else OFF, evidence)

    try:
        if not probe.command(b"help\n", HELP):
            record("identity", False, "Lough Lab Monitor help header absent")
            return results
        probe.identified = True
        record("identity", True, "Lough Lab Monitor help header")
        probe.ack(b"demo\n", "Switched to OFFLINE DEMO (Wi-Fi disabled).")
        probe.ack(b"mode ansi\n", "Serial mode -> ansi")

        state, metrics = probe.status()
        record("offline synthetic", state == OFFLINE, " ".join(state))
        display = probe.command(b"display status\n", DISPLAY)
        if display:
            preset, variant, verified, active, width, height = display.groups()
            record("StickS3 display enabled",
                   (preset, variant, verified, active) ==
                   ("m5sticks3", "m5sticks3_st7789p3", "YES", "YES")
                   and {int(width), int(height)} == {135, 240},
                   f"verified={verified} active={active} size={width}x{height}; "
                   f"StickS3 variant match={variant == 'm5sticks3_st7789p3'}")
        else:
            record("StickS3 display enabled", False, "display status reply absent")

        samples = [metrics] if state == OFFLINE else []
        for _ in range(3):
            probe.clock.sleep(1.1)
            state, metrics = probe.status()
            if state == OFFLINE:
                samples.append(metrics)
        usable = [sample for sample in samples if all(0 <= value <= 100 for value in sample)]
        changed = [name for name, values in zip(("CPU", "RAM", "disk"), zip(*usable))
                   if len(set(values)) > 1]
        record("changing telemetry", len(usable) >= 3 and len(set(usable)) >= 3 and bool(changed),
               f"{len(usable)}/4 valid offline samples; {len(set(usable))} distinct; "
               f"changed fields={','.join(changed) or 'none'}; CPU/RAM/disk %={usable}")

        page_reply = re.compile(r"UI page -> 1|Unknown command\. Type 'help' for commands\.")
        page = probe.command(b"page 1\n", page_reply)
        if page is None:
            raise MissingReply("no result for page 1")
        if page[0] == "UI page -> 1":
            probe.ack(b"page 2\n", "UI page -> 2")
            record("page selection", True, "CLI acknowledged pages 1 and 2")
        else:
            results["page selection"] = (UNKNOWN, "firmware reports page command unavailable")
        probe.ack(b"theme imperial\n", "Theme -> IMPERIAL")
        before = probe.hud()

        record("simulated reboot", *observe_simulation(
            probe, b"sim reboot\n", "SIMULATED LOCAL REBOOT CONFIRMED (lab hosts untouched).", "SIM_REBOOT"
        ))
        record("simulated config reload", *observe_simulation(
            probe, b"sim config\n", "SIMULATED LOCAL CONFIG RELOAD CONFIRMED (lab hosts untouched).", "SIM_CONFIG"
        ))
        if page[0] == "UI page -> 1":
            probe.ack(b"page 0\n", "UI page -> 0")
        probe.ack(b"theme auto\n", "Theme -> AUTO")
        after = probe.hud()
        final_state, _ = probe.status()
        record("responsive", True, f"{probe.status_replies} status replies; "
               f"maximum round trip {probe.max_status_latency * 1000:.0f} ms; "
               f"{probe.follow_up_count} read-only follow-ups")
        if final_state == OFFLINE and page[0] != "UI page -> 1":
            results["restore demo / radar / default palette"] = (
                UNKNOWN, "offline and AUTO confirmed; radar page unavailable via CLI"
            )
        else:
            record("restore demo / radar / default palette", final_state == OFFLINE,
                   f"{' '.join(final_state)}; CLI acknowledged page 0 and AUTO")
        if before[0] is not None and after[0] is not None:
            record("theme change", (before[0], after[0]) == ("IMPERIAL", "REBEL"),
                   f"effective serial palette {before[0]} -> {after[0]}")
        else:
            results["theme change"] = (UNKNOWN, "effective palette missing from ANSI HUD")

        if probe.reset_seen:
            record("uptime and no reset", False, "startup banner recurred during run")
        elif before[1] is not None and after[1] is not None:
            delta = after[1] - before[1]
            elapsed = after[3] - before[3]
            count_delta = after[2] - before[2]
            record("uptime and no reset",
                   delta > 0 and abs(delta - elapsed) <= 2.5 and count_delta == 1,
                   f"synthetic uptime {before[1]} -> {after[1]} s over {elapsed:.1f} s; "
                   f"simulated reboot counter delta={count_delta}")
        else:
            results["uptime and no reset"] = (UNKNOWN, "synthetic uptime or counter absent")
    except (MissingReply, OSError) as exc:
        # OSError from pyserial can contain driver paths or arbitrary device strings.
        evidence = str(exc) if isinstance(exc, MissingReply) else "serial I/O error"
        record("responsive", False, evidence)
        if probe.identified:
            record("restore demo / radar / default palette", False,
                   "run stopped before confirming restoration")
        else:
            record("identity", False, "identity could not be verified")
        if probe.reset_seen:
            record("uptime and no reset", False, "startup banner recurred during run")
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="Explicit Windows COM port (e.g. COM7)")
    args = parser.parse_args()
    if not re.fullmatch(r"COM[1-9][0-9]{0,3}", args.port, re.IGNORECASE):
        parser.error("use an explicit COM port such as COM7")

    try:
        import serial
    except ImportError:
        print("FAIL  setup: pyserial is required in this Python environment")
        return 2

    target = args.port.upper()
    try:
        # Set inactive line states before opening. Some drivers can still glitch on open.
        with serial.Serial(baudrate=115200, timeout=0.05, write_timeout=0.5,
                           rtscts=False, dsrdtr=False, xonxoff=False) as link:
            link.dtr = link.rts = False
            link.port = target
            link.open()
            link.reset_input_buffer()
            results = smoke(Probe(link, target))
    except OSError:
        print(f"FAIL  setup: serial open or close failed on {target}")
        return 2

    for check, (status, detail) in results.items():
        print(f"{status}  {check}: {detail}")
    outcomes = {status for status, _ in results.values()}
    overall = OFF if OFF in outcomes else UNKNOWN if UNKNOWN in outcomes else ON
    print(f"{overall}  serial acceptance ({target})")
    return {ON: 0, OFF: 1, UNKNOWN: 3}[overall]


if __name__ == "__main__":
    raise SystemExit(main())
