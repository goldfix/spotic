"""End-to-end tests of the interactive TUI inside a real pseudo console (Iteration 4.2).

The real ``spotic`` binary runs attached to a Windows ConPTY (``tests/pty_harness.py``); a virtual
screen follows what it draws, so the tests press keys and read the screen like a user would. Soloist is
either the in-process ``MockSoloist`` (explicit ``--addr/--port``: commands and pushed events are fully
controlled) or the mock ``soloist`` executable (supervised start, attach to a daemon, crash).

Windows only for now: there is no POSIX pseudo-terminal back end in the harness yet, so on Linux/macOS
the module is skipped and the interactive layer is only covered by the unit tests and a manual check.

Coverage map (spec 4.2 sections 2.3, 2.4, 2.5, 3 and 4.3):

* layout, menu, header, footer, quit with Q / Ctrl+C, terminal restored      test_start_*, test_quit_*
* playback keys -> exact Soloist commands and the live badges               test_playback_keys_*
* Help popup: open/close, scrolling, modal, Q still quits                    test_help_*
* Esc never quits at level 1                                                 test_escape_*
* resize, "Terminal too small"                                               test_resize_*
* pushed events, timer, error toast                                          test_live_*, test_error_toast_*
* supervised Soloist: started, stopped on Q / terminal close, crash handling test_supervised_*
* attached daemon survives Q                                                 test_attached_daemon_*
"""

from __future__ import annotations

import asyncio
import json
import re
import shutil
import time
from collections.abc import AsyncIterator, Callable, Iterator
from pathlib import Path

import pytest
import pytest_asyncio
from mock_soloist import MockSoloist
from pty_harness import (
    KEY_CTRL_C,
    KEY_DOWN,
    KEY_ESC,
    KEY_F1,
    KEY_LEFT,
    KEY_PGDN,
    KEY_PGUP,
    KEY_RIGHT,
    KEY_TAB,
    KEY_UP,
    PTY_AVAILABLE,
    PtySession,
)
from spotic_harness import (
    ROOT,
    SPOTIC_BIN,
    clean_env,
    install_mock_soloist,
    kill_pid,
    mock_soloist_env,
    pid_alive,
    run_spotic,
    store_api_key,
    wait_until,
)

pytestmark = pytest.mark.skipif(not PTY_AVAILABLE, reason="needs a pseudo console (Windows ConPTY harness)")

PTY_ROOT = ROOT / "tmp" / "tui-pty"
TRACK = {
    "uri": "spotify:track:2JRo0gjbX4GrCqBYdRohoo",
    "entity_type": "track",
    "decorations": {
        "identity": {"name": "Mock Song"},
        "playback": {"duration_ms": 210000},
        "creators": [{"entity": {"uri": "spotify:artist:a", "entity_type": "artist", "decorations": {"identity": {"name": "Mock Artist"}}}}],
    },
}
OTHER_TRACK = {
    "uri": "spotify:track:4cOdK2wGLETKBW3PvgPWqT",
    "entity_type": "track",
    "decorations": {"identity": {"name": "Another Tune"}, "playback": {"duration_ms": 95000}},
}


# ------------------------------------------------------------------- fixtures


@pytest.fixture
def sdir(request: pytest.FixtureRequest) -> Iterator[Path]:
    """An isolated spotic directory holding a valid Web API login."""
    path = PTY_ROOT / re.sub(r"[^A-Za-z0-9_-]", "_", request.node.name)[:60]
    shutil.rmtree(path, ignore_errors=True)
    (path / "data").mkdir(parents=True)
    (path / "data" / "web_auth.json").write_text(
        json.dumps({"version": 1, "client_id": "test", "access_token": "AT", "refresh_token": "RT", "expires_at": int(time.time()) + 3600, "scope": "s"}),
        encoding="utf-8",
    )
    yield path
    record = path / "data" / "pid.record"
    if record.exists():
        kill_pid(int(record.read_text(encoding="utf-8").strip()))
    shutil.rmtree(path, ignore_errors=True)


@pytest.fixture
def installed(sdir: Path) -> Path:
    """`sdir` plus the mock Soloist executable and an API key (for the supervised / attached cases)."""
    install_mock_soloist(sdir)
    store_api_key(sdir / "data")
    return sdir


@pytest.fixture
def sessions() -> Iterator[list[PtySession]]:
    opened: list[PtySession] = []
    yield opened
    for session in opened:
        session.close()


@pytest_asyncio.fixture
async def soloist() -> AsyncIterator[MockSoloist]:
    async with MockSoloist() as server:
        server.item = TRACK
        yield server


def launch(
    sessions: list[PtySession],
    sdir: Path,
    *args: str,
    env: dict[str, str] | None = None,
    cols: int = 100,
    rows: int = 30,
) -> PtySession:
    command = [str(SPOTIC_BIN.resolve()), "--spotic-dir", str(sdir.resolve()), *args]
    session = PtySession(command, {**clean_env(), **mock_soloist_env(), **(env or {})}, cols=cols, rows=rows)
    sessions.append(session)
    return session


def launch_explicit(sessions: list[PtySession], sdir: Path, server: MockSoloist, **kwargs: object) -> PtySession:
    return launch(sessions, sdir, "--addr", server.addr, "--port", str(server.port), **kwargs)  # type: ignore[arg-type]


async def until(session: PtySession, predicate: Callable[[str], bool] | str, seconds: float = 10.0) -> bool:
    """Wait (without blocking the event loop that serves the mock) until the screen satisfies `predicate`."""
    return await asyncio.to_thread(session.wait_for, predicate, seconds)


async def commands(server: MockSoloist, expected: int, seconds: float = 8.0) -> list[str]:
    """Names of the commands the mock received (get_state excluded), once at least `expected` arrived."""
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        names = [str(m.get("command")) for m in server.received if m.get("command") != "get_state"]
        if len(names) >= expected:
            return names
        await asyncio.sleep(0.03)
    return [str(m.get("command")) for m in server.received if m.get("command") != "get_state"]


async def exit_code(session: PtySession, seconds: float = 8.0) -> int | None:
    return await asyncio.to_thread(session.wait_exit, seconds)


def row(session: PtySession, y: int) -> str:
    return session.snapshot().split("\n")[y]


# ===================================================================== start/quit


async def test_start_shows_the_skeleton_and_quit_restores_the_terminal(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    session = launch_explicit(sessions, sdir, soloist)

    assert await until(session, "Mock Song")
    text = session.snapshot()
    lines = text.split("\n")
    assert lines[0].startswith("\u256d") and lines[0].endswith("\u256e")  # rounded corners
    assert lines[29].startswith("\u2570") and lines[29].endswith("\u256f")
    assert "(F)ind / Search:" in lines[1] and "(A)rtist - (P)laylist" in lines[2] and "Pod(C)ast - (R)adio" in lines[3]
    assert "Artists" in lines[1].split("\u2502")[2]  # the section title opens the header on the right
    assert re.search(r"00:00 \| Mock Song \| 03:30 \| \u23f8 \| SHF:OFF \| RPT:OFF", lines[2])
    assert "(Space)Play/Pause" in lines[28] or "Play/Pause(Space)" in lines[28]
    assert "Nothing to show yet" in text and "Content" in text
    assert session.screen.alt_screen_entered and not session.screen.alt_screen_left and session.screen.cursor_hidden

    session.send(b"q")
    assert await exit_code(session) == 0
    assert session.screen.alt_screen_left, "the alternate screen must be left"
    assert not session.screen.cursor_hidden, "the cursor must be visible again"


@pytest.mark.parametrize("key", [b"q", b"Q", KEY_CTRL_C])
async def test_quit_keys(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], key: bytes) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Mock Song")

    session.send(key)

    assert await exit_code(session) == 0


async def test_escape_and_navigation_keys_never_quit(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    """Spec 2.4: Esc at level 1 does nothing (the user quits with Q only)."""
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Mock Song")

    for key in (KEY_ESC, KEY_UP, KEY_DOWN, KEY_PGUP, KEY_PGDN, b"\r", b"x", b"\x08"):
        session.send(key)
        await asyncio.sleep(0.1)
    await asyncio.sleep(0.4)

    assert await exit_code(session, 0.2) is None, "still running"
    assert "Mock Song" in session.snapshot() and "(F)ind / Search:" in session.snapshot()
    assert await commands(soloist, 0, 0.1) == []  # none of them is a playback command


# ================================================================ playback keys


async def test_playback_keys_send_the_right_commands_and_badges_follow_soloist(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Mock Song")
    assert "\u23f8" in row(session, 2)

    session.send(b" ")  # paused -> play
    assert await until(session, lambda t: "\u25b6" in t.split("\n")[2])
    session.send(b" ")  # playing -> pause (Space is Play/Pause, there is no Stop)
    assert await until(session, lambda t: "\u23f8" in t.split("\n")[2])
    assert "\u25a0" not in session.snapshot()

    session.send(KEY_RIGHT)
    session.send(KEY_LEFT)
    session.send(b"s")
    assert await until(session, lambda t: "SHF:ON" in t.split("\n")[2])
    session.send(b"S")
    assert await until(session, lambda t: "SHF:OFF" in t.split("\n")[2])

    for badge in ("RPT:CTX", "RPT:TRK", "RPT:OFF"):  # off > context > track > off
        session.send(b"t")
        assert await until(session, lambda t, b=badge: b in t.split("\n")[2]), badge

    assert await commands(soloist, 12) == [
        "play",
        "pause",
        "skip_next",
        "skip_prev",
        "set_shuffle",
        "set_shuffle",
        "set_repeat_track",  # context: track off first, then context on
        "set_repeat_context",
        "set_repeat_context",  # track: context off first, then track on
        "set_repeat_track",
        "set_repeat_track",  # off: track off, context off
        "set_repeat_context",
    ]
    flags = [(m["command"], m.get("enabled")) for m in soloist.received if str(m.get("command", "")).startswith("set_")]
    assert flags == [
        ("set_shuffle", True),
        ("set_shuffle", False),
        ("set_repeat_track", False),
        ("set_repeat_context", True),
        ("set_repeat_context", False),
        ("set_repeat_track", True),
        ("set_repeat_track", False),
        ("set_repeat_context", False),
    ]
    assert soloist.protocol_errors == []


async def test_commands_are_not_sent_while_help_is_open(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Mock Song")

    session.send(b"h")
    assert await until(session, "Sections")
    for key in (b" ", KEY_RIGHT, KEY_LEFT, b"s", b"t", b"a", b"p", KEY_TAB):
        session.send(key)
        await asyncio.sleep(0.1)
    await asyncio.sleep(0.3)

    assert await commands(soloist, 0, 0.1) == []
    session.send(b"q")
    assert await exit_code(session) == 0


# ======================================================================= help


async def test_help_popup_opens_scrolls_and_closes(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    session = launch_explicit(sessions, sdir, soloist, cols=80, rows=24)
    assert await until(session, "Mock Song")
    assert "Sections" not in session.snapshot()

    session.send(b"h")
    assert await until(session, "Sections")
    text = session.snapshot()
    assert " Help " in text and "Playback" in text
    assert "scroll" in text and "Esc/H/F1 close" in text
    assert "Quit" not in text  # the last lines are below the fold at 80x24

    for _ in range(3):
        session.send(KEY_PGDN)
    assert await until(session, lambda t: "Quit" in t and "Sections" not in t)
    session.send(KEY_PGUP)
    session.send(KEY_PGUP)
    session.send(KEY_UP)
    assert await until(session, lambda t: "Sections" in t)

    session.send(KEY_ESC)
    assert await until(session, lambda t: "Sections" not in t and "Mock Song" in t)
    session.send(KEY_F1)
    assert await until(session, "Sections")
    session.send(b"H")
    assert await until(session, lambda t: "Sections" not in t)
    session.send(b"h")
    assert await until(session, "Sections")
    session.send(KEY_F1)
    assert await until(session, lambda t: "Sections" not in t)

    session.send(b"h")
    assert await until(session, "Sections")
    session.send(b"q")  # Q quits even with Help open
    assert await exit_code(session) == 0


# ===================================================================== resize


async def test_resize_adapts_the_layout_and_reports_too_small(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    session = launch_explicit(sessions, sdir, soloist, cols=110, rows=30)
    assert await until(session, "Mock Song")
    assert "Prev.(\u2191/PgUp)" in row(session, 28)  # the wide footer from 104 columns

    session.resize(80, 24)
    assert await until(session, lambda t: "(Space)Play/Pause" in t and "Prev.(" not in t)
    assert row(session, 0).endswith("\u256e") and len(row(session, 0)) == 80

    session.resize(60, 16)
    assert await until(session, lambda t: "(Space)Play|" in t)
    assert re.search(r"00:00\|Mo…\|03:30\|⏸\|SHF:OFF\|RPT:OFF", row(session, 2))  # compact form: only the title is cut
    assert all(len(line) <= 60 for line in session.snapshot().split("\n"))

    session.resize(50, 12)
    assert await until(session, "Terminal too small (min 60x16)")
    assert "(F)ind" not in session.snapshot()

    session.resize(120, 40)
    assert await until(session, lambda t: "(F)ind / Search:" in t and "Terminal too small" not in t)
    assert "Prev.(\u2191/PgUp)" in row(session, 38)

    session.send(b"q")
    assert await exit_code(session) == 0


# ====================================================================== live


async def test_live_events_update_the_screen_and_the_timer_runs(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Mock Song")

    session.send(b" ")  # play
    assert await until(session, lambda t: "\u25b6" in t.split("\n")[2])
    await asyncio.sleep(0.3)
    await soloist.broadcast({"type": "position_sync", "position": {"position_ms": 0, "speed": 1.0}})  # the clock starts moving
    assert await until(session, lambda t: re.search(r"00:0[2-9] \| Mock Song", t) is not None, 10.0)

    await soloist.broadcast({"type": "track_changed", "item": OTHER_TRACK})
    assert await until(session, lambda t: re.search(r"00:0\d \| Another Tune \| 01:35 \| \u25b6", t) is not None)

    await soloist.broadcast({"type": "playback_changed", "status": "paused"})
    assert await until(session, lambda t: "\u23f8" in t.split("\n")[2])
    frozen = row(session, 2)
    await asyncio.sleep(1.5)
    assert row(session, 2) == frozen, "the timer must not run while paused"

    await soloist.broadcast({"type": "options_changed", "options": {"shuffle": True, "repeat": "track"}})
    assert await until(session, lambda t: "SHF:ON | RPT:TRK" in t)

    await soloist.broadcast({"type": "track_changed", "item": {"uri": OTHER_TRACK["uri"], "decorations": {"identity": {"name": "T" * 150}}}})
    assert await until(session, lambda t: "\u2026" in t.split("\n")[2] and "SHF:ON | RPT:TRK" in t)  # long title cut, badges whole

    session.send(b"q")
    assert await exit_code(session) == 0


async def test_error_toast_shows_the_soloist_error_and_disappears(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    soloist.failing_commands = {"skip_next"}
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Mock Song")

    session.send(KEY_RIGHT)

    assert await until(session, lambda t: "cannot execute skip_next" in t.split("\n")[3])
    assert await until(session, lambda t: "cannot execute" not in t, 8.0), "the toast lasts a few seconds"
    session.send(b"q")
    assert await exit_code(session) == 0


async def test_unreachable_soloist_is_reported_inside_the_ui_and_recovers(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    """The TUI starts (the endpoint was reachable), then Soloist goes away and comes back on the same port."""
    port = soloist.port
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Mock Song")

    for writer in list(soloist.writers):  # drop the live connection first: wait_closed() waits for every client
        writer.close()
    await soloist.stop()
    assert await until(session, lambda t: "Soloist disconnected - reconnecting..." in t, 10.0)
    session.send(b" ")  # refused while down: a toast, no crash
    assert await until(session, "Not connected to Soloist")

    soloist.bind_port = port
    await soloist.start()
    assert await until(session, lambda t: "disconnected" not in t and "Mock Song" in t, 15.0)
    session.send(b"q")
    assert await exit_code(session) == 0


# ================================================================== supervised


async def test_supervised_start_runs_soloist_and_q_stops_it(installed: Path, sessions: list[PtySession]) -> None:
    session = launch(sessions, installed)

    assert await until(session, lambda t: "(F)ind / Search:" in t and "No Song" in t, 15.0)
    pid = int((installed / "data" / "pid.record").read_text(encoding="utf-8").strip())
    assert pid_alive(pid)
    assert (installed / "data" / "ws.port").exists()

    session.send(b"q")
    assert await exit_code(session) == 0
    assert wait_until(lambda: not pid_alive(pid), 5), "Soloist started by spotic must stop with it"
    assert not (installed / "data" / "ws.port").exists() and not (installed / "data" / "soloist.pid").exists()


async def test_supervised_soloist_is_stopped_when_the_terminal_is_closed(installed: Path, sessions: list[PtySession]) -> None:
    """Closing the console window raises the close event: Soloist must not be left behind."""
    session = launch(sessions, installed)
    assert await until(session, lambda t: "No Song" in t, 15.0)
    pid = int((installed / "data" / "pid.record").read_text(encoding="utf-8").strip())

    session.close_terminal()

    assert await exit_code(session, 15.0) is not None, "spotic must leave when its terminal is closed"
    assert wait_until(lambda: not pid_alive(pid), 8), "the supervised Soloist survived its terminal"
    assert not (installed / "data" / "ws.port").exists()


async def test_supervised_soloist_crash_ends_the_tui_with_an_error(installed: Path, sessions: list[PtySession]) -> None:
    session = launch(sessions, installed)
    assert await until(session, lambda t: "No Song" in t, 15.0)
    pid = int((installed / "data" / "pid.record").read_text(encoding="utf-8").strip())

    kill_pid(pid)

    assert await exit_code(session, 10.0) == 3
    assert session.screen.alt_screen_left
    assert "Soloist exited unexpectedly" in session.raw_text()
    assert not (installed / "data" / "ws.port").exists()


async def test_attached_daemon_survives_q(installed: Path, sessions: list[PtySession]) -> None:
    code, _out, err = await run_spotic("--spotic-dir", str(installed), "soloist-start", env_extra=mock_soloist_env())
    assert code == 0, err
    pid = int((installed / "data" / "pid.record").read_text(encoding="utf-8").strip())
    try:
        session = launch(sessions, installed)
        assert await until(session, lambda t: "No Song" in t, 15.0)

        session.send(b"q")

        assert await exit_code(session) == 0
        assert pid_alive(pid), "a daemon spotic did not start must keep running"
        assert (installed / "data" / "ws.port").exists()
    finally:
        await run_spotic("--spotic-dir", str(installed), "soloist-stop", env_extra=mock_soloist_env())


async def test_unpaired_soloist_exits_before_the_ui_opens(installed: Path, sessions: list[PtySession]) -> None:
    session = launch(sessions, installed, env={"MOCK_SOLOIST_MODE": "unauthenticated"})

    assert await exit_code(session, 20.0) == 3
    assert not session.screen.alt_screen_entered, "no alternate screen for a preflight failure"
    assert "Soloist is not logged in" in session.raw_text()
    # ConPTY may drop the tail of what a program printed just before exiting: the pairing steps are
    # checked in test_tui_preflight.py through pipes, here only the start of the message.
