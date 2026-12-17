"""Shared driver of the mutation spot-checks (tests/tools/mutate_i*.py).

The scripts only list their mutants; this module does the work. Building is sequential (one source tree), but every
mutant leaves a snapshot of the executables behind and its tests then run in a pool: the unit binary and each pytest
session get their own scratch directories (``SPOTIC_TEST_TMPDIR``, ``SPOTIC_TEST_SLOT``), so they never meet.

Usage from a script: ``run_mutants(entries)`` with ``entries = [(path, old, new, command_or_None), ...]``;
``None`` means the unit binary. Command line: optional mutant numbers, ``--jobs N`` (default 8), ``--serial`` (= 1).
"""

import concurrent.futures
import os
import shutil
import subprocess
import sys
from pathlib import Path

from patchlib import edit

CONFIG = os.environ.get("SPOTIC_MUT_CONFIG", "debug")  # "release" when a running debug spotic.exe blocks the link (LNK1168)
BUILD = Path(f"tmp/build-{CONFIG}")
WORK = Path("tmp/mut")
EXES = ("spotic.exe", "test_c_units.exe", "mock_soloist_launcher.exe")
TIMEOUT_S = 180


def build() -> bool:
    result = subprocess.run(["bash", "scripts/build.sh", CONFIG], capture_output=True, text=True)
    if result.returncode != 0:
        print((result.stdout[-1500:] + result.stderr[-1500:]).strip(), flush=True)
    return result.returncode == 0


def snapshot(slot: str) -> Path:
    """Copy the executables of the current debug build so the next mutant can overwrite them."""
    target = WORK / slot
    target.mkdir(parents=True, exist_ok=True)
    for name in EXES:
        if (BUILD / name).exists():
            shutil.copy2(BUILD / name, target / name)
    return target


def run_tests(slot: str, snap: Path, command: list[str] | None) -> tuple[bool, str]:
    """Run the tests of one snapshot. Returns (killed, last line of the output)."""
    env = dict(os.environ)
    env["SPOTIC_TEST_SLOT"] = slot
    env["SPOTIC_TEST_TMPDIR"] = str(WORK / slot / "scratch")
    env["SPOTIC_BIN"] = str((snap / "spotic.exe").resolve())
    (WORK / slot / "scratch").mkdir(parents=True, exist_ok=True)
    argv = list(command) if command else [str((snap / "test_c_units.exe").resolve())]
    if "pytest" in argv:
        argv[argv.index("pytest") + 1 : argv.index("pytest") + 1] = ["-p", "no:cacheprovider"]
    try:
        result = subprocess.run(argv, capture_output=True, text=True, timeout=TIMEOUT_S, env=env)
    except subprocess.TimeoutExpired:
        return True, "timeout"
    tail = ((result.stdout.strip() or result.stderr.strip()).splitlines() or [""])[-1]
    return result.returncode != 0, tail


def run_mutants(entries: list[tuple[str, str, str, list[str] | None]]) -> None:
    args = sys.argv[1:]
    jobs = 8
    if "--serial" in args:
        args.remove("--serial")
        jobs = 1
    if "--jobs" in args:
        at = args.index("--jobs")
        jobs = int(args[at + 1])
        del args[at : at + 2]
    only = {int(a) for a in args}
    shutil.rmtree(WORK, ignore_errors=True)
    pending: list[tuple[int, str, concurrent.futures.Future[tuple[bool, str]]]] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        if not build():
            raise SystemExit("baseline build failed")
        base = snapshot("base")
        # The unmutated binary must pass under the same load, or a "killed" would prove nothing.
        baseline = [pool.submit(run_tests, f"base{k}", base, None) for k in range(min(jobs, 4))]
        for number, (path, old, new, command) in enumerate(entries, 1):
            if only and number not in only:
                continue
            original = open(path, "rb").read()
            try:
                try:
                    edit(path, [(old, new)])
                except SystemExit as exc:
                    print(f"#{number} {path}: PATTERN NOT FOUND ({exc})", flush=True)
                    continue
                if not build():
                    print(f"#{number} {path}: DOES NOT BUILD", flush=True)
                    continue
                slot = f"m{number}"
                pending.append((number, path, pool.submit(run_tests, slot, snapshot(slot), command)))
            finally:
                open(path, "wb").write(original)
        flaky = [f.result()[1] for f in baseline if f.result()[0]]
        for number, path, future in pending:
            killed, tail = future.result()
            print(f"#{number} {path}: {'KILLED' if killed else 'SURVIVED'} ({tail})", flush=True)
        if flaky:
            print(f"WARNING: the unmutated unit binary failed under load ({flaky[0]}): results are not reliable", flush=True)
    if build():
        print("restored and rebuilt")
    shutil.rmtree(WORK, ignore_errors=True)
