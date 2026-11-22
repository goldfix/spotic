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
- **Niente numeri fragili** (conteggi di file, righe, versioni) se non servono: invecchiano subito.
- **Niente segreti** (chiavi, token, contenuto di `.env` / `key.json`).
- Non duplicare: se l'informazione sta gia' in un file, rimanda a quel file.
- Nessuna annotazione in `MEMORY.md` per singole consultazioni della documentazione: solo decisioni, problemi e stato.
- Le sezioni di `MEMORY.md` si cercano **per titolo**, non per numero.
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

## Controllo di coerenza

```bash
python3 .agents/skills/memory-updater/scripts/check_consistency.py          # esito 1 se ci sono ERR
python3 .agents/skills/memory-updater/scripts/check_consistency.py --strict # esito 1 anche con WARN
```

Lo script (solo libreria standard, parametro `--root` per altri progetti) verifica:
- fence markdown bilanciati in `README.md`, `MEMORY.md`, `AGENTS.md` e negli `SKILL.md`;
- skill: frontmatter valido, `name` uguale alla cartella, tabella skill di `AGENTS.md` uguale alle cartelle reali;
- dipendenze (solo se esiste `pyproject.toml`, altrimenti saltato): nessun duplicato, `AGENTS.md` non cita dipendenze inesistenti;
- percorsi citati in `AGENTS.md` e nella sezione di stato corrente esistenti sul disco (le frasi con "non", "rimosso", "eliminato"... sono ignorate, perche' parlano di cose che non devono esistere);
- albero directory di `AGENTS.md` coerente con il disco;
- `MEMORY.md`: sezioni obbligatorie, sezione di stato corrente completa, data del checkpoint non anteriore alle modifiche ai file del progetto (euristica su mtime: dopo un clone fresco puo' dare falsi `WARN`), niente date future nel log, roadmap con checkbox;
- riepilogo informativo delle modifiche git non committate, da riportare in *Modifiche non committate*.

Gli `ERR` vanno corretti; i `WARN` vanno valutati caso per caso. Lo script non sostituisce il test a freddo: controlla la coerenza formale, non la completezza.
