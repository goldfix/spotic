#!/usr/bin/env python3
"""Unisce i sorgenti di ``src/`` in file di testo per tipologia (prefisso), da dare a un altro modello.

Esempio: ``tui_*`` -> ``tui.txt``. Ogni file e' preceduto da un'intestazione con il percorso; gli
header (``.h``) vengono prima dei sorgenti (``.c``) dello stesso modulo. Con ``--max-kb`` un gruppo
troppo grande e' diviso in ``<gruppo>_part1.txt``, ``_part2.txt``... sempre a confine di file.
Nessuna dipendenza esterna; non modifica nulla fuori dalla cartella di output (default ``tmp/review``).
"""

from __future__ import annotations

import argparse
import fnmatch
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]

# Regole in ordine: la prima che combacia vince. Quello che non combacia va in "core".
GROUPS: list[tuple[str, list[str]]] = [
    ("tui", ["tui_*"]),
    ("spotify", ["spotify_*"]),
    ("soloist", ["soloist_*"]),
    ("platform", ["platform*"]),
]
DEFAULT_GROUP = "core"
EXTENSIONS = {".c", ".h"}
# I file senza gruppo di prefisso vengono copiati uno a uno (stesso nome), non uniti; --merge-core li unisce in core.txt.
COPY_GROUPS = {DEFAULT_GROUP}


def group_of(name: str) -> str:
    for group, patterns in GROUPS:
        if any(fnmatch.fnmatch(name, p) for p in patterns):
            return group
    return DEFAULT_GROUP


def collect(src: Path) -> dict[str, list[Path]]:
    """Raggruppa i file; dentro un gruppo l'ordine e' per modulo, con .h prima di .c."""
    groups: dict[str, list[Path]] = {}
    for path in sorted(src.iterdir(), key=lambda p: (p.stem, p.suffix != ".h")):
        if path.is_file() and path.suffix in EXTENSIONS:
            groups.setdefault(group_of(path.name), []).append(path)
    return groups


def render(path: Path, root: Path) -> str:
    # Righe normalizzate a LF: il working tree puo' essere CRLF (autocrlf) e il modello non ne ha bisogno.
    text = path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
    if not text.endswith("\n"):
        text += "\n"
    rel = path.relative_to(root).as_posix()
    bar = "=" * 78
    return f"{bar}\nFILE: {rel}\n{bar}\n{text}\n"


def split_parts(chunks: list[tuple[Path, str]], limit: int) -> list[list[tuple[Path, str]]]:
    if limit <= 0:
        return [chunks]
    parts: list[list[tuple[Path, str]]] = [[]]
    size = 0
    for item in chunks:
        n = len(item[1].encode("utf-8"))
        if parts[-1] and size + n > limit:
            parts.append([])
            size = 0
        parts[-1].append(item)
        size += n
    return parts


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--src", default="src", help="cartella dei sorgenti (default: src)")
    ap.add_argument("--out", default="tmp/review", help="cartella di output (default: tmp/review)")
    ap.add_argument("--only", nargs="*", metavar="GRUPPO", help="solo questi gruppi (es. tui spotify)")
    ap.add_argument("--max-kb", type=int, default=0, help="divide i gruppi piu' grandi di N KiB (0 = mai)")
    ap.add_argument("--merge-core", action="store_true", help="unisce anche i file senza prefisso in core.txt invece di copiarli")
    ap.add_argument("--list", action="store_true", help="mostra i gruppi senza scrivere nulla")
    args = ap.parse_args()

    src = (ROOT / args.src).resolve()
    out = (ROOT / args.out).resolve()
    if not src.is_dir():
        print(f"errore: {src} non esiste", file=sys.stderr)
        return 1
    # L'output deve restare dentro tmp/ (regola del progetto) e non sovrapporsi ai sorgenti.
    if (ROOT / "tmp").resolve() not in out.parents:
        print("errore: la cartella di output deve stare sotto tmp/", file=sys.stderr)
        return 1

    groups = collect(src)
    if args.only:
        unknown = sorted(set(args.only) - set(groups))
        if unknown:
            print(f"errore: gruppi sconosciuti: {', '.join(unknown)} (disponibili: {', '.join(sorted(groups))})", file=sys.stderr)
            return 1
        groups = {g: f for g, f in groups.items() if g in args.only}

    if args.list:
        for g, files in groups.items():
            kb = sum(f.stat().st_size for f in files) / 1024
            print(f"{g:9} {len(files):3} file {kb:8.1f} KiB  " + " ".join(f.name for f in files))
        return 0

    if out.exists():
        shutil.rmtree(out)  # solo la cartella di bundle, mai altro
    out.mkdir(parents=True)

    index = ["Indice dei file uniti (ogni file e' introdotto da una riga 'FILE: percorso').", ""]
    copy_groups = set() if args.merge_core else COPY_GROUPS
    for g, files in groups.items():
        if g in copy_groups:
            for f in files:
                shutil.copyfile(f, out / f.name)
            index.append(f"{g} (copiati senza unire): " + ", ".join(f.name for f in files))
            print(f"{g:9} {len(files):3} file copiati uno a uno")
            continue
        chunks = [(f, render(f, ROOT)) for f in files]
        parts = split_parts(chunks, args.max_kb * 1024)
        for i, part in enumerate(parts, 1):
            name = f"{g}.txt" if len(parts) == 1 else f"{g}_part{i}.txt"
            (out / name).write_text("".join(c for _, c in part), encoding="utf-8", newline="\n")
            size = (out / name).stat().st_size / 1024
            index.append(f"{name} ({size:.1f} KiB): " + ", ".join(p.name for p, _ in part))
            print(f"{name:20} {len(part):3} file {size:8.1f} KiB")
    (out / "INDEX.txt").write_text("\n".join(index) + "\n", encoding="utf-8", newline="\n")
    print(f"-> {out.relative_to(ROOT).as_posix()}/")
    return 0


if __name__ == "__main__":
    sys.exit(main())
