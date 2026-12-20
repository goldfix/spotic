# Changelog

Tutte le modifiche rilevanti di `spotic`. Formato basato su [Keep a Changelog](https://keepachangelog.com/it/1.1.0/);
versioni secondo [Semantic Versioning](https://semver.org/lang/it/). Le note di ogni release si scrivono a mano
**prima** di lanciare la skill `release-packager`, che rifiuta di costruire una versione senza sezione `## [x.y.z]`.

## [Unreleased]

Iterazione 3: API Web di Spotify e navigazione della libreria. Rinominare questa sezione in `## [x.y.z]`
prima di lanciare la skill `release-packager`.

### Aggiunto
- Login OAuth 2.0 con PKCE (`auth-login`, `auth-status`, `auth-logout`): serve il proprio client id Spotify
  (`--client-id`, `SPOTIC_CLIENT_ID` o prompt, in chiaro; `--stdin` lo legge da stdin) e un redirect URI
  loopback `http://127.0.0.1:8888/callback` (`--redirect-port`, `SPOTIC_OAUTH_PORT`). Le credenziali stanno in
  `<data-dir>/web_auth.json` (scrittura atomica, `0600` su POSIX) e si rinnovano da sole.
- Navigazione in sola lettura della libreria: `albums`, `playlists`, `artists`, `shows` e, per scendere nei
  contenitori, `album-tracks`, `playlist-items`, `artist-albums`, `show-episodes` (id o URI). Tabelle di testo
  con l'URI canonico di ogni riga, pronto per `spotic play`, oppure `--json`; opzioni `--limit`, `--offset`,
  `--after`. La paginazione è sempre costruita da `spotic`: gli URL `next` di Spotify non vengono mai richiesti.
- HTTPS tramite libcurl (nuovo submodule `source_app/curl/`, statico con Schannel su Windows: sempre un solo `spotic.exe`;
  libcurl di sistema su Linux/macOS, opzione CMake `SPOTIC_USE_SYSTEM_CURL`). Solo `api.spotify.com` e
  `accounts.spotify.com`, verifica del certificato, nessun redirect seguito, risposte limitate a 2 MiB.
- Contratto di febbraio 2026: `playlist-items` usa `/v1/playlists/{id}/items`; le playlist non proprie sono marcate
  `[restricted]` e un 403 spiega la restrizione della Development Mode; `artist-albums` accetta al massimo 10.
- Il pacchetto di release include `LICENSE-curl`.

### Aggiunto (Iterazione 3.1: controlli di riproduzione e ricerca)
- Comandi `next`, `prev`, `shuffle on|off` e `repeat off|context|track` verso Soloist (`skip_next`, `skip_prev`,
  `set_shuffle`, `set_repeat_context`, `set_repeat_track`). `repeat` invia i due flag nell'ordine documentato, si
  ferma al primo errore e non ha una modalita' "toggle": `shuffle` e `repeat` richiedono il valore e lo validano
  prima di aprire qualunque connessione. Accettano `--addr`/`--port` come `play` e `stop`.
- Comando `search "<testo>"` (`GET /v1/search`) per tracce, album, artisti, playlist, podcast ed episodi, con
  `--type`, `--limit` (1-10 per tipo, default 5), `--offset` (0-1000) e `--json`. Ogni riga riporta l'URI
  canonico per `spotic play`. La query e' un solo argomento (tra virgolette); su Windows viene letta dalla riga di
  comando wide, quindi i caratteri accentati o non latini arrivano corretti qualunque sia la code page.
- Le playlist algoritmiche ed editoriali di Spotify (This Is..., Radio, Daily Mix) non vengono servite alle app
  nuove e non compaiono nei risultati.

### Aggiunto (Iterazione 3.2: URI artista e radio)
- `play` accetta `spotify:artist:<id>`, `spotify:station:artist:<id>` e `spotify:station:track:<id>` (radio di un
  artista o di un brano, verificate con un Soloist reale). Altri sottotipi `station:*`, `show` e i link web restano
  rifiutati prima di qualunque connessione.
- `spotic_build_station_uri()` in `uri_parser.h`: costruisce l'URI radio da un id Base62 o da un URI coerente
  (per la futura TUI; nessun nuovo comando CLI).

### Aggiunto (Iterazione 4.1: fondamenta della TUI, nessun cambiamento della CLI)
- Eventi live di Soloist (`playback_state`, `track_changed`, `playback_changed`, `position_sync`, `options_changed`,
  `context_changed`, `volume_changed`) uniti in uno stato di riproduzione (titolo, artisti, album, durata, contesto,
  shuffle, repeat, volume) con posizione interpolata; invio di comandi senza attendere la risposta e lettura con
  timeout su una connessione WebSocket persistente.
- Livello thread portabile (Win32/pthread), livello terminale (raw mode, schermo alternato, decoder dei tasti,
  dimensione, uscita sicura) e motore di rendering a doppio buffer con larghezze Unicode (CJK/emoji), box e a-capo
  delle righe. Nessuna nuova dipendenza.

### Aggiunto (Iterazione 4.2: la TUI)
- `spotic` senza comando apre l'interfaccia a schermo intero collegata a Soloist in tempo reale: menu delle sezioni,
  riga "in riproduzione" (`MM:SS | titolo | MM:SS | ▶/⏸ | SHF:ON/OFF | RPT:OFF/CTX/TRK`, timer aggiornato ogni
  secondo), due pannelli (segnaposto fino alla 4.3), footer che si adatta alla larghezza, popup Help scorrevole,
  gestione del ridimensionamento e messaggio "Terminal too small (min 60x16)". Tasti: `Space` play/pause, `←`/`→`
  brano precedente/successivo, `S` shuffle, `T` repeat (off, context, track), `A`/`P`/`C`/`R`/`F` sezioni, `Tab`
  focus, `H`/`F1` Help, `Esc` chiude l'Help (non esce mai), `Q`/`Ctrl+C` esce.
- Controlli prima di aprire lo schermo, con messaggio su stderr e codice di uscita (2 binario mancante o rete, 3 non
  loggato o Soloist non avviabile, 4 build scaduta): binario di Soloist (saltato con `--addr`/`--port`), login Web API
  (il token viene rinnovato se serve), Soloist raggiungibile e abbinato. Soloist viene agganciato (endpoint esplicito o
  daemon gia' attivo: mai fermati da spotic) oppure avviato in modo supervisionato e fermato all'uscita, anche se la
  finestra del terminale viene chiusa. Se Soloist muore durante l'uso la TUI esce con codice 3.
- Un thread dedicato mantiene la connessione WebSocket, riconnette da solo e mostra gli errori di Soloist per qualche
  secondo; `SPOTIC_ASCII=1|0` forza i glifi ASCII o UTF-8 (automatico con `TERM=linux|dumb` o locale POSIX non UTF-8).
- `soloist_supervisor_start/poll/stop` (`soloist_proc.h`) condivisi da `run` e dalla TUI.
- Variabile per i test: `SPOTIC_TUI_PREFLIGHT_ONLY=1` esegue i controlli e esce senza aprire il terminale.

### Aggiunto (Iterazione 4.3: la libreria nella TUI)
- I pannelli della TUI mostrano la libreria dalla Web API senza mai bloccare lo schermo ne' i tasti di riproduzione:
  artisti seguiti (poi album e brani), playlist (poi brani), podcast (poi episodi) e la lista Radio. `Up`/`Down`/`PgUp`/`PgDn`
  spostano il cursore del pannello con il focus (nessuna chiamata e nessuna riproduzione, tranne la pagina successiva
  vicino alla fine), `Enter` apre il livello successivo, riproduce o riprova una lista fallita, `Esc` torna indietro di
  un livello (al livello 1 non fa nulla). Le pagine si caricano da sole scorrendo e finche' il pannello non e' pieno.
- Dal livello 2 il pannello destro inizia con `Play all` (artista, album o playlist, anche prima che la lista sia
  arrivata); nei podcast non c'e' (uno show non e' riproducibile). Le playlist di altri utenti (`items_restricted` o HTTP 403)
  mostrano un messaggio di cortesia e restano riproducibili con `Play all`; un file locale non si riproduce (avviso).
  Colonne: artista/genere (`n/a` se manca), titolo/anno, titolo/durata `MM:SS` (`H:MM:SS` da un'ora), playlist/proprietario con
  `[play only]`, titolo/artista/durata, show con descrizione su 2 righe (3 da 30 righe di terminale), episodio con
  `[played]`/data/durata. Radio: `Enter` avvia `spotify:station:artist:<id>`, resta sulla lista e marca l'artista in
  ascolto nei due pannelli; il titolo diventa `Radio / <artista>`.
- `tui_web.{h,c}`: un unico thread Web API (possiede l'handle libcurl): coda con `request_id`, credenziali caricate e
  azzerate dentro il thread, attesa locale dopo un HTTP 429 (`Retry-After`, al massimo 300 s) e interruzione della
  richiesta in corso all'uscita (`http_client_set_abort_check()`), cosi' `Q` non aspetta una risposta lenta.
- `tui_views.{h,c}`: cache in RAM (32 liste di dettaglio LRU + le 3 radice, TTL 5 minuti controllato solo quando una
  vista viene riaperta, al massimo 2000 elementi per lista) e macchina a stati pura della navigazione; le risposte
  con un `request_id` diverso da quello atteso vengono scartate.
- `tui_panels.{h,c}`: disegno dei pannelli (tabelle allineate senza `|`, intestazione e filetto, stato `Loading...`,
  errore con "Press Enter to retry", elenco vuoto).
- `spotify_config_t::error_info` (opzionale, NULL per la CLI): stato HTTP e `Retry-After` dell'ultima richiesta fallita.

### Aggiunto (Iterazione 4.4: la ricerca nella TUI, chiusura dell'Iterazione 4)
- `F` o `/` apre la casella `Search:` sopra la sezione aperta (la ricerca non e' una sezione: `Esc` la chiude e
  rimette il focus sull'elenco di sinistra). Con la casella attiva ogni tasto stampabile e' testo (anche `Q`, `S`, `T`,
  `H`, `A`, `P`, `C`, `R`, `F`, `/` e `Space`; UTF-8, al massimo 200 byte, mai un carattere spezzato): `Left`, `Right`,
  `Home`, `End`, `Delete`, `Backspace` modificano, `Enter` cerca, `Esc` chiude, `F1` apre l'Help, `Ctrl+C` esce. Il piede
  della finestra cambia di conseguenza.
- I risultati (tracce, artisti, album, playlist, podcast, episodi: cinque per tipo) sono una lista scorrevole divisa in
  sezioni; `Up`/`Down`/`PgUp`/`PgDn` saltano le intestazioni e tengono visibile la riga scelta e la sua intestazione;
  `[ Load more results ]` chiede la pagina successiva di tutti i tipi (fino all'offset 1000). `F` o `/` tornano alla
  casella col testo; `A`/`P`/`C`/`R` chiudono la ricerca e scelgono la sezione; `Space`, `Left`/`Right`, `S`, `T`, `H`, `Q`
  continuano a funzionare.
- `Enter` su un risultato lo apre nel suo posto della libreria e una seconda `Enter` lo riproduce: una traccia o un
  album (livello 3 di Artists, sotto il primo artista dell'album, con il cursore sulla traccia o su `Play all`), un
  artista (livello 2), una playlist, un podcast (livello 2). L'entita' non deve essere nella libreria: la lista di sinistra
  non evidenzia nulla e l'evidenziazione compare da sola se la lista la contiene piu' tardi; `Esc` risale un livello alla
  volta. Per un episodio la ricerca non dice a quale podcast appartiene: `GET /v1/episodes/{id}` (ancora disponibile nel
  contratto di febbraio 2026) lo trova e si apre il podcast con il cursore sull'episodio. Senza gli id necessari
  (brano senza album, album senza artista) `Enter` riproduce direttamente.
- Il cursore sul brano o sull'episodio atteso si posiziona appena la sua lista lo contiene, caricando da sole le pagine
  successive fino a 300 elementi; se l'utente muove il cursore prima, non salta piu'.
- Qualunque tasto (tranne il ridimensionamento) chiude il messaggio nella terza riga dell'intestazione.
- `tui_search.{h,c}` (stato puro: editing UTF-8, lista piatta dei risultati, azione dell'`Enter`) e `tui_search_panel.{h,c}`
  (casella e risultati); nuovo `TUI_WEB_SEARCH` e `TUI_WEB_EPISODE_SHOW` nel worker Web API; `tui_views_open()`.
- `spotify_track_t` e `spotify_album_t` portano `artist_id`/`artist_name` (e la traccia `album_id`), che la ricerca usa per aprire il risultato;
  `spotify_api_get_episode_show()` e `spotify_parse_episode_show_json()`.
- L'Help descrive i tasti della ricerca. `TUI_SECTION_FIND` e il segnaposto "Coming soon." sono spariti.

### Aggiunto (Iterazione 5.1: libreria locale e sincronizzazione manuale)
- `<spotic-dir>/library.json` (schema versione 1, JSON indentato e modificabile a mano): artisti seguiti, playlist e podcast
  dell'utente, indipendenti dall'account Spotify e da `web_auth.json`. Artists, Playlists, Podcasts e Radio mostrano questo
  file e la TUI non fa piu' richieste al Web API all'avvio ne' quando si cambia sezione (le liste radice non scadono piu'); le
  liste di dettaglio (album, tracce, elementi di playlist, episodi) restano in tempo reale con la cache LRU di 32 liste e TTL
  di 5 minuti. Una libreria vuota dice `No items in local library. / Press Y to sync from Spotify.`
- `Y` avvia la sincronizzazione manuale e additiva da qualsiasi sezione o livello (con i risultati della ricerca aperti li chiude;
  nella casella di ricerca e' una lettera; con l'Help aperto non fa nulla). Una finestra modale "Syncing Library" mostra
  `Fetching Artists... (50 loaded)` e poi Playlists e Podcasts, una pagina alla volta; durante la sincronizzazione contano solo `Q`,
  `Ctrl+C` (esce senza scrivere nulla) e il ridimensionamento. All'ultima pagina gli elementi ricevuti si fondono in una copia
  della libreria (nuovi in coda, esistenti aggiornati, mai rimossi o riordinati; un `genres` o un `owner` vuoto non cancella quello
  locale) e solo se qualcosa e' cambiato la copia viene salvata e sostituisce quella in memoria; le liste a schermo si aggiornano
  sul posto (cursori, elemento aperto e ordine A-Z restano). Errore di rete, HTTP 429 (con `Retry-After`), 5xx, JSON malformato,
  memoria o scrittura fallita: la sincronizzazione si ferma con il messaggio e libreria in memoria e su disco restano intatte.
  Il messaggio finale: `Sync complete: +3 artists, +1 playlists, 2 updated`, `library is up to date` oppure, se una lista e' piena
  (2000), `(limit 2000 reached, N not added)`.
- Salvataggio atomico con copia di sicurezza: prima il contenuto attuale va in `library.json.bak` (sostituito a ogni scrittura; se
  non riesce `library.json` non si tocca), poi il nuovo `library.json`. Un file assente e' una libreria vuota e non viene creato
  finche' non c'e' qualcosa da scrivere; senza modifiche non si riscrive nulla.
- Il preflight (`tui_preflight.c`) carica la libreria dopo il controllo del binario Soloist e prima del login Web API e di Soloist:
  un file illeggibile, piu' grande di 4 MiB, non JSON, con `version` diversa da 1, con un `id` che non e' Base62 "nudo" (un URI
  `spotify:...` no), un elemento senza `name`, piu' di 2000 elementi per lista o campi opzionali del tipo sbagliato esce con codice `3`
  e il messaggio `spotic: <file> is corrupted (<motivo>). Fix it or restore <file>.bak before starting.` prima di toccare il
  terminale, senza avviare Soloist ne' modificare file. Un `id` ripetuto nella stessa lista e' un file corrotto (messaggio
  `<lista>[<posizione>]: duplicate id <id>`): va pulito a mano.
- `library_store.{h,c}`: codec puro (`library_store_from_json/to_json`), `load`/`save`, fusione additiva (`merge_*`), `add_*` e
  `remove_*` (per `id`, unico in ogni lista) per l'Iterazione 5.2.
- Una playlist i cui elementi rispondono HTTP `404` (tipico delle playlist di Spotify) e' trattata come `403`: avviso "Track list
  not available for this playlist (Spotify API restriction)." e `Play all` funziona (`restricted_403` diventa `play_only`).
- Tasto `Y` nell'Help e nel piede di pagina (`(Y)Sync`); il piede largo accorcia `(S)hf` e `Rpt(T)`, quello medio non ha piu' `(↑/↓)Nav`.
- `spotic` (TUI) richiede sempre una cartella spotic (`--spotic-dir`, `SPOTIC_HOME` o home): anche con `--addr`/`--port` e'
  li' che vive `library.json`.

### Aggiunto (Iterazione 5.2: modificare la libreria locale)
- `D` (Artists, Playlists, Podcasts) apre il dialogo "Add ..." con i campi `URL:` e `Name:`. L'URL e' solo un link web Spotify
  (`https://open.spotify.com/[intl-xx/]artist|playlist|show/<id>[/][?query][#frammento]`, `spotic_parse_web_url()`): niente URI
  `spotify:`, `http://`, link brevi `spotify.link`; un link di un altro tipo dice in quale sezione va (`That is a playlist URL.
  Switch to Playlists to add it.`). Con il nome vuoto lo chiede a Spotify (`GET /v1/artists|playlists|shows/{id}`, nuovi tipi di
  richiesta `TUI_WEB_GET_*`); se Spotify non lo dice (403/404, tipico delle playlist editoriali) il dialogo chiede il nome e la
  playlist e' salvata play-only. Con il nome digitato non parte nessuna richiesta. Mentre il dialogo e' aperto ogni tasto e' testo
  (solo `Ctrl+C` esce); durante la richiesta agisce solo `Esc`, e una risposta tardiva viene scartata.
- Con i risultati della ricerca a schermo `D` salva subito l'artista, la playlist (sempre come leggibile: la ricerca non sa dire
  se lo e') o il podcast selezionato, senza dialogo ne' richieste; la ricerca resta aperta. Tracce, album ed episodi: avviso.
- `X` (livello 1, o livello 2 col pannello sinistro attivo) chiede conferma e toglie la voce sotto il cursore dalla libreria locale;
  `Y`/`Invio` confermano, `N`/`Esc` annullano. Tutte le liste e i cursori seguono la rimozione (compresi Radio, l'ordine A-Z,
  l'entita' aperta al livello 2: se e' proprio quella si torna al livello 1).
- Ogni scrittura passa da una copia: si salva `library.json` (con `.bak`) e solo dopo cambia lo schermo. Un `id` gia' presente non
  cambia nulla (nemmeno il nome) e non scrive: un messaggio lo dice.
- `tui_modal.{h,c}`: l'editor di testo UTF-8 a una riga (condiviso con la casella di ricerca; corretto lo scorrimento con un
  carattere largo sul bordo destro) e gli stati del dialogo; Help con `D` e `X`.
- `LIBRARY_ADD_*`, `library_store_add_*` e `library_store_remove_*` per `id`.

### Aggiunto (Iterazione 5.6: liste salvate a pagine e controllo del `total`)

- Le liste di dettaglio (album di un artista, tracce di un album, elementi di una playlist, episodi di un podcast) si salvano
  **a ogni pagina**, non solo a lista intera: una playlist lunga lasciata a meta' e gli album di un artista chiusi con `Q` a
  meta' riprendono dalle pagine salvate al riavvio, senza riscaricarle. Il file dice se la lista e' intera (`complete`) o dove
  si e' fermata (`has_next`, `next_offset` e, per gli album, `series`: la serie propria o quella "appare in"); la scadenza di 7
  giorni parte dalla prima pagina. Gli album salvati parziali tengono gli album propri gia' ordinati e le pagine della seconda
  serie in ordine di arrivo.
- Ogni pagina riporta il `total` della lista (`spotify_page_info_t::has_total` dice se Spotify lo ha mandato davvero). Spotify non
  garantisce l'ordine e la stabilita' della paginazione: se una pagina ha un `total` diverso da quello della prima pagina di
  quello scaricamento (o, dopo un riavvio, diverso da quello scritto nel file) la lista e' cambiata, si butta quanto letto e si
  riparte dalla prima pagina con un avviso (`The list changed on Spotify while it was loading...`). Al massimo 2 riavvii
  (`TUI_LIST_MAX_RESTARTS`), poi un errore (`The list kept changing...`) che Esc e Invio ritentano. Per gli album il
  controllo e' **per serie**: la serie propria e quella "appare in" hanno ciascuna il proprio `total`, e se cambia la seconda si
  riparte solo da quella. Rischio residuo dichiarato: un'aggiunta e una rimozione nello stesso scaricamento, ai due lati di un
  confine di pagina, lasciano il `total` com'era e non si vedono.
- Un file di una versione precedente (senza `total` e `complete`) e' sbagliato e la lista si riscarica da zero; il codec rifiuta
  anche una lista "intera" con una pagina successiva, una lista parziale senza elementi e un `next_offset` che non segue gli
  elementi o che esce dal `total` (ripetuti o saltati alla ripresa). Una lista che Spotify ha piu' lunga di quanto `spotic`
  prende (tetto di 2000 elementi, i primi 500 album "appare in" (100 fino al 2026-12-19), una pagina vuota che dice di averne altre) si salva finale ma
  non `complete`.
- Una copia **parziale** non si mostra mai al posto della lista: quando Spotify non risponde (429, rete, errore) il pannello
  d'errore dice perche' e che la copia salvata e' incompleta (`... The saved copy of this list is incomplete.`), e il file resta
  per la prossima volta. Una copia intera, anche scaduta, si mostra come prima.
- `E` sugli album di un artista **non svuota piu' lo schermo**: la vecchia lista resta visibile con `Reloading... N` nell'ultima
  riga e il file non si tocca; la nuova (le due serie insieme, con un solo ordinamento) la sostituisce quando e' intera. Se non
  si riesce a finirla (errore, coda piena, 3 cambi del `total`) un avviso dice perche' (`The list was not reloaded: ...`) e
  resta la vecchia. Le altre liste restano come prima (`Loading...`, il vecchio file resta finche' la nuova non e' intera).
- Revisione del 2026-12-17: quando la nuova lista di album sostituisce la vecchia il cursore della tabella torna in cima e
  l'album aperto nel frattempo si ritrova per id (prima restava l'indice della vecchia lista, che poteva indicare un altro
  album); riaprire lo stesso artista durante il ricaricamento di una copia scaduta non riparte piu' da zero (una lista con
  una richiesta in corso non viene mai sostituita); gli album "appare in" tagliati dal tetto di 2000 rendono la lista non
  `complete`.
- Superata la scelta C del 2026-12-06: gli album non si salvano piu' solo a serie complete, quindi chiudere durante la seconda
  serie non perde piu' la discografia gia' scaricata.

### Aggiunto (2026-12-20: ricerca locale `G`, Iterazione 5.7)

- Il menu in alto a sinistra dice `(F)ind / (G)o To:` (era `(F)ind / Search:`): con la ricerca di Spotify aperta si evidenzia `(F)ind`, con il popup di `G` `(G)o To:`; in entrambi i casi la sezione sotto non e' evidenziata.
- `G` (una lettera e non `Ctrl+F`, che alcuni terminali tengono per la propria ricerca) apre un popup che cerca, mentre si scrive, in tutto cio' che e' salvato su disco: la libreria (`library.json`) e
  tutte le liste di `webcache/` (album di un artista, brani di un album, elementi di una playlist, episodi), di qualunque
  eta'. Nessuna richiesta a Spotify. I risultati sono `[Tipo] Nome — contesto` (Artist, Album, Playlist, Podcast, Track,
  Episode); `Enter` chiude il popup e porta la TUI sull'entita' senza suonare, `Esc` chiude.
- L'indice sta solo in memoria: si costruisce alla prima apertura (la TUI aspetta, "Indexing the saved lists...") e si butta a
  ogni lista salvata o modifica della libreria. Il confronto ignora maiuscole e accenti latini, cerca dentro le parole e
  accetta piu' parole in qualsiasi ordine (nel nome o nel contesto). Prima i nomi che iniziano con la prima parola, poi gli
  altri, per tipo; al massimo 200 risultati mostrati.
- Un brano di un album si apre sotto l'artista a cui l'album e' salvato; se non si trova, `Enter` lo suona e lo dice. Le
  copie scadute si usano senza chiedere nulla a Spotify (`tui_open_target_t::local`). Vale la regola dell'artista unico.
- Nuovi moduli `local_index.*` e `tui_quick.*`,
  `web_cache_visit()` per elencare i file della cache, e il cursore si posiziona anche su un elemento di una playlist.

### Modificato (2026-12-20: piu' file nella cache su disco e piu' album "appare in")

- La cartella `webcache/` tiene fino a 1000 file (prima 300); quando li supera i piu' vecchi vanno via fino a 900 (prima 250).
  La potatura legge tutti i file per leggere `fetched_at`: con molti file grandi puo' durare qualche secondo, ma scatta una
  volta ogni circa 100 liste nuove.

### Modificato (2026-12-17: artisti in ordine alfabetico)

- Gli artisti (Artists e Radio) partono in ordine alfabetico (`Artists (A-Z)`); `A` (gia' in Artists) o `R` (gia' in Radio) torna
  all'ordine della libreria e di nuovo A-Z. Il file `library.json` non cambia ordine. Il Help dice `(again: library order / A-Z)`.

### Aggiunto (Iterazione 5.5: le liste scaricate restano su disco)
- Le quattro liste di dettaglio (album di un artista, tracce di un album, elementi di una playlist, episodi di un
  podcast) sono salvate in `<spotic-dir>/webcache/`, un file JSON per lista (`albums_<id>.json`, `tracks_<id>.json`,
  `items_<id>.json`, `episodes_<id>.json`), accanto a `library.json`. Ogni tipo di lista ha il suo TTL (tabella unica
  in `web_cache_ttl_s()`, per ora 7 giorni per tutti): premendo `Invio` su un artista, un album, una playlist o un
  podcast, una copia piu' giovane del TTL si mostra subito senza chiedere nulla a Spotify; assente o scaduta, la lista
  si scarica e si salva. Si salva a ogni pagina (una playlist lunga lasciata a meta' riprende da dove si era
  fermata); gli album di un artista solo quando le due serie (propri e "appears on") sono complete.
- Se Spotify non risponde (429, rete, errore) e c'e' una copia, anche scaduta, si mostra quella con un messaggio
  (`Showing the copy saved 10 days ago. ...`) al posto del pannello di errore.
- `E` (Cach(E)): riscarica la lista del pannello destro ignorando la copia. La vecchia copia resta su disco finche' la
  nuova non e' completa (un ricaricamento fallito o interrotto non perde nulla). Non fa nulla (solo un messaggio) al
  livello 1, per una playlist non elencabile e mentre la lista si sta ancora caricando; con i risultati della ricerca
  aperti non fa nulla, nella casella di ricerca e' una lettera. Compare nell'Help.
- `web_cache.{h,c}`: codec rigoroso (versione, tipo e id del file devono corrispondere alla lista, id Base62 nudi, testi
  sanificati, URI ricostruiti, al massimo 2000 elementi e 8 MiB), scrittura atomica riservata al proprietario, al
  massimo 300 file (i piu' vecchi per primi, un file rovinato per primo). Un file rovinato, modificato a mano o troppo
  grande e' ignorato e la lista si riscarica: non e' mai un errore.

### Modificato
- La cache in RAM delle liste di dettaglio usa lo stesso TTL del file (7 giorni, non piu' 1 ora); l'eta' di una copia
  letta da disco conta contro il TTL (`tui_dataset_t::aged_ms`).
- Mentre si carica la seconda serie degli album (quelli in cui l'artista compare soltanto, richiesti dopo i propri) il pannello
  dice `Loading appearances... N` invece del solo `Loading...`: la lista dell'artista e' gia' sullo schermo, quindi il testo deve
  dire cosa sta arrivando, e N e' quanti album di quella serie sono gia' stati scaricati. La prima serie resta `Loading albums... N`.
- Un solo artista alla volta scarica gli album. Mentre gli album di un artista sono ancora in arrivo, aprire un altro artista
  (`Invio` sull'elenco o un risultato della ricerca) mostra un avviso che nomina l'artista in corso (`The albums of <nome>
  are still downloading: finish them first.`, o senza nome se il nome dell'artista manca o non ci sta): il secondo non si apre
  e nessuna richiesta parte verso Spotify, nemmeno per
  un artista gia' in memoria o su disco; la ricerca resta aperta. Lo stesso artista si puo' riaprire. Serve a non spingere
  Spotify verso il limite di frequenza.
- Il "Loading..." in fondo a un pannello con pagine ancora in arrivo (`Loading albums... N`, `Loading appearances... N`) occupa
  l'ultima riga del pannello, riservata: prima, con un artista con molti album, la scritta stava dopo l'ultimo album, cioe' fuori
  schermo, e durante la seconda serie non si vedeva.
- Se la seconda serie degli album (quelli in cui l'artista compare soltanto) non si puo' nemmeno richiedere (coda piena)
  si mostrano gli album propri con un messaggio, come per una serie fallita; prima il caso era silenzioso.
- Il TUI aspetta almeno 1,5 secondi tra una richiesta a Spotify e la successiva (pagine di una lista lunga, sync, qualunque
  richiesta; la prima dopo una pausa parte subito, `Q` interrompe l'attesa, le risposte locali dopo un 429 non
  aspettano): il limite di frequenza di Spotify (`Spotify rate limit reached: waiting 280s...`) si raggiungeva aprendo
  pochi artisti con molti album. `SPOTIC_WEB_MIN_GAP_MS` (0-60000) cambia la pausa. Le liste di dettaglio (album,
  tracce, elementi di playlist, episodi) restano in memoria 1 ora invece di 5 minuti. Un 429 continua a mostrare nel
  pannello il motivo e l'attesa (`Retry after Ns`), mentre l'attesa tra le pagine mostra solo `Loading...`.
- La pausa tra due richieste a Spotify passa da 1,5 a 10 secondi (`SPOTIC_WEB_MIN_GAP_MS` resta modificabile, 0-60000,
  predefinito 10000): un artista con molti album compare una pagina da 10 album ogni 10 s.
- Dopo un HTTP 429 il TUI rispetta l'intero `Retry-After` (prima smetteva di aspettare dopo 300 s e riprovava, cosi'
  il messaggio "waiting 114s" non diceva il tempo vero: Spotify aveva chiesto 4 ore e 53 minuti). Il blocco e'
  globale: nessuna richiesta parte verso Spotify finche' non e' scaduto e ogni richiesta riceve subito `waiting 4h 44m
  before the next request`. Il messaggio di Spotify mostra anche il tempo leggibile (`Retry after 17098s (about 4h
  44m).`, anche nella CLI e nel rinnovo del token) quando l'attesa e' di un minuto o piu'.
- Gli album di un artista sono raggruppati per tipologia (Album, Single, Compilation e, in fondo, quelli in cui l'artista compare soltanto: al massimo 500) e ordinati dal piu' recente al piu' vecchio dentro ogni gruppo, con una riga di separazione tra i gruppi. Per poterli ordinare si scaricano **tutte** le pagine prima di mostrare la lista (`Loading albums... N`): due serie di richieste, `include_groups=album,single,compilation` e poi `include_groups=appears_on` (Spotify non manda piu' `album_group`); la seconda arriva in coda, a lista gia' visibile. Se una pagina fallisce, Esc e Invio sull'artista riprendono da quella pagina. La CLI `artist-albums` non cambia.
- Gli album di un artista hanno le colonne `Title | Type | Tracks | Year`: tipologia (`Album`, `Single`, `Compil.`) e numero di tracce (`n/a` se mancano). In un pannello stretto spariscono prima `Tracks` poi `Type` (il titolo ha sempre almeno 10 colonne); `tui_panels_columns()` gestisce fino a 4 colonne, una larghezza 0 e' una colonna nascosta.
- Playlists e Podcasts sono mostrati in ordine alfabetico (maiuscole ASCII ignorate, lettere accentate dopo la `z`, parita' nell'ordine
  del file): `library_store_sort_names()` ordina la libreria in memoria una sola volta, dopo il caricamento del preflight. Una voce
  aggiunta con `D` compare in fondo e una tolta con `X` sparisce: la lista si rimette in ordine al riavvio, e il file viene
  scritto in quell'ordine al primo salvataggio. Gli artisti non cambiano (ordine del file, o A-Z con `A`). Il confronto dei nomi,
  `library_name_cmp()`, e' ora unico e condiviso con l'ordine A-Z degli artisti.
- Un `id` ripetuto nella stessa lista di `library.json` non e' piu' ammesso (file corrotto, uscita 3, da correggere a mano): non
  esiste piu' l'`uid`. L'aggiunta di nuove voci si fa dal programma.
- `spotic` senza argomenti non stampa piu' "missing command": avvia la TUI (senza terminale esce con codice 1 e
  `interactive terminal required for TUI`). `--addr`/`--port` sono ammessi anche con la TUI.
- Il messaggio di `play` per un URI non valido elenca anche `artist` e le forme radio.
- Gli elementi `--json` delle tracce contengono anche `album` (stringa vuota fuori dai risultati di ricerca).
- Il messaggio per `--addr`/`--port` fuori contesto elenca i sei comandi Soloist che li accettano.
- Artists e Radio: `A` (gia' in Artists, livello 1) o `R` (gia' in Radio) alterna l'ordine alfabetico (`Artists (A-Z)`) e
  quello della libreria (all'inizio quello di Spotify, che non ha parametri di ordinamento ne' un ordine documentato). L'ordine e' unico per le due sezioni (la lista e'
  la stessa); il cursore, l'artista aperto e la posizione nel pannello seguono l'artista. Il confronto ignora le maiuscole ASCII; le
  lettere accentate vengono dopo la `z`. Dal livello 2 o 3 di Artists `A` risale al livello 1, come prima.
- La riga Now Playing della TUI mostra `Titolo - Artista` (con piu' artisti: `Titolo - A, B`): serve soprattutto nella Radio,
  dove ogni brano e' di un artista diverso. Se manca la riga e' stretta, si taglia prima l'artista; senza artista resta il solo titolo.

### Corretto
- TUI (revisione 4.3): al livello 3 degli artisti, aprire piu' di 32 album dal pannello sinistro espelleva dalla
  cache proprio la lista degli album sullo schermo, che restava su "Loading..." senza richiesta. `Enter` ora marca
  come usata la lista su cui e' premuto prima di crearne un'altra.
- TUI: `Esc` dal livello 3 riporta il cursore destro sull'album aperto (prima tornava dove era stato lasciato al
  livello 2); con `Play all` selezionato la tabella si mostra dall'inizio (prima, dopo `PgUp`, poteva restare a meta').
- Test: il Soloist finto dei test del worker leggeva i flag di rifiuto prima di attendere il comando e poteva
  rispondere con un valore vecchio (1 esecuzione su 6 in Debug). Ora li rilegge quando il comando e' arrivato.

### Note
- I piani Web API e Soloist sono indipendenti: `play`/`stop` non richiedono il login Web API e i comandi Web API
  non richiedono Soloist; `auth-logout` non tocca le credenziali di Soloist.
- Variabili d'ambiente per i test: `SPOTIC_WEB_API_URL`, `SPOTIC_ACCOUNTS_URL` (solo origini Spotify o loopback).

## [0.2.0]

### Aggiunto
- Gestione di Spotify Soloist da parte di `spotic`: `soloist-download`, `soloist-key`, `soloist-start`,
  `soloist-stop`, `soloist-status` e `run` (daemon in primo piano con pulizia garantita).
- `soloist-stop` cerca e termina anche le istanze orfane del Soloist gestito da `spotic` (pid file perso).
- Istruzioni di pairing passo-passo quando Soloist non è ancora loggato.
- Dopo l'avvio `spotic` attende fino a 3 s il ripristino della sessione salvata (`get_auth_state`) prima di dichiarare "not logged in": Soloist apre il WebSocket prima di finire il login, e prima il pairing veniva richiesto a ogni riavvio.
- Opzioni `--spotic-dir`, `--data-dir`, `--timeout`; codice di uscita 4 per build di Soloist scaduta.

### Corretto
- `soloist-stop` ferma anche il processo helper di Soloist (crash handler) invece di segnalarlo come
  "another process named soloist (path unknown) was left untouched".
- `soloist-download` trova il binario in qualunque cartella di primo livello dell'archivio e rifiuta
  i symlink; `--data-dir ""` è un errore esplicito; un `ws.addr`/`ws.port` con byte NUL è rifiutato.
- Un errore durante la riverifica del login non trasforma più un daemon già pronto in un timeout di avvio.

## [0.1.0]

### Aggiunto
- Client WebSocket (RFC 6455) verso Soloist in locale: `play [<uri>]`, `stop`, `--help`, `--version`.
- Scoperta dell'endpoint (`--addr`/`--port`, variabili d'ambiente, `ws.addr`/`ws.port`) e codici di uscita 0–3.
