"""Helper for exact-match patches of tracked files.

Written for the agent workflow (AGENTS.md, rule 5): the bash tool mangles backslashes in heredocs and inline Python,
so patch scripts are written with the write tool and import this module instead. Every `old` text must match exactly
once; the line endings of the file are kept as they are.
"""


def edit(path: str, pairs) -> None:
    """Applies a list of (old, new) replacements to `path`, each `old` matching exactly once."""
    with open(path, encoding="utf-8", newline="") as handle:
        data = handle.read()
    for old, new in pairs:
        found = data.count(old)
        if found != 1:
            raise SystemExit(f"{path}: expected exactly one match for: {old[:60]!r} (found {found})")
        data = data.replace(old, new)
    with open(path, "w", encoding="utf-8", newline="") as handle:
        handle.write(data)
