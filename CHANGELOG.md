# Changelog

Tutte le modifiche rilevanti di `spotic`. Formato basato su [Keep a Changelog](https://keepachangelog.com/it/1.1.0/);
versioni secondo [Semantic Versioning](https://semver.org/lang/it/). Le note di ogni release si scrivono a mano
**prima** di lanciare la skill `release-packager`, che rifiuta di costruire una versione senza sezione `## [x.y.z]`.

## [0.2.0]

### Aggiunto
- Gestione di Spotify Soloist da parte di `spotic`: `soloist-download`, `soloist-key`, `soloist-start`,
  `soloist-stop`, `soloist-status` e `run` (daemon in primo piano con pulizia garantita).
- `soloist-stop` cerca e termina anche le istanze orfane del Soloist gestito da `spotic` (pid file perso).
- Istruzioni di pairing passo-passo quando Soloist non è ancora loggato.
- Dopo l'avvio `spotic` attende fino a 3 s il ripristino della sessione salvata (`get_auth_state`) prima di dichiarare "not logged in": Soloist apre il WebSocket prima di finire il login, e prima il pairing veniva richiesto a ogni riavvio.
- Opzioni `--spotic-dir`, `--data-dir`, `--timeout`; codice di uscita 4 per build di Soloist scaduta.

## [0.1.0]

### Aggiunto
- Client WebSocket (RFC 6455) verso Soloist in locale: `play [<uri>]`, `stop`, `--help`, `--version`.
- Scoperta dell'endpoint (`--addr`/`--port`, variabili d'ambiente, `ws.addr`/`ws.port`) e codici di uscita 0–3.
