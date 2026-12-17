---
name: code-bundler
description: Unisce i sorgenti di src/ in pochi file .txt per gruppo (tui_views.txt, tui_workers.txt, spotify.txt, library.txt, ecc.) dentro tmp/review/, per passarli a un altro modello per una verifica. Usala quando l'utente chiede di preparare il codice per una revisione esterna.
---

# Code Bundler

Prepara il codice di `src/` per una revisione fatta da un altro modello: un file `.txt` per gruppo, ognuno con
i file introdotti da una riga `FILE: src/...` (gli header `.h` prima dei `.c` dello stesso modulo, righe a LF).

## Uso

```bash
python -B .agents/skills/code-bundler/scripts/bundle.py                 # tutti i gruppi -> tmp/review/
python -B .agents/skills/code-bundler/scripts/bundle.py --list          # solo l'elenco, non scrive
python -B .agents/skills/code-bundler/scripts/bundle.py --only tui_views   # un solo gruppo (`--only tui` = tutti i tui_*)
python -B .agents/skills/code-bundler/scripts/bundle.py --max-kb 200    # divide i gruppi piu' grandi in _part1, _part2...
python -B .agents/skills/code-bundler/scripts/bundle.py --out tmp/altro # altra cartella (deve stare sotto tmp/)
```

## Gruppi (prima regola che combacia)

| Gruppo | File |
| :--- | :--- |
| `tui_views` | `tui_views*`, `tui_panels*` (navigazione, cache in RAM e su disco, pannelli) |
| `tui_search` | `tui_search*`, `tui_modal*` (ricerca, campo di testo, dialoghi Add/Delete) |
| `tui_workers` | `tui_web*`, `tui_soloist*` (i due thread) |
| `tui_shell` | gli altri `tui_*` (`tui_app`, `tui_render`, `tui_screen`, `tui_preflight`) |
| `library` | `library_store*`, `web_cache*` (`library.json` e `webcache/`) |
| `spotify` | `spotify_*` |
| `soloist` | `soloist_*` |
| `platform` | `platform*` |
| `other` | tutto il resto (`main`, `endpoint`, `exit_codes`, `uri_parser`, `ws_client`, `crypto_util`, `http_client`) -> `other.txt` |

`--only` accetta un nome di gruppo o un prefisso: `--only tui` equivale a `tui_views tui_search tui_workers tui_shell`.
Per cambiare i gruppi basta modificare la lista `GROUPS` in `scripts/bundle.py`. Ogni file nuovo di `src/` finisce
da solo nel gruppo giusto per prefisso, o in `other`.

## Note

- La cartella di output viene **svuotata e ricreata** a ogni esecuzione e deve stare sotto `tmp/` (git-ignored).
- Sono inclusi solo `.c` e `.h` di `src/`; i test (`tests/`) e `cJSON`/`curl` non fanno parte del bundle.
- Per una revisione utile conviene allegare anche `AGENTS.md` (regole e architettura) al prompt; il bundle non lo copia.
- Dopo l'uso i file di `tmp/review/` si possono cancellare: si rigenerano in pochi secondi.
