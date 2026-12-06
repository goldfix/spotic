"""End-to-end tests of what `spotic` (no command) does before the interactive UI opens (Iteration 4.2).

A pytest subprocess has no terminal, so two things are checked separately:

* without a terminal the TUI refuses to start (exit 1, nothing touched);
* with ``SPOTIC_TUI_PREFLIGHT_ONLY=1`` (the test hook of ``main.c``) the same preflight runs, prints
  ``preflight ok ...`` and exits without taking over the terminal. This covers binary check, Web API
  login, daemon discovery / supervised start, session check and cleanup against the mock Soloist and
  the mock Web API.

The interactive part (keys, drawing, resize) is covered by the unit tests of the key map and the
renderer, and by the manual checks listed in MEMORY.md.

Coverage map (spec 4.2 section 4.2):

* non-TTY refusal and option scoping                                   test_no_command_*, test_tui_rejects_*
* binary missing / expired / invalid (exit 2 / 4 / 3, nothing started)  test_preflight_binary_*
* Web API login missing / corrupt / refused / unreachable               test_preflight_web_*
* Soloist not paired: pairing help, supervised child stopped            test_preflight_unpaired_*
* supervised start and clean-up, existing daemon left running           test_preflight_supervised_*, test_preflight_attache*
* explicit endpoint: no binary needed, never stopped                    test_preflight_explicit_*
* regression: CLI commands never start the TUI                         test_cli_commands_do_not_start_the_tui
"""

from __future__ import annotations

import asyncio
import json
import os
import re
import shutil
import time
from collections.abc import Iterator
from pathlib import Path

import pytest
from mock_web_api import INITIAL_ACCESS_TOKEN, INITIAL_REFRESH_TOKEN, QUIRK_REFRESH_REVOKED, MockWebApi
from spotic_harness import (
    EXE_SUFFIX,
    install_mock_soloist,
    kill_pid,
    mock_soloist_env,
    pid_alive,
    run_spotic,
    scratch_root,
    store_api_key,
    wait_until,
)

TUI_ROOT = scratch_root("tui")
HOOK = {"SPOTIC_TUI_PREFLIGHT_ONLY": "1"}


@pytest.fixture
def sdir(request: pytest.FixtureRequest) -> Iterator[Path]:
    """An isolated spotic directory with the mock Soloist, an API key and a valid Web API login."""
    path = TUI_ROOT / re.sub(r"[^A-Za-z0-9_-]", "_", request.node.name)[:70]
    shutil.rmtree(path, ignore_errors=True)
    path.mkdir(parents=True)
    install_mock_soloist(path)
    store_api_key(path / "data")
    write_login(path)
    yield path
    record = path / "data" / "pid.record"
    if record.exists():
        kill_pid(int(record.read_text(encoding="utf-8").strip()))
    shutil.rmtree(path, ignore_errors=True)


def write_login(directory: Path, expires_in: int = 3600) -> Path:
    """Pretend `spotic auth-login` ran (an expired token makes the preflight refresh it)."""
    path = directory / "data" / "web_auth.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        json.dumps(
            {
                "version": 1,
                "client_id": "test-client-id",
                "access_token": INITIAL_ACCESS_TOKEN,
                "refresh_token": INITIAL_REFRESH_TOKEN,
                "expires_at": int(time.time()) + expires_in,
                "scope": "user-library-read",
            }
        ),
        encoding="utf-8",
    )
    return path


async def tui(directory: Path, *args: str, env: dict[str, str] | None = None, **kwargs: object) -> tuple[int, str, str]:
    """Run `spotic [args]` (no command) through the preflight hook, inside ``directory``."""
    return await run_spotic("--spotic-dir", str(directory), *args, env_extra={**mock_soloist_env(), **HOOK, **(env or {})}, **kwargs)  # type: ignore[arg-type]


async def cli(directory: Path, *args: str, env: dict[str, str] | None = None) -> tuple[int, str, str]:
    return await run_spotic("--spotic-dir", str(directory), *args, env_extra={**mock_soloist_env(), **(env or {})})


def runtime_files(directory: Path) -> list[str]:
    return [name for name in ("soloist.pid", "ws.addr", "ws.port") if (directory / "data" / name).exists()]


def recorded_pid(directory: Path) -> int:
    return int((directory / "data" / "pid.record").read_text(encoding="utf-8").strip())


# ------------------------------------------------------------ no terminal, options


async def test_no_command_without_a_terminal_refuses_to_start(sdir: Path) -> None:
    """Spec 2.1: piped stdin/stdout -> one message, exit 1, no process started, nothing created."""
    code, out, err = await run_spotic("--spotic-dir", str(sdir), env_extra=mock_soloist_env())

    assert code == 1
    assert "interactive terminal required for TUI" in err
    assert "spotic --help" in err
    assert out == ""
    assert runtime_files(sdir) == []
    assert not (sdir / "data" / "pid.record").exists()


async def test_no_command_with_stdin_only_piped_refuses_to_start() -> None:
    code, _out, err = await run_spotic(stdin_data=b"q")

    assert code == 1
    assert "interactive terminal required" in err


@pytest.mark.parametrize(
    ("args", "message"),
    [
        (("--force",), "--force is only valid"),
        (("--stdin",), "--stdin is only valid"),
        (("--client-id", "abc"), "only valid with auth-login"),
        (("--redirect-port", "9999"), "only valid with auth-login"),
        (("--limit", "5"), "--limit is only valid"),
        (("--offset", "5"), "--offset is only valid"),
        (("--after", "abc"), "--after is only valid"),
        (("--type", "track"), "--type is only valid"),
        (("--json",), "--json is only valid"),
    ],
)
async def test_tui_rejects_options_of_other_commands(sdir: Path, args: tuple[str, ...], message: str) -> None:
    code, _out, err = await tui(sdir, *args)

    assert code == 1
    assert message in err
    assert "preflight ok" not in _out
    assert not (sdir / "data" / "pid.record").exists()


@pytest.mark.parametrize("value", ["abc", "-1", "60001", "1.5", "1500ms", " 5"])
async def test_tui_refuses_a_bad_web_pause(sdir: Path, value: str) -> None:
    code, out, err = await tui(sdir, env={"SPOTIC_WEB_MIN_GAP_MS": value})

    assert code == 1
    assert "SPOTIC_WEB_MIN_GAP_MS must be between 0 and 60000" in err
    assert "preflight ok" not in out
    assert not (sdir / "data" / "pid.record").exists()  # refused before anything is started


@pytest.mark.parametrize("value", ["", "0", "1500", "60000"])
async def test_tui_accepts_a_web_pause(sdir: Path, value: str) -> None:
    write_login(sdir)
    with MockWebApi() as api:
        env = {"SPOTIC_ACCOUNTS_URL": api.base_url, "SPOTIC_WEB_API_URL": api.base_url, "SPOTIC_WEB_MIN_GAP_MS": value}
        code, out, err = await tui(sdir, env=env)

    assert code == 0, err
    assert "preflight ok" in out


async def test_tui_rejects_a_command_argument(sdir: Path) -> None:
    code, _out, err = await tui(sdir, "extra")

    assert code == 1
    assert "unknown command" in err


@pytest.mark.parametrize("flag", ["--addr", "--port", "--timeout", "--data-dir", "--spotic-dir"])
async def test_tui_global_options_need_a_value(sdir: Path, flag: str) -> None:
    code, _out, err = await run_spotic(flag, env_extra=HOOK)

    assert code == 1
    assert "requires a value" in err


async def test_help_describes_the_tui() -> None:
    code, out, _err = await run_spotic("--help")

    assert code == 0
    assert "Usage: spotic [OPTIONS] [COMMAND] [ARG]" in out
    assert "interactive terminal UI" in out


async def test_cli_commands_do_not_start_the_tui(sdir: Path) -> None:
    """Regression: a subcommand runs as before, even when the hook is exported."""
    code, out, err = await cli(sdir, "soloist-status", env=HOOK)

    assert code == 3  # daemon stopped: the status command's own verdict
    assert "STOPPED" in out
    assert "preflight" not in out + err
    code, out, err = await cli(sdir, "soloist-start", env=HOOK)
    assert code == 0, err
    assert "Soloist daemon started" in out
    assert "preflight" not in out
    code, out, err = await cli(sdir, "stop", env=HOOK)
    assert code == 0, err
    assert "paused playback" in out
    assert (await cli(sdir, "soloist-stop", env=HOOK))[0] == 0


# --------------------------------------------------------------------- binary


async def test_preflight_binary_missing_exits_2_and_starts_nothing(sdir: Path) -> None:
    (sdir / f"soloist{EXE_SUFFIX}").unlink()
    code, out, err = await tui(sdir)

    assert code == 2
    assert "soloist-download" in err
    assert "preflight ok" not in out
    assert runtime_files(sdir) == []
    assert not (sdir / "data" / "pid.record").exists()


async def test_preflight_binary_expired_exits_4(sdir: Path) -> None:
    code, out, err = await tui(sdir, env={"MOCK_SOLOIST_EXPIRED": "1"})

    assert code == 4
    assert "soloist-download" in err
    assert "expired" in err.lower()
    assert "preflight ok" not in out
    assert not (sdir / "data" / "pid.record").exists()


async def test_preflight_binary_invalid_exits_3(sdir: Path) -> None:
    (sdir / f"soloist{EXE_SUFFIX}").write_text("not a program", encoding="utf-8")
    code, _out, err = await tui(sdir)

    assert code == 3
    assert "soloist-download --force" in err


async def test_preflight_checks_the_binary_before_the_web_login(sdir: Path) -> None:
    (sdir / f"soloist{EXE_SUFFIX}").unlink()
    (sdir / "data" / "web_auth.json").unlink()
    code, _out, err = await tui(sdir)

    assert code == 2
    assert "auth-login" not in err


# ---------------------------------------------------------------- Web API login


async def test_preflight_web_login_missing_exits_3_before_starting_soloist(sdir: Path) -> None:
    (sdir / "data" / "web_auth.json").unlink()
    code, out, err = await tui(sdir)

    assert code == 3
    assert "auth-login" in err
    assert "preflight ok" not in out
    assert runtime_files(sdir) == []
    assert not (sdir / "data" / "pid.record").exists()  # no Soloist was ever launched


@pytest.mark.parametrize("content", ["", "not json", '{"version": 1}', "[]"])
async def test_preflight_web_login_corrupt_exits_3(sdir: Path, content: str) -> None:
    (sdir / "data" / "web_auth.json").write_text(content, encoding="utf-8")
    code, _out, err = await tui(sdir)

    assert code == 3
    assert "auth-login" in err
    assert not (sdir / "data" / "pid.record").exists()


async def test_preflight_web_expired_token_is_refreshed_and_never_printed(sdir: Path) -> None:
    write_login(sdir, expires_in=-60)
    with MockWebApi() as api:
        env = {"SPOTIC_ACCOUNTS_URL": api.base_url, "SPOTIC_WEB_API_URL": api.base_url}
        code, out, err = await tui(sdir, env=env)

    assert code == 0, err
    assert "preflight ok" in out
    stored = json.loads((sdir / "data" / "web_auth.json").read_text(encoding="utf-8"))
    assert stored["access_token"] != INITIAL_ACCESS_TOKEN  # the refreshed token was persisted
    for token in (stored["access_token"], stored["refresh_token"], INITIAL_ACCESS_TOKEN, INITIAL_REFRESH_TOKEN):
        assert token not in out + err


async def test_preflight_web_refused_refresh_exits_3(sdir: Path) -> None:
    write_login(sdir, expires_in=-60)
    with MockWebApi(quirk=QUIRK_REFRESH_REVOKED) as api:
        env = {"SPOTIC_ACCOUNTS_URL": api.base_url, "SPOTIC_WEB_API_URL": api.base_url}
        code, out, err = await tui(sdir, env=env)

    assert code == 3
    assert "auth-login" in err
    assert "preflight ok" not in out
    assert not (sdir / "data" / "pid.record").exists()


async def test_preflight_web_unreachable_accounts_service_exits_2(sdir: Path) -> None:
    write_login(sdir, expires_in=-60)
    env = {"SPOTIC_ACCOUNTS_URL": "http://127.0.0.1:1", "SPOTIC_WEB_API_URL": "http://127.0.0.1:1"}
    code, out, _err = await tui(sdir, env=env, limit_seconds=40.0)

    assert code == 2
    assert "preflight ok" not in out
    assert not (sdir / "data" / "pid.record").exists()


# ------------------------------------------------------------- supervised start


async def test_preflight_supervised_start_and_cleanup(sdir: Path) -> None:
    """No daemon yet: spotic starts Soloist itself, checks the session, then stops it again."""
    code, out, err = await tui(sdir)

    assert code == 0, err
    match = re.search(r"preflight ok: Soloist at ws://127\.0\.0\.1:(\d+) \(started by spotic\)", out)
    assert match, out
    pid = recorded_pid(sdir)
    assert wait_until(lambda: not pid_alive(pid), 5), "the supervised Soloist must be stopped"
    assert runtime_files(sdir) == []
    assert (sdir / "soloist.log").is_file()


async def test_preflight_supervised_soloist_uses_the_managed_arguments(sdir: Path) -> None:
    code, _out, err = await tui(sdir)

    assert code == 0, err
    argv = json.loads((sdir / "data" / "daemon_args.json").read_text(encoding="utf-8"))
    assert argv[1:] == ["-n", "spotic", "-D", str(sdir / "data"), "-C", str(sdir / "cache"), "-v", "-w", "127.0.0.1:0", "-i", "100"]


async def test_preflight_waits_for_a_restoring_session(sdir: Path) -> None:
    code, out, err = await tui(sdir, env={"MOCK_SOLOIST_QUIRK": "login_settles"})

    assert code == 0, err
    assert "preflight ok" in out


async def test_preflight_unpaired_soloist_exits_3_with_pairing_help_and_cleans_up(sdir: Path) -> None:
    code, out, err = await tui(sdir, env={"MOCK_SOLOIST_MODE": "unauthenticated"})

    assert code == 3
    assert "not logged in" in err
    assert "Connect to a device" in err
    assert '"spotic-mock"' in err
    assert "preflight ok" not in out
    pid = recorded_pid(sdir)
    assert wait_until(lambda: not pid_alive(pid), 5), "the supervised child must be closed"
    assert runtime_files(sdir) == []


async def test_preflight_soloist_that_exits_at_start_exits_3(sdir: Path) -> None:
    code, out, err = await tui(sdir, env={"MOCK_SOLOIST_EXIT_CODE": "1"})

    assert code == 3
    assert "exited during startup (exit code 1)" in err
    assert "preflight ok" not in out
    assert runtime_files(sdir) == []


async def test_preflight_soloist_expired_at_launch_exits_4(sdir: Path) -> None:
    code, _out, err = await tui(sdir, env={"MOCK_SOLOIST_EXPIRED_AT_START": "1"})

    assert code == 4
    assert "soloist-download" in err
    assert runtime_files(sdir) == []


async def test_preflight_hung_soloist_times_out_and_is_killed(sdir: Path) -> None:
    code, _out, err = await tui(sdir, "--timeout", "1500", env={"MOCK_SOLOIST_HANG": "1"})

    assert code == 3
    assert "did not become ready within 1500 ms" in err
    pid = recorded_pid(sdir)
    assert wait_until(lambda: not pid_alive(pid), 5)
    assert runtime_files(sdir) == []


# ------------------------------------------------------------ existing daemon


async def test_preflight_attaches_to_a_running_daemon_and_leaves_it_running(sdir: Path) -> None:
    code, out, err = await cli(sdir, "soloist-start")
    assert code == 0, err
    pid = recorded_pid(sdir)

    code, out, err = await tui(sdir)

    assert code == 0, err
    assert "(already running)" in out
    assert pid_alive(pid), "a daemon spotic did not start must survive"
    assert runtime_files(sdir) == ["soloist.pid", "ws.addr", "ws.port"]
    assert (await cli(sdir, "soloist-stop"))[0] == 0
    assert wait_until(lambda: not pid_alive(pid), 5)


async def test_preflight_attached_daemon_with_a_restoring_session_is_accepted(sdir: Path) -> None:
    """A daemon someone else started just now still says logged_in=false for a moment: the login is re-checked."""
    daemon = await asyncio.create_subprocess_exec(
        str(sdir / f"soloist{EXE_SUFFIX}"),
        "-n",
        "spotic",
        "-D",
        str(sdir / "data"),
        "-C",
        str(sdir / "cache"),
        "-w",
        "127.0.0.1:0",
        env={**os.environ, **mock_soloist_env(), "MOCK_SOLOIST_QUIRK": "login_settles"},
        stdin=asyncio.subprocess.DEVNULL,
        stdout=asyncio.subprocess.DEVNULL,
        stderr=asyncio.subprocess.DEVNULL,
    )
    try:
        assert wait_until(lambda: runtime_files(sdir) == ["soloist.pid", "ws.addr", "ws.port"], 10)

        code, out, err = await tui(sdir)

        assert code == 0, err
        assert "(already running)" in out
        assert daemon.returncode is None, "an attached daemon is never stopped"
    finally:
        assert (await cli(sdir, "soloist-stop"))[0] == 0
        await asyncio.wait_for(daemon.wait(), 10)


async def test_preflight_attached_daemon_without_login_exits_3_and_survives(sdir: Path) -> None:
    code, _out, err = await cli(sdir, "soloist-start", env={"MOCK_SOLOIST_MODE": "unauthenticated"})
    assert code == 0, err
    pid = recorded_pid(sdir)

    code, out, err = await tui(sdir)

    assert code == 3
    assert "Connect to a device" in err
    assert "preflight ok" not in out
    assert pid_alive(pid), "an attached daemon is never stopped, even on failure"
    assert (await cli(sdir, "soloist-stop"))[0] == 0


async def test_preflight_daemon_with_unreachable_endpoint_exits_3(sdir: Path) -> None:
    """soloist.pid names a live Soloist but the discovery files point nowhere."""
    code, _out, err = await cli(sdir, "soloist-start")
    assert code == 0, err
    (sdir / "data" / "ws.port").write_text("1", encoding="utf-8")

    code, out, err = await tui(sdir)

    assert code == 3
    assert "not reachable" in err
    assert "soloist-stop" in err
    assert "preflight ok" not in out
    assert (await cli(sdir, "soloist-stop"))[0] == 0


# --------------------------------------------------------------- explicit endpoint


async def test_preflight_explicit_endpoint_needs_no_binary_and_is_never_stopped(sdir: Path) -> None:
    code, out, err = await cli(sdir, "soloist-start")
    assert code == 0, err
    pid = recorded_pid(sdir)
    port = (sdir / "data" / "ws.port").read_text(encoding="utf-8").strip()
    other = sdir.parent / (sdir.name + "_other")
    shutil.rmtree(other, ignore_errors=True)
    (other / "data").mkdir(parents=True)
    write_login(other)  # no Soloist binary here: the explicit endpoint makes it unnecessary
    try:
        code, out, err = await tui(other, "--addr", "127.0.0.1", "--port", port)

        assert code == 0, err
        assert f"ws://127.0.0.1:{port} (already running)" in out
        assert pid_alive(pid)
    finally:
        shutil.rmtree(other, ignore_errors=True)
        await cli(sdir, "soloist-stop")


async def test_preflight_explicit_endpoint_from_environment(sdir: Path) -> None:
    code, _out, err = await cli(sdir, "soloist-start")
    assert code == 0, err
    port = (sdir / "data" / "ws.port").read_text(encoding="utf-8").strip()
    other = sdir.parent / (sdir.name + "_other")
    shutil.rmtree(other, ignore_errors=True)
    (other / "data").mkdir(parents=True)
    write_login(other)  # no Soloist binary here: SPOTIC_WS_* name the endpoint
    try:
        code, out, err = await tui(other, env={"SPOTIC_WS_ADDR": "127.0.0.1", "SPOTIC_WS_PORT": port})

        assert code == 0, err
        assert f"ws://127.0.0.1:{port}" in out
        assert pid_alive(recorded_pid(sdir))
    finally:
        shutil.rmtree(other, ignore_errors=True)
        await cli(sdir, "soloist-stop")


async def test_preflight_explicit_unreachable_endpoint_exits_2(sdir: Path) -> None:
    code, out, err = await tui(sdir, "--addr", "127.0.0.1", "--port", "1")

    assert code == 2
    assert "cannot connect to Soloist at ws://127.0.0.1:1" in err
    assert "preflight ok" not in out
    assert not (sdir / "data" / "pid.record").exists()  # an explicit endpoint never spawns Soloist


@pytest.mark.parametrize("args", [("--port", "0"), ("--port", "70000"), ("--addr", "")])
async def test_preflight_explicit_endpoint_is_validated(sdir: Path, args: tuple[str, ...]) -> None:
    code, out, _err = await tui(sdir, *args)

    assert code == 1
    assert "preflight ok" not in out


# ------------------------------------------------------------ local library (5.1)

VALID_LIBRARY = {
    "version": 1,
    "artists": [{"id": "4tZwfgrHOc3mvqYlEYSvVi", "name": "Daft Punk", "genres": "electro"}],
    "playlists": [{"id": "37i9dQZF1DXcBWIGoYBM5M", "name": "Hits", "play_only": True}],
    "podcasts": [{"id": "4rOoJ6Egrf8K2IrywzwOMk", "name": "Pod", "total_episodes": 3}],
}


async def test_preflight_library_absent_is_fine_and_not_created(sdir: Path) -> None:
    """Spec 10.2: no library.json is a valid empty library; the preflight never creates it."""
    code, out, err = await tui(sdir)

    assert code == 0, err
    assert "preflight ok" in out
    assert not (sdir / "library.json").exists()
    assert not (sdir / "library.json.bak").exists()


async def test_preflight_library_valid_passes_and_is_left_alone(sdir: Path) -> None:
    text = json.dumps(VALID_LIBRARY)
    (sdir / "library.json").write_text(text, encoding="utf-8")
    code, out, err = await tui(sdir)

    assert code == 0, err
    assert "preflight ok" in out
    assert (sdir / "library.json").read_text(encoding="utf-8") == text
    assert not (sdir / "library.json.bak").exists()


@pytest.mark.parametrize("key", ["artists", "playlists", "podcasts"])
async def test_preflight_library_repeated_id_is_corrupt_and_named(sdir: Path, key: str) -> None:
    """5.2: an id listed twice is an error the user fixes by hand; the message says where, the file is untouched."""
    doc = {**VALID_LIBRARY, key: VALID_LIBRARY[key] * 2}
    text = json.dumps(doc)
    (sdir / "library.json").write_text(text, encoding="utf-8")
    code, out, err = await tui(sdir)

    assert code == 3
    assert f"{key}[1]: duplicate id" in err
    assert "preflight ok" not in out
    assert (sdir / "library.json").read_text(encoding="utf-8") == text
    assert not (sdir / "library.json.bak").exists()


async def test_preflight_library_same_id_in_two_lists_is_fine(sdir: Path) -> None:
    doc = {**VALID_LIBRARY, "playlists": [{"id": VALID_LIBRARY["artists"][0]["id"], "name": "Same text"}]}
    (sdir / "library.json").write_text(json.dumps(doc), encoding="utf-8")
    code, out, err = await tui(sdir)

    assert code == 0, err
    assert "preflight ok" in out


@pytest.mark.parametrize(
    "content",
    [
        "",
        '{"version": 1, "artists": [',
        json.dumps({**VALID_LIBRARY, "version": 2}),
        json.dumps({**VALID_LIBRARY, "artists": [{"id": "not base62!", "name": "x"}]}),
        json.dumps({**VALID_LIBRARY, "artists": [{"id": "spotify:artist:4tZwfgrHOc3mvqYlEYSvVi", "name": "x"}]}),
        json.dumps({**VALID_LIBRARY, "playlists": [{"id": "37i9dQZF1DXcBWIGoYBM5M"}]}),
        json.dumps({k: v for k, v in VALID_LIBRARY.items() if k != "podcasts"}),
        "[]",
    ],
)
async def test_preflight_library_corrupt_exits_3_before_anything_starts(sdir: Path, content: str) -> None:
    """Spec 3.4: a damaged file is reported with its path and the .bak hint, exit 3, nothing is touched or started."""
    (sdir / "library.json").write_text(content, encoding="utf-8")
    (sdir / "library.json.bak").write_text("previous", encoding="utf-8")
    code, out, err = await tui(sdir)

    assert code == 3
    assert "library.json is corrupted" in err
    assert "library.json.bak" in err
    assert "preflight ok" not in out
    assert (sdir / "library.json").read_text(encoding="utf-8") == content
    assert (sdir / "library.json.bak").read_text(encoding="utf-8") == "previous"
    assert runtime_files(sdir) == []
    assert not (sdir / "data" / "pid.record").exists()  # Soloist never launched


async def test_preflight_library_is_checked_before_the_web_login(sdir: Path) -> None:
    """A damaged library is reported even when the Web API login is also missing (no network is needed to find out)."""
    (sdir / "data" / "web_auth.json").unlink()
    (sdir / "library.json").write_text("{", encoding="utf-8")
    code, _out, err = await tui(sdir)

    assert code == 3
    assert "library.json is corrupted" in err
    assert "auth-login" not in err


async def test_preflight_library_too_large_exits_3(sdir: Path) -> None:
    (sdir / "library.json").write_bytes(b" " * (4 * 1024 * 1024 + 16))
    code, _out, err = await tui(sdir)

    assert code == 3
    assert "library.json is corrupted" in err


async def test_preflight_library_corrupt_with_explicit_endpoint_exits_3(sdir: Path) -> None:
    (sdir / "library.json").write_text("{", encoding="utf-8")
    code, out, err = await tui(sdir, "--addr", "127.0.0.1", "--port", "1")

    assert code == 3
    assert "library.json is corrupted" in err
    assert "preflight ok" not in out


async def test_preflight_library_follows_the_spotic_dir(sdir: Path) -> None:
    """The library belongs to the spotic directory, not to --data-dir: another data dir does not hide it."""
    other_data = sdir / "other-data"
    other_data.mkdir()
    (sdir / "library.json").write_text("{", encoding="utf-8")
    code, _out, err = await tui(sdir, "--data-dir", str(other_data))

    assert code == 3
    assert "library.json is corrupted" in err


async def test_tui_without_a_spotic_directory_is_refused_even_with_an_explicit_endpoint(sdir: Path) -> None:
    """The library lives in the spotic directory: with no HOME, SPOTIC_HOME or --spotic-dir there is nowhere to keep it."""
    code, out, err = await run_spotic(
        "--addr", "127.0.0.1", "--port", "1", "--data-dir", str(sdir / "data"), env_extra=HOOK, env_remove=("HOME", "USERPROFILE")
    )

    assert code == 1
    assert "cannot determine the spotic directory" in err
    assert "preflight ok" not in out
