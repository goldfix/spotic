---
name: memory-updater
description: Mantiene allineati AGENTS.md, MEMORY.md e README.md allo stato reale del progetto. Usala dopo modifiche rilevanti al codice, all'architettura o alle skill e, in modo OBBLIGATORIO, PRIMA di comprimere/compattare la sessione dell'agente (checkpoint pre-compattazione), perche' la compressione perde informazioni.
---

# Memory & Documentation Updater

Mantiene `AGENTS.md`, `MEMORY.md` e `README.md` sincronizzati con lo stato reale del progetto.
Obiettivo di fondo: chi arriva **a freddo** (nuova sessione, nessuna memoria di conversazione, oppure solo un riassunto compresso) deve poter ripartire leggendo `AGENTS.md` + `MEMORY.md` + il manifest delle dipendenze del progetto (es. `pyproject.toml`, `package.json`).

## Requisiti e convenzioni attese

La skill non dipende dal progetto che la ospita: per riusarla altrove basta copiare `.agents/skills/memory-updater/`. Lo script usa solo la libreria standard (Python >= 3.11 consigliato); git e' facoltativo. Presuppone queste convenzioni nel progetto:
- `AGENTS.md` e `MEMORY.md` nella root (`README.md` facoltativo).
- `AGENTS.md`: sezioni con titolo contenente **"Stack"** (dipendenze) e **"Struttura"** (albero in un blocco di codice con `├──` / `└──`); tabella delle skill con righe `| **nome-skill** | ... |`.
- `MEMORY.md`: sezioni con titolo contenente **Descrizione**, **Stato corrente**, **Decisioni**, **Roadmap**, **Problemi**, **Log**.

Se una convenzione manca, lo script lo segnala come `WARN`/`ERR` e indica cosa aggiungere.

Configurazione facoltativa **del progetto** (non della skill): `.agents/memory-updater.ignore`, un pattern `fnmatch` per riga (`#` = commento) con i percorsi che i documenti citano ma che non esistono nel repository perche' li crea il programma a runtime (file di configurazione utente, cache, database locali). Senza, ogni citazione genererebbe un `ERR` fisso e i veri errori si perderebbero nel rumore: l'obiettivo e' una base di partenza a **0 ERR**.

## Quando usarla

| Situazione | Modalita' |
|---|---|
| Nuovo componente/modulo, skill aggiunta/rimossa, cambio di architettura o di comandi | Aggiornamento ordinario |
| Bug insidioso risolto, attivita' di roadmap completata | Aggiornamento ordinario |
| **L'utente chiede di comprimere/compattare/riassumere la sessione o la memoria dell'agente** | **Checkpoint pre-compattazione (obbligatorio, prima di compattare)** |
| Fine di una sessione di lavoro rilevante | Checkpoint pre-compattazione |

La compressione e' lossy: tutto cio' che non e' scritto in `AGENTS.md` / `MEMORY.md` puo' andare perso. Il checkpoint va fatto **prima**, non dopo.

## Cosa va dove

| Informazione | Destinazione |
|---|---|
| Regole stabili per l'agente, comandi, struttura, skill, convenzioni, preferenze dell'utente, divieti | `AGENTS.md` |
| Perche' di una scelta (decisioni), roadmap, problemi ricorrenti e soluzioni, cronologia sessioni | `MEMORY.md` |
| Lavoro in corso, prossimi passi, domande aperte, note di ripartenza | `MEMORY.md` → sezione **Stato corrente e ripartenza** |
| Funzionalita', dipendenze, istruzioni d'uso, variabili `.env` visibili all'utente finale | `README.md` |

Regole di scrittura:
- **Date reali** (`date +%F`), mai stimate. Un blocco di log per sessione.
- Roadmap con checkbox `- [ ]` / `- [x]` (non emoji).
- **Niente numeri fragili** (conteggi di file, righe, test, versioni) se non servono: invecchiano subito. Il controllo li cerca in `AGENTS.md` e `README.md`.
- **Documenti leggeri:** chi riparte a freddo legge `AGENTS.md` e `MEMORY.md` per intero, quindi ogni voce superata va condensata o tolta (resta la decisione e il perche', non la cronaca). Lo stato corrente e' una fotografia: se supera qualche decina di righe la cronologia sta nel posto sbagliato (va nel log). Il controllo avvisa oltre soglia (dimensione dei documenti, righe dello stato).
- **Niente segreti** (chiavi, token, contenuto di `.env` / `key.json`).
- Non duplicare: se l'informazione sta gia' in un file, rimanda a quel file.
- Nessuna annotazione in `MEMORY.md` per singole consultazioni della documentazione: solo decisioni, problemi e stato.
- Le sezioni di `MEMORY.md` si cercano **per titolo**, non per numero.
- Le voci del log seguono un solo ordine cronologico (tutte dalla piu' recente o tutte dalla piu' vecchia).
- Una data scritta "a memoria" sbaglia: l'orologio di sistema (`date +%F`) e' l'unica fonte, anche per la data dello stato corrente.
- Nello stato corrente i file **non ancora esistenti** (proposte, cose da creare) si scrivono senza backtick: tra backtick il controllo di coerenza li tratta come percorsi reali e li segnala.

## Aggiornamento ordinario

1. Esamina lo stato: `git status --short`, `git diff`, albero del progetto.
2. `MEMORY.md`: aggiorna roadmap (checkbox), aggiungi decisioni (tabella *Decisioni architetturali*), problemi comuni, e un blocco nel *Log delle sessioni*.
3. `AGENTS.md`: modificalo **solo** se cambiano struttura/albero, comandi, skill, dipendenze documentate, convenzioni o regole per l'agente.
4. `README.md`: modificalo **solo** se il cambiamento riguarda l'utente finale. Per i diagrammi usa la skill `kroki-diagrams`.
5. Esegui il controllo di coerenza (vedi sotto) e correggi gli `ERR`.

## Checkpoint pre-compattazione

Procedura da eseguire per intero, in quest'ordine, quando l'utente chiede di comprimere la sessione.

1. **Raccogli lo stato.**
   - Repository: `git status --short`, `git diff --stat`.
   - Conversazione: obiettivo della sessione, cosa e' stato fatto, cosa e' in corso o a meta', decisioni prese (e perche'), preferenze espresse dall'utente, scoperte e trappole (errori incontrati, comandi che funzionano/non funzionano), domande rimaste aperte, cose promesse e non ancora fatte.
2. **Smista** ogni informazione verso la destinazione corretta (tabella *Cosa va dove*). Preferenze e regole durature → `AGENTS.md`; il resto → `MEMORY.md`.
3. **Aggiorna la sezione "Stato corrente e ripartenza" di `MEMORY.md`.** Si **sovrascrive** a ogni checkpoint (non si accumula: la cronologia sta nel log). Formato:

   ```markdown
   ## N. Stato Corrente e Ripartenza

   > Sovrascritta a ogni checkpoint (skill `memory-updater`). La cronologia sta nel log sessioni.

   - **Aggiornato il:** YYYY-MM-DD
   - **Obiettivo:** cosa si stava cercando di ottenere
   - **Fatto:** esiti verificati della sessione (breve)
   - **In corso:** lavoro a meta', con lo stato esatto
   - **Modifiche non committate:** file toccati (l'utente esegue i commit)
   - **Prossimi passi:** elenco ordinato, azionabile
   - **Decisioni e domande aperte:** cosa attende una risposta o una scelta dell'utente
   - **Note per la ripartenza:** trappole, comandi utili, cose da non rifare
   ```

4. **Aggiungi il blocco di log** della sessione (data reale, obiettivo, modifiche, verifiche) e registra le eventuali nuove decisioni.
5. **Esegui il controllo di coerenza** e correggi tutti gli `ERR`; valuta i `WARN`.
6. **Test a freddo.** Rileggi *solo* `AGENTS.md`, `MEMORY.md` e il manifest delle dipendenze come se non sapessi nulla e rispondi a:
   - Cos'e' il progetto e qual e' il suo stato?
   - Come si installa, si avvia e si testa?
   - Quali skill esistono e quando si usano?
   - Cosa era in corso e quali sono i prossimi passi?
   - Quali preferenze dell'utente e quali divieti valgono?
   - Quali decisioni sono aperte?

   Se una risposta non si ricava dai file, **manca informazione**: aggiungila e ripeti il test.
7. **Riporta all'utente** cosa e' stato salvato, dove, e cosa e' rimasto fuori (se qualcosa non e' stato persistito, dillo). Solo dopo dichiara che la sessione e' **pronta per essere compattata**.

Limite: la skill funziona solo se viene ingaggiata *prima* della compressione. Una compattazione automatica o lanciata direttamente dall'utente senza passare dall'agente non puo' essere intercettata dalla skill.

## Condensare i documenti

Quando l'utente chiede di "svecchiare" o ottimizzare `AGENTS.md` / `MEMORY.md` (il controllo di dimensione e' scattato, o la lettura a freddo e' diventata lenta):

1. **Copia di sicurezza prima di toccare:** una copia di ciascun file in `tmp/` (o dove il progetto tiene i file temporanei), con la data nel nome; `MEMORY.md` e' spesso ignorato da git, quindi senza copia non c'e' ritorno. Si cancella solo quando l'utente ha riletto i documenti nuovi.
2. **Si condensa la cronaca, non le regole.** `MEMORY.md`: il log dal piu' recente, una voce per iterazione o sessione con *perche'*, decisioni dell'utente, scostamenti dalla specifica, lezioni durevoli e limiti noti; gli elenchi di nomi di test, di mutanti, di funzioni e di file toccati escono (stanno nel codice e in `AGENTS.md`); le righe della tabella delle decisioni sullo stesso argomento si accorpano. `AGENTS.md`: la storia per fasi diventa un paragrafo per fase con rimando alle regole; la strategia di test si organizza per area; ogni regola resta, piu' corta.
3. **Non cambiare i numeri** delle regole numerate: commenti nel codice, altri documenti e il log le citano. Prima di fondere o togliere una voce cerca i riferimenti ("regola N") con `grep`.
4. **Nulla di cio' che esiste solo li' si perde in silenzio:** una trappola, una preferenza dell'utente o una decisione aperta si sposta (stato corrente o decisioni), non si cancella.
5. Esegui il controllo di coerenza (percorsi, albero, ordine del log, dimensione) e riporta all'utente le dimensioni prima e dopo e cio' che resta sopra soglia, senza tagliare oltre il ragionevole per rientrarci.

## Controllo di coerenza

```bash
python3 .agents/skills/memory-updater/scripts/check_consistency.py          # esito 1 se ci sono ERR (`python` dove manca `python3`)
python3 .agents/skills/memory-updater/scripts/check_consistency.py --strict # esito 1 anche con WARN
```

Lo script (solo libreria standard) usa come root la cartella che contiene la skill, da qualunque directory sia lanciato; `--root` la sostituisce. Verifica:
- fence markdown bilanciati in `README.md`, `MEMORY.md`, `AGENTS.md` e negli `SKILL.md`;
- skill: frontmatter valido, `name` uguale alla cartella, tabella skill di `AGENTS.md` uguale alle cartelle reali;
- dipendenze (solo se esiste `pyproject.toml`, altrimenti saltato): nessun duplicato, `AGENTS.md` non cita dipendenze inesistenti;
- percorsi citati in `AGENTS.md` e nella sezione di stato corrente esistenti sul disco, anche se ignorati da git (`tmp/`, ...); le frasi con "non", "rimosso", "eliminato"... sono ignorate (parlano di cose che non devono esistere), come gli elenchi di alternative senza estensione (`start/poll/stop`, `n/a`) e i percorsi di `.agents/memory-updater.ignore`;
- albero directory di `AGENTS.md` coerente con il disco;
- `MEMORY.md`: sezioni obbligatorie, sezione di stato corrente completa e non oltre soglia di righe, data del checkpoint non nel futuro, non anteriore al log e non anteriore alle modifiche ai file del progetto (con git: commit successivi alla data piu' file non committati con mtime recente; senza git: solo mtime), log senza date future e in ordine, roadmap con checkbox;
- segreti nei documenti (chiavi private, token GitHub/AWS/Slack/`sk-`, assegnazioni `token=<valore lungo>`): solo file, riga e tipo, il valore non viene mai stampato;
- dimensione di `AGENTS.md` e `MEMORY.md` (lettura a freddo) e numeri fragili;
- riepilogo informativo delle modifiche git non committate, da riportare in *Modifiche non committate*; la veridicita' di quell'etichetta e' un `WARN` (working tree pulito ma lo stato elenca file, "nessuna" con modifiche in corso, nessun file modificato citato).

Gli `ERR` vanno corretti (un percorso legittimamente assente va nel file `.ignore`, non lasciato come errore); i `WARN` vanno valutati caso per caso.

Limiti noti: le dipendenze si controllano solo con `pyproject.toml`; il controllo dei percorsi e' sintattico (un nome inventato ma plausibile con un'estensione nota viene visto, un identificatore senza estensione no); l'albero di `AGENTS.md` si confronta con il disco solo per le voci elencate e per il primo livello, non per i file mancanti nelle sottocartelle. Lo script non sostituisce il test a freddo: controlla la coerenza formale, non la completezza.
