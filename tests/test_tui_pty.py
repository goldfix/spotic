"""End-to-end tests of the interactive TUI inside a real pseudo console (Iteration 4.2).

The real ``spotic`` binary runs attached to a Windows ConPTY (``tests/pty_harness.py``); a virtual
screen follows what it draws, so the tests press keys and read the screen like a user would. Soloist is
either the in-process ``MockSoloist`` (explicit ``--addr/--port``: commands and pushed events are fully
controlled) or the mock ``soloist`` executable (supervised start, attach to a daemon, crash).

Windows only for now: there is no POSIX pseudo-terminal back end in the harness yet, so on Linux/macOS
the module is skipped and the interactive layer is only covered by the unit tests and a manual check.

Since Iteration 4.3 the panels are filled from the Web API: every test runs against the in-process
``MockWebApi`` (``SPOTIC_WEB_API_URL``), so nothing here ever reaches the real Spotify.

Coverage map (spec 4.2 sections 2.3, 2.4, 2.5, 3 and 4.3; spec 4.3 sections 2 and 4):

* layout, menu, header, footer, quit with Q / Ctrl+C, terminal restored      test_start_*, test_quit_*
* playback keys -> exact Soloist commands and the live badges               test_playback_keys_*
* Help popup: open/close, scrolling, modal, Q still quits                    test_help_*
* Esc never quits at level 1                                                 test_escape_*
* resize, "Terminal too small"                                               test_resize_*
* pushed events, timer, error toast                                          test_live_*, test_error_toast_*
* supervised Soloist: started, stopped on Q / terminal close, crash handling test_supervised_*
* attached daemon survives Q                                                 test_attached_daemon_*
* Artists: lists, three levels, pagination, play commands, cache, Esc          test_artists_*
* Radio: station URI, stays on the list, marks the artist                    test_radio_*
* Playlists: owner column, restricted notice, 403 courtesy, local files      test_playlists_*
* Podcasts: descriptions, episodes, markers                                  test_podcasts_*
* Web API trouble: 429 message and local back-off, 500, quit while waiting    test_web_api_*
* Search (spec 4.4): the box takes every key as text, the query is sent encoded   test_search_box_*
* Search: each result type opens in its place of the library, Enter again plays  test_search_opens_*
* Search: paging, Esc, Help over the box, resize                                  test_search_paging_*, test_search_esc_*
* Search: API quirks (nulls, missing sections, hostile names, a failing lookup)   test_search_quirks_*
* Search: rate limit                                                              test_search_rate_limit_*
* Local library and manual sync (spec 5.1): empty start, no request at start,
  sync additive + backup, 404/403 play-only, corrupt file, keys while syncing   test_library_*, test_sync_*
* Editing the library (spec 5.2): D by web URL (lookup, hidden playlist, manual name, wrong URL),
  D on a search result, X with confirmation                                        test_add_*, test_search_quick_add_*, test_delete_*
"""

from __future__ import annotations

import asyncio
import itertools
import json
import re
import shutil
import time
from collections.abc import AsyncIterator, Callable, Iterator
from pathlib import Path

import pytest
import pytest_asyncio
from mock_soloist import MockSoloist
from mock_web_api import (
    INITIAL_ACCESS_TOKEN,
    PLAYLIST_TOTAL,
    QUIRK_EPISODE_WITHOUT_SHOW,
    QUIRK_HANG,
    QUIRK_HOSTILE_ANSI_NAMES,
    QUIRK_PLAYLIST_FORBIDDEN,
    QUIRK_PLAYLIST_HIDDEN_404,
    QUIRK_PLAYLIST_NOT_FOUND,
    QUIRK_RATE_LIMITED,
    QUIRK_RATE_LIMITED_LONG,
    QUIRK_SEARCH_NULLS,
    QUIRK_SEARCH_OMITS_SECTIONS,
    QUIRK_SERVER_ERROR,
    MockWebApi,
    RecordedRequest,
    library_document,
    make_id,
    make_uri,
)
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
    SPOTIC_BIN,
    clean_env,
    install_mock_soloist,
    kill_pid,
    mock_soloist_env,
    pid_alive,
    run_spotic,
    scratch_root,
    store_api_key,
    wait_until,
)

pytestmark = pytest.mark.skipif(not PTY_AVAILABLE, reason="needs a pseudo console (Windows ConPTY harness)")

PTY_ROOT = scratch_root("tui-pty")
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
    """An isolated spotic directory holding a valid Web API login and the library a sync of the mock would save."""
    path = PTY_ROOT / re.sub(r"[^A-Za-z0-9_-]", "_", request.node.name)[:60]
    shutil.rmtree(path, ignore_errors=True)
    (path / "data").mkdir(parents=True)
    (path / "data" / "web_auth.json").write_text(
        json.dumps(
            {
                "version": 1,
                "client_id": "test",
                "access_token": INITIAL_ACCESS_TOKEN,
                "refresh_token": "RT",
                "expires_at": int(time.time()) + 3600,
                "scope": "s",
            }
        ),
        encoding="utf-8",
    )
    write_library(path)
    yield path
    record = path / "data" / "pid.record"
    if record.exists():
        kill_pid(int(record.read_text(encoding="utf-8").strip()))
    shutil.rmtree(path, ignore_errors=True)


def write_library(directory: Path, document: dict[str, object] | None = None) -> Path:
    """Seed ``<spotic-dir>/library.json`` (the default is what the mock Web API would give a sync)."""
    path = directory / "library.json"
    path.write_text(json.dumps(library_document() if document is None else document, indent=2), encoding="utf-8")
    return path


WEB_API: list[MockWebApi] = []


@pytest.fixture(autouse=True)
def webapi() -> Iterator[MockWebApi]:
    """The mock Spotify the TUI talks to (accounts and Web API on one loopback port)."""
    with MockWebApi() as api:
        WEB_API.append(api)
        yield api
    WEB_API.clear()


def web_env(api: MockWebApi | None = None) -> dict[str, str]:
    server = api if api is not None else WEB_API[-1]
    # The pause between two requests (10 s by default) would only slow the tests down: the one that checks it asks for its own.
    return {"SPOTIC_WEB_API_URL": server.base_url, "SPOTIC_ACCOUNTS_URL": server.base_url, "SPOTIC_WEB_MIN_GAP_MS": "0"}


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
    session = PtySession(command, {**clean_env(), **mock_soloist_env(), **web_env(), **(env or {})}, cols=cols, rows=rows)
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


async def library_order(session: PtySession) -> None:
    """The artists start A-Z; A (already in Artists) brings back the order of the library, which these tests were written for."""
    assert await until(session, "Artists (A-Z)")
    session.send(b"a")
    assert await until(session, lambda t: "(A-Z)" not in t and "Artists" in t)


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
    assert "(F)ind / (G)o To:" in lines[1] and "(A)rtist - (P)laylist" in lines[2] and "Pod(C)ast - (R)adio" in lines[3]
    assert "Artists" in lines[1].split("\u2502")[2]  # the section title opens the header on the right
    assert re.search(r"00:00 \| Mock Song - Mock Artist \| 03:30 \| \u23f8 \| SHF:OFF \| RPT:OFF", lines[2])
    assert "(Space)Play/Pause" in lines[28] or "Play/Pause(Space)" in lines[28]
    assert await until(session, "Artist 14")  # the followed artists arrive from the Web API
    assert "Loading..." not in session.snapshot()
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
    assert "Mock Song" in session.snapshot() and "(F)ind / (G)o To:" in session.snapshot()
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
    assert " Help " in text and "Navigation" in text
    assert "scroll" in text and "Esc/H/F1 close" in text
    assert "Quit" not in text  # the last lines are below the fold at 80x24
    assert "Search the catalog" in text

    for _ in range(7):
        session.send(KEY_PGDN)
    assert await until(session, lambda t: "Quit" in t and "Sections" not in t)
    for _ in range(7):
        session.send(KEY_PGUP)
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
    assert await until(session, lambda t: "(F)ind / (G)o To:" in t and "Terminal too small" not in t)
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

    assert await until(session, lambda t: "(F)ind / (G)o To:" in t and "No Song" in t, 15.0)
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


# ======================================================== Web API views (Iteration 4.3)

PLAYLIST_RESTRICTED = 2  # the mock hides the items of every third playlist (Development Mode)


def playlist_row(number: int) -> int:
    """Row of 'Playlist <number>' in the list: the Playlists list is alphabetical (so 'Playlist 10' comes before 'Playlist 2')."""
    names = sorted(f"Playlist {i}" for i in range(PLAYLIST_TOTAL))
    return names.index(f"Playlist {number}")


async def played(server: MockSoloist, uri: str, seconds: float = 8.0) -> bool:
    """True once the mock Soloist received `play` with exactly this URI."""
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if any(m.get("command") == "play" and m.get("uri") == uri for m in server.received):
            return True
        await asyncio.sleep(0.03)
    return False


def plays(server: MockSoloist) -> list[str]:
    return [str(m["uri"]) for m in server.received if m.get("command") == "play" and "uri" in m]


async def test_artists_drill_down_paginates_and_plays(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    session = launch_explicit(sessions, sdir, soloist)

    # Level 1: both panels list the followed artists; a missing genre reads n/a.
    assert await until(session, "Artist 14")
    text = session.snapshot()
    assert "Genre" in text and "indie rock / indie folk" in text and "n/a" in text
    assert "Artists" in row(session, 1) and "Loading..." not in text
    assert webapi.requests_to("/v1/me/following") == []  # the list is the local library: the start asks Spotify for nothing
    assert INITIAL_ACCESS_TOKEN not in session.raw_text()  # a token never reaches the screen

    # Level 2: Enter opens the albums; the second page (10 per page) fills the panel by itself.
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Artist 1 / Albums")
    assert await until(session, "Album 14")
    text = session.snapshot()
    assert "Play all \u25b6" in text and "Year" in text and "Title" in text
    assert "Type" in text and "Tracks" in text and "Single" in text and "Album" in text  # album type and number of tracks
    albums = webapi.requests_to(f"/v1/artists/{make_id('artist', 1)}/albums")
    own = [r for r in albums if r.query["include_groups"] == ["album,single,compilation"]]
    appears = [r for r in albums if r.query["include_groups"] == ["appears_on"]]
    assert [r.query["offset"][0] for r in own] == ["0", "10"] and [r.query["offset"][0] for r in appears] == ["0"]
    assert all(r.query["limit"] == ["10"] for r in albums) and len(albums) == 3  # every page, the whole list is loaded
    session.send(b"\r")  # the cursor starts on "Play all"
    assert await played(soloist, make_uri("artist", 1))

    # Level 3: tracks (a track of an hour or more reads H:MM:SS), albums listed on the left.
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Artist 1 / Album 0 / Tracks")
    assert await until(session, "Track 12")
    text = session.snapshot()
    assert "03:20" in text and "1:03:32" in text and "Duration" in text
    assert "Albums" in row(session, 5) and "Album 0" in row(session, 7)
    session.send(b"\r")
    assert await played(soloist, make_uri("album", 0))
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await played(soloist, make_uri("track", 0))
    assert plays(soloist) == [make_uri("artist", 1), make_uri("album", 0), make_uri("track", 0)]

    # Esc climbs back one level at a time, restoring the left panel; at level 1 it does nothing.
    session.send(KEY_ESC)
    assert await until(session, lambda t: "Artist 1 / Albums" in t and "Artists" in t.split("\n")[5])
    session.send(KEY_ESC)
    assert await until(session, lambda t: "Artist 1 /" not in t and "Artist 14" in t)
    session.send(KEY_ESC)
    await asyncio.sleep(0.3)
    assert await exit_code(session, 0.2) is None

    # Going down again uses the cache: no new request for the albums.
    session.send(b"\r")
    assert await until(session, "Artist 1 / Albums")
    assert await until(session, "Album 14")
    assert len(webapi.requests_to(f"/v1/artists/{make_id('artist', 1)}/albums")) == 3
    assert INITIAL_ACCESS_TOKEN not in session.raw_text()


async def test_artists_other_entries_and_left_panel_choices(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    await library_order(session)

    # Tab moves the focus; Enter on the right panel works like Enter on the left one.
    session.send(KEY_TAB)
    session.send(KEY_DOWN)
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Artist 2 / Albums")
    # Only one artist's albums download at a time: the second one waits until the "appears on" series is in too.
    assert await until(session, lambda t: "Loading" not in t)
    # Back on the left, another artist: its albums replace the current ones at the same level.
    session.send(KEY_TAB)
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Artist 3 / Albums")
    assert await until(session, "Album 14")
    assert len(webapi.requests_to(f"/v1/artists/{make_id('artist', 3)}/albums")) == 3
    # Switching the section drops the levels: coming back shows the artists again.
    session.send(b"p")
    assert await until(session, "Playlists")
    session.send(b"a")
    assert await until(session, lambda t: "Artist 3 /" not in t and "Artist 14" in t)
    assert webapi.requests_to("/v1/me/following") == []  # the list is the library, never fetched


async def test_a_second_artist_waits_while_the_first_one_downloads(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    """Enter on a second artist while the albums of the first one are still coming: a notice, no request, no level change."""
    with MockWebApi() as api:
        api.delay_s = 1.5
        session = launch_explicit(sessions, sdir, soloist, env=web_env(api))
        assert await until(session, "Artist 14")
        await library_order(session)
        session.send(KEY_TAB)
        session.send(KEY_DOWN)
        session.send(KEY_DOWN)
        session.send(b"\r")
        assert await until(session, "Artist 2 / Albums")  # its albums are on their way
        session.send(KEY_TAB)
        session.send(KEY_DOWN)
        session.send(b"\r")
        assert await until(session, "still downloading")
        assert "Artist 2" in session.snapshot() and "finish them first" in session.snapshot()
        assert "Artist 3 /" not in session.snapshot()
        assert api.requests_to(f"/v1/artists/{make_id('artist', 3)}/albums") == []
        session.send(KEY_CTRL_C)
        assert await exit_code(session) == 0


def artist_rows_in_order(text: str, first: str, second: str) -> bool:
    """True when the row of `first` comes above the row of `second` (the same list is drawn twice at level 1)."""
    lines = text.splitlines()
    rows = {name: next((i for i, line in enumerate(lines) if f"{name} " in line + " " or line.rstrip().endswith(name)), -1) for name in (first, second)}
    return 0 <= rows[first] < rows[second]


async def test_a_and_r_again_switch_between_a_z_and_the_library_order(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    assert "Artists (A-Z)" in session.snapshot()  # A-Z is the default
    assert artist_rows_in_order(session.snapshot(), "Artist 10", "Artist 2")

    session.send(b"a")  # already in Artists: back to the order of the library
    assert await until(session, lambda t: "(A-Z)" not in t and artist_rows_in_order(t, "Artist 2", "Artist 10"))
    session.send(b"r")  # from another section: only selects, the order is the same list
    assert await until(session, lambda t: "Radio Artists" in t and "(A-Z)" not in t)
    assert artist_rows_in_order(session.snapshot(), "Artist 2", "Artist 10")
    session.send(b"R")  # already in Radio: A-Z again
    assert await until(session, lambda t: "Artists (A-Z)" in t and artist_rows_in_order(t, "Artist 10", "Artist 2"))
    session.send(b"a")  # a different section's key: selects Artists, does not change the order
    assert await until(session, lambda t: "(F)ind / (G)o To:" in t and "Artists (A-Z)" in t)
    assert webapi.requests_to("/v1/me/following") == []  # sorting is local and the list is the library
    assert await exit_code(session, 0.2) is None


async def test_radio_starts_the_station_and_marks_the_artist(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    await library_order(session)

    session.send(b"r")
    assert await until(session, "Radio Artists")
    assert webapi.requests_to("/v1/me/following") == []  # the artists list is the library, shared with Artists
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await played(soloist, f"spotify:station:artist:{make_id('artist', 1)}")
    assert await until(session, "Radio / Artist 1")
    text = session.snapshot()
    assert text.count("\u25b6 Artist 1") == 2  # the listening artist is marked in both panels
    assert "Albums" not in text  # no drill-down
    assert "\u25b6 Artist 0" not in text

    # Esc does nothing here; a second Enter from the right panel starts another radio.
    session.send(KEY_ESC)
    session.send(KEY_TAB)
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await played(soloist, f"spotify:station:artist:{make_id('artist', 2)}")
    assert await until(session, lambda t: "Radio / Artist 2" in t and t.count("\u25b6 Artist 2") == 2 and "\u25b6 Artist 1" not in t)

    # The radio plays other artists' songs: the Now Playing line names the artist of each one.
    radio_track = {
        "uri": OTHER_TRACK["uri"],
        "decorations": {
            "identity": {"name": "Radio Tune"},
            "creators": [{"entity": {"entity_type": "artist", "decorations": {"identity": {"name": "Some Singer"}}}}],
        },
    }
    await soloist.broadcast({"type": "track_changed", "item": radio_track})
    assert await until(session, lambda t: "Radio Tune - Some Singer" in t)
    assert await exit_code(session, 0.2) is None


async def test_playlists_restricted_notice_and_local_choices(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    session.send(b"P")
    assert await until(session, "Playlist 11")
    text = session.snapshot()
    assert "Owner / Notes" in text and "Me" in text and "Spotify [play only]" in text

    # A playlist of somebody else: no items are requested, "Play all" still plays it.
    restricted = make_id("playlist", PLAYLIST_RESTRICTED)
    for _ in range(playlist_row(PLAYLIST_RESTRICTED)):
        session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Playlist 2 / Tracks")
    assert await until(session, "Track list not available for this playlist")
    assert 'Select "Play all" and press Enter' in session.snapshot()
    session.send(b"\r")
    assert await played(soloist, make_uri("playlist", PLAYLIST_RESTRICTED))
    assert webapi.requests_to(f"/v1/playlists/{restricted}/items") == []

    # One of mine: the tracks are listed (title, artist, duration) and playable one by one.
    session.send(KEY_ESC)
    for _ in range(playlist_row(PLAYLIST_RESTRICTED) - playlist_row(0)):
        session.send(KEY_UP)
    session.send(b"\r")
    assert await until(session, "Playlist 0 / Tracks")
    assert await until(session, "Track 6")
    text = session.snapshot()
    assert "Artist" in text and "03:20" in text and "Track list not available" not in text
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await played(soloist, make_uri("track", 0))


async def test_playlist_items_forbidden_shows_the_courtesy_notice(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi(quirk=QUIRK_PLAYLIST_FORBIDDEN) as forbidden:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(forbidden))
        assert await until(session, "Artist 14")
        session.send(b"p")
        assert await until(session, "Playlist 11")
        session.send(b"\r")  # playlist 0 is readable according to the list, but Spotify answers 403
        assert await until(session, "Track list not available for this playlist")
        assert "(HTTP 403)" not in session.snapshot()  # a courtesy text, not an error
        session.send(b"\r")
        assert await played(soloist, make_uri("playlist", 0))


async def test_podcasts_descriptions_and_episodes(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    session.send(b"c")
    assert await until(session, "Description of show 4")
    text = session.snapshot()
    assert "Podcasts" in row(session, 1) and "Description" in text and "Show 0" in text
    session.send(b"\r")
    assert await until(session, "Show 0 / Episodes")
    assert await until(session, "Episode 9")  # 30 episodes, one page; the panel shows what fits
    text = session.snapshot()
    assert "Play all" not in text  # a show is not playable
    assert "Episode 0 [played]" in text and "Episode 1" in text and "Episode 1 [played]" not in text
    assert "2026-04-01" in text and "30:00" in text
    session.send(b"\r")  # no "Play all" row: the cursor starts on the first episode
    assert await played(soloist, make_uri("episode", 0))
    session.send(KEY_ESC)
    assert await until(session, lambda t: "Show 0 / Episodes" not in t and "Description of show 4" in t)


# ------------------------------------------------------------------------- Web API trouble


async def test_a_rate_limit_while_the_albums_load_shows_the_reason_and_the_wait(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi(quirk=QUIRK_RATE_LIMITED) as limited:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(limited))
        assert await until(session, "Artist 14")
        session.send(KEY_DOWN)
        session.send(b"\r")
        assert await until(session, "Retry after 17s")  # the panel says why it is empty, not just "Loading..."
        text = session.snapshot()
        assert "rate limit" in text and "Loading" not in text
        assert len(limited.requests_to("/v1/artists/" + make_id("artist", 1) + "/albums")) == 1

        # Opening the artist again inside the wait is answered locally: the reason becomes the countdown, Spotify hears nothing.
        session.send(KEY_ESC)
        session.send(b"\r")
        assert await until(session, "waiting")
        await asyncio.sleep(0.3)
        assert len(limited.requests_to("/v1/artists/" + make_id("artist", 1) + "/albums")) == 1


async def test_a_long_rate_limit_is_obeyed_whole_and_shown_in_hours(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi(quirk=QUIRK_RATE_LIMITED_LONG) as limited:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(limited))
        assert await until(session, "Artist 14")
        session.send(KEY_DOWN)
        session.send(b"\r")
        assert await until(session, lambda t: "Retry after 17098s" in t and "(about 4h 44m)" in t)
        assert len(limited.requests_to("/v1/artists/" + make_id("artist", 1) + "/albums")) == 1

        # Whatever is asked next is answered here with the time that is left, in hours: it is not capped at a few minutes.
        session.send(KEY_ESC)
        session.send(b"\r")
        assert await until(session, lambda t: "rate limit reached" in t and "4h 44m" in t)
        session.send(KEY_ESC)
        session.send(b"p")  # another section: the block is global
        session.send(b"\r")
        assert await until(session, lambda t: "rate limit reached" in t and "4h 4" in t)
        await asyncio.sleep(0.3)
        assert len(limited.api_requests()) == 1


async def test_web_api_rate_limit_is_reported_and_enter_retries_locally(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi(quirk=QUIRK_RATE_LIMITED) as limited:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(limited))
        assert await until(session, "Artist 14")  # the library is local: nothing was asked yet
        assert limited.requests == []
        before = (sdir / "library.json").read_text(encoding="utf-8")

        # A sync meets the 429: the reason and the wait are shown, and nothing is written.
        session.send(b"y")
        assert await until(session, "Retry after 17s")
        assert "rate limit exceeded" in session.snapshot() and "Syncing Library" not in session.snapshot()
        assert len(limited.requests_to("/v1/me/following")) == 1
        assert (sdir / "library.json").read_text(encoding="utf-8") == before
        assert not (sdir / "library.json.bak").exists()

        # The playback keys are not affected by a failing Web API.
        session.send(b" ")
        assert await commands(soloist, 1) == ["play"]

        # Syncing again inside the Retry-After window is refused locally, without a request to Spotify.
        session.send(b"y")
        assert await until(session, "waiting")
        await asyncio.sleep(0.3)
        assert len(limited.requests_to("/v1/me/following")) == 1
        assert (sdir / "library.json").read_text(encoding="utf-8") == before
        assert await exit_code(session, 0.2) is None


async def test_web_api_server_error_is_shown_without_closing_the_ui(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi(quirk=QUIRK_SERVER_ERROR) as broken:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(broken))
        assert await until(session, "Artist 14")
        before = (sdir / "library.json").read_text(encoding="utf-8")
        session.send(b"y")
        assert await until(session, "unavailable (HTTP 500)")
        assert (sdir / "library.json").read_text(encoding="utf-8") == before
        session.send(b"s")
        assert await until(session, "SHF:ON")
        session.send(b"q")
        assert await exit_code(session) == 0


async def test_web_api_quit_does_not_wait_for_a_slow_request(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi(quirk=QUIRK_HANG) as slow:  # every answer takes 4 s
        session = launch_explicit(sessions, sdir, soloist, env=web_env(slow))
        assert await until(session, "Artist 14")
        session.send(b"y")
        assert await until(session, "Fetching Artists... (0 loaded)")  # the box stays up while Spotify is slow
        started = time.monotonic()
        session.send(b"q")
        assert await exit_code(session, 3.5) == 0
        assert time.monotonic() - started < 3.0, "quitting must abort the request in flight"
        assert session.screen.alt_screen_left


# ===================================================== Search (Iteration 4.4)

BACKSPACE = b"\x7f"
SEARCH_TYPES = {"track", "album", "artist", "playlist", "show", "episode"}
# Rows of the results of any query on the mock (5 per type; the artists and shows are fewer): tracks 0-4,
# artists 5-8, albums 9-13, playlists 14-18, shows 19-21, episodes 22-26, then "Load more".
ROW_ARTIST, ROW_ALBUM, ROW_PLAYLIST, ROW_SHOW, ROW_EPISODE, ROW_MORE = 5, 9, 14, 19, 22, 27


def search_requests(api: MockWebApi) -> list[RecordedRequest]:
    return api.requests_to("/v1/search")


async def open_search(session: PtySession, query: str) -> None:
    """Opens the box, types `query` and presses Enter; returns once the results are on the screen."""
    assert await until(session, "Artist 14")
    session.send(b"f")
    assert await until(session, "Search: [")
    session.send(query.encode("utf-8"))
    session.send(b"\r")
    assert await until(session, "Duration")


async def test_search_box_takes_every_key_as_text_and_sends_the_query_encoded(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi
) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    session.send(b"f")
    assert await until(session, "Search: [")
    text = session.snapshot()
    assert "Type a search and press Enter" in text and "(Enter)Search" in text and "(Q)uit" not in text
    assert "Artist 0" in text and "Artist 14" in text  # the section underneath stays on the left

    # Every shortcut is text while the box has the focus: nothing quits, nothing reaches Soloist.
    session.send(b"qsthapcr/ ")
    assert await until(session, "qsthapcr/")
    session.send(KEY_LEFT)
    session.send(KEY_RIGHT)
    session.send(KEY_TAB)
    session.send(KEY_DOWN)
    await asyncio.sleep(0.3)
    assert await exit_code(session, 0.1) is None
    assert await commands(soloist, 1, 0.4) == []
    assert "Playlists" not in row(session, 2) and "Search: [ qsthapcr/" in row(session, 1)

    # Backspace empties it; a blank query is refused with a hint and nothing is sent.
    for _ in range(12):
        session.send(BACKSPACE)
    assert await until(session, lambda t: "qsthapcr" not in t)
    session.send(b"   ")
    session.send(b"\r")
    assert await until(session, "Type something to search for")
    assert not search_requests(webapi)
    for _ in range(3):
        session.send(BACKSPACE)

    # The query is one percent-encoded value: what looks like parameters in it stays text.
    session.send("a&type=x&limit=1000 caf\u00e9".encode("utf-8"))
    session.send(b"\r")
    assert await until(session, "Duration")
    requests = search_requests(webapi)
    assert len(requests) == 1
    query = requests[0].query
    assert query["q"] == ["a&type=x&limit=1000 caf\u00e9"]
    assert set(query["type"][0].split(",")) == SEARCH_TYPES
    assert query["limit"] == ["5"] and query["offset"] == ["0"] and "market" not in query
    text = session.snapshot()
    for heading in ("Tracks", "Artists", "Albums"):
        assert heading in text
    assert "Track 0" in text and "Artist 0" in text and "Genre" in text and "Year" in text
    assert "Search: [ a&type=x" in row(session, 1)

    # Esc closes it and gives the focus back to the list underneath.
    session.send(KEY_ESC)
    assert await until(session, lambda t: "Search: [" not in t and "Tracks" not in t)
    assert "\u2502 Artists" in row(session, 1)
    session.send(b"q")
    assert await exit_code(session) == 0


@pytest.mark.parametrize(
    ("downs", "title", "uri"),
    [
        pytest.param(2, "Artist 0 / Album 2 / Tracks", f"spotify:track:{make_id('track', 2)}", id="track"),
        pytest.param(ROW_ARTIST + 2, "Artist 2 / Albums", f"spotify:artist:{make_id('artist', 2)}", id="artist"),
        pytest.param(ROW_ALBUM + 2, "Artist 2 / Album 2 / Tracks", f"spotify:album:{make_id('album', 2)}", id="album"),
        pytest.param(ROW_PLAYLIST + 1, "Playlist 1 / Tracks", f"spotify:playlist:{make_id('playlist', 1)}", id="playlist"),
        pytest.param(ROW_SHOW + 1, "Show 1 / Episodes", f"spotify:episode:{make_id('episode', 0)}", id="show"),
        pytest.param(ROW_EPISODE + 2, "Show 1 / Episodes", f"spotify:episode:{make_id('episode', 2)}", id="episode"),
    ],
)
async def test_search_opens_each_result_in_its_place_and_a_second_enter_plays(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi, downs: int, title: str, uri: str
) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    await open_search(session, "mix")
    for _ in range(downs):
        session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, lambda t: "Search: [" not in t and title in row(session, 1))
    # What the section shows once the lists have arrived, then Enter on the cursor.
    if title.endswith("Tracks") and title.startswith("Artist"):
        assert await until(session, "Track 12")
    elif title.endswith("Albums"):
        assert await until(session, "Album 9")
    elif title.startswith("Show"):
        assert await until(session, "Episode 9")
    session.send(b"\r")
    assert await played(soloist, uri), plays(soloist)
    assert plays(soloist) == [uri]  # the first Enter only opened it
    assert await exit_code(session, 0.2) is None


async def test_search_paging_loads_more_and_stops_at_the_last_page(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    await open_search(session, "page")
    for _ in range(ROW_MORE):
        session.send(KEY_DOWN)
    assert await until(session, "[ Load more results ]")
    session.send(b"\r")
    assert await until(session, lambda t: len(search_requests(webapi)) == 2)
    assert search_requests(webapi)[1].query["offset"] == ["5"] and search_requests(webapi)[1].query["q"] == ["page"]
    for _ in range(ROW_MORE + 5):
        session.send(KEY_UP)
    assert await until(session, "Track 5")  # the second page of the tracks sits under the first
    assert plays(soloist) == []
    # Walk to the end through every page: the mock has 37 tracks, so eight pages of five, then no more "Load more".
    for _ in range(12):
        for _ in range(8):
            session.send(KEY_PGDN)
        if await until(session, "[ Load more results ]", 2.0):
            before = len(search_requests(webapi))
            session.send(b"\r")
            assert await until(session, lambda _t, n=before: len(search_requests(webapi)) > n)
        else:
            break
    assert len(search_requests(webapi)) == 8
    session.send(KEY_PGDN)
    assert await until(session, lambda t: "Load more" not in t and "Episode 24" in t)
    assert await exit_code(session, 0.2) is None


async def test_search_esc_help_and_resize_keep_the_box_and_the_results(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi
) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    session.send(b"/")
    assert await until(session, "Search: [")
    session.send(b"hello")
    session.send(KEY_F1)  # Help over the box: letters are not commands there either
    assert await until(session, "Sections")
    session.send(KEY_ESC)
    assert await until(session, lambda t: "Sections" not in t and "Search: [ hello" in t)

    session.send(b"\r")
    assert await until(session, "Duration")
    session.send(KEY_PGDN)
    session.resize(60, 16)
    assert await until(session, lambda t: "Search: [" in t and "Tracks" in t)
    session.resize(120, 40)
    assert await until(session, lambda t: "Search: [ hello" in t)
    session.resize(40, 10)
    assert await until(session, "Terminal too small")
    session.resize(100, 30)
    assert await until(session, "Search: [ hello")

    # F goes back to the box with the text; Esc from there closes everything.
    session.send(b"f")
    assert await until(session, "(Enter)Search")
    session.send(b"!")
    assert await until(session, "Search: [ hello!")
    session.send(KEY_ESC)
    assert await until(session, lambda t: "Search: [" not in t)
    # Outside the search Q quits again.
    session.send(b"q")
    assert await exit_code(session) == 0
    assert session.screen.alt_screen_left


async def test_search_quirks_nulls_missing_sections_and_hostile_names(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi(quirk=QUIRK_SEARCH_NULLS) as nulls:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(nulls))
        await open_search(session, "nulls")
        text = session.snapshot()
        assert "Track 1" in text and "Track 0" not in text  # the first entry of each list was null
    with MockWebApi(quirk=QUIRK_SEARCH_OMITS_SECTIONS) as omits:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(omits))
        await open_search(session, "omits")
        for _ in range(ROW_MORE):
            session.send(KEY_DOWN)
        assert await until(session, "Playlists")
        text = session.snapshot()
        assert "Podcasts" not in text and "Episodes" not in text
    with MockWebApi(quirk=QUIRK_HOSTILE_ANSI_NAMES) as hostile:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(hostile))
        assert await until(session, "Mock Song")
        session.send(b"f")
        session.send(b"evil\r")
        assert await until(session, "Duration")
        raw = session.raw_text()
        assert "\x1b[31mRED" not in raw  # the escape sequence of the name never reaches the terminal
        assert "?[31mRED?" in session.snapshot()


async def test_search_ctrl_c_in_the_box_quits_and_restores_the_terminal(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    session.send(b"f")
    session.send(b"abc")
    assert await until(session, "Search: [ abc")
    session.send(KEY_CTRL_C)  # Q would be a letter here, Ctrl+C is not
    assert await exit_code(session) == 0
    assert session.screen.alt_screen_left
    assert not list((sdir / "data").glob("*.tmp"))  # nothing was left behind

    # The same with results on the screen and a request just sent.
    session = launch_explicit(sessions, sdir, soloist)
    await open_search(session, "bye")
    session.send(KEY_CTRL_C)
    assert await exit_code(session) == 0
    assert session.screen.alt_screen_left
    assert not list((sdir / "data").glob("*.tmp"))


async def test_search_episode_without_its_show_reports_and_stays(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi(quirk=QUIRK_EPISODE_WITHOUT_SHOW) as odd:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(odd))
        await open_search(session, "talk")
        for _ in range(ROW_EPISODE):
            session.send(KEY_DOWN)
        session.send(b"\r")
        assert await until(session, "without a usable show")
        assert "Search: [ talk" in row(session, 1) and "Duration" in session.snapshot()  # still in the search
        assert odd.requests_to(f"/v1/episodes/{make_id('episode', 0)}")
        assert plays(soloist) == []


async def test_search_rate_limit_is_reported_and_enter_retries_locally(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi(quirk=QUIRK_RATE_LIMITED) as limited:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(limited))
        assert await until(session, "Artist 14")
        session.send(b"f")
        session.send(b"jazz\r")
        assert await until(session, lambda t: "Retry after 17s" in t and "Search: [ jazz" in t)
        assert len(search_requests(limited)) == 1
        assert await until(session, "Press Enter to retry")
        session.send(b"\r")
        assert await until(session, "waiting")
        assert len(search_requests(limited)) == 1  # the retry was answered locally: nothing more reached Spotify
        # The playback keys still work from the results; Esc leaves.
        session.send(b" ")
        assert await commands(soloist, 1) == ["play"]
        session.send(KEY_ESC)
        assert await until(session, lambda t: "Search: [" not in t)
        assert await exit_code(session, 0.2) is None


# ============================================== Local library and manual sync (Iteration 5.1)


def read_library(directory: Path) -> dict[str, list[dict[str, object]]]:
    return json.loads((directory / "library.json").read_text(encoding="utf-8"))  # type: ignore[no-any-return]


async def test_library_empty_start_shows_the_hint_and_asks_spotify_nothing(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi
) -> None:
    """Spec 10.3: no library.json -> every list says how to fill it, nothing is created and no request is made."""
    (sdir / "library.json").unlink()
    session = launch_explicit(sessions, sdir, soloist)

    assert await until(session, "Mock Song")
    assert await until(session, "No items in local library.")
    assert "Press Y to sync from Spotify." in session.snapshot() and "Loading..." not in session.snapshot()
    for key, title in ((b"p", "Playlists"), (b"c", "Podcasts"), (b"r", "Radio"), (b"a", "Artists")):
        session.send(key)
        assert await until(session, lambda t, title=title: title in t.split("\n")[1] and "No items in local library." in t)
    await asyncio.sleep(0.3)
    assert webapi.requests == []
    assert not (sdir / "library.json").exists()
    assert await exit_code(session, 0.2) is None


async def test_library_is_shown_at_start_with_local_only_items_and_no_request(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi
) -> None:
    """Spec 10.3: what is in library.json shows at once, even entries Spotify has never heard of."""
    document = library_document()
    document["artists"].append({"id": make_id("artist", 900), "name": "Only Here Artist", "genres": ""})  # type: ignore[union-attr]
    document["playlists"].append({"id": make_id("playlist", 900), "name": "Only Here List", "owner": "Me", "total_items": 3})  # type: ignore[union-attr]
    write_library(sdir, document)
    session = launch_explicit(sessions, sdir, soloist)

    assert await until(session, "Only Here Artist")
    session.send(b"p")
    assert await until(session, "Only Here List")
    assert "Playlist 11" in session.snapshot()
    await asyncio.sleep(0.3)
    assert webapi.requests == []


async def test_library_playlist_items_404_degrade_to_play_only_and_play_all_works(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    """Spec 6.1: a 404 on the items (a playlist made by Spotify) is not an error: the notice shows and Play all plays it."""
    with MockWebApi(quirk=QUIRK_PLAYLIST_NOT_FOUND) as missing:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(missing))
        assert await until(session, "Artist 14")
        session.send(b"p")
        assert await until(session, "Playlist 0")
        session.send(b"\r")  # Playlist 0 is readable according to the library: its items are asked and answered 404
        assert await until(session, "Track list not available for this playlist")
        assert "Press Enter to retry" not in session.snapshot() and "Not found" not in session.snapshot()
        assert len(missing.requests_to(f"/v1/playlists/{make_id('playlist', 0)}/items")) == 1
        session.send(b"\r")  # the cursor is on "Play all"
        assert await played(soloist, make_uri("playlist", 0))
        assert await exit_code(session, 0.2) is None


async def test_library_play_only_playlist_asks_nothing_and_plays(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    session.send(b"p")
    assert await until(session, "Playlist 2")
    for _ in range(playlist_row(PLAYLIST_RESTRICTED)):
        session.send(KEY_DOWN)
    session.send(b"\r")  # Playlist 2 has play_only in the library
    assert await until(session, "Track list not available for this playlist")
    session.send(b"\r")
    assert await played(soloist, make_uri("playlist", 2))
    assert not [r for r in webapi.requests if "/items" in r.path]


async def test_library_corrupt_file_exits_3_before_the_alternate_screen(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    (sdir / "library.json").write_text('{"version": 2}', encoding="utf-8")
    session = launch_explicit(sessions, sdir, soloist)

    assert await exit_code(session) == 3
    assert not session.screen.alt_screen_entered
    assert "library.json is corrupted" in session.raw_text()
    assert (sdir / "library.json").read_text(encoding="utf-8") == '{"version": 2}'


async def test_sync_adds_updates_keeps_local_items_and_rotates_the_backup(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    """Spec 10.3: multi-page sync, additive merge, renamed items refreshed, .bak = the previous library.json."""
    document = library_document()
    document["artists"].append({"id": make_id("artist", 900), "name": "Only Here Artist", "genres": "keep me"})  # type: ignore[union-attr]
    document["artists"][3]["name"] = "Old Name"  # type: ignore[index]
    document["playlists"].append({"id": make_id("playlist", 900), "name": "Only Here List", "owner": "Me", "total_items": 3})  # type: ignore[union-attr]
    document["playlists"][1]["total_items"] = 999  # type: ignore[index]
    write_library(sdir, document)
    seeded = (sdir / "library.json").read_text(encoding="utf-8")
    with MockWebApi() as api:
        api.artist_total, api.playlist_total, api.show_total = 120, 55, 5  # three, two and one pages
        api.delay_s = 0.15
        session = launch_explicit(sessions, sdir, soloist, env=web_env(api))
        assert await until(session, "Artist 14")
        await library_order(session)

        session.send(b"y")
        assert await until(session, "Syncing Library")
        assert "Fetching Artists..." in session.snapshot() and "Press Q or Ctrl+C to quit" in session.snapshot()
        # Everything but Q / Ctrl+C waits: no section change, no Help, nothing is written before the end.
        session.send(b"p")
        session.send(b"h")
        session.send(b"y")
        assert (sdir / "library.json").read_text(encoding="utf-8") == seeded
        assert await until(session, "Sync complete", 20.0)
        assert "+105 artists, +43 playlists, 2 updated" in session.snapshot()
        assert "Syncing Library" not in session.snapshot() and "Sections" not in session.snapshot()
        assert "Artists" in row(session, 1)  # the keys pressed meanwhile did nothing

        assert len(api.requests_to("/v1/me/following")) == 3
        assert len(api.requests_to("/v1/me/playlists")) == 2
        assert len(api.requests_to("/v1/me/shows")) == 1
        after_first = read_library(sdir)
        assert len(after_first["artists"]) == 121 and len(after_first["playlists"]) == 56 and len(after_first["podcasts"]) == 5
        names = {str(a["name"]) for a in after_first["artists"]}
        assert "Only Here Artist" in names and "Old Name" not in names and "Artist 119" in names
        assert next(p for p in after_first["playlists"] if p["name"] == "Playlist 1")["total_items"] == 6
        assert any(p["name"] == "Only Here List" for p in after_first["playlists"])
        assert next(a for a in after_first["artists"] if a["name"] == "Only Here Artist")["genres"] == "keep me"
        assert (sdir / "library.json.bak").read_text(encoding="utf-8") == seeded
        first_text = (sdir / "library.json").read_text(encoding="utf-8")

        # The new artists are on screen without leaving the program.
        session.send(KEY_PGDN * 20)
        assert await until(session, "Artist 119")

        # Everything renamed on Spotify: the next sync refreshes the names and rotates the backup again.
        api.name_suffix = " v2"
        session.send(b"y")
        assert await until(session, "180 updated", 20.0)
        second = read_library(sdir)
        assert any(a["name"] == "Artist 3 v2" for a in second["artists"])
        assert any(a["name"] == "Only Here Artist" for a in second["artists"])  # not on Spotify, not touched
        assert (sdir / "library.json.bak").read_text(encoding="utf-8") == first_text

        # Nothing changed: the file and its backup are not written again.
        before = (sdir / "library.json").read_text(encoding="utf-8")
        backup = (sdir / "library.json.bak").read_text(encoding="utf-8")
        session.send(b"y")
        assert await until(session, "library is up to date", 20.0)
        assert (sdir / "library.json").read_text(encoding="utf-8") == before
        assert (sdir / "library.json.bak").read_text(encoding="utf-8") == backup
        assert await exit_code(session, 0.2) is None


async def test_sync_works_from_every_section_and_closes_the_search(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi() as api:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(api))
        assert await until(session, "Artist 14")
        session.send(b"c")
        assert await until(session, "Description of show 4")
        session.send(b"y")
        assert await until(session, "library is up to date")
        # Y in the box is a letter...
        session.send(b"f")
        assert await until(session, "Search: [")
        session.send(b"yes")
        assert await until(session, "Search: [ yes")
        assert len(api.requests_to("/v1/me/following")) == 1
        # ...and with the results open it closes the search and syncs.
        session.send(b"\r")
        assert await until(session, "Duration")
        session.send(b"y")
        assert await until(session, lambda t: "Search: [" not in t and len(api.requests_to("/v1/me/following")) == 2)
        assert await until(session, "library is up to date")


async def test_sync_quit_while_it_runs_writes_nothing(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    before = (sdir / "library.json").read_text(encoding="utf-8")
    with MockWebApi() as api:
        api.artist_total = 200
        api.delay_s = 0.4
        session = launch_explicit(sessions, sdir, soloist, env=web_env(api))
        assert await until(session, "Artist 14")
        session.send(b"y")
        assert await until(session, "Syncing Library")
        session.send(b"q")
        assert await exit_code(session, 5.0) == 0
    assert (sdir / "library.json").read_text(encoding="utf-8") == before
    assert not (sdir / "library.json.bak").exists()


# ============================================ Editing the library (Iteration 5.2)

EDITORIAL_ID = "37i9dQZF1DXcBWIGoYBM5M"
EDITORIAL_URL = f"https://open.spotify.com/intl-it/playlist/{EDITORIAL_ID}?si=9f8a7b"


def web_url(kind: str, index: int) -> str:
    return f"https://open.spotify.com/intl-it/{kind}/{make_id(kind, index)}?si=123"


def entity_requests(api: MockWebApi) -> list[RecordedRequest]:
    """Requests for one artist, playlist or show by id (what the Add dialog asks)."""
    return [r for r in api.api_requests() if re.fullmatch(r"/v1/(artists|playlists|shows)/[A-Za-z0-9]+", r.path)]


def row_of(session: PtySession, text: str) -> int:
    """Index of the first row of the panels (below the header, so a message does not count) that shows ``text``, or -1."""
    for y, line in enumerate(session.snapshot().split("\n")):
        if y >= 5 and text in line:
            return y
    return -1


async def test_artists_playlists_and_podcasts_are_alphabetical_and_the_file_keeps_its_order(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession]
) -> None:
    """Artists, Playlists and Podcasts are sorted when the program starts (case ignored); the file is not."""
    document = library_document(artists=0, playlists=0, shows=0)
    document["artists"] = [{"id": make_id("artist", 800 + i), "name": n} for i, n in enumerate(["Zed Band", "abe Band"])]
    document["playlists"] = [
        {"id": make_id("playlist", 800 + i), "name": n, "owner": "Me", "total_items": 1} for i, n in enumerate(["Zebra mix", "apple mix", "Mango mix"])
    ]
    document["podcasts"] = [
        {"id": make_id("show", 800 + i), "name": n, "total_episodes": 1, "description": "d"} for i, n in enumerate(["Zulu cast", "alpha cast"])
    ]
    write_library(sdir, document)
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Zed Band")
    assert 0 < row_of(session, "abe Band") < row_of(session, "Zed Band")
    session.send(b"p")
    assert await until(session, "Zebra mix")
    assert 0 < row_of(session, "apple mix") < row_of(session, "Mango mix") < row_of(session, "Zebra mix")
    session.send(b"c")
    assert await until(session, "Zulu cast")
    assert 0 < row_of(session, "alpha cast") < row_of(session, "Zulu cast")
    assert (sdir / "library.json").read_text(encoding="utf-8") == json.dumps(document, indent=2)  # nothing written


async def test_a_playlist_added_later_stays_at_the_end_until_the_next_start(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    document = library_document(artists=1, playlists=0, shows=0)
    document["playlists"] = [{"id": make_id("playlist", 810 + i), "name": n, "owner": "Me", "total_items": 1} for i, n in enumerate(["Bravo", "Alpha"])]
    write_library(sdir, document)
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 0")
    session.send(b"p")
    assert await until(session, "Bravo")
    assert row_of(session, "Alpha") < row_of(session, "Bravo")
    session.send(b"d")
    assert await until(session, "Add Playlist")
    session.send(f"https://open.spotify.com/playlist/{make_id('playlist', 820)}".encode())
    session.send(KEY_TAB)
    session.send(b"Aardvark")
    session.send(b"\r")
    assert await until(session, 'Added "Aardvark" to Playlists')
    assert row_of(session, "Alpha") < row_of(session, "Bravo") < row_of(session, "Aardvark")  # not re-sorted
    assert [p["name"] for p in read_library(sdir)["playlists"]] == ["Alpha", "Bravo", "Aardvark"]
    session.send(b"q")
    assert await exit_code(session, 5.0) == 0

    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 0")
    session.send(b"p")
    assert await until(session, "Bravo")
    assert row_of(session, "Aardvark") < row_of(session, "Alpha") < row_of(session, "Bravo")


async def test_add_artist_by_web_url_auto_lookup(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    """Spec 10.2 (1): D, paste the address, Enter: the artist is asked of Spotify, listed, saved, the old file kept as .bak."""
    write_library(sdir, library_document(artists=3))
    seeded = (sdir / "library.json").read_text(encoding="utf-8")
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 2")

    session.send(b"d")
    assert await until(session, "Add Artist")
    text = session.snapshot()
    assert "URL:" in text and "Name:" in text and "(optional - auto-fetched if empty)" in text
    assert "(Enter)Save | (Tab)Field | (Esc)Cancel | Ctrl+C Quit" in text and "(Space)Play" not in text
    session.send(web_url("artist", 20).encode())
    assert await until(session, lambda t: "Add Artist" in t and "?si=123" in t)
    session.send(b"\r")
    assert await until(session, 'Added "Artist 20" to Artists')
    assert "Add Artist" not in session.snapshot() and "Artist 20" in session.snapshot()
    assert [r.path for r in entity_requests(webapi)] == [f"/v1/artists/{make_id('artist', 20)}"]

    document = read_library(sdir)
    assert [a["name"] for a in document["artists"]] == ["Artist 0", "Artist 1", "Artist 2", "Artist 20"]
    assert document["artists"][3]["id"] == make_id("artist", 20)
    assert (sdir / "library.json.bak").read_text(encoding="utf-8") == seeded
    assert await exit_code(session, 0.2) is None


async def test_add_hidden_playlist_404_requires_manual_name_and_plays(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    """Spec 10.2 (2) and the example of section 9: Spotify hides the playlist, the user names it, it plays."""
    with MockWebApi(quirk=QUIRK_PLAYLIST_HIDDEN_404) as api:
        session = launch_explicit(sessions, sdir, soloist, env=web_env(api))
        assert await until(session, "Artist 14")
        session.send(b"p")
        assert await until(session, "Playlist 0")
        session.send(b"d")
        assert await until(session, "Add Playlist")
        session.send(EDITORIAL_URL.encode())
        session.send(b"\r")
        assert await until(session, "(HTTP 404)")
        assert "metadata" in session.snapshot()
        assert [r.path for r in entity_requests(api)] == [f"/v1/playlists/{EDITORIAL_ID}"]

        session.send(b"\r")  # still no name: refused, and Spotify is not asked again
        assert await until(session, "Spotify hides this item. Enter a name to save it.")
        session.send(b"Today's Top Hits")
        session.send(b"\r")
        assert await until(session, 'Added "Today\'s Top Hits" to Playlists')
        assert len(entity_requests(api)) == 1
        saved = [p for p in read_library(sdir)["playlists"] if p["id"] == EDITORIAL_ID]
        assert len(saved) == 1 and saved[0]["name"] == "Today's Top Hits" and saved[0]["play_only"] is True
        assert "Today's Top Hits" in session.snapshot() and "[play only]" in session.snapshot()

        # The cursor is on it: open it (no request for its items) and play it.
        session.send(b"\r")
        assert await until(session, "Track list not available for this playlist")
        session.send(b"\r")
        assert await played(soloist, f"spotify:playlist:{EDITORIAL_ID}")
        assert not [r for r in api.api_requests() if "/items" in r.path]


async def test_add_with_manual_name_skips_network(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    """Spec 10.2 (3): a name typed up front saves at once; Spotify is never asked."""
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    session.send(b"c")
    assert await until(session, "Show 0")
    before = len(webapi.api_requests())
    session.send(b"d")
    assert await until(session, "Add Podcast")
    session.send(f"https://open.spotify.com/show/{make_id('show', 40)}".encode())
    session.send(KEY_TAB)
    session.send("Il mio podcast \u00e8 qui".encode("utf-8"))
    assert await until(session, "Il mio podcast")
    session.send(b"\r")
    assert await until(session, 'Added "Il mio podcast \u00e8 qui" to Podcasts')
    assert len(webapi.api_requests()) == before and not entity_requests(webapi)
    saved = read_library(sdir)["podcasts"][-1]
    assert saved["id"] == make_id("show", 40) and saved["name"] == "Il mio podcast \u00e8 qui"
    assert "Il mio podcast" in session.snapshot()


async def test_add_rejects_spotify_uri_and_wrong_section_url(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    """Spec 10.2 (4): a URI and a link of another kind stay in the dialog with a message; nothing is asked or written."""
    seeded = (sdir / "library.json").read_text(encoding="utf-8")
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    before = len(webapi.api_requests())
    session.send(b"d")
    assert await until(session, "Add Artist")
    session.send(f"spotify:artist:{make_id('artist', 30)}".encode())
    session.send(b"\r")
    assert await until(session, "Invalid URL. Expected https://open.spotify.com/")
    assert "Add Artist" in session.snapshot()

    for _ in range(60):  # clear the field
        session.send(BACKSPACE)
    session.send(EDITORIAL_URL.encode())
    session.send(b"\r")
    assert await until(session, "That is a playlist URL. Switch to Playlists to add it.")
    for _ in range(120):
        session.send(BACKSPACE)
    session.send(f"http://open.spotify.com/artist/{make_id('artist', 30)}".encode())
    session.send(b"\r")
    assert await until(session, "Invalid URL. Expected")
    session.send(KEY_ESC)
    assert await until(session, lambda t: "Add Artist" not in t)
    assert len(webapi.api_requests()) == before
    assert (sdir / "library.json").read_text(encoding="utf-8") == seeded and not (sdir / "library.json.bak").exists()

    # Radio has no list of its own.
    session.send(b"r")
    assert await until(session, "Radio")
    session.send(b"d")
    assert await until(session, "Switch to Artists (A) to add artists.")
    assert "Add Artist" not in session.snapshot()


async def test_add_dialog_takes_every_key_as_text_and_ctrl_c_quits(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    session.send(b"d")
    assert await until(session, "Add Artist")
    session.send(b"qshtyxdapcrf/ ")
    assert await until(session, "qshtyxdapcrf/")
    session.send(KEY_F1)
    session.send(KEY_LEFT)
    session.send(KEY_RIGHT)
    await asyncio.sleep(0.3)
    assert await exit_code(session, 0.1) is None
    assert await commands(soloist, 1, 0.4) == []
    assert "Add Artist" in session.snapshot() and "Help" not in session.snapshot() and "Syncing" not in session.snapshot()
    session.send(KEY_CTRL_C)
    assert await exit_code(session) == 0
    assert session.screen.alt_screen_left


async def test_add_esc_while_waiting_drops_the_late_answer(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    with MockWebApi() as api:
        api.delay_s = 1.0
        session = launch_explicit(sessions, sdir, soloist, env=web_env(api))
        assert await until(session, "Artist 14")
        before = (sdir / "library.json").read_text(encoding="utf-8")
        session.send(b"d")
        assert await until(session, "Add Artist")
        session.send(web_url("artist", 33).encode())
        session.send(b"\r")
        assert await until(session, "Fetching details from Spotify...")
        session.send(b"q")  # text? no: the dialog waits, only Esc and Ctrl+C act
        session.send(KEY_ESC)
        assert await until(session, lambda t: "Add Artist" not in t)
        await asyncio.sleep(1.5)  # the answer arrives, nobody is waiting for it
        assert (sdir / "library.json").read_text(encoding="utf-8") == before
        assert "Artist 33" not in session.snapshot()
        assert await exit_code(session, 0.2) is None


async def test_add_existing_id_says_so_and_writes_nothing(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    before = (sdir / "library.json").read_text(encoding="utf-8")
    session.send(b"d")
    assert await until(session, "Add Artist")
    session.send(web_url("artist", 3).encode())
    session.send(KEY_TAB)
    session.send(b"Whatever")
    session.send(b"\r")
    assert await until(session, '"Whatever" is already in Artists.')
    assert (sdir / "library.json").read_text(encoding="utf-8") == before and not (sdir / "library.json.bak").exists()
    assert "Add Artist" not in session.snapshot()


async def test_search_quick_add_d(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    """Spec 10.2 (5): D on a result saves it with no form and no request; the search stays open."""
    write_library(sdir, library_document(artists=2, playlists=0, shows=0))
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 1")
    session.send(b"f")
    assert await until(session, "Search: [")
    session.send(b"mix\r")
    assert await until(session, "Duration")
    before = len(webapi.api_requests())

    session.send(b"d")  # a track
    assert await until(session, "Only artists, playlists and podcasts can be added to the library.")
    assert len(read_library(sdir)["artists"]) == 2
    for _ in range(ROW_ARTIST + 2):
        session.send(KEY_DOWN)
    session.send(b"d")
    assert await until(session, 'Added "Artist 2" to Artists')
    for _ in range(ROW_PLAYLIST - ROW_ARTIST - 2 + 3):  # Playlist 3: the search never says if the items are readable
        session.send(KEY_DOWN)
    session.send(b"D")
    assert await until(session, 'Added "Playlist 3" to Playlists')
    for _ in range(ROW_SHOW - ROW_PLAYLIST - 3):
        session.send(KEY_DOWN)
    session.send(b"d")
    assert await until(session, 'Added "Show 0" to Podcasts')
    session.send(b"d")
    assert await until(session, '"Show 0" is already in Podcasts.')
    assert "Search: [" in session.snapshot() and "Podcasts" in session.snapshot()  # the results are still there
    assert len(webapi.api_requests()) == before  # no request of any kind

    document = read_library(sdir)
    assert [a["name"] for a in document["artists"]] == ["Artist 0", "Artist 1", "Artist 2"]
    assert [(p["name"], p["play_only"]) for p in document["playlists"]] == [("Playlist 3", False)]
    assert [s["name"] for s in document["podcasts"]] == ["Show 0"]

    session.send(KEY_ESC)
    assert await until(session, lambda t: "Search: [" not in t and "Artist 2" in t)
    session.send(b"p")
    assert await until(session, "Playlist 3")


async def test_delete_item_with_confirmation_and_cancel(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    """Spec 10.2 (6): X asks; N and Esc keep it; Y removes it (file + .bak); a later sync brings it back."""
    seeded = (sdir / "library.json").read_text(encoding="utf-8")
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    session.send(b"x")
    assert await until(session, 'Remove "Artist 0" from local library?')
    text = session.snapshot()
    assert "Remove from Local Library" in text and "(If still on Spotify, Y sync re-adds it)" in text
    assert "[Y] Yes, remove    [N] Cancel" in text and "(Y/Enter)Confirm remove | (N/Esc)Cancel" in text
    session.send(b"q")  # ignored in this dialog
    session.send(b" ")
    await asyncio.sleep(0.3)
    assert await exit_code(session, 0.1) is None and await commands(soloist, 1, 0.3) == []
    session.send(b"n")
    assert await until(session, lambda t: "Remove from Local Library" not in t)
    session.send(b"x")
    assert await until(session, "Remove from Local Library")
    session.send(KEY_ESC)
    assert await until(session, lambda t: "Remove from Local Library" not in t)
    assert (sdir / "library.json").read_text(encoding="utf-8") == seeded and not (sdir / "library.json.bak").exists()

    follows = len(webapi.requests_to("/v1/me/following"))
    session.send(b"x")
    assert await until(session, "Remove from Local Library")
    session.send(b"y")  # confirms the removal: it is not the sync
    assert await until(session, 'Removed "Artist 0" from local library.')
    await asyncio.sleep(0.3)
    assert len(webapi.requests_to("/v1/me/following")) == follows and "Syncing Library" not in session.snapshot()
    assert [a["name"] for a in read_library(sdir)["artists"]][:2] == ["Artist 1", "Artist 2"]
    assert (sdir / "library.json.bak").read_text(encoding="utf-8") == seeded
    assert "Artist 1" in session.snapshot()

    # Spotify still has it: the next sync adds it again (at the end).
    session.send(b"y")
    assert await until(session, "Sync complete: +1 artists", 20.0)
    assert [a["name"] for a in read_library(sdir)["artists"]][-1] == "Artist 0"


async def test_delete_at_level_2_removes_the_left_row_and_goes_back(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    session = launch_explicit(sessions, sdir, soloist)
    assert await until(session, "Artist 14")
    session.send(KEY_DOWN)  # Artist 1
    session.send(b"\r")
    assert await until(session, "Album 9")
    session.send(b"x")  # the right panel shows albums: nothing to remove
    await asyncio.sleep(0.3)
    assert "Remove from Local Library" not in session.snapshot()
    session.send(KEY_TAB)
    session.send(b"x")
    assert await until(session, 'Remove "Artist 1" from local library?')
    session.send(b"\r")
    assert await until(session, 'Removed "Artist 1" from local library.')
    assert await until(session, lambda t: "Album 9" not in t)  # the artist that was open is gone: back to the list
    assert [a["name"] for a in read_library(sdir)["artists"]][:2] == ["Artist 0", "Artist 2"]
    assert await exit_code(session, 0.2) is None


def _line_of(session: PtySession, pattern: str) -> int:
    """Row of the panels (below the header) whose text matches the regular expression, or -1."""
    for y, line in enumerate(session.snapshot().split("\n")):
        if y >= 5 and re.search(pattern, line):
            return y
    return -1


@pytest.mark.parametrize(("gap", "least"), [("600", 0.55), ("", 9.9)])  # an empty value means the default: 10 s
async def test_the_requests_to_spotify_keep_a_pause_between_them(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi, gap: str, least: float
) -> None:
    """Opening an artist makes three requests in a row (two pages of albums and the "appears on" one): each one starts
    at least the pause after the end of the one before."""
    session = launch_explicit(sessions, sdir, soloist, rows=40, env={**web_env(), "SPOTIC_WEB_MIN_GAP_MS": gap})
    assert await until(session, "Artist 14")
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Artist 1 / Albums")
    assert await until(session, "Loading albums")  # the pause is not an error: the panel keeps saying Loading
    assert await until(session, "Appears 2", 40.0)
    calls = [r for r in webapi.api_requests() if r.path == "/v1/artists/" + make_id("artist", 1) + "/albums"]
    assert len(calls) == 3
    gaps = [b.at - a.at for a, b in itertools.pairwise(calls)]
    assert all(spacing >= least for spacing in gaps), gaps
    assert "rate limit" not in session.snapshot()


def saved_albums(sdir: Path, artist: str, age_days: float, names: tuple[str, ...] = ("Saved Album",)) -> Path:
    """Writes the on-disk copy of the albums of `artist` the way the TUI does, `age_days` old."""
    document = {
        "version": 1,
        "kind": "albums",
        "id": artist,
        "fetched_at": int(time.time() - age_days * 86400),
        "has_next": False,
        "next_offset": 0,
        "total": len(names),
        "complete": True,
        "items": [
            {"id": make_id("album", 40 + n), "name": name, "album_type": "album", "release_date": "2020-01-01", "total_tracks": 7}
            for n, name in enumerate(names)
        ],
    }
    path = sdir / "webcache" / f"albums_{artist}.json"
    path.parent.mkdir(exist_ok=True)
    path.write_text(json.dumps(document), encoding="utf-8")
    return path


async def test_the_lists_are_kept_on_disk_and_the_next_run_asks_spotify_nothing(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi
) -> None:
    artist = make_id("artist", 1)
    session = launch_explicit(sessions, sdir, soloist, rows=40)
    assert await until(session, "Artist 14")
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Appears 2")
    assert await until(session, lambda t: "Loading" not in t)
    assert (sdir / "webcache" / f"albums_{artist}.json").exists()
    session.send(KEY_DOWN)  # Album 0 (row 0 is "Play all"): its tracks
    session.send(b"\r")
    assert await until(session, "Artist 1 / Album 0 / Tracks")
    assert await until(session, lambda t: "Track 0" in t and "Loading" not in t)
    assert len(list((sdir / "webcache").glob("tracks_*.json"))) == 1
    asked = len(webapi.api_requests())
    assert asked > 0
    session.send(b"q")
    assert await exit_code(session) == 0

    # Another run, same folder: the same screens, and not one request to Spotify.
    session = launch_explicit(sessions, sdir, soloist, rows=40)
    assert await until(session, "Artist 14")
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Appears 2")
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Artist 1 / Album 0 / Tracks")
    assert await until(session, "Track 0")
    assert "Loading" not in session.snapshot()
    assert len(webapi.api_requests()) == asked


async def test_cach_e_loads_the_list_again_and_only_where_there_is_a_list(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi
) -> None:
    artist = make_id("artist", 1)
    albums = "/v1/artists/" + artist + "/albums"
    session = launch_explicit(sessions, sdir, soloist, rows=40)
    assert await until(session, "Artist 14")
    session.send(b"e")  # the artists are the local library: Y syncs them
    assert await until(session, "Nothing to reload")
    assert webapi.requests == []
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Appears 2")
    assert await until(session, lambda t: "Loading" not in t)
    first = len(webapi.requests_to(albums))
    assert first == 3

    # The saved copy is good for a week, yet E asks again, and the new list replaces the old one on screen and on disk.
    path = sdir / "webcache" / f"albums_{artist}.json"
    stamp = json.loads(path.read_text(encoding="utf-8"))["fetched_at"] - 1000
    document = json.loads(path.read_text(encoding="utf-8"))
    document["fetched_at"] = stamp
    path.write_text(json.dumps(document), encoding="utf-8")
    webapi.delay_s = 0.3  # long enough to see the old list while the new one comes
    session.send(b"e")
    assert await until(session, "Reloading")
    assert "Album 0" in session.snapshot() and "Appears 2" in session.snapshot()  # the old list stays on screen
    assert json.loads(path.read_text(encoding="utf-8"))["fetched_at"] == stamp  # and so does its file
    assert await until(session, lambda t: "Reloading" not in t)
    assert len(webapi.requests_to(albums)) == 2 * first
    assert json.loads(path.read_text(encoding="utf-8"))["fetched_at"] > stamp + 900
    assert "Album 0" in session.snapshot() and "Appears 2" in session.snapshot()


async def test_a_saved_copy_is_used_while_it_is_young_and_shown_when_spotify_will_not_answer(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession]
) -> None:
    artist = make_id("artist", 1)
    with MockWebApi(quirk=QUIRK_RATE_LIMITED) as limited:
        # Young: no request at all (every request would be answered with a 429).
        saved_albums(sdir, artist, age_days=1)
        session = launch_explicit(sessions, sdir, soloist, rows=40, env=web_env(limited))
        assert await until(session, "Artist 14")
        session.send(KEY_DOWN)
        session.send(b"\r")
        assert await until(session, "Saved Album")
        assert limited.requests == []
        session.send(b"q")
        assert await exit_code(session) == 0

        # Ten days old: Spotify is asked, says no, and the old list is shown with the reason.
        path = saved_albums(sdir, artist, age_days=10, names=("Saved Album", "Second Saved"))
        before = path.read_text(encoding="utf-8")
        session = launch_explicit(sessions, sdir, soloist, rows=40, env=web_env(limited))
        assert await until(session, "Artist 14")
        session.send(KEY_DOWN)
        session.send(b"\r")
        assert await until(session, "Second Saved")
        text = session.snapshot()
        assert "copy saved 10 days ago" in text and "Loading" not in text and "Press Enter to retry" not in text
        assert len(limited.requests_to("/v1/artists/" + artist + "/albums")) == 1
        assert path.read_text(encoding="utf-8") == before  # the file was not touched


def partial_albums(sdir: Path, artist: str, *, own_pages: int, total: int, age_days: float = 0.5) -> Path:
    """The file of an artist whose own albums stopped after `own_pages` pages of ten (the way the TUI keeps them)."""
    document = {
        "version": 1,
        "kind": "albums",
        "id": artist,
        "fetched_at": int(time.time() - age_days * 86400),
        "has_next": True,
        "next_offset": own_pages * 10,
        "total": total,
        "complete": False,
        "appears_total": 0,
        "series": "own",
        "items": [
            {"id": make_id("album", n), "name": f"Album {n}", "album_type": "album", "release_date": "2020-01-01", "total_tracks": 7}
            for n in range(own_pages * 10)
        ],
    }
    path = sdir / "webcache" / f"albums_{artist}.json"
    path.parent.mkdir(exist_ok=True)
    path.write_text(json.dumps(document), encoding="utf-8")
    return path


async def test_a_download_that_stopped_half_way_goes_on_from_the_saved_pages(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi
) -> None:
    artist = make_id("artist", 1)
    albums = "/v1/artists/" + artist + "/albums"
    path = partial_albums(sdir, artist, own_pages=1, total=15)
    session = launch_explicit(sessions, sdir, soloist, rows=40)
    assert await until(session, "Artist 14")
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Appears 2")
    assert await until(session, lambda t: "Loading" not in t)
    calls = webapi.requests_to(albums)
    assert len(calls) == 2  # the second page of the own albums, and the "appears on" series: not the first page again
    assert calls[0].query["offset"] == ["10"] and calls[0].query["limit"] == ["10"]
    assert "include_groups" in calls[0].query and calls[0].query["include_groups"] != ["appears_on"]
    assert calls[1].query["include_groups"] == ["appears_on"] and calls[1].query["offset"] == ["0"]
    document = json.loads(path.read_text(encoding="utf-8"))
    assert document["complete"] is True and document["has_next"] is False and "series" not in document
    assert document["total"] == 15 and document["appears_total"] == 3 and len(document["items"]) == 18


async def test_a_list_that_changes_while_it_loads_is_downloaded_again_from_the_start(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    artist = make_id("artist", 1)
    albums = "/v1/artists/" + artist + "/albums"
    with MockWebApi(artist_album_total_later=16) as changing:  # the first page says 15, every later one 16
        session = launch_explicit(sessions, sdir, soloist, rows=40, env=web_env(changing))
        assert await until(session, "Artist 14")
        session.send(KEY_DOWN)
        session.send(b"\r")
        assert await until(session, "Appears 2")
        assert await until(session, lambda t: "Loading" not in t)
        calls = [(r.query["offset"][0], r.query["include_groups"][0]) for r in changing.requests_to(albums)]
        # page 1 (15), page 2 (16: the list changed), page 1 and page 2 again (16), then the "appears on" series
        assert [offset for offset, _ in calls[:4]] == ["0", "10", "0", "10"] and calls[4][1] == "appears_on"
        assert len(calls) == 5
        document = json.loads((sdir / "webcache" / f"albums_{artist}.json").read_text(encoding="utf-8"))
        assert document["complete"] is True and document["total"] == 16 and len(document["items"]) == 19


async def test_a_saved_half_list_is_not_shown_when_spotify_will_not_answer(sdir: Path, soloist: MockSoloist, sessions: list[PtySession]) -> None:
    artist = make_id("artist", 1)
    path = partial_albums(sdir, artist, own_pages=1, total=15, age_days=10)  # too old to be resumed
    before = path.read_text(encoding="utf-8")
    with MockWebApi(quirk=QUIRK_RATE_LIMITED) as limited:
        session = launch_explicit(sessions, sdir, soloist, rows=40, env=web_env(limited))
        assert await until(session, "Artist 14")
        session.send(KEY_DOWN)
        session.send(b"\r")
        assert await until(session, "rate limit")
        text = session.snapshot()
        assert "incomplete" in text and "Album 0" not in text and "Press Enter to retry" in text
        assert path.read_text(encoding="utf-8") == before  # the file is left as it was


async def test_a_damaged_saved_list_is_ignored_and_replaced(sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi) -> None:
    artist = make_id("artist", 1)
    path = saved_albums(sdir, artist, age_days=1)
    path.write_text('{"version": 1, "kind": "albums"', encoding="utf-8")
    session = launch_explicit(sessions, sdir, soloist, rows=40)
    assert await until(session, "Artist 14")
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Appears 2")
    assert await until(session, lambda t: "Loading" not in t)
    assert len(webapi.requests_to("/v1/artists/" + artist + "/albums")) == 3
    document = json.loads(path.read_text(encoding="utf-8"))
    assert document["id"] == artist and len(document["items"]) > 5  # a good file took its place


async def test_albums_are_grouped_by_type_newest_first_with_a_line_between_the_groups(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi
) -> None:
    session = launch_explicit(sessions, sdir, soloist, rows=40)
    assert await until(session, "Artist 14")
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Artist 1 / Albums")
    assert await until(session, "Appears 2")  # the albums the artist appears on arrive last
    assert await until(session, lambda t: "Loading" not in t)

    # Albums (newest first: Album 0 is 2024 and Album 14 is 2010), then the singles, the compilation, and the appears-on series.
    albums = [0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 14]
    rows = [_line_of(session, rf"\bAlbum {n}\b") for n in albums]
    assert rows == sorted(rows) and rows[0] > 0 and rows[-1] - rows[0] == len(albums) - 1  # one block, no gap inside it
    singles = [_line_of(session, rf"\bAlbum {n}\b") for n in (3, 7, 11)]
    compilation = _line_of(session, r"\bAlbum 13\b")
    appears = [_line_of(session, rf"Appears {n}\b") for n in range(3)]
    assert singles == [rows[-1] + 2, rows[-1] + 3, rows[-1] + 4]  # a line separates the groups
    assert compilation == singles[-1] + 2 and appears == [compilation + 2, compilation + 3, compilation + 4]
    lines = session.snapshot().split("\n")
    for y in (rows[-1] + 1, singles[-1] + 1, compilation + 1):
        assert "\u2500\u2500\u2500" in lines[y].split("\u2502")[2] and "Album" not in lines[y].split("\u2502")[2]
    assert "Single" in lines[singles[0]] and "Compil." in lines[compilation] and "Album" in lines[rows[0]]
    assert "2024" in lines[rows[0]] and "2010" in lines[rows[-1]] and "2025" in lines[appears[0]]
    # The cursor walks over the lines: from "Play all", twelve steps down is the first single (Album 3), and Enter opens it.
    for _ in range(len(albums) + 1):
        session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Artist 1 / Album 3 / Tracks")


async def test_g_finds_what_is_saved_and_goes_there_without_asking_spotify(
    sdir: Path, soloist: MockSoloist, sessions: list[PtySession], webapi: MockWebApi
) -> None:
    session = launch_explicit(sessions, sdir, soloist, rows=40)
    assert await until(session, "Artist 14")
    session.send(KEY_DOWN)
    session.send(b"\r")
    assert await until(session, "Appears 2")
    assert await until(session, lambda t: "Loading" not in t)
    session.send(KEY_DOWN)  # Album 0 (row 0 is "Play all"): its tracks
    session.send(b"\r")
    assert await until(session, "Artist 1 / Album 0 / Tracks")
    assert await until(session, lambda t: "Track 0" in t and "Loading" not in t)
    asked = len(webapi.api_requests())
    session.send(KEY_ESC)
    session.send(KEY_ESC)
    assert await until(session, lambda t: "Tracks" not in t)

    # G builds the index (nothing is sent anywhere), and the results follow the typing.
    session.send(b"g")
    assert await until(session, "Find in saved lists")
    assert await until(session, "Type to search everything saved")
    session.send(b"qhtrack 2")  # every key is text: Q does not quit and H does not open Help
    assert await until(session, lambda t: "Find: [ qhtrack 2" in t and "No results" in t)
    for _ in range(9):
        session.send(b"\x7f")
    session.send(b"track 2")
    assert await until(session, lambda t: "[Track]" in t and "Track 2" in t and "result" in t)
    assert "Sections" not in session.snapshot()

    # Enter goes to the track (it does not play): its album under its artist, the cursor on it.
    session.send(b"\r")
    assert await until(session, lambda t: "Find in saved lists" not in t and "Artist 1 / Album 0 / Tracks" in t)
    assert await until(session, "Track 2")
    assert [m for m in soloist.received if str(m.get("command", "")).startswith("play")] == []
    assert len(webapi.api_requests()) == asked

    # An artist, found by a piece of its name; Esc closes the popup and leaves the screen as it was.
    session.send(b"g")
    assert await until(session, "Find in saved lists")
    session.send(b"rtist 1")
    assert await until(session, lambda t: "[Artist]" in t and "Artist 14" in t)
    session.send(KEY_ESC)
    assert await until(session, lambda t: "Find in saved lists" not in t)
    assert "Artist 1 / Album 0 / Tracks" in session.snapshot()
    assert len(webapi.api_requests()) == asked
    session.send(b"q")
    assert await exit_code(session) == 0
