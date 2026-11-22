"""RFC 6455 mock server simulating Spotify Soloist for spotic integration tests.

Standard library only (asyncio/hashlib/base64/json/struct), so `uv run pytest`
works without extra downloads. The mock can run in-process (used by the pytest
suite) or standalone:

    uv run python tests/mock_soloist.py --mode normal --data-dir tmp/mock-state

Standalone mode prints one JSON line with the bound endpoint, then serves until
interrupted.
"""

from __future__ import annotations

import argparse
import asyncio
import base64
import contextlib
import hashlib
import json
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


class MockProtocolError(RuntimeError):
    """Raised when the client violates RFC 6455 or the Soloist protocol."""


def compute_accept_key(client_key: str) -> str:
    """Return Base64(SHA1(client_key + RFC 6455 GUID))."""
    digest = hashlib.sha1((client_key + WS_GUID).encode("ascii")).digest()  # noqa: S324
    return base64.b64encode(digest).decode("ascii")


def build_frame(opcode: int, payload: bytes = b"") -> bytes:
    """Encode an unmasked, unfragmented server frame."""
    header = bytearray([0x80 | opcode])
    length = len(payload)
    if length < 126:
        header.append(length)
    elif length <= 0xFFFF:
        header.append(126)
        header.extend(struct.pack("!H", length))
    else:
        header.append(127)
        header.extend(struct.pack("!Q", length))
    return bytes(header) + payload


@dataclass
class MockSoloist:
    """In-process Soloist stand-in with configurable behaviours."""

    mode: str = MODE_NORMAL
    data_dir: Path | None = None
    invalid_uris: set[str] = field(default_factory=set)
    send_playback_state: bool = True
    device_name: str = "spotic-mock"
    addr: str = "127.0.0.1"
    port: int = 0
    connections: int = 0
    received: list[dict[str, Any]] = field(default_factory=list)
    protocol_errors: list[str] = field(default_factory=list)
    _server: asyncio.AbstractServer | None = None

    async def __aenter__(self) -> MockSoloist:
        await self.start()
        return self

    async def __aexit__(self, *exc_info: object) -> None:
        await self.stop()

    async def start(self) -> None:
        """Bind to an ephemeral port and start serving."""
        self._server = await asyncio.start_server(self._handle_client, self.addr, 0)
        sockets = self._server.sockets
        if not sockets:
            msg = "mock Soloist failed to bind a socket"
            raise RuntimeError(msg)
        self.port = int(sockets[0].getsockname()[1])
        if self.data_dir is not None:
            self._write_discovery_files()

    async def stop(self) -> None:
        """Stop serving; safe to call more than once."""
        if self._server is not None:
            self._server.close()
            await self._server.wait_closed()
            self._server = None

    def _write_discovery_files(self) -> None:
        assert self.data_dir is not None
        self.data_dir.mkdir(parents=True, exist_ok=True)
        (self.data_dir / "ws.addr").write_text(f"{self.addr}\n", encoding="utf-8")
        (self.data_dir / "ws.port").write_text(f"{self.port}\n", encoding="utf-8")

    async def _handle_client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        self.connections += 1
        try:
            await self._handshake(reader, writer)
            await self._send_event(
                writer,
                {
                    "type": "auth_state",
                    "logged_in": self.mode != MODE_UNAUTHENTICATED,
                    "is_active": True,
                    "device_name": self.device_name,
                },
            )
            if self.mode != MODE_UNAUTHENTICATED and self.send_playback_state:
                await self._send_event(writer, {"type": "playback_state", "status": "paused", "is_active": True})
            await self._serve_frames(reader, writer)
        except (ConnectionError, asyncio.IncompleteReadError):
            pass
        except MockProtocolError as exc:
            self.protocol_errors.append(str(exc))
        finally:
            writer.close()
            with contextlib.suppress(ConnectionError):
                await writer.wait_closed()

    async def _handshake(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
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

        key = headers.get("sec-websocket-key")
        if not key:
            msg = "missing Sec-WebSocket-Key header"
            raise MockProtocolError(msg)
        if headers.get("upgrade", "").lower() != "websocket":
            msg = "missing Upgrade: websocket header"
            raise MockProtocolError(msg)

        response = f"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {compute_accept_key(key)}\r\n\r\n"
        writer.write(response.encode("ascii"))
        await writer.drain()

    async def _serve_frames(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        while True:
            frame = await self._read_frame(reader)
            if frame is None:
                return
            opcode, payload = frame
            if opcode == OPCODE_CLOSE:
                writer.write(build_frame(OPCODE_CLOSE, payload[:2]))
                await writer.drain()
                return
            if opcode == OPCODE_PING:
                writer.write(build_frame(OPCODE_PONG, payload))
                await writer.drain()
                continue
            if opcode == OPCODE_PONG:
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
        if opcode >= OPCODE_CLOSE and not fin:
            msg = "client sent a fragmented control frame"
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

        self.received.append(message)
        command = message.get("command")
        uri = message.get("uri")

        if self.mode == MODE_UNAUTHENTICATED:
            await self._send_event(writer, {"type": "error", "message": "command requires authentication"})
            return
        if self.mode == MODE_ERROR or (uri is not None and uri in self.invalid_uris):
            await self._send_event(writer, {"type": "error", "message": f"invalid uri: {uri}"})
            return

        # Asynchronous state events precede the acknowledgement: the client must
        # ignore them while waiting for command_result.
        await self._send_event(writer, {"type": "playback_changed", "status": "playing", "is_active": True})
        await self._send_event(writer, {"type": "position_sync", "position_ms": 0})
        await self._send_event(writer, {"type": "command_result", "command": command})

    async def _send_event(self, writer: asyncio.StreamWriter, event: dict[str, Any]) -> None:
        payload = json.dumps(event, separators=(",", ":")).encode("utf-8")
        writer.write(build_frame(OPCODE_TEXT, payload))
        await writer.drain()


async def _amain(args: argparse.Namespace) -> int:
    server = MockSoloist(
        mode=args.mode,
        data_dir=Path(args.data_dir) if args.data_dir else None,
        invalid_uris=set(args.invalid_uri),
    )
    await server.start()
    endpoint = {"addr": server.addr, "port": server.port}
    print(json.dumps(endpoint), flush=True)
    stop_event = asyncio.Event()
    try:
        await stop_event.wait()
    except asyncio.CancelledError:
        pass
    finally:
        await server.stop()
    return 0


def main(argv: Sequence[str] | None = None) -> int:
    """Entry point for standalone runs."""
    parser = argparse.ArgumentParser(description="Mock Spotify Soloist WebSocket server")
    parser.add_argument("--mode", choices=(MODE_NORMAL, MODE_UNAUTHENTICATED, MODE_ERROR), default=MODE_NORMAL)
    parser.add_argument("--data-dir", help="Write ws.addr/ws.port into this directory")
    parser.add_argument("--invalid-uri", action="append", default=[], help="URI that must trigger an error event")
    args = parser.parse_args(argv)
    try:
        return asyncio.run(_amain(args))
    except KeyboardInterrupt:
        return 0


if __name__ == "__main__":
    sys.exit(main())
