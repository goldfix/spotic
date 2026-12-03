---
name: code-bundler
description: Unisce i sorgenti di src/ in pochi file .txt per tipologia (tui_* -> tui.txt, spotify_* -> spotify.txt, ecc.) dentro tmp/review/, per passarli a un altro modello per una verifica. Usala quando l'utente chiede di preparare il codice per una revisione esterna.
---

# Code Bundler

Prepara il codice di `src/` per una revisione fatta da un altro modello: un file `.txt` per gruppo, ognuno con
i file introdotti da una riga `FILE: src/...` (gli header `.h` prima dei `.c` dello stesso modulo, righe a LF).

## Uso

```bash
python -B .agents/skills/code-bundler/scripts/bundle.py                 # tutti i gruppi -> tmp/review/
python -B .agents/skills/code-bundler/scripts/bundle.py --list          # solo l'elenco, non scrive
python -B .agents/skills/code-bundler/scripts/bundle.py --only tui      # un solo gruppo
python -B .agents/skills/code-bundler/scripts/bundle.py --max-kb 200    # divide i gruppi piu' grandi in _part1, _part2...
python -B .agents/skills/code-bundler/scripts/bundle.py --out tmp/altro # altra cartella (deve stare sotto tmp/)
```

## Gruppi (prima regola che combacia)

| Gruppo | File |
| :--- | :--- |
| `tui` | `tui_*` |
| `spotify` | `spotify_*` |
| `soloist` | `soloist_*` |
| `platform` | `platform*` |
| `core` | tutto il resto (`main`, `endpoint`, `exit_codes`, `uri_parser`, `ws_client`, `crypto_util`, `http_client`): **copiati uno a uno** con il loro nome, non uniti (`--merge-core` li unisce in `core.txt`) |

Per cambiare i gruppi basta modificare la lista `GROUPS` in `scripts/bundle.py`. Ogni file nuovo di `src/` finisce
da solo nel gruppo giusto per prefisso, o in `core`.

## Note

- La cartella di output viene **svuotata e ricreata** a ogni esecuzione e deve stare sotto `tmp/` (git-ignored).
- Sono inclusi solo `.c` e `.h` di `src/`; i test (`tests/`) e `cJSON`/`curl` non fanno parte del bundle.
- Per una revisione utile conviene allegare anche `AGENTS.md` (regole e architettura) al prompt; il bundle non lo copia.
- Dopo l'uso i file di `tmp/review/` si possono cancellare: si rigenerano in pochi secondi.
