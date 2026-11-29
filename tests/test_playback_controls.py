"""Iteration 3.1 playback controls: ``next``, ``prev``, ``shuffle`` and ``repeat``.

The real binary runs against ``tests/mock_soloist.py``, which validates the ``enabled`` flag of the
``set_*`` commands (a JSON boolean, like Soloist) and keeps the shuffle/repeat state.

Coverage map:

* wire format of every command, JSON booleans, accepted spellings          (wire)
* the two-command repeat sequence and its order, never both flags enabled  (repeat)
* failures: server error, second command failing, not logged in, no server (failures)
* input validation without opening a socket, option scoping                (validation)
* endpoint discovery and robustness quirks apply to the new commands       (reuse)
"""

from __future__ import annotations

import shutil
import socket
from pathlib import Path

import pytest
from mock_soloist import (
    MODE_ERROR,
    MODE_UNAUTHENTICATED,
    QUIRK_NO_RESULT,
    QUIRK_NOISE_EVENTS,
    QUIRK_PING_BEFORE_RESULT,
    QUIRK_WRONG_COMMAND_RESULT,
    MockSoloist,
)
from spotic_harness import HOME_DIR, run_spotic


async def _run(
    *args: str,
    soloist: MockSoloist | None = None,
    extra_args: tuple[str, ...] = (),
) -> tuple[int, str, str, MockSoloist]:
    """Run one spotic command against a mock Soloist (a fresh one unless ``soloist`` is given)."""
    async with soloist or MockSoloist() as server:
        code, out, err = await run_spotic(*args, "--addr", server.addr, "--port", str(server.port), *extra_args)
    return code, out, err, server


def _command(name: str, **fields: object) -> dict[str, object]:
    return {"type": "command", "command": name, **fields}


@pytest.fixture(autouse=True)
def _fresh_home() -> None:
    shutil.rmtree(HOME_DIR, ignore_errors=True)
    HOME_DIR.mkdir(parents=True, exist_ok=True)


def _unused_port() -> int:
    probe = socket.socket()
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
    probe.close()
    return port


# ------------------------------------------------------------------------ wire


@pytest.mark.parametrize(
    ("verb", "wire", "message"),
    [("next", "skip_next", "next track"), ("prev", "skip_prev", "previous track")],
)
async def test_next_and_prev_send_the_skip_commands(verb: str, wire: str, message: str) -> None:
    code, out, err, server = await _run(verb)

    assert code == 0, err
    assert server.received == [_command(wire)]  # no uri, no other field
    assert message in out
    assert server.protocol_errors == []


@pytest.mark.parametrize(("value", "enabled"), [("on", True), ("true", True), ("1", True), ("off", False), ("false", False), ("0", False)])
async def test_shuffle_sends_a_json_boolean(value: str, enabled: bool) -> None:
    code, out, err, server = await _run("shuffle", value, soloist=MockSoloist(shuffle=not enabled))

    assert code == 0, err
    assert server.received == [_command("set_shuffle", enabled=enabled)]
    assert type(server.received[0]["enabled"]) is bool  # 1 == True in Python: the type must match too
    assert out.strip() == f"shuffle {'on' if enabled else 'off'}"
    assert server.shuffle is enabled  # Soloist actually applied it
    assert server.protocol_errors == []


@pytest.mark.parametrize(
    ("mode", "sequence"),
    [
        ("off", [("set_repeat_track", False), ("set_repeat_context", False)]),
        ("context", [("set_repeat_track", False), ("set_repeat_context", True)]),
        ("track", [("set_repeat_context", False), ("set_repeat_track", True)]),
    ],
)
async def test_repeat_sends_the_two_flags_in_the_documented_order(mode: str, sequence: list[tuple[str, bool]]) -> None:
    code, out, err, server = await _run("repeat", mode)

    assert code == 0, err
    assert server.received == [_command(name, enabled=flag) for name, flag in sequence]
    assert all(type(message["enabled"]) is bool for message in server.received)
    assert out.strip() == f"repeat {mode}"
    assert server.repeat_mode == mode
    assert server.protocol_errors == []


# ---------------------------------------------------------------------- repeat


@pytest.mark.parametrize("start", ["off", "context", "track"])
@pytest.mark.parametrize("target", ["off", "context", "track"])
async def test_every_repeat_transition_ends_in_exactly_the_requested_mode(start: str, target: str) -> None:
    soloist = MockSoloist(repeat_context=start == "context", repeat_track=start == "track")
    code, _out, err, server = await _run("repeat", target, soloist=soloist)

    assert code == 0, err
    assert server.repeat_mode == target
    # Exactly one flag (or none) is on: switching between context and track never leaves both enabled.
    assert not (server.repeat_context and server.repeat_track)
    assert server.repeat_context is (target == "context")
    assert server.repeat_track is (target == "track")


async def test_repeat_stops_when_the_first_command_fails() -> None:
    # `repeat context` starts with set_repeat_track(false): when that fails, set_repeat_context is never sent.
    soloist = MockSoloist(failing_commands={"set_repeat_track"}, repeat_track=True)
    code, out, err, server = await _run("repeat", "context", soloist=soloist)

    assert code == 3
    assert "soloist error" in err.lower()
    assert "set_repeat_track" in err
    assert [m["command"] for m in server.received] == ["set_repeat_track"]
    assert out == ""  # and no success message


async def test_repeat_reports_a_failing_second_command() -> None:
    code, out, err, server = await _run("repeat", "off", soloist=MockSoloist(failing_commands={"set_repeat_context"}))

    assert code == 3
    assert "set_repeat_context" in err
    assert [m["command"] for m in server.received] == ["set_repeat_track", "set_repeat_context"]
    assert out == ""


# -------------------------------------------------------------------- failures


@pytest.mark.parametrize(
    "args",
    [("next",), ("prev",), ("shuffle", "on"), ("repeat", "context")],
)
async def test_server_error_event_exits_3(args: tuple[str, ...]) -> None:
    code, out, err, server = await _run(*args, soloist=MockSoloist(mode=MODE_ERROR, error_message="device is busy"))

    assert code == 3
    assert "device is busy" in err
    assert out == ""
    assert len(server.received) == 1  # a failing command is not retried or followed by another


@pytest.mark.parametrize("args", [("next",), ("repeat", "context")])
async def test_controls_need_a_logged_in_soloist(args: tuple[str, ...]) -> None:
    code, _out, err, server = await _run(*args, soloist=MockSoloist(mode=MODE_UNAUTHENTICATED))

    assert code == 3
    assert "not logged in" in err.lower()
    assert server.received == []  # nothing is sent to an unauthenticated Soloist


@pytest.mark.parametrize("args", [("next",), ("prev",), ("shuffle", "on"), ("repeat", "track")])
async def test_controls_exit_2_when_soloist_is_not_running(args: tuple[str, ...]) -> None:
    code, _out, err = await run_spotic(*args, "--addr", "127.0.0.1", "--port", str(_unused_port()), "--timeout", "700")

    assert code == 2
    assert "cannot connect to Soloist" in err


# ------------------------------------------------------------------ validation


@pytest.mark.parametrize(
    ("args", "message"),
    [
        (("shuffle",), "missing shuffle value"),
        (("shuffle", "maybe"), "invalid shuffle value 'maybe'"),
        (("shuffle", "ON"), "invalid shuffle value"),
        (("shuffle", "yes"), "invalid shuffle value"),
        (("shuffle", ""), "invalid shuffle value"),
        (("shuffle", "on", "off"), "unexpected argument"),
        (("repeat",), "missing repeat mode"),
        (("repeat", "all"), "invalid repeat mode 'all'"),
        (("repeat", "Track"), "invalid repeat mode"),
        (("repeat", "on"), "invalid repeat mode"),
        (("repeat", ""), "invalid repeat mode"),
        (("repeat", "off", "track"), "unexpected argument"),
        (("next", "extra"), "unexpected argument"),
        (("prev", "extra"), "unexpected argument"),
        (("next", "--json"), "--json is only valid"),
        (("prev", "--type", "track"), "--type is only valid with search"),
        (("shuffle", "on", "--limit", "1"), "--limit is only valid"),
        (("repeat", "off", "--offset", "1"), "--offset is only valid"),
        (("next", "--force"), "--force is only valid"),
        (("next", "--client-id", "abc"), "--client-id and --redirect-port are only valid"),
    ],
)
async def test_invalid_arguments_exit_1_without_connecting(args: tuple[str, ...], message: str) -> None:
    async with MockSoloist() as server:
        code, out, err = await run_spotic(*args, "--addr", server.addr, "--port", str(server.port))

    assert code == 1, err
    assert message in err
    assert out == ""
    assert server.connections == 0  # rejected before any socket was opened
    assert server.received == []
    assert not (HOME_DIR / ".spotic").exists()  # and before any directory was provisioned


async def test_addr_and_port_are_scoped_to_the_soloist_commands() -> None:
    code, _out, err = await run_spotic("albums", "--port", "9090")

    assert code == 1
    assert "--addr and --port are only valid with play, stop, next, prev, shuffle, repeat and the TUI" in err


async def test_help_lists_the_playback_controls() -> None:
    code, out, _err = await run_spotic("--help")

    assert code == 0
    for text in ("next ", "prev ", "shuffle <on|off>", "repeat <off|context|track>"):
        assert text in out


# ----------------------------------------------------------------------- reuse


async def test_endpoint_discovery_files_apply_to_the_new_commands(tmp_path: Path) -> None:
    async with MockSoloist(data_dir=tmp_path) as server:
        code, _out, err = await run_spotic("next", "--data-dir", str(tmp_path))

    assert code == 0, err
    assert server.received == [_command("skip_next")]


@pytest.mark.parametrize("quirk", [QUIRK_NOISE_EVENTS, QUIRK_PING_BEFORE_RESULT])
async def test_acknowledgement_is_matched_by_command_name_amid_noise(quirk: str) -> None:
    # The noise includes someone else's command_result ("seek"): each repeat step must wait for its own.
    code, _out, err, server = await _run("repeat", "context", soloist=MockSoloist(quirk=quirk))

    assert code == 0, err
    assert [m["command"] for m in server.received] == ["set_repeat_track", "set_repeat_context"]
    assert server.protocol_errors == []


@pytest.mark.parametrize("quirk", [QUIRK_WRONG_COMMAND_RESULT, QUIRK_NO_RESULT])
async def test_missing_acknowledgement_fails_the_command_cleanly(quirk: str) -> None:
    code, out, err, server = await _run("shuffle", "on", soloist=MockSoloist(quirk=quirk), extra_args=("--timeout", "700"))

    assert code == 2, err
    assert err.strip()
    assert out == ""
    assert len(server.received) == 1
