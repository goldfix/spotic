"""End-to-end CLI tests: run the real spotic binary against tests/mock_soloist.py."""

from __future__ import annotations

import asyncio
import os
import shutil
import socket
import time
from pathlib import Path

import pytest
from mock_soloist import MODE_ERROR, MODE_UNAUTHENTICATED, MockSoloist

ROOT = Path(__file__).resolve().parents[1]
BINARY_NAMES = ("spotic.exe", "spotic")
# Isolated fake home so tests never touch the developer's ~/.spotic.
HOME_DIR = ROOT / "tmp" / "test-home"


def _locate_binary() -> Path:
    override = os.environ.get("SPOTIC_BIN")
    if override:
        candidate = Path(override)
        if candidate.is_file():
            return candidate
        pytest.fail(f"SPOTIC_BIN points to a missing file: {candidate}")

    for build_dir in sorted((ROOT / "tmp").glob("build*")):
        for name in BINARY_NAMES:
            candidate = build_dir / name
            if candidate.is_file():
                return candidate
    pytest.skip("spotic binary not found; build it first (see README build instructions)")


SPOTIC_BIN = _locate_binary()


def _clean_env(extra: dict[str, str] | None = None) -> dict[str, str]:
    """Inherit the environment but drop SPOTIC_* and use an isolated HOME."""
    env = {key: value for key, value in os.environ.items() if not key.startswith("SPOTIC_")}
    env["HOME"] = str(HOME_DIR)
    env["USERPROFILE"] = str(HOME_DIR)
    if extra:
        env.update(extra)
    return env


async def run_spotic(
    *args: str,
    env_extra: dict[str, str] | None = None,
    limit_seconds: float = 20.0,
) -> tuple[int, str, str]:
    """Run the binary and return (exit_code, stdout, stderr)."""
    process = await asyncio.create_subprocess_exec(
        str(SPOTIC_BIN),
        *args,
        stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.PIPE,
        env=_clean_env(env_extra),
    )
    try:
        stdout, stderr = await asyncio.wait_for(process.communicate(), limit_seconds)
    except TimeoutError:
        process.kill()
        await process.wait()
        pytest.fail(f"spotic {args} did not terminate within {limit_seconds}s")
    return process.returncode, stdout.decode(errors="replace"), stderr.decode(errors="replace")


async def _with_mock(*args: str, mode: str = "normal", invalid_uris: set[str] | None = None) -> tuple[int, str, str, MockSoloist]:
    async with MockSoloist(mode=mode, invalid_uris=invalid_uris or set()) as server:
        code, out, err = await run_spotic(
            *args,
            "--addr",
            server.addr,
            "--port",
            str(server.port),
        )
    return code, out, err, server


async def test_play_canonical_uri() -> None:
    code, _out, err, server = await _with_mock("play", "spotify:track:4cOdK2wGLETKBW3PvgPWqT")

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play", "uri": "spotify:track:4cOdK2wGLETKBW3PvgPWqT"}]
    assert server.protocol_errors == []


async def test_play_rejects_web_url_without_connecting() -> None:
    code, _out, err, server = await _with_mock("play", "https://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT")

    assert code == 1
    assert "invalid Spotify URI" in err
    assert server.connections == 0
    assert server.received == []


async def test_play_resume_without_uri() -> None:
    code, _out, err, server = await _with_mock("play")

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play"}]


async def test_stop_sends_pause() -> None:
    code, _out, err, server = await _with_mock("stop")

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "pause"}]


async def test_discovery_via_data_dir(tmp_path: Path) -> None:
    async with MockSoloist(data_dir=tmp_path) as server:
        code, _out, err = await run_spotic("play", "--data-dir", str(tmp_path))

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play"}]
    assert (tmp_path / "ws.addr").is_file()
    assert (tmp_path / "ws.port").is_file()


async def test_discovery_via_default_home_data_dir() -> None:
    shutil.rmtree(HOME_DIR, ignore_errors=True)
    data_dir = HOME_DIR / ".spotic" / "data"

    async with MockSoloist(data_dir=data_dir) as server:
        code, _out, err = await run_spotic("play")

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play"}]


async def test_home_working_dirs_created() -> None:
    shutil.rmtree(HOME_DIR, ignore_errors=True)

    # Informational commands must not create anything.
    version_code, _version_out, _ = await run_spotic("--version")
    assert version_code == 0
    assert not (HOME_DIR / ".spotic").exists()

    code, _out, err, _server = await _with_mock("stop")

    assert code == 0, err
    assert (HOME_DIR / ".spotic" / "data").is_dir()
    assert (HOME_DIR / ".spotic" / "cache").is_dir()


async def test_discovery_via_environment() -> None:
    async with MockSoloist() as server:
        code, _out, err = await run_spotic(
            "stop",
            env_extra={"SPOTIC_WS_ADDR": server.addr, "SPOTIC_WS_PORT": str(server.port)},
        )

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "pause"}]


async def test_unauthenticated_soloist_exits_3() -> None:
    code, _out, err, server = await _with_mock("play", mode=MODE_UNAUTHENTICATED)

    assert code == 3
    assert "not logged in" in err.lower()
    assert server.received == []


async def test_server_error_event_exits_3() -> None:
    failing_uri = "spotify:track:4cOdK2wGLETKBW3PvgPWqT"
    code, _out, err, server = await _with_mock(
        "play",
        failing_uri,
        mode=MODE_ERROR,
        invalid_uris={failing_uri},
    )

    assert code == 3
    assert "soloist error" in err.lower()
    assert len(server.received) == 1


async def test_invalid_uri_does_not_open_socket() -> None:
    code, _out, err, server = await _with_mock("play", 'spotify:track:bad"uri')

    assert code == 1
    assert "invalid Spotify URI" in err
    assert server.connections == 0


async def test_unreachable_port_exits_2() -> None:
    probe = socket.socket()
    probe.bind(("127.0.0.1", 0))
    unused_port = probe.getsockname()[1]
    probe.close()

    started = time.monotonic()
    code, _out, err = await run_spotic(
        "stop",
        "--addr",
        "127.0.0.1",
        "--port",
        str(unused_port),
        "--timeout",
        "800",
    )
    elapsed = time.monotonic() - started

    assert code == 2, err
    assert "cannot connect" in err.lower()
    assert elapsed < 10.0


async def test_help_and_version() -> None:
    help_code, help_out, _ = await run_spotic("--help")
    version_code, version_out, _ = await run_spotic("--version")

    assert help_code == 0
    assert "Usage: spotic" in help_out
    assert version_code == 0
    assert version_out.startswith("spotic ")


async def test_missing_command_exits_1() -> None:
    code, _out, err = await run_spotic()

    assert code == 1
    assert "missing command" in err


async def test_malformed_port_is_rejected() -> None:
    code, _out, err = await run_spotic("stop", "--port", "70000")

    assert code == 1
    assert "invalid --port" in err
