---
name: release-packager
description: Prepara una release di spotic. Aggiorna la versione (CMakeLists.txt, src/main.c, pyproject.toml), compila ed esegue tutti i test sul sistema operativo corrente (Windows, Linux o macOS) e genera lo ZIP di distribuzione tmp/dist/spotic-<versione>-<piattaforma>-<arch>.zip con verifica finale (contenuto, formato del binario, esecuzione di `spotic --version` dallo ZIP estratto) e SHA-256. Un pacchetto per piattaforma, ognuno costruito sulla propria macchina.
---

# Release Packager

Un unico script Python: `.agents/skills/release-packager/scripts/release.py`.

> Usare il Python del venv del progetto (`source py_env.sh activate`, `uv sync`): servono cmake, ninja, pytest e ruff.
> Serve `bash` nel PATH (Git Bash su Windows; `System32\bash.exe` è WSL e viene scartato) e il toolchain C della piattaforma
> (MSVC da `.env` su Windows, GCC/Clang su Linux/macOS), più i submodule `source_app/cJSON/` e `source_app/curl/`.

## Quando usare questa skill
- L'utente chiede di "rilasciare", "portare la versione a X.Y.Z" o di "preparare lo ZIP" per una piattaforma.
- Mai per modifiche di codice: prima si completano e l'utente le committa, poi si rilascia. Git (commit, tag, push) è sempre dell'utente.

## Piattaforme e nome del pacchetto
| Piattaforma | Costruita su | Pacchetto (in `tmp/dist/`) | Contenuto eseguibile |
| :--- | :--- | :--- | :--- |
| `windows` | Windows (MSVC) | `spotic-<ver>-windows-x86_64.zip` | `spotic.exe` (PE) |
| `linux` | Linux (GCC/Clang) | `spotic-<ver>-linux-<x86_64\|aarch64>.zip` | `spotic` (ELF) |
| `macos` | macOS (Clang) | `spotic-<ver>-macos-<arm64\|x86_64>.zip` | `spotic` (Mach-O, thin) |

- **Niente cross-compilazione**: la piattaforma è quella dell'host; `--platform` esiste solo per esplicitarla e dà errore se non coincide. L'architettura è quella della macchina (un Mac Intel e uno Apple Silicon producono due ZIP diversi).
- Ogni ZIP ha una cartella radice `spotic-<ver>-<piattaforma>-<arch>/` con: l'eseguibile (bit di esecuzione nello ZIP su Linux/macOS), `README.md`, `LICENSE`, `CHANGELOG.md`, `LICENSE-cJSON` (avviso MIT di cJSON, linkato nel binario) e `LICENSE-curl` (`source_app/curl/COPYING`: libcurl è linkata staticamente su Windows).
- **Mai** nel pacchetto: il binario di Soloist (licenza proprietaria, `spotic soloist-download` lo scarica a runtime), `.env`, `tmp/`, file di test.

## Flusso consigliato (tre macchine)
1. **Macchina di sviluppo** (qui Windows): scrivere la sezione `## [X.Y.Z]` in `CHANGELOG.md` (a mano: lo script non genera note), poi
   `python .agents/skills/release-packager/scripts/release.py X.Y.Z --notes "..."` → bump + test + ZIP Windows.
2. L'utente committa il bump (`CMakeLists.txt`, `src/main.c`, `pyproject.toml`, `CHANGELOG.md`) e fa push.
3. **Su Linux e su macOS**: `git pull` (con submodule), `source py_env.sh activate`, `uv sync`, poi
   `python .agents/skills/release-packager/scripts/release.py X.Y.Z --package-only` → test + ZIP della piattaforma.
   `--package-only` fallisce se la versione non è già a posto (bump non ancora tirato giù): è voluto, così nessuno ZIP esce da un albero con versioni diverse.
4. L'utente mette il tag `vX.Y.Z` e carica i tre ZIP e i `.sha256` su GitHub Releases.

## Uso

```bash
python .agents/skills/release-packager/scripts/release.py 0.3.0 --dry-run        # anteprima, non scrive nulla
python .agents/skills/release-packager/scripts/release.py 0.3.0 --notes "..."    # procedura completa
python .agents/skills/release-packager/scripts/release.py 0.3.0 --package-only   # versione già a posto (Linux/macOS)
python .agents/skills/release-packager/scripts/release.py 0.3.0 --skip-tests     # solo build Release + suo test + ZIP
python .agents/skills/release-packager/scripts/release.py 0.3.0 --no-build       # solo file di versione e log
```

Versione `MAJOR.MINOR.PATCH` (ogni componente ≤ 65535). Una versione più bassa dell'attuale richiede `--force`.

## Cosa fa lo script (in ordine)
1. **Controlli iniziali**: piattaforma = host; versione valida e non inferiore; `CHANGELOG.md` con `## [X.Y.Z]` (non per `--dry-run`/`--no-build`); submodule cJSON e curl presenti. Si ferma prima di toccare qualsiasi file.
2. **Bump** (idempotente, conserva CRLF/LF, fallisce se un pattern manca): `CMakeLists.txt` (`project(spotic VERSION ...)`), `src/main.c` (`SPOTIC_VERSION`), `pyproject.toml` (solo la versione del progetto). Con `--package-only` non scrive nulla.
3. **Build e test** con `scripts/build.sh`: Debug (su GCC/Clang con ASan/UBSan) → `test_c_units` → `pytest` → `ruff check` e `ruff format --check` (su `tests/` e sullo script stesso); poi **Release da zero** (la cartella `tmp/build-release` viene cancellata) → `test_c_units` → `pytest` sul binario Release. `--skip-tests` salta Debug e ruff. Si ferma al primo errore.
4. **ZIP** `tmp/dist/<nome>.zip` (timestamp da `SOURCE_DATE_EPOCH` se impostata).
5. **Verifica ZIP**: contenuto esatto, integrità, eseguibile identico al build, documenti identici ai file del repository, bit di esecuzione (Unix), intestazione del binario coerente con piattaforma/architettura (PE machine, ELF `e_machine`, Mach-O cputype), poi **estrazione in una cartella temporanea ed esecuzione** di `spotic --version` (deve stampare `spotic <ver>`, quindi verifica anche che CMake e `main.c` siano allineati) e `spotic --help`. Scrive `<zip>.sha256` e ne stampa l'hash.
6. **MEMORY.md** (se esiste: è git-ignored, può mancare su un'altra macchina): voce "Release X.Y.Z (release-packager)" con una riga per piattaforma (hash, commit corto con `+dirty` se l'albero non è pulito, tipo di test). Rilanciare per un'altra piattaforma la aggiorna senza perdere le altre.

## Dopo lo script (compiti dell'agente)
1. `git diff --stat` (sola lettura): devono risultare modificati solo `CMakeLists.txt`, `src/main.c`, `pyproject.toml` (e `CHANGELOG.md` scritto prima).
2. Se la release cambia funzionalità, allineare `README.md`, `AGENTS.md` e `MEMORY.md` con la skill `memory-updater`.
3. Comunicare all'utente percorso e SHA-256 dello ZIP; ricordare i pacchetti ancora da produrre sulle altre piattaforme. Commit, tag e upload sono dell'utente.

## Note e limiti
- **Linux**: il binario si lega alla glibc della macchina di build; per la massima compatibilità costruire su una distribuzione datata (o un container) e non su una rolling. Non c'è linking statico.
- **macOS**: il binario non è firmato né notarizzato; scaricato da browser riceve la quarantena di Gatekeeper. Chi lo estrae da terminale con `unzip` non ne è toccato; altrimenti `xattr -d com.apple.quarantine spotic`. Firma/notarizzazione sono fuori scope.
- **Windows**: CRT statico (nessun redistributable), nessuna firma Authenticode.
- Su Linux/macOS il profilo Debug usa i sanitizer (`SPOTIC_ENABLE_SANITIZERS` di default ON con GCC/Clang): un report di ASan/UBSan blocca la release. Su Windows/MSVC i sanitizer non sono attivi.
- I rami POSIX del codice sono stati verificati solo in compilazione (`scripts/check_posix.sh`): la prima release su Linux/macOS è anche la prima esecuzione reale dei test lì.
- Se un passo fallisce, i file di versione sono già modificati: correggere e rilanciare (idempotente) o `git checkout` dei tre file.
- Per cambiare il contenuto dello ZIP modificare `PACKAGE_DOCS` in `release.py` (usato sia per creare sia per verificare).
- Non usare heredoc con backslash nella shell dell'agente: per modifiche allo script usare `edit`/`write`.
