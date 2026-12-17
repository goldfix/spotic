"""Dry run: every mutant pattern of every tests/tools/mutate_i*.py must match exactly once (nothing is built)."""

import ast
import glob

for script in sorted(glob.glob("tests/tools/mutate_i*.py")):
    tree = ast.parse(open(script, encoding="utf-8").read())
    consts = {}
    mutants = None
    for node in tree.body:
        if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name):
            name = node.targets[0].id
            if name == "MUTANTS":
                mutants = node.value
            else:
                try:
                    consts[name] = ast.literal_eval(node.value)
                except Exception:
                    pass
    bad = 0
    for i, elt in enumerate(mutants.elts, 1):
        if isinstance(elt, ast.IfExp):  # `(a) if False else (b)`: the mutant is b
            elt = elt.orelse
        first = elt.elts[0]
        path = consts.get(first.id) if isinstance(first, ast.Name) else ast.literal_eval(first)
        old = ast.literal_eval(elt.elts[1])
        text = open(path, encoding="utf-8", newline="").read().replace("\r\n", "\n")
        n = text.count(old)
        if n != 1:
            bad += 1
            print(f"{script} #{i} {path}: found {n} times")
    print(f"{script}: {len(mutants.elts)} mutants, {bad} stale")
