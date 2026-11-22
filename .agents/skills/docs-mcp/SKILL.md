---
name: docs-mcp
description: Consulta la documentazione tecnica di librerie e framework tramite il server MCP docs-mcp-server (search_docs, list_libraries, find_version, fetch_url, scrape_docs, refresh_version). Usala prima di scrivere o modificare codice che usa una libreria esterna.
---

# Docs MCP — consultazione documentazione

## Quando usarla
- Domande su API, parametri, comportamento o errori di una libreria esterna.
- Prima di implementare codice che usa una libreria esterna.
- Verifica della versione di una libreria indicizzata.

Non usarla per il codice interno del progetto né per ricerche generiche sul web (per quelle usa `web_search`).

## Prerequisiti
- Server MCP `docs-mcp-server` attivo e registrato nella configurazione MCP di Pi-Agent (es. `~/.pi/agent/mcp.json`, voce `docs-mcp-server`, tipicamente su `http://127.0.0.1:6280/mcp`).
- I tool si invocano **solo via `codemode`**. Il prefisso deriva dal nome del server nella configurazione: con il nome `docs-mcp-server` è `tools.mcp__docs_mcp_server__*`. Se il server ha un altro nome, adatta il prefisso (verifica con `ALL_TOOLS` in `codemode`).
- Nessuna dipendenza dal progetto che la ospita: per riusarla altrove basta copiare la cartella `.agents/skills/docs-mcp/`.
- Risposta testuale: `res.content[0].text`. Errore: `res.isError === true`.

## Workflow standard
1. **Verifica la libreria** con `list_libraries`. Il catalogo cambia nel tempo e dipende dal server: non fare affidamento su elenchi scritti altrove, interrogalo sempre.
2. **Cerca con termini tecnici** con `search_docs`: nomi di funzioni, classi, opzioni CLI, parametri. Query generiche come `quickstart` possono non dare risultati (es. `sqlite-vec`), mentre `vec0 vector` funziona.
   - Usa `limit` basso (2-3 risultati sono di solito sufficienti).
3. **Leggi la fonte**: ogni risultato riporta l'URL di origine. Se serve la pagina intera, usa `fetch_url({ url })`.
4. **Applica al codice solo ciò che la documentazione conferma.** Se la risposta è incerta o incompleta, dichiaralo esplicitamente.

## Versioni
- `find_version({ library, targetVersion })` elenca le versioni indicizzate compatibili. Sono accettati X-range (`5.x`, `5.2.x`).
- Passa `version` a `search_docs` quando il progetto usa una versione precisa (ricavala dal file di lock/manifest del progetto, es. `uv.lock`, `package-lock.json`).

## Libreria non indicizzata
Se `search_docs` risponde `Library <nome> not found ... Did you mean: <alt>?`:
1. Controlla il nome corretto con `list_libraries` (es. `beautiful-soup`, non `beautifulsoup4`).
2. Se la libreria serve davvero, **chiedi conferma all'utente** (il crawl richiede tempo e risorse), poi indicizza con `scrape_docs`:
   - `library`: nome breve e stabile (es. `fastapi`)
   - `url`: radice della documentazione ufficiale
   - `scope`: `subpages` (consigliato per una guida), `hostname` o `domain`
   - `maxPages` / `maxDepth`: limiti del crawl (default 1000 / 3)
   - `includePatterns` / `excludePatterns`: per escludere changelog, traduzioni o pagine superflue
3. `scrape_docs` è un **job asincrono**: monitora con `list_jobs({ status: "running" })` e `get_job_info({ jobId })`. Per annullare usa `cancel_job({ jobId })`.

## Aggiornamento
- `refresh_version({ library, version? })` riscansiona solo le pagine modificate di una libreria già indicizzata.

## Regole
- **Non usare `remove_docs`** se l'utente non lo richiede esplicitamente.
- **Non copiare la documentazione nel repository** (niente cartelle `docs/` locali con contenuti di terze parti, salvo richiesta esplicita): il contenuto resta nel server MCP.
- **Non annotare nella memoria di progetto** (`MEMORY.md`, se presente) le singole consultazioni: solo decisioni, problemi e stato (vedi le regole del progetto in `AGENTS.md`).

## Snippet `codemode`

Ricerca:
```javascript
const res = await tools.mcp__docs_mcp_server__search_docs({
  library: "uv",
  query: "uv sync frozen locked lockfile",
  limit: 3
});
console.log(res.content[0].text);
```

Catalogo librerie:
```javascript
const libs = await tools.mcp__docs_mcp_server__list_libraries({});
console.log(libs.content[0].text);
```

Stato dei job di indicizzazione:
```javascript
const jobs = await tools.mcp__docs_mcp_server__list_jobs({ status: "running" });
console.log(jobs.content[0].text);
```

Indicizzazione di una nuova libreria (esegui solo dopo conferma dell'utente):
```javascript
const job = await tools.mcp__docs_mcp_server__scrape_docs({
  library: "fastapi",
  url: "https://fastapi.tiangolo.com/",
  scope: "subpages",
  maxPages: 200
});
console.log(job.content[0].text);
```
