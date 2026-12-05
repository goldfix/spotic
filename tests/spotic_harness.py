"""Shared helpers for the end-to-end tests: locating the binaries and running spotic.

Every test runs against an isolated ``HOME``/``USERPROFILE`` (``tmp/test-home``) or an
explicit ``--spotic-dir`` below ``tmp/``, so the developer's real ``~/.spotic`` and any
Soloist running there are never touched.
"""

from __future__ import annotations

import asyncio
import contextlib
import ctypes
import os
import shutil
import sys
import time
from collections.abc import Callable
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
IS_WINDOWS = sys.platform == "win32"
EXE_SUFFIX = ".exe" if IS_WINDOWS else ""
MOCK_SCRIPT = ROOT / "tests" / "mock_soloist.py"


def scratch_root(name: str) -> Path:
    """Scratch directory ``tmp/<name>``, private to this test process.

    The suffix keeps parallel runs apart: ``PYTEST_XDIST_WORKER`` (pytest -n) and ``SPOTIC_TEST_SLOT`` (set by the
    mutation scripts, which run several pytest sessions at once). Both are empty in a plain run.
    """
    tag = "-".join(part for part in (os.environ.get("SPOTIC_TEST_SLOT", ""), os.environ.get("PYTEST_XDIST_WORKER", "")) if part)
    return ROOT / "tmp" / (f"{name}-{tag}" if tag else name)


# Isolated fake home so tests never touch the developer's real ~/.spotic.
HOME_DIR = scratch_root("test-home")


def locate_binary(name: str) -> Path:
    """Find a build artifact: ``SPOTIC_BIN``'s directory first, then any ``tmp/build*``."""
    override = os.environ.get("SPOTIC_BIN")
    if override:
        candidate = Path(override)
        if not candidate.is_file():
            pytest.fail(f"SPOTIC_BIN points to a missing file: {candidate}")
        sibling = candidate.parent / f"{name}{EXE_SUFFIX}"
        if sibling.is_file():
            return sibling
    for build_dir in sorted((ROOT / "tmp").glob("build*")):
        candidate = build_dir / f"{name}{EXE_SUFFIX}"
        if candidate.is_file():
            return candidate
    pytest.skip(f"{name} not found; build it first (see README build instructions)")


SPOTIC_BIN = locate_binary("spotic")


def clean_env(extra: dict[str, str] | None = None, remove: tuple[str, ...] = ()) -> dict[str, str]:
    """Inherit the environment, drop SPOTIC_* and point HOME/USERPROFILE at an isolated dir."""
    env = {key: value for key, value in os.environ.items() if not key.startswith("SPOTIC_")}
    env["HOME"] = str(HOME_DIR)
    env["USERPROFILE"] = str(HOME_DIR)
    if extra:
        env.update(extra)
    for name in remove:
        env.pop(name, None)
    return env


async def run_spotic(
    *args: str,
    env_extra: dict[str, str] | None = None,
    env_remove: tuple[str, ...] = (),
    limit_seconds: float = 20.0,
    stdin_data: bytes | None = None,
) -> tuple[int, str, str]:
    """Run the binary and return (exit_code, stdout, stderr).

    ``stdin_data`` is piped to the child (then closed); without it stdin is empty.
    """
    process = await asyncio.create_subprocess_exec(
        str(SPOTIC_BIN),
        *args,
        stdin=asyncio.subprocess.PIPE,
        stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.PIPE,
        env=clean_env(env_extra, env_remove),
    )
    try:
        stdout, stderr = await asyncio.wait_for(process.communicate(stdin_data or b""), limit_seconds)
    except TimeoutError:
        process.kill()
        await process.wait()
        pytest.fail(f"spotic {args} did not terminate within {limit_seconds}s")
    return process.returncode, stdout.decode(errors="replace"), stderr.decode(errors="replace")


# ------------------------------------------------------------------ processes


def pid_alive(pid: int) -> bool:
    """True while ``pid`` is a live (non-zombie) process. Never signals it."""
    if IS_WINDOWS:
        synchronize = 0x00100000
        handle = ctypes.windll.kernel32.OpenProcess(synchronize, False, pid)  # type: ignore[attr-defined]
        if not handle:
            return False
        try:
            return ctypes.windll.kernel32.WaitForSingleObject(handle, 0) == 0x102  # type: ignore[attr-defined]
        finally:
            ctypes.windll.kernel32.CloseHandle(handle)  # type: ignore[attr-defined]
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    stat = Path(f"/proc/{pid}/stat")
    if stat.exists():  # a zombie (unreaped daemon in a container) counts as dead
        return stat.read_text().rsplit(")", 1)[1].split()[0] != "Z"
    return True


def kill_pid(pid: int) -> None:
    """Forcefully end a process (test cleanup / simulated crash of Soloist)."""
    if IS_WINDOWS:
        terminate = 0x0001
        handle = ctypes.windll.kernel32.OpenProcess(terminate, False, pid)  # type: ignore[attr-defined]
        if handle:
            ctypes.windll.kernel32.TerminateProcess(handle, 1)  # type: ignore[attr-defined]
            ctypes.windll.kernel32.CloseHandle(handle)  # type: ignore[attr-defined]
        return
    import signal

    with contextlib.suppress(ProcessLookupError):
        os.kill(pid, signal.SIGKILL)


def wait_until(predicate: Callable[[], bool], timeout: float = 10.0, interval: float = 0.05) -> bool:
    """Poll ``predicate`` until it is true or ``timeout`` seconds elapsed."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(interval)
    return predicate()


# ---------------------------------------------------------------- mock Soloist


def install_mock_soloist(spotic_dir: Path) -> Path:
    """Copy the native launcher to ``<spotic_dir>/soloist[.exe]`` (the Python mock runs behind it)."""
    launcher = locate_binary("mock_soloist_launcher")
    spotic_dir.mkdir(parents=True, exist_ok=True)
    target = spotic_dir / f"soloist{EXE_SUFFIX}"
    shutil.copy2(launcher, target)
    return target


def mock_soloist_env() -> dict[str, str]:
    """Environment the launcher needs to find the Python mock."""
    return {"MOCK_SOLOIST_PYTHON": sys.executable, "MOCK_SOLOIST_SCRIPT": str(MOCK_SCRIPT)}


def store_api_key(data_dir: Path, key: str = "test-key") -> None:
    """Pretend ``soloist setup-api-key`` ran (the mock daemon refuses to start without a key)."""
    credentials = data_dir / "credentials"
    credentials.mkdir(parents=True, exist_ok=True)
    (credentials / "api_key").write_text(key, encoding="utf-8")
