"""RFC 6455 mock server simulating Spotify Soloist for spotic integration tests.

Standard library only (asyncio/hashlib/base64/json/struct), so `pytest` works
without extra downloads. The mock runs in-process (used by the pytest suite) or
standalone:

    python tests/mock_soloist.py --mode normal --data-dir tmp/mock-state

Standalone mode prints one JSON line with the bound endpoint, then serves until
interrupted.

Executable emulation: when ``MOCK_SOLOIST_EMULATE=1`` the script behaves like the real
``soloist`` binary (``--version``, ``setup-api-key``, daemon flags ``-n -D -C -v -w -i``).
``tests/mock_soloist_launcher.c`` sets that variable; see ``emulate_soloist`` for the
``MOCK_SOLOIST_*`` environment knobs.

Two orthogonal knobs configure the behaviour:

* ``mode`` - what Soloist *state* is simulated (authenticated / not / erroring).
* ``quirk`` - how the *server misbehaves at wire level* (fragmentation, pings,
  oversized frames, bad handshakes, silence, ...). Quirks exist to exercise the
  C WebSocket client against situations a well-behaved server never produces.
"""

from __future__ import annotations

import argparse
import asyncio
import base64
import contextlib
import hashlib
import json
import os
import signal
import struct
import sys
from collections.abc import Sequence
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
MAX_FRAME_BYTES = 65536

OPCODE_CONTINUATION = 0x0
OPCODE_TEXT = 0x1
OPCODE_CLOSE = 0x8
OPCODE_PING = 0x9
OPCODE_PONG = 0xA

MODE_NORMAL = "normal"
MODE_UNAUTHENTICATED = "unauthenticated"
MODE_ERROR = "error"

QUIRK_NONE = "none"
# Handshake level
QUIRK_BAD_ACCEPT = "bad_accept"  # wrong Sec-WebSocket-Accept
QUIRK_NON_101 = "non_101"  # HTTP 400 instead of 101
QUIRK_NO_UPGRADE_HEADER = "no_upgrade_header"  # 101 without "Upgrade: websocket"
QUIRK_KEEPALIVE_UPGRADE = "keepalive_upgrade"  # "Connection: keep-alive, Upgrade" (valid)
QUIRK_SPLIT_WRITES = "split_writes"  # every byte sent separately (partial reads)
# Connection level
QUIRK_CLOSE_AFTER_HANDSHAKE = "close_after_handshake"  # WebSocket Close frame, no auth_state
QUIRK_DROP_AFTER_HANDSHAKE = "drop_after_handshake"  # TCP reset/close, no auth_state
QUIRK_SILENT = "silent"  # handshake then total silence
QUIRK_NO_RESULT = "no_result"  # async events but never command_result
QUIRK_CLOSE_AFTER_COMMAND = "close_after_command"  # Close frame instead of command_result
QUIRK_EVENT_FLOOD = "event_flood"  # 100 async events, never command_result
# Framing level
QUIRK_FRAGMENTED = "fragmented"  # fragmented messages with a Ping in between
QUIRK_PING_BEFORE_RESULT = "ping_before_result"  # Ping right before command_result
QUIRK_MASKED_SERVER_FRAME = "masked_server_frame"  # RFC violation: server frame masked
QUIRK_LIMIT_FRAME = "limit_frame"  # playback_state of exactly 65536 bytes (allowed)
QUIRK_OVERSIZED_FRAME = "oversized_frame"  # playback_state of 65537 bytes (must be rejected)
# Protocol level
QUIRK_NOISE_EVENTS = "noise_events"  # garbage + unknown events around the real ones
QUIRK_WRONG_COMMAND_RESULT = "wrong_command_result"  # only a command_result for another command
QUIRK_AUTH_LATE = "auth_late"  # playback_state before auth_state
QUIRK_LOGIN_SETTLES = "login_settles"  # greeting says logged_in=false; logged in from the LOGIN_SETTLES_QUERIES-th get_auth_state
QUIRK_CLOSE_ON_AUTH_QUERY = "close_on_auth_query"  # not logged in; Close frame instead of answering get_auth_state
QUIRK_NO_AUTH_QUERY = "no_auth_query"  # not logged in and get_auth_state is rejected with an error event

LOGIN_SETTLES_QUERIES = 2  # unanswered-by-login queries before the restored session shows up

# Control commands that carry a boolean ``enabled`` flag, and the MockSoloist attribute they set.
TOGGLE_COMMANDS = {
    "set_shuffle": "shuffle",
    "set_repeat_context": "repeat_context",
    "set_repeat_track": "repeat_track",
}

ALL_QUIRKS = tuple(value for name, value in sorted(globals().items()) if name.startswith("QUIRK_"))


class MockProtocolError(RuntimeError):
    """Raised when the client violates RFC 6455 or the Soloist protocol."""


def compute_accept_key(client_key: str) -> str:
    """Return Base64(SHA1(client_key + RFC 6455 GUID))."""
    digest = hashlib.sha1((client_key + WS_GUID).encode("ascii")).digest()  # noqa: S324
    return base64.b64encode(digest).decode("ascii")


def build_frame(opcode: int, payload: bytes = b"", *, fin: bool = True, masked: bool = False) -> bytes:
    """Encode a server frame (unmasked unless ``masked`` is set to simulate a violation)."""
    header = bytearray([(0x80 if fin else 0x00) | opcode])
    mask_bit = 0x80 if masked else 0x00
    length = len(payload)
    if length < 126:
        header.append(mask_bit | length)
    elif length <= 0xFFFF:
        header.append(mask_bit | 126)
        header.extend(struct.pack("!H", length))
    else:
        header.append(mask_bit | 127)
        header.extend(struct.pack("!Q", length))
    if masked:
        key = os.urandom(4)
        header.extend(key)
        payload = bytes(byte ^ key[index % 4] for index, byte in enumerate(payload))
    return bytes(header) + payload


def padded_event(event_type: str, total_bytes: int) -> bytes:
    """Build a JSON event whose serialized size is exactly ``total_bytes``."""
    skeleton = json.dumps({"type": event_type, "pad": ""}, separators=(",", ":")).encode()
    return json.dumps({"type": event_type, "pad": "x" * (total_bytes - len(skeleton))}, separators=(",", ":")).encode()


@dataclass
class MockSoloist:
    """In-process Soloist stand-in with configurable behaviours."""

    mode: str = MODE_NORMAL
    quirk: str = QUIRK_NONE
    data_dir: Path | None = None
    invalid_uris: set[str] = field(default_factory=set)
    error_message: str | None = None
    device_name: str = "spotic-mock"
    addr: str = "127.0.0.1"
    bind_port: int = 0
    port: int = 0
    playback_status: str = "paused"
    shuffle: bool = False  # set_shuffle
    repeat_context: bool = False  # set_repeat_context
    repeat_track: bool = False  # set_repeat_track
    failing_commands: set[str] = field(default_factory=set)  # commands answered with an error event
    connections: int = 0
    received: list[dict[str, Any]] = field(default_factory=list)
    protocol_errors: list[str] = field(default_factory=list)
    auth_queries: int = 0  # get_auth_state received (kept out of `received`)
    handshake_request: dict[str, str] = field(default_factory=dict)
    pongs: list[bytes] = field(default_factory=list)
    close_received: asyncio.Event = field(default_factory=asyncio.Event)
    item: dict[str, Any] | None = None  # the entity reported as the current track (playback_state / get_state)
    writers: list[asyncio.StreamWriter] = field(default_factory=list)  # connected, handshaken clients
    _server: asyncio.AbstractServer | None = None

    async def __aenter__(self) -> MockSoloist:
        await self.start()
        return self

    async def __aexit__(self, *exc_info: object) -> None:
        await self.stop()

    async def start(self) -> None:
        """Bind to an ephemeral port and start serving."""
        self._server = await asyncio.start_server(self._handle_client, self.addr, self.bind_port)
        sockets = self._server.sockets
        if not sockets:
            msg = "mock Soloist failed to bind a socket"
            raise RuntimeError(msg)
        self.port = int(sockets[0].getsockname()[1])
        if self.data_dir is not None:
            self.write_discovery_files()

    async def stop(self) -> None:
        """Stop serving; safe to call more than once."""
        if self._server is not None:
            self._server.close()
            await self._server.wait_closed()
            self._server = None

    def write_discovery_files(self) -> None:
        """Write ws.addr / ws.port the way Soloist does when started with --ws."""
        assert self.data_dir is not None
        self.data_dir.mkdir(parents=True, exist_ok=True)
        (self.data_dir / "ws.addr").write_text(f"{self.addr}\n", encoding="utf-8")
        (self.data_dir / "ws.port").write_text(f"{self.port}\n", encoding="utf-8")

    # ------------------------------------------------------------- connection

    async def _handle_client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        self.connections += 1
        try:
            if not await self._handshake(reader, writer):
                return
            if self.quirk == QUIRK_CLOSE_AFTER_HANDSHAKE:
                await self._write(writer, build_frame(OPCODE_CLOSE, struct.pack("!H", 1001)))
                return
            if self.quirk == QUIRK_DROP_AFTER_HANDSHAKE:
                return
            if self.quirk != QUIRK_SILENT:
                await self._send_greeting(writer)
            self.writers.append(writer)
            await self._serve_frames(reader, writer)
        except (ConnectionError, asyncio.IncompleteReadError):
            pass
        except MockProtocolError as exc:
            self.protocol_errors.append(str(exc))
        finally:
            if writer in self.writers:
                self.writers.remove(writer)
            writer.close()
            with contextlib.suppress(ConnectionError):
                await writer.wait_closed()

    async def broadcast(self, event: dict[str, Any]) -> None:
        """Push an asynchronous event to every connected client (what Soloist does when playback changes)."""
        for writer in list(self.writers):
            with contextlib.suppress(ConnectionError):
                await self._send_event(writer, event)

    async def _handshake(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> bool:
        """Perform the server handshake. Returns False when the connection must end."""
        request = await reader.readuntil(b"\r\n\r\n")
        text = request.decode("iso-8859-1")
        request_line, _, header_block = text.partition("\r\n")
        if not request_line.startswith("GET "):
            msg = f"unexpected request line: {request_line!r}"
            raise MockProtocolError(msg)

        headers: dict[str, str] = {}
        for line in header_block.split("\r\n"):
            name, separator, value = line.partition(":")
            if separator:
                headers[name.strip().lower()] = value.strip()
        self.handshake_request = headers

        key = headers.get("sec-websocket-key")
        if not key:
            msg = "missing Sec-WebSocket-Key header"
            raise MockProtocolError(msg)
        if headers.get("upgrade", "").lower() != "websocket":
            msg = "missing Upgrade: websocket header"
            raise MockProtocolError(msg)

        if self.quirk == QUIRK_NON_101:
            await self._write(writer, b"HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n")
            return False

        accept = compute_accept_key(key)
        if self.quirk == QUIRK_BAD_ACCEPT:
            accept = compute_accept_key(key + "tampered")
        lines = ["HTTP/1.1 101 Switching Protocols"]
        if self.quirk != QUIRK_NO_UPGRADE_HEADER:
            lines.append("Upgrade: websocket")
        lines.append("Connection: keep-alive, Upgrade" if self.quirk == QUIRK_KEEPALIVE_UPGRADE else "Connection: Upgrade")
        lines.append(f"Sec-WebSocket-Accept: {accept}")
        await self._write(writer, ("\r\n".join(lines) + "\r\n\r\n").encode("ascii"))
        return self.quirk not in {QUIRK_BAD_ACCEPT, QUIRK_NO_UPGRADE_HEADER}

    async def _send_greeting(self, writer: asyncio.StreamWriter) -> None:
        """Events Soloist emits right after accepting a connection."""
        authenticated = self._logged_in()
        auth = {"type": "auth_state", "logged_in": authenticated, "is_active": True, "device_name": self.device_name}

        if self.quirk == QUIRK_NOISE_EVENTS:
            await self._send_raw_text(writer, b"this is not json")
            await self._send_event(writer, {"type": "something_new", "payload": [1, 2, 3]})
            await self._send_raw_text(writer, b"[1, 2, 3]")
        if self.quirk == QUIRK_AUTH_LATE and authenticated:
            await self._send_event(writer, {"type": "playback_state", "status": "paused", "is_active": True})
        await self._send_event(writer, auth)
        if not authenticated or self.quirk == QUIRK_AUTH_LATE:
            return
        if self.quirk == QUIRK_LIMIT_FRAME:
            await self._send_raw_text(writer, padded_event("playback_state", MAX_FRAME_BYTES))
        elif self.quirk == QUIRK_OVERSIZED_FRAME:
            await self._send_raw_text(writer, padded_event("playback_state", MAX_FRAME_BYTES + 1))
        else:
            snapshot = {"type": "playback_state", "status": self.playback_status, "is_active": True}
            if self.item is not None:
                snapshot["item"] = self.item
            await self._send_event(writer, snapshot)

    async def _serve_frames(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        while True:
            frame = await self._read_frame(reader)
            if frame is None:
                return
            opcode, payload = frame
            if opcode == OPCODE_CLOSE:
                self.close_received.set()
                await self._write(writer, build_frame(OPCODE_CLOSE, payload[:2]))
                return
            if opcode == OPCODE_PING:
                await self._write(writer, build_frame(OPCODE_PONG, payload))
                continue
            if opcode == OPCODE_PONG:
                self.pongs.append(payload)
                continue
            if opcode == OPCODE_CONTINUATION:
                msg = "client sent an unexpected continuation frame"
                raise MockProtocolError(msg)
            if opcode != OPCODE_TEXT:
                msg = f"unexpected opcode 0x{opcode:x}"
                raise MockProtocolError(msg)
            await self._handle_message(writer, payload)

    async def _read_frame(self, reader: asyncio.StreamReader) -> tuple[int, bytes] | None:
        try:
            header = await reader.readexactly(2)
        except asyncio.IncompleteReadError:
            return None

        fin = bool(header[0] & 0x80)
        opcode = header[0] & 0x0F
        masked = bool(header[1] & 0x80)
        length = header[1] & 0x7F
        if header[0] & 0x70:
            msg = "client set RSV bits without negotiating an extension"
            raise MockProtocolError(msg)
        if length == 126:
            length = struct.unpack("!H", await reader.readexactly(2))[0]
        elif length == 127:
            length = struct.unpack("!Q", await reader.readexactly(8))[0]
        if length > MAX_FRAME_BYTES:
            msg = f"frame too large: {length} bytes"
            raise MockProtocolError(msg)
        if not masked:
            msg = "client frame is not masked (RFC 6455 violation)"
            raise MockProtocolError(msg)
        if opcode >= OPCODE_CLOSE and (not fin or length > 125):
            msg = "client sent an invalid control frame"
            raise MockProtocolError(msg)
        if not fin:
            msg = "client sent a fragmented data frame (spotic never fragments)"
            raise MockProtocolError(msg)

        mask = await reader.readexactly(4)
        data = await reader.readexactly(length)
        payload = bytes(byte ^ mask[index % 4] for index, byte in enumerate(data))
        return opcode, payload

    async def _handle_message(self, writer: asyncio.StreamWriter, payload: bytes) -> None:
        try:
            message = json.loads(payload.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            msg = f"invalid JSON payload: {exc}"
            raise MockProtocolError(msg) from exc
        if not isinstance(message, dict):
            msg = "JSON payload is not an object"
            raise MockProtocolError(msg)
        if message.get("type") != "command":
            msg = f"unexpected message type: {message.get('type')!r}"
            raise MockProtocolError(msg)

        command = message.get("command")
        if command == "get_auth_state":  # allowed before login; not a playback command
            await self._answer_auth_query(writer)
            return
        self.received.append(message)
        uri = message.get("uri")

        if not self._logged_in():
            await self._send_event(writer, {"type": "error", "message": "command requires authentication"})
            return
        if self.mode == MODE_ERROR or (uri is not None and uri in self.invalid_uris):
            await self._send_event(writer, {"type": "error", "message": self.error_message or f"invalid uri: {uri}"})
            return
        if command in self.failing_commands:
            await self._send_event(writer, {"type": "error", "message": f"cannot execute {command}"})
            return
        await self._answer_command(writer, command, message)

    def _logged_in(self) -> bool:
        if self.mode == MODE_UNAUTHENTICATED or self.quirk in {QUIRK_NO_AUTH_QUERY, QUIRK_CLOSE_ON_AUTH_QUERY}:
            return False
        return not (self.quirk == QUIRK_LOGIN_SETTLES and self.auth_queries < LOGIN_SETTLES_QUERIES)

    async def _answer_auth_query(self, writer: asyncio.StreamWriter) -> None:
        if self.quirk == QUIRK_CLOSE_ON_AUTH_QUERY:
            await self._write(writer, build_frame(OPCODE_CLOSE, struct.pack("!H", 1011)))
            return
        if self.quirk == QUIRK_NO_AUTH_QUERY:
            await self._send_event(writer, {"type": "error", "message": "unknown command: get_auth_state"})
            return
        self.auth_queries += 1
        auth = {"type": "auth_state", "logged_in": self._logged_in(), "is_active": True, "device_name": self.device_name}
        await self._send_event(writer, auth)

    @property
    def repeat_mode(self) -> str:
        """The ``options.repeat`` value Soloist reports for the two repeat flags."""
        if self.repeat_track:
            return "track"
        return "context" if self.repeat_context else "off"

    async def _answer_command(self, writer: asyncio.StreamWriter, command: object, message: dict[str, Any]) -> None:
        if command == "get_state":  # query command: answered by playback_state, no command_result
            options = {"shuffle": self.shuffle, "repeat": self.repeat_mode}
            snapshot = {"type": "playback_state", "status": self.playback_status, "is_active": True, "options": options}
            if self.item is not None:
                snapshot["item"] = self.item
            await self._send_event(writer, snapshot)
            return
        if command in TOGGLE_COMMANDS:
            enabled = message.get("enabled")
            if not isinstance(enabled, bool):  # Soloist insists on a JSON boolean
                await self._send_event(writer, {"type": "error", "message": f"{command}: enabled must be a boolean"})
                return
            setattr(self, TOGGLE_COMMANDS[str(command)], enabled)
        if command == "play":
            self.playback_status = "playing"
        elif command == "pause":
            self.playback_status = "paused"
        if self.quirk == QUIRK_EVENT_FLOOD:
            for index in range(100):
                await self._send_event(writer, {"type": "position_sync", "position": {"position_ms": index}})
            return
        if self.quirk == QUIRK_CLOSE_AFTER_COMMAND:
            await self._write(writer, build_frame(OPCODE_CLOSE, struct.pack("!H", 1000)))
            return

        # Asynchronous state events precede the acknowledgement: the client must
        # ignore them while waiting for command_result.
        await self._send_event(writer, {"type": "playback_changed", "status": self.playback_status, "is_active": True})
        if command in TOGGLE_COMMANDS:
            options = {"shuffle": self.shuffle, "repeat": self.repeat_mode}
            await self._send_event(writer, {"type": "options_changed", "options": options})
        await self._send_event(writer, {"type": "position_sync", "position": {"position_ms": 0}})
        if self.quirk == QUIRK_NO_RESULT:
            return
        if self.quirk == QUIRK_NOISE_EVENTS:
            await self._send_raw_text(writer, b"{broken")
            await self._send_event(writer, {"type": "track_changed", "item": {"uri": "spotify:track:x"}})
            await self._send_event(writer, {"type": "command_result", "command": "seek"})  # someone else's ack
        if self.quirk == QUIRK_WRONG_COMMAND_RESULT:
            await self._send_event(writer, {"type": "command_result", "command": "seek"})
            return  # the acknowledgement for *our* command never arrives
        if self.quirk == QUIRK_PING_BEFORE_RESULT:
            await self._write(writer, build_frame(OPCODE_PING, b"hb"))
        await self._send_event(writer, {"type": "command_result", "command": command})

    # ------------------------------------------------------------------ output

    async def _write(self, writer: asyncio.StreamWriter, data: bytes) -> None:
        if self.quirk == QUIRK_SPLIT_WRITES:
            for index in range(len(data)):
                writer.write(data[index : index + 1])
                await writer.drain()
                await asyncio.sleep(0)
            return
        writer.write(data)
        await writer.drain()

    async def _send_event(self, writer: asyncio.StreamWriter, event: dict[str, Any]) -> None:
        await self._send_raw_text(writer, json.dumps(event, separators=(",", ":")).encode("utf-8"))

    async def _send_raw_text(self, writer: asyncio.StreamWriter, payload: bytes) -> None:
        if self.quirk == QUIRK_FRAGMENTED and len(payload) >= 3:
            third = len(payload) // 3
            await self._write(writer, build_frame(OPCODE_TEXT, payload[:third], fin=False))
            await self._write(writer, build_frame(OPCODE_PING, b"mid"))  # control frames may interleave
            await self._write(writer, build_frame(OPCODE_CONTINUATION, payload[third : 2 * third], fin=False))
            await self._write(writer, build_frame(OPCODE_CONTINUATION, payload[2 * third :], fin=True))
            return
        masked = self.quirk == QUIRK_MASKED_SERVER_FRAME
        await self._write(writer, build_frame(OPCODE_TEXT, payload, masked=masked))


async def _amain(args: argparse.Namespace) -> int:
    server = MockSoloist(
        mode=args.mode,
        quirk=args.quirk,
        data_dir=Path(args.data_dir) if args.data_dir else None,
        invalid_uris=set(args.invalid_uri),
    )
    await server.start()
    print(json.dumps({"addr": server.addr, "port": server.port}), flush=True)
    stop_event = asyncio.Event()
    try:
        await stop_event.wait()
    except asyncio.CancelledError:
        pass
    finally:
        await server.stop()
    return 0


# ---------------------------------------------------------------- executable emulation


def _write_json(path: Path, value: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value), encoding="utf-8")


def _option_value(argv: Sequence[str], *names: str) -> str | None:
    for index, arg in enumerate(argv[:-1]):
        if arg in names:
            return argv[index + 1]
    return None


def _emulate_setup_key(argv: Sequence[str]) -> int:
    """`soloist setup-api-key [--data-dir D]`: read the key from stdin and store it."""
    data_dir = Path(_option_value(argv, "--data-dir", "-D") or "mock-soloist-data")
    key = sys.stdin.readline().strip()
    _write_json(data_dir / "credentials" / "setup_args.json", list(sys.argv))
    if not key:
        print("error: empty API key", file=sys.stderr)
        return 1
    if os.environ.get("MOCK_SOLOIST_SETUP_FAIL") == "1":
        if os.environ.get("MOCK_SOLOIST_ECHO_KEY") == "1":
            print(f"rejected key {key}", file=sys.stderr)  # hostile tool echoing the secret
        else:
            print("error: cannot store the key", file=sys.stderr)
        return 1
    (data_dir / "credentials").mkdir(parents=True, exist_ok=True)
    (data_dir / "credentials" / "api_key").write_text(key, encoding="utf-8")
    print("API key saved.")
    return 0


async def _run_daemon(data_dir: Path, bind_host: str, bind_port: int) -> int:
    environ = os.environ
    server = MockSoloist(
        mode=environ.get("MOCK_SOLOIST_MODE", MODE_NORMAL),
        quirk=environ.get("MOCK_SOLOIST_QUIRK", QUIRK_NONE),
        addr=bind_host,
        bind_port=bind_port,
    )
    stop_event = asyncio.Event()
    loop = asyncio.get_running_loop()

    def request_stop(*_: object) -> None:
        loop.call_soon_threadsafe(stop_event.set)

    for name in ("SIGTERM", "SIGINT", "SIGBREAK"):
        if hasattr(signal, name):
            signal.signal(getattr(signal, name), request_stop)

    await server.start()
    record_file = data_dir / "pid.record"
    record_file.write_text(str(environ.get("MOCK_SOLOIST_PID") or os.getpid()), encoding="utf-8")  # survives cleanup
    if environ.get("MOCK_SOLOIST_HELPER_PID"):  # helper copy started by the native launcher
        (data_dir / "helper.record").write_text(environ["MOCK_SOLOIST_HELPER_PID"], encoding="utf-8")
    pid_file = data_dir / "soloist.pid"
    pid_file.write_text(f"{environ.get('MOCK_SOLOIST_PID') or os.getpid()}" + chr(10), encoding="utf-8")
    await asyncio.sleep(int(environ.get("MOCK_SOLOIST_START_DELAY_MS", "0")) / 1000)
    if environ.get("MOCK_SOLOIST_HANG") != "1":  # HANG: never publish the endpoint
        server.data_dir = data_dir
        server.write_discovery_files()
    print(f"mock soloist ready on {server.addr}:{server.port}", flush=True)
    try:
        await stop_event.wait()
    finally:
        await server.stop()
        for name in ("soloist.pid", "ws.addr", "ws.port"):
            (data_dir / name).unlink(missing_ok=True)
    print("mock soloist stopped", flush=True)
    return 0


def _emulate_daemon(argv: Sequence[str]) -> int:
    environ = os.environ
    data_dir = Path(_option_value(argv, "-D", "--data-dir") or "mock-soloist-data")
    _write_json(data_dir / "daemon_args.json", list(sys.argv))
    if environ.get("MOCK_SOLOIST_EXPIRED_AT_START") == "1":
        print("build expired", file=sys.stderr, flush=True)
        return 10
    if environ.get("MOCK_SOLOIST_EXIT_CODE"):
        print("simulated startup failure", file=sys.stderr, flush=True)
        return int(environ["MOCK_SOLOIST_EXIT_CODE"])
    if _option_value(argv, "-k", "--api-key") is None and not (data_dir / "credentials" / "api_key").exists():
        print("error: API key setup is incomplete", file=sys.stderr, flush=True)
        return 1
    ws_endpoint = _option_value(argv, "-w", "--ws")
    if ws_endpoint is None:
        print("error: the mock only supports --ws", file=sys.stderr, flush=True)
        return 1
    host, _, port = ws_endpoint.rpartition(":")
    try:
        return asyncio.run(_run_daemon(data_dir, host, int(port)))
    except KeyboardInterrupt:
        return 0


def emulate_soloist(argv: Sequence[str]) -> int:
    """Behave like the real ``soloist`` executable (selected by ``MOCK_SOLOIST_EMULATE=1``).

    Environment knobs: ``MOCK_SOLOIST_EXPIRED`` (``--version`` exits 10),
    ``MOCK_SOLOIST_EXPIRED_AT_START`` (daemon exits 10), ``MOCK_SOLOIST_EXIT_CODE`` (daemon
    exits at once), ``MOCK_SOLOIST_HANG`` (never publish ws.addr/ws.port),
    ``MOCK_SOLOIST_START_DELAY_MS``, ``MOCK_SOLOIST_MODE``, ``MOCK_SOLOIST_QUIRK``,
    ``MOCK_SOLOIST_SETUP_FAIL`` / ``MOCK_SOLOIST_ECHO_KEY`` and ``MOCK_SOLOIST_PID``.
    """
    if "--version" in argv or "-V" in argv:
        if os.environ.get("MOCK_SOLOIST_EXPIRED") == "1":
            print("soloist: this build has expired", file=sys.stderr)
            return 10
        print("soloist 1.4.0-mock build 1 (20260101) (mock) (test/mock)")
        return 0
    if argv and argv[0] == "setup-api-key":
        return _emulate_setup_key(argv[1:])
    return _emulate_daemon(argv)


def main(argv: Sequence[str] | None = None) -> int:
    """Entry point for standalone runs."""
    if os.environ.get("MOCK_SOLOIST_EMULATE") == "1":
        return emulate_soloist(sys.argv[1:] if argv is None else argv)
    parser = argparse.ArgumentParser(description="Mock Spotify Soloist WebSocket server")
    parser.add_argument("--mode", choices=(MODE_NORMAL, MODE_UNAUTHENTICATED, MODE_ERROR), default=MODE_NORMAL)
    parser.add_argument("--quirk", choices=ALL_QUIRKS, default=QUIRK_NONE)
    parser.add_argument("--data-dir", help="Write ws.addr/ws.port into this directory")
    parser.add_argument("--invalid-uri", action="append", default=[], help="URI that must trigger an error event")
    args = parser.parse_args(argv)
    try:
        return asyncio.run(_amain(args))
    except KeyboardInterrupt:
        return 0


if __name__ == "__main__":
    sys.exit(main())
