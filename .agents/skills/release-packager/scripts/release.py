#!/usr/bin/env python3
"""Release helper for spotic.

Bumps the version everywhere, builds and tests the project on the *current* operating
system and creates the distribution ZIP for that system:

    tmp/dist/spotic-<version>-<platform>-<arch>.zip      (+ .sha256)

Platforms: ``windows``, ``linux``, ``macos``. There is no cross-compilation: every
package is produced on its own operating system (a ZIP of a native build is verified by
actually running the extracted binary). The version bump is idempotent, so the typical
flow is: release on the development machine (bump + docs + package), commit, then on the
other machines pull and run the same command with ``--package-only``.

Usage (from anywhere; the repository root is detected automatically):
    python .agents/skills/release-packager/scripts/release.py 0.3.0 --dry-run
    python .agents/skills/release-packager/scripts/release.py 0.3.0 --notes "Short summary"
    python .agents/skills/release-packager/scripts/release.py 0.3.0 --package-only
    python .agents/skills/release-packager/scripts/release.py 0.3.0 --skip-tests
    python .agents/skills/release-packager/scripts/release.py 0.3.0 --no-build

Requirements: the project virtual environment (``uv sync``: cmake, ninja, pytest, ruff),
``bash`` in PATH (Git Bash on Windows), a C toolchain (MSVC on Windows, GCC/Clang elsewhere)
and the ``cJSON`` and ``curl`` submodules.
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]

CMAKE_LISTS = ROOT / "CMakeLists.txt"
MAIN_C = ROOT / "src" / "main.c"
PYPROJECT = ROOT / "pyproject.toml"
CHANGELOG = ROOT / "CHANGELOG.md"
MEMORY_MD = ROOT / "MEMORY.md"  # git-ignored: may be missing on a secondary machine
DIST_DIR = ROOT / "tmp" / "dist"

PLATFORMS = ("windows", "linux", "macos")

# Files copied next to the executable (name inside the package -> source in the repository).
# cJSON (MIT) and libcurl (curl license) are linked into the binary: their notices must travel with it.
# Soloist is proprietary and is never part of the package (spotic downloads it at run time).
PACKAGE_DOCS = {
    "README.md": ROOT / "README.md",
    "LICENSE": ROOT / "LICENSE",
    "CHANGELOG.md": CHANGELOG,
    "LICENSE-cJSON": ROOT / "source_app" / "cJSON" / "LICENSE",
    "LICENSE-curl": ROOT / "source_app" / "curl" / "COPYING",
}

# Machine identifiers expected in the executable header, per normalized architecture.
PE_MACHINE = {"x86_64": 0x8664, "arm64": 0xAA64}
ELF_MACHINE = {"x86_64": 62, "aarch64": 183, "armv7": 40}
MACHO_CPU = {"x86_64": 0x01000007, "arm64": 0x0100000C}


# --------------------------------------------------------------------------- helpers
def log(msg: str) -> None:
    print(f"[release] {msg}", flush=True)


def read_text(path: Path) -> tuple[str, str]:
    """Returns (text normalized to LF, original newline sequence)."""
    raw = path.read_bytes().decode("utf-8")
    newline = "\r\n" if "\r\n" in raw else "\n"
    return raw.replace("\r\n", "\n"), newline


def write_text(path: Path, text: str, newline: str) -> None:
    path.write_bytes(text.replace("\n", newline).encode("utf-8"))


def parse_version(value: str) -> tuple[int, int, int]:
    match = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)", value.strip())
    if not match:
        raise SystemExit(f"Invalid version '{value}': expected MAJOR.MINOR.PATCH (e.g. 1.2.3)")
    major, minor, patch = (int(g) for g in match.groups())
    if max(major, minor, patch) > 65535:
        raise SystemExit("Each version component must be <= 65535")
    return major, minor, patch


def sub_once(text: str, pattern: str, template: str, what: str, flags: int = 0) -> str:
    """Regex replace (``\\g<n>`` groups allowed in the template) that fails when nothing matches."""
    new_text, count = re.subn(pattern, lambda m: m.expand(template), text, count=1, flags=flags)
    if count != 1:
        raise SystemExit(f"Pattern for {what} not found: {pattern}")
    return new_text


def host_platform() -> str:
    if sys.platform == "win32":
        return "windows"
    if sys.platform == "darwin":
        return "macos"
    if sys.platform.startswith("linux"):
        return "linux"
    raise SystemExit(f"Unsupported host operating system: {sys.platform}")


def host_arch(plat: str) -> str:
    """Normalized architecture name used in the package name and in the binary check."""
    machine = platform.machine().lower()
    if machine in ("amd64", "x86_64", "x64"):
        return "x86_64"
    if machine in ("arm64", "aarch64"):
        return "aarch64" if plat == "linux" else "arm64"
    if machine.startswith("armv7"):
        return "armv7"
    return machine


def exe_name(plat: str) -> str:
    return "spotic.exe" if plat == "windows" else "spotic"


def package_stem(ver: str, plat: str, arch: str) -> str:
    return f"spotic-{ver}-{plat}-{arch}"


# --------------------------------------------------------------------------- version files
def current_version() -> str:
    text, _ = read_text(CMAKE_LISTS)
    match = re.search(r"^project\(spotic\s+VERSION\s+(\d+\.\d+\.\d+)", text, re.MULTILINE)
    if not match:
        raise SystemExit("project(spotic VERSION x.y.z ...) not found in CMakeLists.txt")
    return match.group(1)


def planned_updates(ver: str) -> dict[Path, str]:
    """New content for every file that carries the version (single place per file)."""
    cmake, _ = read_text(CMAKE_LISTS)
    cmake = sub_once(
        cmake,
        r"^(project\(spotic\s+VERSION\s+)\d+\.\d+\.\d+",
        rf"\g<1>{ver}",
        "CMakeLists.txt project version",
        re.MULTILINE,
    )
    main_c, _ = read_text(MAIN_C)
    main_c = sub_once(
        main_c,
        r'^(#define\s+SPOTIC_VERSION\s+")[^"]*(")',
        rf"\g<1>{ver}\g<2>",
        "SPOTIC_VERSION in src/main.c",
        re.MULTILINE,
    )
    pyproject, _ = read_text(PYPROJECT)
    # The [project] version is the first `version = "..."` line; never touch dependency specifiers.
    pyproject = sub_once(
        pyproject,
        r'^(version\s*=\s*")[^"]*(")',
        rf"\g<1>{ver}\g<2>",
        "pyproject.toml version",
        re.MULTILINE,
    )
    return {CMAKE_LISTS: cmake, MAIN_C: main_c, PYPROJECT: pyproject}


def changelog_has(ver: str) -> bool:
    if not CHANGELOG.is_file():
        return False
    text, _ = read_text(CHANGELOG)
    return re.search(rf"^## \[{re.escape(ver)}\]", text, re.MULTILINE) is not None


# --------------------------------------------------------------------------- git (read-only)
def git_output(*args: str) -> str | None:
    git = shutil.which("git")
    if not git:
        return None
    result = subprocess.run([git, *args], cwd=ROOT, capture_output=True, text=True, check=False)  # noqa: S603
    return result.stdout.strip() if result.returncode == 0 else None


def git_description() -> str:
    """Short commit id with a ``+dirty`` marker; empty when git is unavailable."""
    commit = git_output("rev-parse", "--short", "HEAD")
    if not commit:
        return ""
    dirty = git_output("status", "--porcelain")
    return f"{commit}+dirty" if dirty else commit


# --------------------------------------------------------------------------- build / test
def find_bash() -> str:
    found = shutil.which("bash")
    if sys.platform == "win32" and (found is None or "system32" in found.lower()):
        # System32\bash.exe is the WSL launcher: it cannot run the MSVC build. Prefer Git Bash.
        for variable in ("ProgramFiles", "ProgramW6432"):
            base = os.environ.get(variable)
            if base and (Path(base) / "Git" / "bin" / "bash.exe").is_file():
                return str(Path(base) / "Git" / "bin" / "bash.exe")
        raise SystemExit("Git Bash not found: put `bash` (Git for Windows) in PATH")
    if not found:
        raise SystemExit("`bash` not found in PATH (scripts/build.sh needs it)")
    return found


def run(cmd: list[str], what: str, env: dict[str, str] | None = None) -> None:
    log(f"{what}: {' '.join(Path(cmd[0]).name if i == 0 else c for i, c in enumerate(cmd))}")
    result = subprocess.run(cmd, cwd=ROOT, env=env, check=False)  # noqa: S603
    if result.returncode != 0:
        raise SystemExit(
            f"{what} failed (exit {result.returncode}). The version files may already be updated: fix the problem and re-run (the command is idempotent)."
        )


def build_and_test(profile: str, plat: str, with_tests: bool) -> Path:
    """Builds one profile with scripts/build.sh, optionally running unit and end-to-end tests."""
    suffix = ".exe" if plat == "windows" else ""
    build_dir = ROOT / "tmp" / f"build-{profile}"
    if profile == "release" and build_dir.exists():
        shutil.rmtree(build_dir)  # never ship from a cache configured by an older run
    run([find_bash(), "scripts/build.sh", profile], f"build {profile}")
    binary = build_dir / f"spotic{suffix}"
    if not binary.is_file():
        raise SystemExit(f"Build succeeded but {binary} is missing")
    if with_tests:
        run([str(build_dir / f"test_c_units{suffix}")], f"C unit tests ({profile})")
        env = {k: v for k, v in os.environ.items() if not k.startswith("SPOTIC_")}
        env["SPOTIC_BIN"] = str(binary)
        run([sys.executable, "-B", "-m", "pytest", "tests", "-q"], f"pytest ({profile})", env)
    return binary


def run_lint() -> None:
    targets = ["tests/", ".agents/skills/release-packager/scripts/"]
    run([sys.executable, "-m", "ruff", "check", *targets], "ruff check")
    run([sys.executable, "-m", "ruff", "format", "--check", *targets], "ruff format --check")


# --------------------------------------------------------------------------- binary inspection
def check_binary_format(plat: str, arch: str, data: bytes) -> str:
    """Validates the executable header against the host platform/architecture.

    Returns a short description; raises SystemExit on a mismatch.
    """
    if plat == "windows":
        if data[:2] != b"MZ":
            raise SystemExit("spotic.exe is not a PE file")
        offset = int.from_bytes(data[0x3C:0x40], "little")
        if data[offset : offset + 4] != b"PE\0\0":
            raise SystemExit("spotic.exe has no PE signature")
        machine = int.from_bytes(data[offset + 4 : offset + 6], "little")
        expected = PE_MACHINE.get(arch)
        if expected is None or machine != expected:
            raise SystemExit(f"PE machine {machine:#06x} does not match architecture {arch}")
        return f"PE {arch}"
    if plat == "linux":
        if data[:4] != b"\x7fELF":
            raise SystemExit("spotic is not an ELF file")
        machine = int.from_bytes(data[18:20], "little")
        expected = ELF_MACHINE.get(arch)
        if expected is None or machine != expected:
            raise SystemExit(f"ELF machine {machine} does not match architecture {arch}")
        return f"ELF {arch}"
    if plat == "macos":
        if data[:4] != bytes.fromhex("cffaedfe"):  # thin 64-bit little-endian Mach-O
            raise SystemExit("spotic is not a thin 64-bit Mach-O file (universal binaries are not expected)")
        cpu = int.from_bytes(data[4:8], "little")
        expected = MACHO_CPU.get(arch)
        if expected is None or cpu != expected:
            raise SystemExit(f"Mach-O cpu type {cpu:#010x} does not match architecture {arch}")
        return f"Mach-O {arch}"
    raise SystemExit(f"Unknown platform {plat}")


# --------------------------------------------------------------------------- packaging
def zip_timestamp() -> tuple[int, int, int, int, int, int]:
    """Honours SOURCE_DATE_EPOCH so the same inputs can give the same ZIP bytes."""
    epoch = int(os.environ.get("SOURCE_DATE_EPOCH", str(int(time.time()))))
    stamp = time.gmtime(max(epoch, 315532800))  # ZIP cannot store dates before 1980
    return stamp.tm_year, stamp.tm_mon, stamp.tm_mday, stamp.tm_hour, stamp.tm_min, stamp.tm_sec


def add_member(zf: zipfile.ZipFile, name: str, data: bytes, mode: int) -> None:
    info = zipfile.ZipInfo(name, date_time=zip_timestamp())
    info.compress_type = zipfile.ZIP_DEFLATED
    info.create_system = 3  # Unix: lets unzip restore the executable bit
    info.external_attr = (0o100000 | mode) << 16
    zf.writestr(info, data, compresslevel=9)


def expected_members(stem: str, plat: str) -> set[str]:
    return {f"{stem}/{exe_name(plat)}", *(f"{stem}/{name}" for name in PACKAGE_DOCS)}


def create_zip(ver: str, plat: str, arch: str, binary: Path) -> Path:
    for name, source in PACKAGE_DOCS.items():
        if not source.is_file():
            raise SystemExit(f"Missing file for the package: {source.relative_to(ROOT)} ({name})")
    stem = package_stem(ver, plat, arch)
    DIST_DIR.mkdir(parents=True, exist_ok=True)
    zip_path = DIST_DIR / f"{stem}.zip"
    zip_path.unlink(missing_ok=True)
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
        add_member(zf, f"{stem}/{exe_name(plat)}", binary.read_bytes(), 0o755)
        for name, source in PACKAGE_DOCS.items():
            add_member(zf, f"{stem}/{name}", source.read_bytes(), 0o644)
    return zip_path


def verify_zip(zip_path: Path, ver: str, plat: str, arch: str, binary: Path) -> str:
    """Checks the package contents, the binary header and runs the extracted executable."""
    stem = package_stem(ver, plat, arch)
    exe_member = f"{stem}/{exe_name(plat)}"
    with zipfile.ZipFile(zip_path) as zf:
        names = set(zf.namelist())
        expected = expected_members(stem, plat)
        if names != expected:
            raise SystemExit(f"Unexpected ZIP contents.\n  missing: {sorted(expected - names)}\n  extra: {sorted(names - expected)}")
        if zf.testzip() is not None:
            raise SystemExit("ZIP integrity check failed")
        exe_data = zf.read(exe_member)
        if exe_data != binary.read_bytes():
            raise SystemExit("The executable inside the ZIP differs from the build output")
        for name, source in PACKAGE_DOCS.items():
            if zf.read(f"{stem}/{name}") != source.read_bytes():
                raise SystemExit(f"{name} inside the ZIP differs from the repository file")
        if plat != "windows" and (zf.getinfo(exe_member).external_attr >> 16) & 0o111 != 0o111:
            raise SystemExit("The executable has no execute permission inside the ZIP")
        kind = check_binary_format(plat, arch, exe_data)

        # Smoke test: extract like a user would and run the binary with an empty home.
        work = Path(tempfile.mkdtemp(prefix="verify-", dir=DIST_DIR))
        try:
            for info in zf.infolist():
                target = work / info.filename
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(zf.read(info))
                target.chmod((info.external_attr >> 16) & 0o777 or 0o644)
            extracted = work / exe_member
            env = {k: v for k, v in os.environ.items() if not k.startswith("SPOTIC_")}
            env["HOME"] = env["USERPROFILE"] = str(work)
            version = subprocess.run([str(extracted), "--version"], env=env, capture_output=True, text=True, timeout=30, check=False)  # noqa: S603
            if version.returncode != 0 or version.stdout.strip() != f"spotic {ver}":
                raise SystemExit(f"`spotic --version` printed {version.stdout.strip()!r} (exit {version.returncode}), expected 'spotic {ver}'")
            helped = subprocess.run([str(extracted), "--help"], env=env, capture_output=True, text=True, timeout=30, check=False)  # noqa: S603
            if helped.returncode != 0:
                raise SystemExit(f"`spotic --help` exited with {helped.returncode}")
        finally:
            shutil.rmtree(work, ignore_errors=True)

    digest = hashlib.sha256(zip_path.read_bytes()).hexdigest()
    (zip_path.parent / f"{zip_path.name}.sha256").write_text(f"{digest} *{zip_path.name}\n", encoding="ascii")
    log(f"ZIP verified: {zip_path.name} ({zip_path.stat().st_size} bytes, {kind}), `spotic --version` = {ver}")
    log(f"SHA-256: {digest}")
    return digest


# --------------------------------------------------------------------------- MEMORY.md
def update_memory(ver: str, notes: str, package: tuple[str, str, str, str] | None) -> None:
    """Adds/refreshes the session-log entry of this release (MEMORY.md is local, may be absent).

    `package` = (label, zip name, sha256, test mode). Entries of other platforms are kept.
    """
    if not MEMORY_MD.is_file():
        log("MEMORY.md not found on this machine: log entry skipped")
        return
    text, newline = read_text(MEMORY_MD)
    today = datetime.date.today().isoformat()
    heading = f"### {today} \u2014 Release {ver} (release-packager)"
    pattern = re.compile(r"^### [^\n]* \u2014 Release " + re.escape(ver) + r" \(release-packager\)\n.*?(?=^### |\Z)", re.MULTILINE | re.DOTALL)

    packages: dict[str, str] = {}
    old_notes = ""
    existing = pattern.search(text)
    if existing:
        for line in existing.group(0).splitlines():
            match = re.match(r"- \*\*Pacchetto ([^:*]+):\*\*", line)
            if match:
                packages[match.group(1)] = line
            if line.startswith("- **Note:**"):
                old_notes = line
    if package:
        label, zip_name, digest, mode = package
        commit = git_description()
        commit_text = f", commit `{commit}`" if commit else ""
        packages[label] = f"- **Pacchetto {label}:** `tmp/dist/{zip_name}` (SHA-256 `{digest}`{commit_text}; test: {mode})."
    lines = [heading, f"- **Obiettivo:** preparare la release `{ver}` (versione in `CMakeLists.txt`, `src/main.c`, `pyproject.toml`)."]
    lines += [packages[key] for key in sorted(packages)]
    if not packages:
        lines.append("- **Pacchetto:** non creato (`--no-build`: solo file e documentazione).")
    if notes:
        lines.append(f"- **Note:** {notes}")
    elif old_notes:
        lines.append(old_notes)
    lines.append("- **Prossimo passo:** commit e tag `v" + ver + "` a cura dell'utente, upload degli ZIP di tutte le piattaforme.")
    block = "\n".join(lines) + "\n"

    prefix, suffix = (text[: existing.start()], "\n" + text[existing.end() :]) if existing else (text.rstrip("\n") + "\n\n", "")
    text = prefix + block + suffix
    write_text(MEMORY_MD, text, newline)
    log("updated: MEMORY.md")


# --------------------------------------------------------------------------- main
def main() -> int:
    parser = argparse.ArgumentParser(description="Bump the version, build, test and package spotic for this operating system.")
    parser.add_argument("version", help="new version as MAJOR.MINOR.PATCH (e.g. 0.3.0)")
    parser.add_argument("--platform", choices=PLATFORMS, help="package type; must match the host (no cross-compilation). Default: the host")
    parser.add_argument("--dry-run", action="store_true", help="show what would happen without touching any file")
    parser.add_argument(
        "--package-only", action="store_true", help="the version is already bumped (pulled from git): build, test and package only, touching no source file"
    )
    parser.add_argument("--skip-tests", action="store_true", help="Release build + its tests only (skips the Debug/sanitizer build and ruff)")
    parser.add_argument("--no-build", action="store_true", help="update version files and log only; build, test and package nothing")
    parser.add_argument("--notes", default="", help="free text added to the MEMORY.md log entry")
    parser.add_argument("--force", action="store_true", help="allow a version lower than the current one")
    args = parser.parse_args()

    if args.package_only and args.no_build:
        raise SystemExit("--package-only and --no-build are mutually exclusive")
    host = host_platform()
    plat = args.platform or host
    if plat != host:
        raise SystemExit(f"Cannot build the {plat} package on a {host} host: run this command on a {plat} machine (no cross-compilation)")
    arch = host_arch(plat)

    ver = "{}.{}.{}".format(*parse_version(args.version))
    old = current_version()
    if parse_version(ver) < parse_version(old) and not args.force:
        raise SystemExit(f"Version {ver} is lower than the current {old}: use --force if intended")
    builds = not args.no_build
    if builds and not args.dry_run and not changelog_has(ver):
        raise SystemExit(f"CHANGELOG.md has no '## [{ver}]' section: write it first (the script never generates release notes)")

    log(f"Repository: {ROOT}")
    log(f"Version: {old} -> {ver}; package: {package_stem(ver, plat, arch)}.zip")

    updates = planned_updates(ver)
    changed = [path for path, new in updates.items() if new != read_text(path)[0]]
    for path in updates:
        if path in changed:
            log(f"{'would update' if args.dry_run else 'updating'}: {path.relative_to(ROOT)}")
        else:
            log(f"already up to date: {path.relative_to(ROOT)}")
    if args.package_only and changed:
        raise SystemExit(
            "--package-only expects the version already bumped and committed; pull the bump commit, or run without --package-only on the development machine"
        )
    if builds and not (ROOT / "source_app" / "cJSON" / "cJSON.c").is_file():
        raise SystemExit("The cJSON submodule is missing: git submodule update --init --recursive")
    if builds and not (ROOT / "source_app" / "curl" / "COPYING").is_file():
        raise SystemExit("The curl submodule is missing: git submodule update --init --recursive")

    if args.dry_run:
        steps = "Release build + tests" if args.skip_tests else "Debug (sanitizers on GCC/Clang) + Release build, unit tests, pytest, ruff"
        if builds:
            log(f"would run: {steps}; create and verify tmp/dist/{package_stem(ver, plat, arch)}.zip")
        log("Dry run complete: no file was modified.")
        return 0

    if not args.package_only:
        for path in changed:
            write_text(path, updates[path], read_text(path)[1])

    if args.no_build:
        update_memory(ver, args.notes, None)
        log("Files updated (--no-build): build, test and package skipped.")
        return 0

    if not args.skip_tests:
        build_and_test("debug", plat, with_tests=True)
        run_lint()
    binary = build_and_test("release", plat, with_tests=True)
    zip_path = create_zip(ver, plat, arch, binary)
    digest = verify_zip(zip_path, ver, plat, arch, binary)
    mode = "ridotti (solo Release)" if args.skip_tests else "Debug + Release, unit C, pytest, ruff"
    update_memory(ver, args.notes, (f"{plat}-{arch}", zip_path.name, digest, mode))
    dirty = git_description().endswith("+dirty")
    if dirty and args.package_only:
        log("WARNING: the working tree has uncommitted changes: the ZIP does not match a commit")
    log(f"DONE. {zip_path.relative_to(ROOT)} (tag the release as v{ver} after committing).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
