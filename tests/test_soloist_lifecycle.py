"""End-to-end tests for the Soloist lifecycle commands (Iteration 2).

The real ``spotic`` binary manages a *mock* ``soloist`` executable: the tiny native
launcher ``mock_soloist_launcher`` is copied to ``<spotic_dir>/soloist[.exe]`` and runs
``tests/mock_soloist.py`` in "executable emulation" mode (``--version``,
``setup-api-key``, daemon flags). Every test uses its own directory below
``tmp/lifecycle`` so the developer's ``~/.spotic`` and real Soloist are never touched.

Coverage map (spec section 7.2 items in brackets):

* soloist-download: install, layouts, idempotency/--force, failures, safety   [1, 2]
* 90-day expiry and missing/invalid binary handling                           [3]
* soloist-key: secret hygiene and input validation                            [4]
* daemon lifecycle start/status/play/stop/soloist-stop, stale files, PID reuse [5]
* supervised ``run``: signal handling and guaranteed child cleanup            [6]
* CLI scoping and directory resolution
"""

from __future__ import annotations

import asyncio
import http.server
import io
import json
import re
import shutil
import signal
import subprocess
import sys
import tarfile
import threading
import zipfile
from collections.abc import Iterator
from pathlib import Path

import pytest
from mock_soloist import MockSoloist
from spotic_harness import (
    EXE_SUFFIX,
    IS_WINDOWS,
    SPOTIC_BIN,
    clean_env,
    install_mock_soloist,
    kill_pid,
    locate_binary,
    mock_soloist_env,
    pid_alive,
    run_spotic,
    scratch_root,
    store_api_key,
    wait_until,
)

LIFECYCLE_ROOT = scratch_root("lifecycle")
TRACK_URI = "spotify:track:4cOdK2wGLETKBW3PvgPWqT"
SECRET = "sp-test-SECRET-key-8f3a91"  # noqa: S105 - fake key used only against the mock
POSIX_ONLY = pytest.mark.skipif(IS_WINDOWS, reason="POSIX signals")


# ------------------------------------------------------------------- fixtures


def _read_int(path: Path) -> int:
    return int(path.read_text(encoding="utf-8").strip())


@pytest.fixture
def sdir(request: pytest.FixtureRequest) -> Iterator[Path]:
    """An empty, isolated spotic directory; a daemon left running is killed afterwards."""
    path = LIFECYCLE_ROOT / re.sub(r"[^A-Za-z0-9_-]", "_", request.node.name)[:70]
    shutil.rmtree(path, ignore_errors=True)
    path.mkdir(parents=True)
    yield path
    record = path / "data" / "pid.record"
    if record.exists():
        kill_pid(_read_int(record))
    shutil.rmtree(path, ignore_errors=True)


@pytest.fixture
def installed(sdir: Path) -> Path:
    """A spotic directory with the mock Soloist installed and an API key stored."""
    install_mock_soloist(sdir)
    store_api_key(sdir / "data")
    return sdir


async def spotic(directory: Path, *args: str, env: dict[str, str] | None = None, **kwargs: object) -> tuple[int, str, str]:
    """Run spotic against ``directory`` with the mock Soloist wired in."""
    return await run_spotic("--spotic-dir", str(directory), *args, env_extra={**mock_soloist_env(), **(env or {})}, **kwargs)  # type: ignore[arg-type]


def soloist_pid(directory: Path) -> int:
    return _read_int(directory / "data" / "soloist.pid")


def runtime_files(directory: Path) -> list[str]:
    return [name for name in ("soloist.pid", "ws.addr", "ws.port") if (directory / "data" / name).exists()]


# ------------------------------------------------------------- download server


class ArchiveServer:
    """Local HTTP server (127.0.0.1) serving fixed byte payloads and counting requests."""

    def __init__(self, routes: dict[str, bytes]) -> None:
        self.routes = routes
        self.hits: list[str] = []
        owner = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self) -> None:
                owner.hits.append(self.path)
                body = owner.routes.get(self.path)
                if body is None:
                    self.send_error(404)
                    return
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *_: object) -> None:
                pass

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)

    def __enter__(self) -> ArchiveServer:
        self.thread.start()
        return self

    def __exit__(self, *_: object) -> None:
        self.server.shutdown()
        self.server.server_close()

    def url(self, path: str = "/soloist-archive") -> str:
        return f"http://127.0.0.1:{self.server.server_address[1]}{path}"


def build_archive(entries: dict[str, bytes]) -> bytes:
    """Archive in the format of the host platform (.zip on Windows, .tar.gz elsewhere)."""
    buffer = io.BytesIO()
    if IS_WINDOWS:
        with zipfile.ZipFile(buffer, "w") as archive:
            for name, data in entries.items():
                archive.writestr(name, data)
    else:
        with tarfile.open(fileobj=buffer, mode="w:gz") as archive:
            for name, data in entries.items():
                info = tarfile.TarInfo(name)
                info.size = len(data)
                info.mode = 0o755
                archive.addfile(info, io.BytesIO(data))
    return buffer.getvalue()


def soloist_payload() -> bytes:
    return locate_binary("mock_soloist_launcher").read_bytes()


def need_download_tools() -> None:
    tools = ("curl", "tar")
    if IS_WINDOWS:
        system32 = Path(r"C:\Windows\System32")
        missing = [tool for tool in tools if not (system32 / f"{tool}.exe").exists()]
    else:
        missing = [tool for tool in tools if shutil.which(tool) is None]
    if missing:
        pytest.skip(f"required system tool(s) not available: {missing}")


def download_env(server: ArchiveServer, path: str = "/soloist-archive") -> dict[str, str]:
    return {"SPOTIC_SOLOIST_DOWNLOAD_URL": server.url(path)}


# ============================================================ soloist-download


@pytest.mark.parametrize("layout", ["root", "wrapped", "wrapped_with_siblings"])
async def test_download_installs_binary(sdir: Path, layout: str) -> None:
    """[7.2.1] download -> extract -> atomic install, for every archive layout."""
    need_download_tools()
    name = f"soloist{EXE_SUFFIX}"
    entries = {name if layout == "root" else f"soloist_release/{name}": soloist_payload()}
    if layout == "wrapped_with_siblings":  # folders listed before the one holding the binary
        entries = {"aaa_licenses/LICENSE.txt": b"text", "aab_empty/README": b"x", **entries}
    with ArchiveServer({"/soloist-archive": build_archive(entries)}) as server:
        code, out, err = await spotic(sdir, "soloist-download", env=download_env(server), limit_seconds=60)

    assert code == 0, err
    assert (sdir / name).is_file()
    assert "Soloist installed" in out
    assert not (sdir / "tmp").exists()  # staging area removed
    assert [path.name for path in sdir.iterdir()] == [name]  # nothing else left behind
    # The installed binary really is the mock: `status` can run it.
    code, out, _ = await spotic(sdir, "soloist-status")
    assert "[OK]" in out
    assert "1.4.0-mock" in out


async def test_download_is_idempotent_and_force_redownloads(sdir: Path) -> None:
    """[7.2.2] a second run without --force never contacts the server; --force does."""
    need_download_tools()
    with ArchiveServer({"/soloist-archive": build_archive({f"soloist{EXE_SUFFIX}": soloist_payload()})}) as server:
        env = download_env(server)
        assert (await spotic(sdir, "soloist-download", env=env, limit_seconds=60))[0] == 0
        hits_after_first = len(server.hits)
        assert hits_after_first == 1

        code, out, err = await spotic(sdir, "soloist-download", env=env, limit_seconds=60)
        assert code == 0, err
        assert "already installed" in out
        assert "--force" in out
        assert len(server.hits) == hits_after_first

        code, out, err = await spotic(sdir, "soloist-download", "--force", env=env, limit_seconds=60)
        assert code == 0, err
        assert "Soloist installed" in out
        assert len(server.hits) == hits_after_first + 1


async def test_download_replaces_invalid_binary(sdir: Path) -> None:
    need_download_tools()
    (sdir / f"soloist{EXE_SUFFIX}").write_text("this is not an executable", encoding="utf-8")
    with ArchiveServer({"/soloist-archive": build_archive({f"soloist{EXE_SUFFIX}": soloist_payload()})}) as server:
        code, _out, err = await spotic(sdir, "soloist-download", env=download_env(server), limit_seconds=60)

    assert code == 0, err
    assert (await spotic(sdir, "soloist-status"))[1].count("[OK]") == 1


async def test_download_replaces_expired_binary(installed: Path) -> None:
    need_download_tools()
    with ArchiveServer({"/soloist-archive": build_archive({f"soloist{EXE_SUFFIX}": soloist_payload()})}) as server:
        env = {**download_env(server), "MOCK_SOLOIST_EXPIRED": "1"}
        # The *old* binary is expired -> the download proceeds; the "new" one (same mock) is
        # expired too because the variable is global, which is reported with exit 4.
        code, _out, err = await spotic(installed, "soloist-download", env=env, limit_seconds=60)
        assert code == 4
        assert "expired" in err.lower()
        assert len(server.hits) == 1


async def test_download_purges_stale_staging_directory(sdir: Path) -> None:
    need_download_tools()
    stale = sdir / "tmp" / "extract" / "left-over.txt"
    stale.parent.mkdir(parents=True)
    stale.write_text("old", encoding="utf-8")
    with ArchiveServer({"/soloist-archive": build_archive({f"soloist{EXE_SUFFIX}": soloist_payload()})}) as server:
        code, _out, err = await spotic(sdir, "soloist-download", env=download_env(server), limit_seconds=60)

    assert code == 0, err
    assert not (sdir / "tmp").exists()


async def test_download_archive_path_traversal_does_not_escape(sdir: Path) -> None:
    """Hostile ``../`` entries must never be written outside the staging directory."""
    need_download_tools()
    archive = build_archive({"../../escape.txt": b"pwned", f"soloist{EXE_SUFFIX}": soloist_payload()})
    with ArchiveServer({"/soloist-archive": archive}) as server:
        await spotic(sdir, "soloist-download", env=download_env(server), limit_seconds=60)

    assert not (sdir / "escape.txt").exists()
    assert not (sdir.parent / "escape.txt").exists()


@pytest.mark.parametrize(
    ("routes", "path"),
    [
        pytest.param({}, "/missing", id="http-404"),
        pytest.param({"/soloist-archive": b"definitely not an archive"}, "/soloist-archive", id="corrupt-archive"),
        pytest.param({"/soloist-archive": build_archive({"other.txt": b"x"})}, "/soloist-archive", id="binary-absent-from-archive"),
    ],
)
async def test_download_failures_exit_2_and_clean_up(sdir: Path, routes: dict[str, bytes], path: str) -> None:
    need_download_tools()
    with ArchiveServer(routes) as server:
        code, _out, err = await spotic(sdir, "soloist-download", env=download_env(server, path), limit_seconds=60)

    assert code == 2, err
    assert err.strip()
    assert not (sdir / f"soloist{EXE_SUFFIX}").exists()
    assert not (sdir / "tmp").exists()


async def test_download_unreachable_server_exits_2(sdir: Path) -> None:
    need_download_tools()
    with ArchiveServer({}) as server:
        url_env = download_env(server)
    # server is closed now: connection refused
    code, _out, err = await spotic(sdir, "soloist-download", env=url_env, limit_seconds=60)

    assert code == 2
    assert "download failed" in err


@pytest.mark.parametrize(
    "url",
    ["http://example.com/soloist.zip", "ftp://127.0.0.1:21/x", "file:///etc/passwd", "https://exa mple.com/x", "-o/tmp/pwn"],
)
async def test_download_rejects_unsafe_url_override(sdir: Path, url: str) -> None:
    code, _out, err = await spotic(sdir, "soloist-download", env={"SPOTIC_SOLOIST_DOWNLOAD_URL": url})

    assert code == 1
    assert "invalid SPOTIC_SOLOIST_DOWNLOAD_URL" in err
    assert not (sdir / "tmp").exists()


# ===================================================== binary state: all commands


async def test_missing_binary_is_reported_by_every_command(sdir: Path) -> None:
    for command in ("soloist-start", "soloist-status", "run"):
        code, out, err = await spotic(sdir, command)
        assert code == 2, (command, out, err)
    code, _out, err = await spotic(sdir, "soloist-key", "--stdin", stdin_data=b"key\n")
    assert code == 2
    assert "soloist-download" in err
    assert str(sdir) in err


async def test_missing_binary_status_output(sdir: Path) -> None:
    code, out, _err = await spotic(sdir, "soloist-status")

    assert code == 2
    assert "[MISSING]" in out
    assert "STOPPED" in out


@pytest.mark.parametrize("command", ["soloist-start", "soloist-status", "run", "soloist-key"])
async def test_expired_binary_exits_4_with_guidance(installed: Path, command: str) -> None:
    """[7.2.3] `--version` exit code 10 -> exit 4 + advice to run soloist-download."""
    args = (command, "--stdin") if command == "soloist-key" else (command,)
    code, out, err = await spotic(installed, *args, env={"MOCK_SOLOIST_EXPIRED": "1"}, stdin_data=b"key\n")

    assert code == 4, (out, err)
    if command == "soloist-status":
        assert "[EXPIRED]" in out
        assert "soloist-download" in out
    else:
        assert "soloist-download" in err
        assert "expired" in err.lower()
    assert not (installed / "data" / "soloist.pid").exists()


@pytest.mark.parametrize("command", ["soloist-start", "soloist-status", "run"])
async def test_invalid_binary_exits_3(sdir: Path, command: str) -> None:
    (sdir / f"soloist{EXE_SUFFIX}").write_text("not a program", encoding="utf-8")
    code, out, err = await spotic(sdir, command)

    assert code == 3, (out, err)
    assert "soloist-download --force" in (out + err)


# =================================================================== soloist-key


async def test_key_via_stdin_reaches_soloist_and_never_leaks(installed: Path) -> None:
    """[7.2.4] the key is delivered over stdin only: not in argv, output or the log."""
    (installed / "data" / "credentials" / "api_key").unlink()
    code, out, err = await spotic(installed, "soloist-key", "--stdin", stdin_data=f"{SECRET}\n".encode())

    assert code == 0, err
    assert "configured successfully" in out
    assert "developer.spotify.com/dashboard/soloist" in out
    assert (installed / "data" / "credentials" / "api_key").read_text(encoding="utf-8") == SECRET
    assert SECRET not in out
    assert SECRET not in err
    argv = json.loads((installed / "data" / "credentials" / "setup_args.json").read_text(encoding="utf-8"))
    assert SECRET not in " ".join(argv)
    assert argv[1:] == ["setup-api-key", "--data-dir", str(installed / "data")]
    assert "-k" not in argv
    log = installed / "soloist.log"
    assert not log.exists() or SECRET not in log.read_text(encoding="utf-8")


async def test_key_without_flag_reads_piped_stdin(installed: Path) -> None:
    """When stdin is not a terminal the prompt path is skipped even without --stdin."""
    code, _out, err = await spotic(installed, "soloist-key", stdin_data=f"{SECRET}\r\n".encode())

    assert code == 0, err
    assert (installed / "data" / "credentials" / "api_key").read_text(encoding="utf-8") == SECRET  # CRLF trimmed


async def test_key_then_daemon_start_uses_stored_key(installed: Path) -> None:
    (installed / "data" / "credentials" / "api_key").unlink()
    assert (await spotic(installed, "soloist-start"))[0] == 3  # no key yet: Soloist refuses to start
    assert (await spotic(installed, "soloist-key", "--stdin", stdin_data=b"abc\n"))[0] == 0
    code, _out, err = await spotic(installed, "soloist-start")

    assert code == 0, err
    assert (await spotic(installed, "soloist-stop"))[0] == 0


@pytest.mark.parametrize(
    "payload",
    [
        pytest.param(b"", id="eof"),
        pytest.param(b"\n", id="empty-line"),
        pytest.param(b"\r\n", id="only-crlf"),
        pytest.param(b"two words\n", id="space"),
        pytest.param(b"tab\tkey\n", id="tab"),
        pytest.param(b"ctrl\x01key\n", id="control-char"),
        pytest.param("caf\u00e9\n".encode(), id="non-ascii"),
        pytest.param(b"x" * 600 + b"\n", id="too-long"),
    ],
)
async def test_key_rejects_invalid_input(installed: Path, payload: bytes) -> None:
    (installed / "data" / "credentials" / "api_key").unlink()
    code, _out, err = await spotic(installed, "soloist-key", "--stdin", stdin_data=payload)

    assert code == 1
    assert "no valid API key" in err
    assert not (installed / "data" / "credentials" / "api_key").exists()


async def test_key_accepts_maximum_length(installed: Path) -> None:
    key = "k" * 512
    code, _out, err = await spotic(installed, "soloist-key", "--stdin", stdin_data=f"{key}\n".encode())

    assert code == 0, err
    assert (installed / "data" / "credentials" / "api_key").read_text(encoding="utf-8") == key


@pytest.mark.parametrize("echo", [False, True])
async def test_key_setup_failure_exits_3_and_never_echoes_the_key(installed: Path, echo: bool) -> None:
    env = {"MOCK_SOLOIST_SETUP_FAIL": "1", **({"MOCK_SOLOIST_ECHO_KEY": "1"} if echo else {})}
    code, out, err = await spotic(installed, "soloist-key", "--stdin", env=env, stdin_data=f"{SECRET}\n".encode())

    assert code == 3
    assert SECRET not in out
    assert SECRET not in err  # even when the tool itself printed it
    assert "failed" in err


# ============================================================ daemon lifecycle


async def test_daemon_lifecycle_start_status_play_stop_soloist_stop(installed: Path) -> None:
    """[7.2.5] the full background workflow."""
    code, out, err = await spotic(installed, "soloist-start")
    assert code == 0, err
    assert "Soloist daemon started" in out
    assert "logged_in=true" in out
    pid = soloist_pid(installed)
    assert pid_alive(pid)
    assert f"PID {pid}" in out
    assert (installed / "soloist.log").is_file()
    assert runtime_files(installed) == ["soloist.pid", "ws.addr", "ws.port"]

    # Exact argument vector (no -k: the key is stored, never passed).
    argv = json.loads((installed / "data" / "daemon_args.json").read_text(encoding="utf-8"))
    assert argv[1:] == ["-n", "spotic", "-D", str(installed / "data"), "-C", str(installed / "cache"), "-v", "-w", "127.0.0.1:0", "-i", "100"]
    assert (installed / "cache").is_dir()

    code, out, err = await spotic(installed, "soloist-status")
    assert code == 0, err
    assert f"RUNNING (PID {pid})" in out
    assert "logged_in=true" in out
    assert "Playback:  paused" in out
    assert "[OK]" in out

    code, out, err = await spotic(installed, "play", TRACK_URI)
    assert code == 0, err
    assert TRACK_URI in out
    assert "Playback:  playing" in (await spotic(installed, "soloist-status"))[1]

    code, out, err = await spotic(installed, "stop")
    assert code == 0, err
    assert "paused" in out
    assert pid_alive(pid)  # `stop` pauses audio, the daemon keeps running
    assert "Playback:  paused" in (await spotic(installed, "soloist-status"))[1]

    code, out, err = await spotic(installed, "soloist-stop")
    assert code == 0, err
    assert "Soloist daemon stopped" in out
    assert wait_until(lambda: not pid_alive(pid), 5)
    assert runtime_files(installed) == []

    code, out, _ = await spotic(installed, "soloist-status")
    assert code == 3
    assert "STOPPED" in out
    assert "not bound" in out


async def test_start_twice_reports_already_running(installed: Path) -> None:
    assert (await spotic(installed, "soloist-start"))[0] == 0
    pid = soloist_pid(installed)

    code, out, err = await spotic(installed, "soloist-start")

    assert code == 0, err
    assert "already running" in out
    assert f"PID {pid}" in out
    assert soloist_pid(installed) == pid


async def test_start_detaches_daemon_from_spotic(installed: Path) -> None:
    """The daemon must outlive the spotic process that started it."""
    code, _out, err = await spotic(installed, "soloist-start")

    assert code == 0, err
    await asyncio.sleep(0.5)
    assert pid_alive(soloist_pid(installed))
    assert (await spotic(installed, "play"))[0] == 0


async def test_stop_without_daemon_is_a_noop(installed: Path) -> None:
    code, out, err = await spotic(installed, "soloist-stop")

    assert code == 0, err
    assert "not running" in out


async def test_stop_removes_stale_runtime_files(installed: Path) -> None:
    data = installed / "data"
    data.mkdir(exist_ok=True)
    (data / "ws.addr").write_text("127.0.0.1\n", encoding="utf-8")
    (data / "ws.port").write_text("1\n", encoding="utf-8")
    (data / "soloist.pid").write_text("2147483646\n", encoding="utf-8")  # dead pid

    code, out, _err = await spotic(installed, "soloist-stop")

    assert code == 0
    assert "not running" in out
    assert runtime_files(installed) == []


@pytest.mark.parametrize("content", ["not-a-number", "0", "1", "-5", "99999999999999999999", "12 34", ""])
async def test_stop_ignores_garbage_pid_files(installed: Path, content: str) -> None:
    data = installed / "data"
    data.mkdir(exist_ok=True)
    (data / "soloist.pid").write_text(content, encoding="utf-8")

    code, out, _err = await spotic(installed, "soloist-stop")

    assert code == 0
    assert "not running" in out
    assert not (data / "soloist.pid").exists()


async def test_stop_never_signals_a_process_that_is_not_soloist(installed: Path) -> None:
    """PID-reuse guard: a live pid whose image is not 'soloist' must be left alone."""
    victim = await asyncio.create_subprocess_exec(sys.executable, "-c", "import time; time.sleep(60)")
    try:
        data = installed / "data"
        data.mkdir(exist_ok=True)
        (data / "soloist.pid").write_text(f"{victim.pid}\n", encoding="utf-8")
        (data / "ws.port").write_text("1\n", encoding="utf-8")

        code, out, _err = await spotic(installed, "soloist-stop")

        assert code == 0
        assert "not running" in out
        assert victim.returncode is None, "spotic killed an unrelated process"
        assert pid_alive(victim.pid)
        assert runtime_files(installed) == []  # the stale record is cleaned up
    finally:
        victim.kill()
        await victim.wait()


async def test_stop_kills_orphaned_daemon_when_the_pid_file_is_lost(installed: Path) -> None:
    """A daemon whose soloist.pid disappeared must still be found (by process list) and stopped."""
    assert (await spotic(installed, "soloist-start"))[0] == 0
    pid = soloist_pid(installed)
    (installed / "data" / "soloist.pid").unlink()  # the identity is lost

    code, out, err = await spotic(installed, "soloist-stop")

    assert code == 0, err
    assert "orphan" in out
    assert str(pid) in out
    assert wait_until(lambda: not pid_alive(pid), 5), "the orphaned Soloist survived"
    assert runtime_files(installed) == []
    assert "not running" not in out


async def test_stop_kills_orphan_when_the_pid_file_points_elsewhere(installed: Path) -> None:
    """A wrong (stale) pid in the file must not hide the real daemon."""
    assert (await spotic(installed, "soloist-start"))[0] == 0
    pid = soloist_pid(installed)
    (installed / "data" / "soloist.pid").write_text("2147483646" + chr(10), encoding="utf-8")

    code, out, _err = await spotic(installed, "soloist-stop")

    assert code == 0
    assert "orphan" in out
    assert wait_until(lambda: not pid_alive(pid), 5)


async def test_stop_kills_every_orphan_of_the_managed_binary(installed: Path) -> None:
    """Two daemons started on different data directories: both are found."""
    other_data = installed / "second-data"
    store_api_key(other_data)
    assert (await spotic(installed, "soloist-start"))[0] == 0
    assert (await spotic(installed, "--data-dir", str(other_data), "soloist-start"))[0] == 0
    first, second = soloist_pid(installed), _read_int(other_data / "soloist.pid")
    assert first != second
    (installed / "data" / "soloist.pid").unlink()
    (other_data / "soloist.pid").unlink()

    code, out, err = await spotic(installed, "soloist-stop")

    assert code == 0, err
    assert "2 orphan" in out
    assert wait_until(lambda: not pid_alive(first) and not pid_alive(second), 5)


async def test_stop_also_stops_helper_processes_of_the_daemon(installed: Path) -> None:
    """Soloist runs a helper copy of itself (crash handler); it is part of the daemon, not an orphan."""
    env = {"MOCK_SOLOIST_HELPER": "1"}
    assert (await spotic(installed, "soloist-start", env=env))[0] == 0
    helper = _read_int(installed / "data" / "helper.record")
    try:
        assert pid_alive(helper)
        code, out, err = await spotic(installed, "soloist-stop", env=env)

        assert code == 0, err
        assert "Soloist daemon stopped." in out
        assert "orphan Soloist process" not in out  # not reported as a leftover ...
        # ... nor as somebody else's process. Only lines about *this* test's processes count: a Soloist the
        # user is running elsewhere is (rightly) reported as left untouched.
        untouched = [line for line in out.splitlines() if "left untouched" in line]
        assert not any(f"PID {helper}," in line or str(installed).lower() in line.lower() for line in untouched), out
        assert wait_until(lambda: not pid_alive(helper), 5), "the helper must not outlive the daemon"
    finally:
        kill_pid(helper)


async def test_stop_leaves_other_soloist_installations_alone(installed: Path, sdir: Path) -> None:
    """Only the binary managed by *this* spotic directory is killed; others are just reported."""
    foreign = sdir.parent / f"{sdir.name}-foreign"
    install_mock_soloist(foreign)
    store_api_key(foreign / "data")
    try:
        assert (await spotic(foreign, "soloist-start"))[0] == 0
        foreign_pid = soloist_pid(foreign)

        code, out, _err = await spotic(installed, "soloist-stop")

        assert code == 0
        assert "not running" in out
        assert "left untouched" in out
        assert str(foreign_pid) in out
        assert pid_alive(foreign_pid), "spotic killed a Soloist it does not manage"
        assert (await spotic(foreign, "soloist-stop"))[0] == 0
        assert wait_until(lambda: not pid_alive(foreign_pid), 5)
    finally:
        record = foreign / "data" / "pid.record"
        if record.exists():
            kill_pid(_read_int(record))
        shutil.rmtree(foreign, ignore_errors=True)


async def test_start_failure_hint_mentions_a_running_instance(installed: Path) -> None:
    code, _out, err = await spotic(installed, "soloist-start", env={"MOCK_SOLOIST_EXIT_CODE": "1"})

    assert code == 3
    assert "soloist-stop" in err


async def test_start_replaces_stale_files_of_a_dead_daemon(installed: Path) -> None:
    """Leftover endpoint files must not be trusted: something else may now listen there."""
    async with MockSoloist() as impostor:  # answers like Soloist, but is not the daemon we start
        data = installed / "data"
        data.mkdir(exist_ok=True)
        (data / "ws.addr").write_text("127.0.0.1" + chr(10), encoding="utf-8")
        (data / "ws.port").write_text(f"{impostor.port}" + chr(10), encoding="utf-8")
        (data / "soloist.pid").write_text("2147483646" + chr(10), encoding="utf-8")  # dead pid

        code, out, err = await spotic(installed, "soloist-start")

        assert code == 0, err
        assert f"ws://127.0.0.1:{impostor.port}," not in out
        assert impostor.connections == 0
        assert soloist_pid(installed) != 2147483646


async def test_start_waits_for_a_slow_daemon(installed: Path) -> None:
    code, out, err = await spotic(installed, "soloist-start", env={"MOCK_SOLOIST_START_DELAY_MS": "600"})

    assert code == 0, err
    assert "Soloist daemon started" in out


async def test_start_without_api_key_exits_3_with_hint(installed: Path) -> None:
    (installed / "data" / "credentials" / "api_key").unlink()
    code, _out, err = await spotic(installed, "soloist-start")

    assert code == 3
    assert "soloist-key" in err
    assert str(installed / "soloist.log") in err
    assert "API key setup is incomplete" in (installed / "soloist.log").read_text(encoding="utf-8")
    assert runtime_files(installed) == []


async def test_start_reports_daemon_that_exits_immediately(installed: Path) -> None:
    code, _out, err = await spotic(installed, "soloist-start", env={"MOCK_SOLOIST_EXIT_CODE": "1"})

    assert code == 3
    assert "exited during startup (exit code 1)" in err


async def test_start_reports_expiry_discovered_at_launch(installed: Path) -> None:
    """`--version` succeeds but the daemon exits 10 at start: still exit code 4."""
    code, _out, err = await spotic(installed, "soloist-start", env={"MOCK_SOLOIST_EXPIRED_AT_START": "1"})

    assert code == 4
    assert "soloist-download" in err


async def test_start_timeout_kills_the_hung_daemon(installed: Path) -> None:
    code, _out, err = await spotic(installed, "soloist-start", "--timeout", "1500", env={"MOCK_SOLOIST_HANG": "1"})

    assert code == 3
    assert "did not become ready within 1500 ms" in err
    pid = _read_int(installed / "data" / "pid.record")
    assert wait_until(lambda: not pid_alive(pid), 5), "the hung Soloist must be terminated"
    assert runtime_files(installed) == []


async def test_unauthenticated_daemon_is_reported_but_usable_after_pairing(installed: Path) -> None:
    code, out, err = await spotic(installed, "soloist-start", env={"MOCK_SOLOIST_MODE": "unauthenticated"})

    assert code == 0, err
    assert "logged_in=false" in out
    assert "pair" in out.lower()
    assert '"spotic-mock"' in out  # the device name Soloist reports: what to pick in the Spotify app
    assert "Connect to a device" in out
    assert "same network" in out.lower() or "SAME network" in out
    code, out, _ = await spotic(installed, "soloist-status")
    assert code == 0
    assert "logged_in=false" in out
    assert "unavailable" in out
    assert (await spotic(installed, "play"))[0] == 3  # Iteration 1 behaviour: not logged in


async def test_start_waits_for_the_stored_session_to_restore(installed: Path) -> None:
    """The WebSocket opens before the stored session is restored: no pairing help for a paired user."""
    env = {"MOCK_SOLOIST_QUIRK": "login_settles"}
    code, out, err = await spotic(installed, "soloist-start", env=env)

    assert code == 0, err
    assert "logged_in=true" in out
    assert "pair" not in out.lower()
    assert (await spotic(installed, "soloist-status"))[1].count("logged_in=true") == 1


async def test_start_survives_a_failed_login_recheck(installed: Path) -> None:
    """The daemon already answered auth_state: a broken re-check must not become a start timeout."""
    code, out, err = await spotic(installed, "soloist-start", env={"MOCK_SOLOIST_QUIRK": "close_on_auth_query"})

    assert code == 0, err
    assert "logged_in=false" in out
    pid = soloist_pid(installed)
    assert pid_alive(pid)  # not killed as "did not become ready"
    assert (await spotic(installed, "soloist-stop"))[0] == 0


async def test_status_is_read_only(installed: Path) -> None:
    before = sorted(path.name for path in installed.rglob("*"))
    await spotic(installed, "soloist-status")

    assert sorted(path.name for path in installed.rglob("*")) == before


async def test_custom_data_dir_is_used_for_everything(installed: Path) -> None:
    custom = installed / "elsewhere"
    store_api_key(custom)
    code, _out, err = await spotic(installed, "--data-dir", str(custom), "soloist-start")
    assert code == 0, err

    argv = json.loads((custom / "daemon_args.json").read_text(encoding="utf-8"))
    assert argv[argv.index("-D") + 1] == str(custom)
    assert (custom / "soloist.pid").is_file()
    assert not (installed / "data" / "soloist.pid").exists()
    assert (await spotic(installed, "--data-dir", str(custom), "soloist-status"))[0] == 0
    assert (await spotic(installed, "--data-dir", str(custom), "play"))[0] == 0
    assert (await spotic(installed, "--data-dir", str(custom), "soloist-stop"))[0] == 0
    assert not (custom / "soloist.pid").exists()


# ======================================================================= run


CTRL_FLAGS = {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP} if IS_WINDOWS else {}  # type: ignore[attr-defined]


async def start_run(directory: Path, env: dict[str, str] | None = None) -> tuple[asyncio.subprocess.Process, Path]:
    """Launch `spotic run` (own process group on Windows) with output captured in a file."""
    log = directory.parent / f"{directory.name}.run.log"
    handle = log.open("wb")
    process = await asyncio.create_subprocess_exec(
        str(SPOTIC_BIN),
        "--spotic-dir",
        str(directory),
        "run",
        stdin=asyncio.subprocess.DEVNULL,
        stdout=handle,
        stderr=handle,
        env=clean_env({**mock_soloist_env(), **(env or {})}),
        **CTRL_FLAGS,
    )
    handle.close()
    return process, log


def read_text(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""


async def wait_for_run_ready(process: asyncio.subprocess.Process, log: Path) -> None:
    deadline = asyncio.get_running_loop().time() + 15
    while asyncio.get_running_loop().time() < deadline:
        if "Press Ctrl+C" in read_text(log):
            return
        assert process.returncode is None, read_text(log)
        await asyncio.sleep(0.05)
    pytest.fail(f"spotic run never became ready:\n{read_text(log)}")


STOP_SIGNALS = (
    [pytest.param("ctrl-break", id="ctrl-break")] if IS_WINDOWS else [pytest.param(name, id=name) for name in ("SIGINT", "SIGTERM", "SIGHUP", "SIGQUIT")]
)


def deliver_stop(process: asyncio.subprocess.Process, kind: str) -> None:
    if IS_WINDOWS:
        process.send_signal(signal.CTRL_BREAK_EVENT)  # type: ignore[attr-defined]
    else:
        process.send_signal(getattr(signal, kind))


@pytest.mark.parametrize("kind", STOP_SIGNALS)
async def test_run_stops_soloist_when_interrupted(installed: Path, kind: str) -> None:
    """[7.2.6] an interrupt ends *both* spotic and the Soloist child, and files are cleaned."""
    process, log = await start_run(installed)
    try:
        await wait_for_run_ready(process, log)
        pid = soloist_pid(installed)
        assert pid_alive(pid)
        output = read_text(log)
        assert "Soloist is running" in output
        assert "ws://127.0.0.1:" in output
        assert "Device name: spotic-mock" in output

        # While `run` is active another terminal can drive playback.
        assert (await spotic(installed, "play", TRACK_URI))[0] == 0
        assert (await spotic(installed, "stop"))[0] == 0

        deliver_stop(process, kind)
        assert await asyncio.wait_for(process.wait(), 20) == 0, read_text(log)
    finally:
        if process.returncode is None:
            process.kill()
            await process.wait()

    assert wait_until(lambda: not pid_alive(pid), 5), "Soloist survived spotic"
    assert runtime_files(installed) == []
    assert "Soloist stopped" in read_text(log)


async def test_run_refuses_when_a_daemon_is_already_running(installed: Path) -> None:
    assert (await spotic(installed, "soloist-start"))[0] == 0
    pid = soloist_pid(installed)

    code, _out, err = await spotic(installed, "run")

    assert code == 3
    assert "soloist-stop" in err
    assert pid_alive(pid)  # the existing daemon is untouched


@pytest.mark.skipif(sys.platform == "darwin", reason="macOS has no parent-death signal for children")
async def test_run_child_dies_when_spotic_is_killed(installed: Path) -> None:
    """Kernel-level guarantee (Job Object / PDEATHSIG): even a hard kill of spotic stops Soloist."""
    process, log = await start_run(installed)
    try:
        await wait_for_run_ready(process, log)
        pid = soloist_pid(installed)
        assert pid_alive(pid)
        process.kill()
        await process.wait()
    finally:
        if process.returncode is None:
            process.kill()

    assert wait_until(lambda: not pid_alive(pid), 10), "Soloist outlived a killed spotic"


async def test_run_reports_soloist_dying_on_its_own(installed: Path) -> None:
    process, log = await start_run(installed)
    try:
        await wait_for_run_ready(process, log)
        kill_pid(soloist_pid(installed))
        code = await asyncio.wait_for(process.wait(), 20)
    finally:
        if process.returncode is None:
            process.kill()
            await process.wait()

    assert code == 3
    assert "exited unexpectedly" in read_text(log)
    assert runtime_files(installed) == []


async def test_run_reports_startup_failure(installed: Path) -> None:
    code, _out, err = await spotic(installed, "run", env={"MOCK_SOLOIST_EXIT_CODE": "1"})

    assert code == 3
    assert "exited during startup" in err


async def test_run_timeout_stops_the_child(installed: Path) -> None:
    code, _out, err = await spotic(installed, "run", "--timeout", "1500", env={"MOCK_SOLOIST_HANG": "1"})

    assert code == 3
    assert "did not become ready" in err
    assert wait_until(lambda: not pid_alive(_read_int(installed / "data" / "pid.record")), 5)
    assert runtime_files(installed) == []


async def test_run_reports_expiry_at_launch(installed: Path) -> None:
    code, _out, err = await spotic(installed, "run", env={"MOCK_SOLOIST_EXPIRED_AT_START": "1"})

    assert code == 4
    assert "soloist-download" in err


# ============================================================= CLI and scoping


@pytest.mark.parametrize(
    ("args", "message"),
    [
        (("play", "--force"), "--force is only valid with soloist-download"),
        (("soloist-status", "--force"), "--force is only valid"),
        (("stop", "--stdin"), "--stdin is only valid with soloist-key"),
        (("soloist-download", "--stdin"), "--stdin is only valid"),
        (("soloist-status", "--addr", "127.0.0.1"), "--addr and --port are only valid with play, stop, next, prev, shuffle, repeat and the TUI"),
        (("run", "--port", "9"), "--addr and --port are only valid"),
        (("soloist-start", "extra"), "unexpected argument"),
        (("soloist-stop", "--timeout", "0"), "invalid --timeout"),
        (("--spotic-dir",), "requires a value"),
        (("soloist-status", "--data-dir", ""), "invalid --data-dir value"),
        (("play", "--data-dir", ""), "invalid --data-dir value"),
    ],
)
async def test_option_scoping_is_enforced(sdir: Path, args: tuple[str, ...], message: str) -> None:
    code, _out, err = await run_spotic(*args, env_extra={"SPOTIC_HOME": str(sdir)})

    assert code == 1
    assert message in err
    assert not (sdir / "data").exists()  # rejected before any side effect


async def test_empty_spotic_dir_is_rejected() -> None:
    code, _out, err = await run_spotic("--spotic-dir", "", "soloist-status")

    assert code == 1
    assert "invalid --spotic-dir" in err


async def test_spotic_home_environment_variable_is_honoured(installed: Path) -> None:
    code, out, _err = await run_spotic("soloist-status", env_extra={"SPOTIC_HOME": str(installed), **mock_soloist_env()})

    assert "[OK]" in out
    assert code == 3  # stopped


async def test_spotic_dir_flag_beats_environment(installed: Path, sdir: Path) -> None:
    other = sdir.parent / f"{sdir.name}-other"
    other.mkdir(exist_ok=True)
    try:
        code, out, _ = await run_spotic("--spotic-dir", str(installed), "soloist-status", env_extra={"SPOTIC_HOME": str(other), **mock_soloist_env()})
    finally:
        shutil.rmtree(other, ignore_errors=True)

    assert "[OK]" in out
    assert code == 3


async def test_default_directory_is_home_dot_spotic(sdir: Path) -> None:
    home = sdir / "home"
    install_mock_soloist(home / ".spotic")
    code, out, _ = await run_spotic(
        "soloist-status",
        env_extra={"HOME": str(home), "USERPROFILE": str(home), **mock_soloist_env()},
    )

    assert "[OK]" in out
    assert code == 3


@pytest.mark.parametrize("command", ["soloist-download", "soloist-key", "soloist-start", "soloist-stop", "soloist-status", "run"])
async def test_lifecycle_commands_need_a_resolvable_directory(command: str) -> None:
    code, _out, err = await run_spotic(command, env_remove=("HOME", "USERPROFILE"))

    assert code == 1
    assert "cannot determine the spotic directory" in err


async def test_help_lists_every_command_and_exit_code() -> None:
    code, out, _err = await run_spotic("--help")

    assert code == 0
    for word in (
        "soloist-download",
        "soloist-key",
        "soloist-start",
        "soloist-stop",
        "soloist-status",
        "run",
        "--spotic-dir",
        "--force",
        "--stdin",
        "4 Soloist build expired",
    ):
        assert word in out
