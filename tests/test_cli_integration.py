"""End-to-end CLI tests: run the real spotic binary against tests/mock_soloist.py.

Coverage map (spec section 7.3 items are marked [7.3.n]):

* command flow: play/resume/stop, server error, unauthenticated      [1,3,4,6]
* input validation without opening a socket                           [2,7]
* endpoint discovery and its precedence rules                         [5]
* network failures and timeouts                                       [8]
* WebSocket robustness against a misbehaving server (mock "quirks")
* CLI argument parsing and ``~/.spotic`` provisioning side effects
"""

from __future__ import annotations

import asyncio
import base64
import shutil
import socket
import sys
import time
from pathlib import Path

import pytest
from mock_soloist import (
    LOGIN_SETTLES_QUERIES,
    MODE_ERROR,
    MODE_UNAUTHENTICATED,
    QUIRK_AUTH_LATE,
    QUIRK_BAD_ACCEPT,
    QUIRK_CLOSE_AFTER_COMMAND,
    QUIRK_CLOSE_AFTER_HANDSHAKE,
    QUIRK_CLOSE_ON_AUTH_QUERY,
    QUIRK_DROP_AFTER_HANDSHAKE,
    QUIRK_EVENT_FLOOD,
    QUIRK_FRAGMENTED,
    QUIRK_KEEPALIVE_UPGRADE,
    QUIRK_LIMIT_FRAME,
    QUIRK_LOGIN_SETTLES,
    QUIRK_MASKED_SERVER_FRAME,
    QUIRK_NO_AUTH_QUERY,
    QUIRK_NO_RESULT,
    QUIRK_NO_UPGRADE_HEADER,
    QUIRK_NOISE_EVENTS,
    QUIRK_NON_101,
    QUIRK_OVERSIZED_FRAME,
    QUIRK_PING_BEFORE_RESULT,
    QUIRK_SILENT,
    QUIRK_SPLIT_WRITES,
    QUIRK_WRONG_COMMAND_RESULT,
    MockSoloist,
)
from spotic_harness import HOME_DIR, run_spotic

TRACK_URI = "spotify:track:4cOdK2wGLETKBW3PvgPWqT"
IS_WINDOWS = sys.platform == "win32"


async def _with_mock(
    *args: str,
    mode: str = "normal",
    quirk: str = "none",
    invalid_uris: set[str] | None = None,
    error_message: str | None = None,
    extra_args: tuple[str, ...] = (),
) -> tuple[int, str, str, MockSoloist]:
    """Start a mock Soloist, point spotic at it via flags, and run one command."""
    async with MockSoloist(mode=mode, quirk=quirk, invalid_uris=invalid_uris or set(), error_message=error_message) as server:
        code, out, err = await run_spotic(*args, "--addr", server.addr, "--port", str(server.port), *extra_args)
    return code, out, err, server


def unused_port() -> int:
    """Return a loopback TCP port that nothing is listening on."""
    probe = socket.socket()
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
    probe.close()
    return port


@pytest.fixture(autouse=True)
def _fresh_home() -> None:
    """Every test starts without ~/.spotic so provisioning side effects are observable."""
    shutil.rmtree(HOME_DIR, ignore_errors=True)
    HOME_DIR.mkdir(parents=True, exist_ok=True)


# ---------------------------------------------------------------- [7.3.1-4,6]


async def test_play_canonical_uri() -> None:
    code, out, err, server = await _with_mock("play", TRACK_URI)

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play", "uri": TRACK_URI}]
    assert server.protocol_errors == []
    assert TRACK_URI in out


@pytest.mark.parametrize("kind", ["track", "album", "playlist", "episode", "artist"])
async def test_play_every_playable_type(kind: str) -> None:
    uri = f"spotify:{kind}:37i9dQZF1DXcBWIGoYBM5M"
    code, out, err, server = await _with_mock("play", uri)

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play", "uri": uri}]
    assert f"playing {uri} ({kind})" in out


@pytest.mark.parametrize("seed", ["artist", "track"])
async def test_play_station_uri(seed: str) -> None:
    """Radio URIs (spotify:station:<seed>:<id>) reach Soloist unchanged, labelled with their two-part type."""
    uri = f"spotify:station:{seed}:4tZwfgrHOc3mvqYlEYSvVi"
    code, out, err, server = await _with_mock("play", uri)

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play", "uri": uri}]
    assert f"playing {uri} (station:{seed})" in out
    assert server.protocol_errors == []


async def test_play_resume_without_uri() -> None:
    code, out, err, server = await _with_mock("play")

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play"}]
    assert "resumed" in out
    assert server.protocol_errors == []


async def test_stop_sends_pause() -> None:
    code, out, err, server = await _with_mock("stop")

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "pause"}]
    assert "paused" in out
    assert server.protocol_errors == []


async def test_client_handshake_and_close_are_rfc6455_compliant() -> None:
    code, _out, err, server = await _with_mock("stop")
    await asyncio.wait_for(server.close_received.wait(), 2.0)  # client sends a Close frame

    assert code == 0, err
    request = server.handshake_request
    assert request["sec-websocket-version"] == "13"
    assert request["upgrade"].lower() == "websocket"
    assert "upgrade" in request["connection"].lower()
    assert request["host"] == f"{server.addr}:{server.port}"
    assert len(base64.b64decode(request["sec-websocket-key"])) == 16
    assert server.protocol_errors == []  # every client frame was masked


async def test_server_error_event_exits_3() -> None:
    code, _out, err, server = await _with_mock("play", TRACK_URI, mode=MODE_ERROR, invalid_uris={TRACK_URI})

    assert code == 3
    assert "soloist error" in err.lower()
    assert "invalid uri" in err
    assert len(server.received) == 1


async def test_server_error_message_is_sanitised() -> None:
    hostile = "boom \x1b[31mred\x07 \x1b]0;pwned\x07"
    code, _out, err, _server = await _with_mock("stop", mode=MODE_ERROR, error_message=hostile)

    assert code == 3
    assert "\x1b" not in err
    assert "\x07" not in err
    assert "boom" in err


async def test_unauthenticated_soloist_exits_3_after_the_login_grace_period() -> None:
    started = time.monotonic()
    code, _out, err, server = await _with_mock("play", mode=MODE_UNAUTHENTICATED)

    assert code == 3
    assert "not logged in" in err.lower()
    assert "pair" in err.lower()
    assert "Connect to a device" in err
    assert server.auth_queries >= 3  # it kept asking before giving up
    assert time.monotonic() - started >= 2.5  # SOLOIST_LOGIN_GRACE_MS is 3 s
    assert server.received == []  # no command is sent to an unauthenticated Soloist


# ------------------------------------------------------- input validation [7.3.2,7]


@pytest.mark.parametrize(
    "uri",
    [
        "https://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT",
        "http://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT",
        'spotify:track:bad"uri',
        "spotify:track:bad\\uri",
        "spotify:user:foo",
        "spotify:show:4rOoJ6Egrf8K2IrywzwOMk",
        "spotify:station:4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:station:album:4m2880jivSbbyEGAKfITCa",
        "spotify:station:artist:",
        'spotify:station:artist:bad"id',
        "spotify:station:artist:a:b",
        "spotify:station:track:" + "a" * 65,
        "spotify:STATION:artist:4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:track:",
        "spotify:track:abc:def",
        "spotify:track:" + "a" * 65,
        "SPOTIFY:track:4cOdK2wGLETKBW3PvgPWqT",
        "spotify:track:a b",
        "",
    ],
)
async def test_invalid_uri_is_rejected_without_side_effects(uri: str) -> None:
    async with MockSoloist() as server:
        code, _out, err = await run_spotic("play", uri, "--addr", server.addr, "--port", str(server.port))

    assert code == 1
    assert "invalid spotify uri" in err.lower()
    assert server.connections == 0
    assert not (HOME_DIR / ".spotic").exists()


async def test_no_command_starts_the_tui_which_needs_a_terminal() -> None:
    """Iteration 4.2: `spotic` alone is the TUI; without a terminal it refuses and touches nothing."""
    async with MockSoloist() as server:
        code, out, err = await run_spotic("--addr", server.addr, "--port", str(server.port))

    assert code == 1
    assert "interactive terminal required for TUI" in err
    assert "missing command" not in err
    assert out == ""
    assert server.connections == 0
    assert not (HOME_DIR / ".spotic").exists()


# ---------------------------------------------------------------- CLI parsing


@pytest.mark.parametrize(
    ("args", "message"),
    [
        (("bogus",), "unknown command"),
        (("--bogus", "stop"), "unknown option"),
        (("-x", "stop"), "unknown option"),
        (("play", TRACK_URI, "extra"), "unexpected argument"),
        (("stop", "extra"), "unexpected argument"),
        (("stop", "--addr"), "requires a value"),
        (("stop", "--port"), "requires a value"),
        (("stop", "--data-dir"), "requires a value"),
        (("stop", "--timeout"), "requires a value"),
        (("stop", "--timeout", "0"), "invalid --timeout"),
        (("stop", "--timeout", "abc"), "invalid --timeout"),
        (("stop", "--timeout", "-5"), "invalid --timeout"),
        (("stop", "--timeout", "999999999"), "invalid --timeout"),
        (("stop", "--port", "0"), "invalid --port"),
        (("stop", "--port", "65536"), "invalid --port"),
        (("stop", "--port", "70000"), "invalid --port"),
        (("stop", "--port", "-1"), "invalid --port"),
        (("stop", "--port", "80a"), "invalid --port"),
        (("stop", "--port", " 80"), "invalid --port"),
        (("stop", "--port", ""), "invalid --port"),
        (("stop", "--addr", "bad host"), "invalid endpoint address"),
        (("stop", "--addr", 'x"y'), "invalid endpoint address"),
        (("stop", "--addr", "a/b"), "invalid endpoint address"),
        (("stop", "--addr", "a\r\nHost: evil"), "invalid endpoint address"),
        (("stop", "--addr", ""), "invalid endpoint address"),
        (("stop", "--addr", "a" * 254), "too long"),
    ],
)
async def test_bad_arguments_exit_1_without_side_effects(args: tuple[str, ...], message: str) -> None:
    # An explicit valid port keeps the failure attributable to the argument under test.
    code, _out, err = await run_spotic(*args, env_extra={"SPOTIC_WS_PORT": "9"})

    assert code == 1, err
    assert message in err.lower() or message in err
    assert not (HOME_DIR / ".spotic").exists()  # a rejected command must leave nothing behind


async def test_help_and_version() -> None:
    help_code, help_out, _ = await run_spotic("--help")
    short_code, short_out, _ = await run_spotic("-h")
    trailing_code, trailing_out, _ = await run_spotic("stop", "--help")
    version_code, version_out, _ = await run_spotic("--version")
    short_version_code, short_version_out, _ = await run_spotic("-v")

    assert help_code == short_code == trailing_code == 0
    for text in (help_out, short_out, trailing_out):
        assert "Usage: spotic" in text
        for flag in ("--addr", "--port", "--data-dir", "--timeout", "--help", "--version"):
            assert flag in text
    assert version_code == short_version_code == 0
    assert version_out.startswith("spotic ")
    assert version_out == short_version_out
    assert not (HOME_DIR / ".spotic").exists()  # informational commands create nothing


# ----------------------------------------------------------- endpoint discovery [7.3.5]


async def test_discovery_via_data_dir(tmp_path: Path) -> None:
    async with MockSoloist(data_dir=tmp_path) as server:
        code, _out, err = await run_spotic("play", "--data-dir", str(tmp_path))

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play"}]
    assert (tmp_path / "ws.addr").is_file()
    assert (tmp_path / "ws.port").is_file()


async def test_discovery_via_default_home_data_dir() -> None:
    data_dir = HOME_DIR / ".spotic" / "data"

    async with MockSoloist(data_dir=data_dir) as server:
        code, _out, err = await run_spotic("play")

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play"}]


async def test_discovery_via_environment_data_dir(tmp_path: Path) -> None:
    async with MockSoloist(data_dir=tmp_path) as server:
        code, _out, err = await run_spotic("stop", env_extra={"SPOTIC_SOLOIST_DATA_DIR": str(tmp_path)})

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "pause"}]


async def test_data_dir_flag_beats_data_dir_environment(tmp_path: Path) -> None:
    stale_dir = tmp_path / "stale"
    stale_dir.mkdir()
    (stale_dir / "ws.port").write_text(f"{unused_port()}\n", encoding="utf-8")

    async with MockSoloist(data_dir=tmp_path / "live") as server:
        code, _out, err = await run_spotic(
            "stop",
            "--data-dir",
            str(tmp_path / "live"),
            env_extra={"SPOTIC_SOLOIST_DATA_DIR": str(stale_dir)},
        )

    assert code == 0, err
    assert len(server.received) == 1


async def test_discovery_via_environment() -> None:
    async with MockSoloist() as server:
        code, _out, err = await run_spotic(
            "stop",
            env_extra={"SPOTIC_WS_ADDR": server.addr, "SPOTIC_WS_PORT": str(server.port)},
        )

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "pause"}]


async def test_flags_beat_environment() -> None:
    async with MockSoloist() as server:
        code, _out, err = await run_spotic(
            "stop",
            "--addr",
            server.addr,
            "--port",
            str(server.port),
            env_extra={"SPOTIC_WS_ADDR": "127.0.0.1", "SPOTIC_WS_PORT": str(unused_port())},
        )

    assert code == 0, err
    assert len(server.received) == 1


async def test_environment_beats_discovery_files(tmp_path: Path) -> None:
    (tmp_path / "ws.addr").write_text("127.0.0.1\n", encoding="utf-8")
    (tmp_path / "ws.port").write_text(f"{unused_port()}\n", encoding="utf-8")

    async with MockSoloist() as server:
        code, _out, err = await run_spotic(
            "stop",
            "--data-dir",
            str(tmp_path),
            env_extra={"SPOTIC_WS_PORT": str(server.port)},
        )

    assert code == 0, err
    assert len(server.received) == 1


async def test_fields_are_resolved_independently(tmp_path: Path) -> None:
    """--addr from the CLI, port from the discovery file."""
    async with MockSoloist(data_dir=tmp_path) as server:
        (tmp_path / "ws.addr").write_text("203.0.113.1\n", encoding="utf-8")  # unreachable, must be overridden
        code, _out, err = await run_spotic("stop", "--addr", "127.0.0.1", "--data-dir", str(tmp_path))

    assert code == 0, err
    assert len(server.received) == 1


async def test_discovery_files_tolerate_whitespace(tmp_path: Path) -> None:
    async with MockSoloist() as server:
        (tmp_path / "ws.addr").write_bytes(b"  127.0.0.1\r\n\r\n")
        (tmp_path / "ws.port").write_bytes(f"\t{server.port} \r\n".encode())
        code, _out, err = await run_spotic("stop", "--data-dir", str(tmp_path))

    assert code == 0, err
    assert len(server.received) == 1


async def test_port_file_alone_defaults_address_to_loopback(tmp_path: Path) -> None:
    async with MockSoloist() as server:
        (tmp_path / "ws.port").write_text(f"{server.port}\n", encoding="utf-8")
        code, _out, err = await run_spotic("stop", "--data-dir", str(tmp_path))

    assert code == 0, err
    assert len(server.received) == 1


@pytest.mark.parametrize("wildcard", ["0.0.0.0", "::"])  # noqa: S104 - test data, never bound
async def test_wildcard_bind_address_is_mapped_to_loopback(tmp_path: Path, wildcard: str) -> None:
    """Soloist writes its *bind* address; a wildcard must still be connectable."""
    async with MockSoloist() as server:
        (tmp_path / "ws.addr").write_text(f"{wildcard}\n", encoding="utf-8")
        (tmp_path / "ws.port").write_text(f"{server.port}\n", encoding="utf-8")
        code, _out, err = await run_spotic("stop", "--data-dir", str(tmp_path), limit_seconds=20.0)

    if wildcard == "::":
        # The mock only listens on IPv4 loopback, so ::1 is refused: the address
        # must have been accepted and mapped (exit 2), not rejected as malformed (exit 1).
        assert code == 2, err
        assert "ws://::1:" in err
    else:
        assert code == 0, err
        assert len(server.received) == 1


@pytest.mark.parametrize(
    ("port_text", "message"),
    [("abc", "invalid port"), ("0", "invalid port"), ("70000", "invalid port"), ("-1", "invalid port"), ("", "cannot read"), ("1" * 300, "cannot read")],
)
async def test_malformed_port_file_exits_1(tmp_path: Path, port_text: str, message: str) -> None:
    (tmp_path / "ws.port").write_text(port_text, encoding="utf-8")

    code, _out, err = await run_spotic("stop", "--data-dir", str(tmp_path))

    assert code == 1, err
    assert message in err.lower()


@pytest.mark.parametrize("addr_text", ["bad host", 'x"y', "a/b", "", "a" * 300])
async def test_malformed_addr_file_exits_1(tmp_path: Path, addr_text: str) -> None:
    (tmp_path / "ws.addr").write_text(addr_text, encoding="utf-8")
    (tmp_path / "ws.port").write_text("9\n", encoding="utf-8")

    code, _out, err = await run_spotic("stop", "--data-dir", str(tmp_path))

    assert code == 1, err
    assert "ws.addr" in err


@pytest.mark.parametrize(("name", "value"), [("SPOTIC_WS_PORT", "99999"), ("SPOTIC_WS_PORT", "x"), ("SPOTIC_WS_ADDR", "bad host")])
async def test_malformed_environment_exits_1(name: str, value: str) -> None:
    env = {"SPOTIC_WS_PORT": "9"} | {name: value}
    code, _out, err = await run_spotic("stop", env_extra=env)

    assert code == 1, err
    assert name in err or "invalid" in err


async def test_hostname_with_multiple_addresses_connects() -> None:
    """'localhost' may resolve to ::1 first; the IPv4 candidate must still be tried in time."""
    async with MockSoloist() as server:
        code, _out, err = await run_spotic("stop", "--addr", "localhost", "--port", str(server.port), "--timeout", "3000")

    assert code == 0, err
    assert len(server.received) == 1


# ----------------------------------------------------------- network failures [7.3.8]


async def test_unreachable_port_exits_2_within_timeout() -> None:
    started = time.monotonic()
    code, _out, err = await run_spotic("stop", "--addr", "127.0.0.1", "--port", str(unused_port()), "--timeout", "800")
    elapsed = time.monotonic() - started

    assert code == 2, err
    assert "cannot connect" in err.lower()
    assert elapsed < 10.0


async def test_unresolvable_host_exits_2() -> None:
    code, _out, err = await run_spotic("stop", "--addr", "no-such-host.invalid", "--port", "9", "--timeout", "2000")

    assert code == 2, err
    assert "cannot connect" in err.lower()


async def test_ipv6_loopback_literal_is_accepted_as_address() -> None:
    code, _out, err = await run_spotic("stop", "--addr", "::1", "--port", str(unused_port()), "--timeout", "800")

    assert code == 2, err  # refused, not rejected as malformed
    assert "ws://::1:" in err


# -------------------------------------------------- WebSocket robustness (quirks)

# Server misbehaviour that must end in a clean, bounded failure.
FAILING_QUIRKS = [
    (QUIRK_BAD_ACCEPT, 2),
    (QUIRK_NON_101, 2),
    (QUIRK_NO_UPGRADE_HEADER, 2),
    (QUIRK_MASKED_SERVER_FRAME, 2),
    (QUIRK_OVERSIZED_FRAME, 2),
    (QUIRK_CLOSE_AFTER_HANDSHAKE, 2),
    (QUIRK_DROP_AFTER_HANDSHAKE, 2),
    (QUIRK_CLOSE_AFTER_COMMAND, 2),
    (QUIRK_SILENT, 2),
    (QUIRK_NO_RESULT, 2),
    (QUIRK_WRONG_COMMAND_RESULT, 2),
    (QUIRK_EVENT_FLOOD, 3),
]


@pytest.mark.parametrize(("quirk", "expected_code"), FAILING_QUIRKS)
async def test_misbehaving_server_fails_cleanly(quirk: str, expected_code: int) -> None:
    started = time.monotonic()
    code, _out, err, server = await _with_mock("stop", quirk=quirk, extra_args=("--timeout", "700"))
    elapsed = time.monotonic() - started

    assert code == expected_code, err
    assert err.strip(), "a failure must explain itself on stderr"
    assert elapsed < 8.0  # bounded by the socket timeout, never a hang
    assert server.protocol_errors == []


# Server oddities a robust client must tolerate.
@pytest.mark.parametrize(
    "quirk",
    [
        QUIRK_FRAGMENTED,
        QUIRK_PING_BEFORE_RESULT,
        QUIRK_NOISE_EVENTS,
        QUIRK_AUTH_LATE,
        QUIRK_SPLIT_WRITES,
        QUIRK_LIMIT_FRAME,
        QUIRK_KEEPALIVE_UPGRADE,
    ],
)
async def test_tolerated_server_behaviour_succeeds(quirk: str) -> None:
    code, _out, err, server = await _with_mock("play", TRACK_URI, quirk=quirk)

    assert code == 0, err
    assert server.received == [{"type": "command", "command": "play", "uri": TRACK_URI}]
    assert server.protocol_errors == []


async def test_ping_is_answered_with_matching_pong() -> None:
    code, _out, err, server = await _with_mock("stop", quirk=QUIRK_PING_BEFORE_RESULT)
    await asyncio.sleep(0.2)

    assert code == 0, err
    assert server.pongs == [b"hb"]


async def test_ping_between_fragments_is_answered() -> None:
    code, _out, err, server = await _with_mock("stop", quirk=QUIRK_FRAGMENTED)
    await asyncio.sleep(0.2)

    assert code == 0, err
    assert server.pongs
    assert set(server.pongs) == {b"mid"}


async def test_unauthenticated_state_is_detected_through_noise() -> None:
    code, _out, err, server = await _with_mock("play", mode=MODE_UNAUTHENTICATED, quirk=QUIRK_NOISE_EVENTS)

    assert code == 3
    assert "not logged in" in err.lower()
    assert server.received == []


async def test_session_still_restoring_is_waited_for() -> None:
    """Right after a daemon start Soloist first says logged_in=false while the stored session restores."""
    code, _out, err, server = await _with_mock("play", quirk=QUIRK_LOGIN_SETTLES)

    assert code == 0, err
    assert server.auth_queries == LOGIN_SETTLES_QUERIES  # polled until the session showed up
    assert server.received == [{"type": "command", "command": "play"}]


async def test_connection_closed_during_the_login_recheck_exits_2() -> None:
    code, _out, err, server = await _with_mock("play", quirk=QUIRK_CLOSE_ON_AUTH_QUERY)

    assert code == 2
    assert "no response from Soloist" in err
    assert server.received == []


async def test_soloist_rejecting_get_auth_state_is_not_waited_for() -> None:
    started = time.monotonic()
    code, _out, err, server = await _with_mock("play", quirk=QUIRK_NO_AUTH_QUERY)

    assert code == 3
    assert "not logged in" in err.lower()
    assert server.auth_queries == 0
    assert time.monotonic() - started < 2.5  # one rejected query, no grace period
    assert server.received == []


# ----------------------------------------------------- ~/.spotic provisioning


async def test_home_working_dirs_are_created() -> None:
    code, _out, err, _server = await _with_mock("stop")

    assert code == 0, err
    assert (HOME_DIR / ".spotic" / "data").is_dir()
    assert (HOME_DIR / ".spotic" / "cache").is_dir()


async def test_home_working_dirs_creation_is_idempotent() -> None:
    marker = HOME_DIR / ".spotic" / "data" / "keep.txt"
    marker.parent.mkdir(parents=True)
    marker.write_text("x", encoding="utf-8")

    code, _out, err, _server = await _with_mock("stop")

    assert code == 0, err
    assert marker.read_text(encoding="utf-8") == "x"  # existing content is never touched


async def test_missing_home_is_a_warning_not_an_error() -> None:
    async with MockSoloist() as server:
        code, _out, err = await run_spotic(
            "stop",
            "--addr",
            server.addr,
            "--port",
            str(server.port),
            env_remove=("HOME", "USERPROFILE"),
        )

    assert code == 0, err
    assert "cannot determine the home directory" in err
    assert len(server.received) == 1


async def test_missing_home_is_silent_with_explicit_data_dir(tmp_path: Path) -> None:
    async with MockSoloist(data_dir=tmp_path) as server:
        code, _out, err = await run_spotic("stop", "--data-dir", str(tmp_path), env_remove=("HOME", "USERPROFILE"))

    assert code == 0, err
    assert "home directory" not in err
    assert len(server.received) == 1


async def test_unwritable_home_is_a_warning_not_an_error(tmp_path: Path) -> None:
    not_a_directory = tmp_path / "home-is-a-file"
    not_a_directory.write_text("x", encoding="utf-8")

    async with MockSoloist() as server:
        code, _out, err = await run_spotic(
            "stop",
            "--addr",
            server.addr,
            "--port",
            str(server.port),
            env_extra={"HOME": str(not_a_directory), "USERPROFILE": str(not_a_directory)},
        )

    assert code == 0, err
    assert "warning: cannot create" in err
    assert len(server.received) == 1


@pytest.mark.skipif(not IS_WINDOWS, reason="USERPROFILE precedence is a Windows-only rule")
async def test_windows_prefers_userprofile_over_msys_style_home() -> None:
    async with MockSoloist() as server:
        code, _out, err = await run_spotic(
            "stop",
            "--addr",
            server.addr,
            "--port",
            str(server.port),
            env_extra={"HOME": "/c/this/posix/path/does/not/exist", "USERPROFILE": str(HOME_DIR)},
        )

    assert code == 0, err
    assert "warning" not in err
    assert (HOME_DIR / ".spotic" / "data").is_dir()
