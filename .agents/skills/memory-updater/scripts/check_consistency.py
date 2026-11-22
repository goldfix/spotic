#!/usr/bin/env python3
"""Verifica la coerenza tra AGENTS.md, MEMORY.md, README.md e lo stato reale del progetto.

Usato dalla skill `memory-updater` (aggiornamento ordinario e checkpoint pre-compattazione).
Solo libreria standard (Python >= 3.11 consigliato) e agnostico rispetto al progetto: non assume
una struttura di cartelle, un linguaggio o un gestore di pacchetti. Git e' facoltativo.

Controlli:
  1. fence markdown bilanciati (README/MEMORY/AGENTS e SKILL.md delle skill)
  2. skill: frontmatter valido, nome == cartella, tabella skill di AGENTS.md == cartelle reali
  3. dipendenze (solo se esiste pyproject.toml): nessun duplicato, AGENTS.md cita solo dipendenze esistenti
  4. percorsi citati in AGENTS.md (e nella sezione "Stato corrente" di MEMORY.md) esistenti,
     dalla root o come suffisso di un file del progetto (es. `SKILL.md`, `scripts/x.py`);
     le frasi che parlano di cose rimosse/vietate, es. "Non cercare `docs/`", sono ignorate
  5. albero directory di AGENTS.md coerente con il disco
  6. struttura di MEMORY.md: sezioni obbligatorie, sezione "Stato corrente" completa e non vecchia

Livelli: OK, INFO, WARN (da valutare), ERR (da correggere). Exit code 1 se c'e' almeno un ERR
(o un WARN con --strict).

Uso:
    python3 .agents/skills/memory-updater/scripts/check_consistency.py [--root PATH] [--strict]
"""

import argparse
import re
import subprocess
import sys
from datetime import date, datetime
from pathlib import Path

try:
    import tomllib
except ImportError:  # Python < 3.11: il controllo delle dipendenze viene saltato
    tomllib = None

DOC_FILES = ("README.md", "MEMORY.md", "AGENTS.md")
SKILLS_REL = Path(".agents/skills")

# Righe che descrivono cose rimosse o vietate: i percorsi citati li' non devono esistere.
NEGATION = re.compile(r"\b(non|mai|rimoss\w*|eliminat\w*|obsolet\w*|decommission\w*|superat\w*|vecchi\w*)\b", re.IGNORECASE)
PATH_EXTENSIONS = (".py", ".md", ".toml", ".json", ".sh", ".ipynb", ".csv", ".lock", ".yaml", ".yml", ".adoc")
# Un token che contiene questi caratteri non e' un percorso (URL, glob, placeholder, codice...).
NOT_PATH_CHARS = set("*<>{}$~=:()+|\"'!?")
# File di primo livello che possono non comparire nell'albero di AGENTS.md.
TOPLEVEL_ALLOWED = {"LICENSE", "uv.lock", ".gitignore", ".python-version", ".pi", ".mcp.json"}
# Etichette attese nella sezione "Stato corrente e ripartenza" di MEMORY.md.
STATE_LABELS = ("Obiettivo", "Fatto", "In corso", "Modifiche non committate", "Prossimi passi", "Decisioni e domande aperte", "Note per la ripartenza")
MEMORY_SECTIONS = ("Descrizione", "Stato corrente", "Decisioni", "Roadmap", "Problemi", "Log")

TREE_LINE = re.compile(r"^(?P<prefix>(?:│   |    )*)(?:├── |└── )(?P<rest>.+)$")


class Report:
    """Raccoglie e stampa i risultati dei controlli."""

    def __init__(self) -> None:
        self.counts = {"OK": 0, "INFO": 0, "WARN": 0, "ERR": 0}
        self.git_ok = True  # senza git i file ignorati non sono riconoscibili: gli "inesistenti" diventano WARN

    @property
    def missing_level(self) -> str:
        return "ERR" if self.git_ok else "WARN"

    def add(self, level: str, message: str) -> None:
        self.counts[level] += 1
        print(f"[{level:<4}] {message}")


# --------------------------------------------------------------------------- helper


def read_text(path: Path) -> str | None:
    """Legge un file di testo, None se non esiste."""
    try:
        return path.read_text(encoding="utf-8")
    except OSError:
        return None


def run_git(root: Path, *args: str) -> subprocess.CompletedProcess[str] | None:
    """Esegue git nella root; None se git non e' disponibile."""
    try:
        return subprocess.run(["git", *args], cwd=root, capture_output=True, text=True, check=False)  # noqa: S603, S607
    except OSError:
        return None


def is_git_repo(root: Path) -> bool:
    res = run_git(root, "rev-parse", "--is-inside-work-tree")
    return bool(res) and res.returncode == 0


def is_ignored(root: Path, rel: Path) -> bool:
    """True se il percorso e' ignorato da git (es. .env, py_var.sh, .venv/ anche se la cartella non esiste)."""
    for candidate in (str(rel), f"{rel}/"):
        res = run_git(root, "check-ignore", "-q", "--", candidate)
        if res is not None and res.returncode == 0:
            return True
    return False


def project_files(root: Path) -> list[str]:
    """Elenco dei file del progetto (non ignorati) come percorsi posix relativi alla root."""
    res = run_git(root, "ls-files", "--cached", "--others", "--exclude-standard")
    if res is not None and res.returncode == 0:
        return [line for line in res.stdout.splitlines() if line]
    skip = {".git", ".venv", "__pycache__", "node_modules"}
    return [p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file() and not skip & set(p.relative_to(root).parts)]


def path_exists(root: Path, rel: Path, files: list[str]) -> bool:
    """True se il percorso esiste dalla root oppure e' suffisso (a livello di componenti) di un file del progetto."""
    if (root / rel).exists():
        return True
    needle = f"/{rel.as_posix()}/"
    return any(needle in f"/{f}/" for f in files)


def fenced_ranges(lines: list[str]) -> list[tuple[int, int]]:
    """Intervalli [inizio, fine] (indici di riga, fence incluse) dei blocchi di codice."""
    ranges, start = [], None
    for i, line in enumerate(lines):
        if line.lstrip().startswith("```"):
            if start is None:
                start = i
            else:
                ranges.append((start, i))
                start = None
    return ranges


def split_sections(text: str) -> dict[str, str]:
    """Mappa titolo -> corpo delle sezioni di livello 2 (`## `), ignorando i blocchi di codice."""
    sections: dict[str, str] = {}
    current = None
    in_fence = False
    for line in text.splitlines():
        if line.lstrip().startswith("```"):
            in_fence = not in_fence
        if not in_fence and line.startswith("## "):
            current = line[3:].strip()
            sections[current] = ""
        elif current is not None:
            sections[current] += line + "\n"
    return sections


def find_section(sections: dict[str, str], keyword: str) -> tuple[str, str] | None:
    for title, body in sections.items():
        if keyword.lower() in title.lower():
            return title, body
    return None


def parse_frontmatter(text: str) -> dict[str, str]:
    match = re.match(r"---\s*\n(.*?)\n---", text, re.DOTALL)
    fields: dict[str, str] = {}
    if match:
        for line in match.group(1).splitlines():
            key, sep, value = line.partition(":")
            if sep:
                fields[key.strip()] = value.strip()
    return fields


def normalize(name: str) -> str:
    return re.sub(r"[-_.]+", "-", name.lower())


# --------------------------------------------------------------------------- controlli


def check_fences(root: Path, rep: Report) -> None:
    targets = [root / name for name in DOC_FILES]
    targets += sorted((root / SKILLS_REL).glob("*/SKILL.md"))
    for path in targets:
        text = read_text(path)
        rel = path.relative_to(root)
        if text is None:
            level = "WARN" if path.name == "README.md" else "ERR"
            rep.add(level, f"{rel}: file mancante")
            continue
        count = sum(1 for line in text.splitlines() if line.lstrip().startswith("```"))
        if count % 2 == 0:
            rep.add("OK", f"{rel}: fence bilanciati ({count})")
        else:
            rep.add("ERR", f"{rel}: fence NON bilanciati ({count})")


def check_skills(root: Path, agents_text: str | None, rep: Report) -> None:
    skills_dir = root / SKILLS_REL
    on_disk = sorted(p.parent.name for p in skills_dir.glob("*/SKILL.md")) if skills_dir.is_dir() else []

    for name in on_disk:
        fields = parse_frontmatter((skills_dir / name / "SKILL.md").read_text(encoding="utf-8"))
        if fields.get("name") != name:
            rep.add("ERR", f"skill '{name}': frontmatter name='{fields.get('name')}' diverso dalla cartella")
        if not fields.get("description"):
            rep.add("ERR", f"skill '{name}': description mancante nel frontmatter")
    if on_disk:
        rep.add("INFO", f"skill su disco: {', '.join(on_disk)}")

    if agents_text is None:
        return
    documented = set(re.findall(r"^\|\s*\*\*([a-z0-9][a-z0-9-]*)\*\*", agents_text, re.MULTILINE))
    for name in sorted(documented - set(on_disk)):
        rep.add("ERR", f"AGENTS.md cita la skill '{name}' ma la cartella non esiste")
    for name in sorted(set(on_disk) - documented):
        rep.add("ERR", f"la skill '{name}' esiste ma non e' nella tabella skill di AGENTS.md")
    if documented == set(on_disk):
        rep.add("OK", "tabella skill di AGENTS.md == cartelle in .agents/skills/")


def check_dependencies(root: Path, agents_text: str | None, rep: Report) -> None:
    text = read_text(root / "pyproject.toml")
    if text is None or tomllib is None:
        rep.add("INFO", "nessun pyproject.toml (o Python < 3.11): controllo dipendenze saltato")
        return
    if agents_text is None:
        return
    data = tomllib.loads(text)
    groups: dict[str, list[str]] = {"dependencies": list(data.get("project", {}).get("dependencies", []))}
    for group, specs in data.get("dependency-groups", {}).items():
        groups[f"group:{group}"] = [s for s in specs if isinstance(s, str)]

    declared: set[str] = set()
    for label, specs in groups.items():
        names = [normalize(m.group(0)) for s in specs if (m := re.match(r"[A-Za-z0-9_.\-]+", s))]
        for dup in sorted({n for n in names if names.count(n) > 1}):
            rep.add("ERR", f"pyproject.toml [{label}]: '{dup}' dichiarata piu' volte")
        declared.update(names)

    agents_norm = normalize(agents_text)
    for name in sorted(declared):
        if name not in agents_norm:
            rep.add("WARN", f"dipendenza '{name}' in pyproject.toml non documentata in AGENTS.md")

    section = find_section(split_sections(agents_text), "Stack")
    if section is None:
        rep.add("WARN", "AGENTS.md: sezione 'Stack' non trovata, controllo dipendenze citate saltato")
        return
    cited = {normalize(n) for n in re.findall(r"`([A-Za-z][A-Za-z0-9_.\-]*)\s*(?:==|>=|<=|~=|!=|>|<)", section[1])}
    stale = sorted(cited - declared)
    for name in stale:
        rep.add("ERR", f"AGENTS.md cita la dipendenza '{name}' assente da pyproject.toml")
    if not stale:
        rep.add("OK", f"dipendenze di AGENTS.md coerenti con pyproject.toml ({len(cited)} citate)")


def path_candidates(line: str, in_fence: bool) -> list[str]:
    """Estrae da una riga i token che sembrano percorsi (da span `...` o da righe di codice)."""
    spans = [word for span in re.findall(r"`([^`]+)`", line) for word in span.split()]
    chunks = line.split("#")[0].split() if in_fence else spans
    result = []
    for raw in chunks:
        token = raw.strip(",;").rstrip(".")
        if not token or token.startswith(("-", "/")) or any(c in NOT_PATH_CHARS for c in token):
            continue
        if "/" in token or token.endswith(PATH_EXTENSIONS):
            result.append(token)
    return result


def check_paths(root: Path, label: str, text: str, files: list[str], rep: Report) -> None:
    lines = text.splitlines()
    ranges = fenced_ranges(lines)
    tree_ranges = [r for r in ranges if any(("├──" in ln or "└──" in ln) for ln in lines[r[0] : r[1] + 1])]
    checked, errors = 0, 0
    for i, line in enumerate(lines):
        if any(a <= i <= b for a, b in tree_ranges) or line.lstrip().startswith("```"):
            continue
        in_fence = any(a < i < b for a, b in ranges)
        # La negazione ("non", "rimosso"...) vale per la frase in cui compare, non per l'intera riga.
        sentences = [line] if in_fence else re.split(r"(?<=[.;])\s+", line)
        tokens = [tok for sent in sentences if not NEGATION.search(sent) for tok in path_candidates(sent, in_fence)]
        for token in dict.fromkeys(tokens):
            rel = Path(token.rstrip("/"))
            checked += 1
            if path_exists(root, rel, files) or is_ignored(root, rel):
                continue
            errors += 1
            rep.add(rep.missing_level, f"{label}:{i + 1}: percorso '{token}' non esiste")
    if not errors:
        rep.add("OK", f"{label}: {checked} percorsi citati, tutti esistenti")


def check_tree(root: Path, agents_text: str | None, rep: Report) -> None:
    if agents_text is None:
        return
    section = find_section(split_sections(agents_text), "Struttura")
    if section is None:
        rep.add("WARN", "AGENTS.md: sezione 'Struttura' non trovata, controllo albero saltato")
        return

    stack: list[Path] = []
    entries: list[Path] = []
    for line in section[1].splitlines():
        match = TREE_LINE.match(line)
        if not match:
            continue
        depth = len(match["prefix"]) // 4
        rest = re.sub(r"\(.*?\)", "", match["rest"].split("#")[0])
        names = [n.strip() for n in re.split(r",|\s/\s", rest) if n.strip() and not set("<>*") & set(n)]
        base = stack[depth - 1] if 0 < depth <= len(stack) else Path()
        paths = [base / n.rstrip("/") for n in names]
        entries += paths
        if names and names[0].endswith("/"):
            stack = [*stack[:depth], paths[0]]

    missing = 0
    for rel in entries:
        if not (root / rel).exists() and not is_ignored(root, rel):
            missing += 1
            rep.add(rep.missing_level, f"albero di AGENTS.md: '{rel}' non esiste")
    if entries and not missing:
        rep.add("OK", f"albero di AGENTS.md: {len(entries)} voci, tutte esistenti")

    # Direzione inversa: file/cartelle di primo livello non ignorati e non presenti nell'albero.
    res = run_git(root, "ls-files", "--cached", "--others", "--exclude-standard")
    if res is None or res.returncode != 0:
        return
    on_disk = {line.split("/")[0] for line in res.stdout.splitlines() if line}
    in_tree = {e.parts[0] for e in entries if e.parts}
    for name in sorted(on_disk - in_tree - TOPLEVEL_ALLOWED):
        rep.add("WARN", f"'{name}' esiste al primo livello ma non compare nell'albero di AGENTS.md")


def sources_modified_after(root: Path, since: date, files: list[str]) -> list[Path]:
    """File del progetto (esclusi i documenti di memoria) modificati dopo la data indicata (euristica su mtime)."""
    paths = [root / f for f in files if f not in DOC_FILES and "__pycache__" not in f]
    newer = [p for p in paths if p.is_file() and datetime.fromtimestamp(p.stat().st_mtime).date() > since]
    return sorted(newer, key=lambda p: p.stat().st_mtime, reverse=True)


def check_memory(root: Path, memory_text: str | None, files: list[str], rep: Report) -> None:
    if memory_text is None:
        return
    sections = split_sections(memory_text)
    for keyword in MEMORY_SECTIONS:
        if find_section(sections, keyword) is None:
            rep.add("ERR", f"MEMORY.md: sezione '{keyword}' mancante")

    roadmap = find_section(sections, "Roadmap")
    if roadmap and re.search(r"[🔲✅]", roadmap[1]):
        rep.add("WARN", "MEMORY.md: la roadmap usa emoji (🔲/✅) invece delle checkbox '- [ ]' / '- [x]'")

    log = find_section(sections, "Log")
    if log:
        today = date.today()
        for found in re.findall(r"^###\s+(\d{4}-\d{2}-\d{2})", log[1], re.MULTILINE):
            if date.fromisoformat(found) > today:
                rep.add("WARN", f"MEMORY.md: voce di log con data futura {found} (usa la data reale)")

    state = find_section(sections, "Stato corrente")
    if state is None:
        return
    for label in STATE_LABELS:
        if f"**{label}" not in state[1]:
            rep.add("WARN", f"MEMORY.md '{state[0]}': etichetta '{label}' mancante")
    match = re.search(r"Aggiornato il:?\**\s*(\d{4}-\d{2}-\d{2})", state[1])
    if not match:
        rep.add("ERR", f"MEMORY.md '{state[0]}': manca '**Aggiornato il:** YYYY-MM-DD'")
        return
    checkpoint = date.fromisoformat(match.group(1))
    newer = sources_modified_after(root, checkpoint, files)
    if newer:
        names = ", ".join(str(p.relative_to(root)) for p in newer[:3])
        rep.add("WARN", f"file modificati dopo il checkpoint del {checkpoint} (es. {names}): stato corrente da aggiornare?")
    else:
        rep.add("OK", f"stato corrente aggiornato al {checkpoint}, nessun file modificato dopo il checkpoint")


def report_git_state(root: Path, rep: Report) -> None:
    """Riepilogo informativo da riportare in 'Modifiche non committate'."""
    res = run_git(root, "status", "--short")
    if res is None or res.returncode != 0:
        rep.add("INFO", "git non disponibile: stato delle modifiche non rilevato")
        return
    changes = [line for line in res.stdout.splitlines() if line]
    if not changes:
        rep.add("INFO", "git: working tree pulito")
        return
    rep.add("INFO", f"git: {len(changes)} modifiche non committate")
    for line in changes[:20]:
        print(f"         {line}")
    if len(changes) > 20:
        print(f"         ... altre {len(changes) - 20}")


# --------------------------------------------------------------------------- main


def main() -> int:
    parser = argparse.ArgumentParser(description="Verifica coerenza di AGENTS.md / MEMORY.md / README.md con lo stato del progetto.")
    parser.add_argument("--root", type=Path, default=Path.cwd(), help="root del progetto (default: directory corrente)")
    parser.add_argument("--strict", action="store_true", help="exit code 1 anche in presenza di WARN")
    args = parser.parse_args()
    root = args.root.resolve()

    rep = Report()
    agents_text = read_text(root / "AGENTS.md")
    memory_text = read_text(root / "MEMORY.md")
    rep.git_ok = is_git_repo(root)
    if not rep.git_ok:
        rep.add("WARN", "la root non e' un repository git: controlli sui file ignorati e sullo stato git limitati")

    files = project_files(root)
    check_fences(root, rep)
    check_skills(root, agents_text, rep)
    check_dependencies(root, agents_text, rep)
    if agents_text is not None:
        check_paths(root, "AGENTS.md", agents_text, files, rep)
    if memory_text is not None:
        state = find_section(split_sections(memory_text), "Stato corrente")
        if state is not None:
            check_paths(root, "MEMORY.md[stato corrente]", state[1], files, rep)
    check_tree(root, agents_text, rep)
    check_memory(root, memory_text, files, rep)
    report_git_state(root, rep)

    c = rep.counts
    print(f"\nRiepilogo: {c['ERR']} ERR, {c['WARN']} WARN, {c['OK']} OK, {c['INFO']} INFO")
    failed = c["ERR"] > 0 or (args.strict and c["WARN"] > 0)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
