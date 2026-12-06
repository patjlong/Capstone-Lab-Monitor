#!/usr/bin/env python3
"""Serve reviewed static or live v1 snapshots over HTTPS."""

import argparse
import getpass
import hashlib
import hmac
from http import HTTPStatus
from ipaddress import IPv4Address
import json
import os
from pathlib import Path
import re
import socket
import ssl
import stat
import sys
import time
import warnings


MAX_HEADER_BYTES = 4096
MAX_SNAPSHOT_BYTES = 8192
REQUEST_SECONDS = 5
SNAPSHOT_PATH = b"/snapshot.json"
V1_FIELDS = {
    "schema_version", "profile", "captured_at", "host", "uptime_s", "boot_at",
    "cpu", "ram", "root_disk", "units",
}
HEADER_NAME = re.compile(rb"[!#$%&'*+.^_`|~0-9A-Za-z-]+")
TOKEN = re.compile(r"[A-Za-z0-9_-]{24,128}")


def read_snapshot(path, digest):
    flags = os.O_RDONLY | getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_NOFOLLOW", 0)
    with os.fdopen(os.open(path, flags), "rb") as stream:
        if not stat.S_ISREG(os.fstat(stream.fileno()).st_mode):
            raise ValueError("snapshot must be a regular file")
        payload = stream.read(MAX_SNAPSHOT_BYTES + 1)
    if len(payload) > MAX_SNAPSHOT_BYTES or not payload.endswith(b"\n"):
        raise ValueError("snapshot must be at most 8192 bytes and end with LF")
    if hashlib.sha256(payload).hexdigest() != digest:
        raise ValueError("snapshot bytes differ from the reviewed SHA-256")
    try:
        data = json.loads(payload.decode("ascii"))
    except (ValueError, RecursionError):
        raise ValueError("snapshot must be an ASCII JSON object") from None
    if (not isinstance(data, dict) or not V1_FIELDS <= data.keys()
            or type(data["schema_version"]) is not int or data["schema_version"] != 1
            or data["profile"] not in ("local", "synthetic")
            or type(data["captured_at"]) is not int
            or not 0 <= data["captured_at"] <= 9007199254740991):
        raise ValueError("snapshot is missing required v1 fields or markers")
    return payload


def set_remaining_timeout(connection, deadline):
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        raise TimeoutError("request deadline")
    connection.settimeout(remaining)


def read_request(connection, deadline, authorization, authority=None):
    request = bytearray()
    while b"\r\n\r\n" not in request:
        if len(request) == MAX_HEADER_BYTES:
            return HTTPStatus.REQUEST_HEADER_FIELDS_TOO_LARGE
        set_remaining_timeout(connection, deadline)
        chunk = connection.recv(MAX_HEADER_BYTES - len(request))
        if not chunk:
            return HTTPStatus.BAD_REQUEST
        request.extend(chunk)

    head, _, remainder = bytes(request).partition(b"\r\n\r\n")
    request_line, *headers = head.split(b"\r\n")
    parts = request_line.split(b" ")
    if len(parts) != 3 or parts[2] not in (b"HTTP/1.0", b"HTTP/1.1"):
        return HTTPStatus.BAD_REQUEST
    method, target, version = parts
    if method != b"GET":
        return HTTPStatus.METHOD_NOT_ALLOWED
    if target != SNAPSHOT_PATH:
        return HTTPStatus.NOT_FOUND

    fields = {}
    for line in headers:
        name, colon, value = line.partition(b":")
        if not colon or not HEADER_NAME.fullmatch(name) or b"\r" in value or b"\n" in value:
            return HTTPStatus.BAD_REQUEST
        fields.setdefault(name.lower(), []).append(value.strip(b" \t"))
    hosts = fields.get(b"host", [])
    if version == b"HTTP/1.1" and (len(hosts) != 1 or not hosts[0]):
        return HTTPStatus.BAD_REQUEST
    if remainder or b"transfer-encoding" in fields or fields.get(b"content-length", [b"0"]) != [b"0"]:
        return HTTPStatus.BAD_REQUEST
    credentials = fields.get(b"authorization", [])
    if len(credentials) != 1 or not hmac.compare_digest(credentials[0], authorization):
        return HTTPStatus.UNAUTHORIZED
    if authority is not None and hosts != [authority]:
        return HTTPStatus.MISDIRECTED_REQUEST
    return HTTPStatus.OK


def send_response(connection, deadline, status, payload):
    headers = [f"HTTP/1.1 {status.value} {status.phrase}", "Connection: close",
               "Cache-Control: no-store", f"Content-Length: {len(payload)}"]
    if status == HTTPStatus.OK:
        headers.append("Content-Type: application/json")
    elif status == HTTPStatus.UNAUTHORIZED:
        headers.append('WWW-Authenticate: Bearer realm="snapshot"')
    elif status == HTTPStatus.METHOD_NOT_ALLOWED:
        headers.append("Allow: GET")
    set_remaining_timeout(connection, deadline)
    connection.sendall(("\r\n".join(headers) + "\r\n\r\n").encode("ascii") + payload)


def serve_client(raw, context, get_payload, authorization, endpoint, authority):
    if raw.getsockname() != endpoint:
        return
    deadline = time.monotonic() + REQUEST_SECONDS
    with context.wrap_socket(raw, server_side=True, do_handshake_on_connect=False) as client:
        set_remaining_timeout(client, deadline)
        client.do_handshake()
        status = read_request(client, deadline, authorization, authority)
        payload = b""
        if status == HTTPStatus.OK:
            try:
                payload = get_payload()
            except (OSError, ValueError):
                status = HTTPStatus.SERVICE_UNAVAILABLE
        send_response(client, deadline, status, payload)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bind", required=True, type=IPv4Address, help="approved interface IPv4")
    parser.add_argument("--port", required=True, type=int, help="approved TCP port (1024-65535)")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--snapshot", type=Path, help="private reviewed snapshot file")
    mode.add_argument("--registry", type=Path, help="private reviewed team-range registry")
    parser.add_argument("--sha256", help="SHA-256 of reviewed snapshot bytes")
    parser.add_argument("--registry-sha256", help="SHA-256 of reviewed registry bytes")
    parser.add_argument("--collector-sha256", help="SHA-256 of reviewed repository collector.py")
    parser.add_argument("--interval", type=int, help="live capture interval in seconds (5-3600, default 30)")
    parser.add_argument("--cert", required=True, type=Path, help="server certificate PEM")
    parser.add_argument("--key", required=True, type=Path, help="private server key PEM")
    args = parser.parse_args()
    if args.bind.is_unspecified or args.bind.is_multicast or int(args.bind) == 0xFFFFFFFF:
        parser.error("choose a specific unicast bind IPv4 address")
    if not 1024 <= args.port <= 65535:
        parser.error("choose an approved TCP port in 1024-65535")
    if hasattr(os, "geteuid") and os.geteuid() == 0:
        parser.error("run as a non-root account")
    def digest(value):
        if value is None or not re.fullmatch(r"[a-fA-F0-9]{64}", value):
            parser.error("provide a 64-character SHA-256 for each approved input")
        return value.lower()

    live = None
    authority = None
    endpoint = (str(args.bind), args.port)
    if args.registry is not None:
        if args.sha256 is not None:
            parser.error("--sha256 is for static mode")
        if sys.platform != "linux" or not 5 <= (args.interval if args.interval is not None else 30) <= 3600:
            parser.error("live mode requires Linux and a 5-3600 second interval")
        from live_snapshot import LiveSnapshots

        registry_digest = digest(args.registry_sha256)
        collector_digest = digest(args.collector_sha256)
        try:
            live = LiveSnapshots(args.registry, registry_digest, collector_digest, args.interval or 30)
        except Exception:
            parser.error("check the approved team registry, collector, and their SHA-256 pins")
        get_payload = live.payload
        authority = f"{args.bind}:{args.port}".encode("ascii")
    else:
        if any(value is not None for value in (args.registry_sha256, args.collector_sha256, args.interval)):
            parser.error("registry pins and interval are for live mode")
        snapshot_digest = digest(args.sha256)

        def get_payload():
            return read_snapshot(args.snapshot, snapshot_digest)

        try:
            get_payload()
        except (OSError, ValueError):
            parser.error("check the reviewed v1 snapshot and its SHA-256")

    try:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(args.cert, args.key, password=lambda: b"")
    except (OSError, ValueError):
        parser.error("check the certificate/key pair")

    token = os.environ.pop("LOUGHLAB_SNAPSHOT_TOKEN", None)
    if token is None:
        try:
            with warnings.catch_warnings():
                warnings.simplefilter("error", getpass.GetPassWarning)
                token = getpass.getpass("Snapshot bearer token: ")
        except (EOFError, getpass.GetPassWarning):
            parser.error("use a private terminal or inject LOUGHLAB_SNAPSHOT_TOKEN privately")
        except KeyboardInterrupt:
            return
    if not TOKEN.fullmatch(token):
        parser.error("use a random 24-128 character bearer token with letters, digits, _ or -")
    authorization = b"Bearer " + token.encode("ascii")

    try:
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
            listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            listener.bind(endpoint)
            listener.listen(8)
            print("Serving /snapshot.json. Press Ctrl+C to stop.", flush=True)
            while True:
                if live is not None:
                    live.tick()
                    listener.settimeout(max(0.001, live.next_capture - time.monotonic()))
                try:
                    raw, _ = listener.accept()
                except TimeoutError:
                    continue
                with raw:
                    try:
                        serve_client(raw, context, get_payload, authorization, endpoint, authority)
                    except OSError:
                        # A timed-out, disconnected or failed TLS client is closed silently.
                        continue
    except KeyboardInterrupt:
        return
    except OSError:
        parser.error("could not bind or continue listening on the selected IP and port")


if __name__ == "__main__":
    main()
