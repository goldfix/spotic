"""Offline mock of the Spotify Accounts service and Web API (Python standard library only).

``MockWebApi`` serves ``POST /api/token`` (authorization-code + PKCE exchange and refresh) and the
read-only library endpoints of the February 2026 Web API contract on ``127.0.0.1:<ephemeral>``. It is
wired into ``spotic`` with ``SPOTIC_ACCOUNTS_URL`` / ``SPOTIC_WEB_API_URL``.

Wire-level and API behaviours are selected with *quirks* (see the ``QUIRK_*`` constants), so every
protocol rule implemented in ``spotic`` can be tested on its accepted *and* its rejected side:

* ``expired_token_once``     first API call answers 401, the refreshed token then works
* ``refresh_no_rotate``      the refresh answer omits ``refresh_token``
* ``refresh_revoked``        API answers 401 and the refresh is rejected with ``invalid_grant``
* ``rate_limited_429``       API answers 429 with ``Retry-After: 17``
* ``rate_limited_long``     API answers 429 with ``Retry-After: 17098`` (about 4 h 44 m)
* ``playlist_forbidden_403`` ``GET /v1/playlists/{id}/items`` answers 403
* ``broken_next_url``        ``/v1/me/playlists`` ``next`` points to the removed users endpoint
* ``playlist_null_and_mixed`` playlist items hold a null item, a track and an episode
* ``redirect_302``           API answers 302 towards ``/leak`` (which must never be requested)
* ``oversized_body``         API streams a body larger than 2 MiB
* ``malformed_json``         API answers 200 with broken JSON
* ``hostile_ansi_names``     names carry terminal escape sequences
* ``hang``                   API never answers within the client's timeout
* ``server_error_500``       API answers 500
* ``empty``                  every list is empty
* ``always_401``             the API rejects every token, even a freshly refreshed one
* ``search_nulls``          ``/v1/search``: the first entry of every result list is ``null``
* ``search_omits_sections`` ``/v1/search``: the ``shows`` and ``episodes`` sections are left out
* ``episode_without_show``  ``/v1/episodes/{id}``: the episode has no ``show`` object
* ``playlist_hidden_404``   ``GET /v1/playlists/{id}`` and its ``/items`` answer 404 (an editorial playlist)
* ``playlist_hidden_403``   ``GET /v1/playlists/{id}`` and its ``/items`` answer 403
"""

from __future__ import annotations

import base64
import hashlib
import http.server
import json
import threading
import time
from dataclasses import dataclass, field
from typing import Any
from urllib.parse import parse_qs, urlsplit

QUIRK_NONE = "none"
QUIRK_EXPIRED_TOKEN_ONCE = "expired_token_once"  # noqa: S105 - quirk name, not a secret
QUIRK_REFRESH_NO_ROTATE = "refresh_no_rotate"
QUIRK_REFRESH_REVOKED = "refresh_revoked"
QUIRK_RATE_LIMITED = "rate_limited_429"
QUIRK_RATE_LIMITED_LONG = "rate_limited_long"
QUIRK_PLAYLIST_FORBIDDEN = "playlist_forbidden_403"
QUIRK_PLAYLIST_NOT_FOUND = "playlist_not_found_404"
QUIRK_BROKEN_NEXT_URL = "broken_next_url"
QUIRK_PLAYLIST_NULL_AND_MIXED = "playlist_null_and_mixed"
QUIRK_REDIRECT_302 = "redirect_302"
QUIRK_OVERSIZED_BODY = "oversized_body"
QUIRK_MALFORMED_JSON = "malformed_json"
QUIRK_HOSTILE_ANSI_NAMES = "hostile_ansi_names"
QUIRK_HANG = "hang"
QUIRK_SERVER_ERROR = "server_error_500"
QUIRK_EMPTY = "empty"
QUIRK_ALWAYS_401 = "always_401"
QUIRK_SEARCH_NULLS = "search_nulls"
QUIRK_SEARCH_OMITS_SECTIONS = "search_omits_sections"
QUIRK_EPISODE_WITHOUT_SHOW = "episode_without_show"
QUIRK_PLAYLIST_HIDDEN_404 = "playlist_hidden_404"
QUIRK_PLAYLIST_HIDDEN_403 = "playlist_hidden_403"

HOSTILE_NAME = "\x1b[31mRED\x07"
AUTH_CODE = "AUTHCODE-123"
INITIAL_ACCESS_TOKEN = "AT-0"  # noqa: S105 - fake token for the mock
INITIAL_REFRESH_TOKEN = "RT-0"  # noqa: S105 - fake token for the mock
RETRY_AFTER_SECONDS = 17
RETRY_AFTER_LONG_SECONDS = 17098
GRANTED_SCOPES = "user-library-read playlist-read-private playlist-read-collaborative user-follow-read user-read-playback-position"
ALBUM_TOTAL = 48
PLAYLIST_TOTAL = 12
ARTIST_TOTAL = 15
SHOW_TOTAL = 5
ALBUM_TRACK_TOTAL = 13
PLAYLIST_ITEM_TOTAL = 7
ARTIST_ALBUM_TOTAL = 15
APPEARS_ON_TOTAL = 3  # albums of other artists an artist appears on (include_groups=appears_on)
EPISODE_TOTAL = 30
HANG_SECONDS = 4.0
OVERSIZED_BYTES = 3 * 1024 * 1024
ID_LENGTH = 22
# Results per type of a search (February 2026: at most 10 per page, default 5, offset up to 1000).
SEARCH_TOTALS = {"track": 37, "album": 12, "artist": 4, "playlist": 9, "show": 3, "episode": 25}
SEARCH_KEYS = {"track": "tracks", "album": "albums", "artist": "artists", "playlist": "playlists", "show": "shows", "episode": "episodes"}
SEARCH_MAX_LIMIT = 10
SEARCH_MAX_OFFSET = 1000

PREFIXES = {
    "album": "Al",
    "playlist": "Pl",
    "artist": "Ar",
    "show": "Sh",
    "track": "Tr",
    "episode": "Ep",
}


def make_id(kind: str, index: int) -> str:
    """Deterministic 22-character Base62 identifier: ``Al000000000000000000007``."""
    prefix = PREFIXES[kind]
    return f"{prefix}{index:0{ID_LENGTH - len(prefix)}d}"


def make_uri(kind: str, index: int) -> str:
    return f"spotify:{kind}:{make_id(kind, index)}"


def pkce_challenge(verifier: str) -> str:
    """RFC 7636 S256 challenge of ``verifier``."""
    digest = hashlib.sha256(verifier.encode("ascii")).digest()
    return base64.urlsafe_b64encode(digest).rstrip(b"=").decode("ascii")


@dataclass
class RecordedRequest:
    method: str
    path: str
    query: dict[str, list[str]]
    headers: dict[str, str]
    body: str
    at: float = 0.0  # time.monotonic() when the request arrived


@dataclass
class MockWebApi:
    """Mock server state. Use as ``with MockWebApi(quirk=...) as api:``."""

    quirk: str = QUIRK_NONE
    expected_challenge: str | None = None
    expected_client_id: str | None = None
    expected_redirect_uri: str | None = None
    requests: list[RecordedRequest] = field(default_factory=list)
    access_token: str = INITIAL_ACCESS_TOKEN
    refresh_token: str = INITIAL_REFRESH_TOKEN
    issued: int = 0
    artist_total: int = ARTIST_TOTAL  # followed artists, playlists and saved shows the library routes serve
    playlist_total: int = PLAYLIST_TOTAL
    show_total: int = SHOW_TOTAL
    appears_total: int = APPEARS_ON_TOTAL
    artist_album_total: int = ARTIST_ALBUM_TOTAL  # the artist's own albums (include_groups=album,single,compilation)
    artist_album_total_later: int | None = None  # when set, every answer after the first one reports this total instead
    name_suffix: str = ""  # appended to every name served: a "renamed on Spotify" switch for the sync tests
    delay_s: float = 0.0  # pause before every API answer (lets a test look at the sync box)
    _api_calls: int = 0
    _own_album_calls: int = 0
    _server: http.server.ThreadingHTTPServer | None = None
    _thread: threading.Thread | None = None
    _lock: threading.Lock = field(default_factory=threading.Lock)

    # ------------------------------------------------------------- lifecycle

    @property
    def base_url(self) -> str:
        assert self._server is not None
        return f"http://127.0.0.1:{self._server.server_address[1]}"

    def __enter__(self) -> MockWebApi:
        mock = self

        class Handler(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, format: str, *args: Any) -> None:  # noqa: A002
                return

            def do_GET(self) -> None:
                mock.handle(self, "GET")

            def do_POST(self) -> None:
                mock.handle(self, "POST")

        self._server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self._server.daemon_threads = True
        self._thread = threading.Thread(target=self._server.serve_forever, daemon=True)
        self._thread.start()
        return self

    def __exit__(self, *exc: object) -> None:
        assert self._server is not None
        self._server.shutdown()
        self._server.server_close()

    # ------------------------------------------------------------- inspection

    def api_requests(self) -> list[RecordedRequest]:
        """Requests to ``/v1/...`` (not the token endpoint)."""
        return [r for r in self.requests if r.path.startswith("/v1/")]

    def token_requests(self) -> list[RecordedRequest]:
        return [r for r in self.requests if r.path == "/api/token"]

    def requests_to(self, path: str) -> list[RecordedRequest]:
        return [r for r in self.requests if r.path == path]

    # --------------------------------------------------------------- dispatch

    def handle(self, handler: http.server.BaseHTTPRequestHandler, method: str) -> None:
        split = urlsplit(handler.path)
        length = int(handler.headers.get("Content-Length") or 0)
        body = handler.rfile.read(length).decode("utf-8", errors="replace") if length else ""
        headers = {key.lower(): value for key, value in handler.headers.items()}
        with self._lock:
            self.requests.append(RecordedRequest(method, split.path, parse_qs(split.query), headers, body, time.monotonic()))
        try:
            if split.path == "/api/token" and method == "POST":
                self._token(handler, body)
            elif split.path.startswith("/v1/") and method == "GET":
                self._api(handler, split.path, parse_qs(split.query), headers)
            else:
                self._json(handler, 404, {"error": {"status": 404, "message": "no such route"}})
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            pass  # the client gave up (oversized body, timeout): expected in those tests

    # ------------------------------------------------------------------ token

    def _token(self, handler: http.server.BaseHTTPRequestHandler, body: str) -> None:
        form = {key: values[0] for key, values in parse_qs(body, keep_blank_values=True).items()}
        grant = form.get("grant_type")
        if grant == "authorization_code":
            problem = self._check_code_exchange(form)
            if problem:
                self._json(handler, 400, {"error": "invalid_grant", "error_description": problem})
                return
            self._issue(handler, rotate=True)
        elif grant == "refresh_token":
            if self.quirk == QUIRK_REFRESH_REVOKED or form.get("refresh_token") != self.refresh_token:
                self._json(handler, 400, {"error": "invalid_grant", "error_description": "Refresh token revoked"})
                return
            self._issue(handler, rotate=self.quirk != QUIRK_REFRESH_NO_ROTATE)
        else:
            self._json(handler, 400, {"error": "unsupported_grant_type"})

    def _check_code_exchange(self, form: dict[str, str]) -> str:
        if form.get("code") != AUTH_CODE:
            return "Invalid authorization code"
        if self.expected_client_id is not None and form.get("client_id") != self.expected_client_id:
            return "Invalid client"
        if self.expected_redirect_uri is not None and form.get("redirect_uri") != self.expected_redirect_uri:
            return "Invalid redirect URI"
        verifier = form.get("code_verifier", "")
        if not 43 <= len(verifier) <= 128:
            return "code_verifier has an invalid length"
        if self.expected_challenge is not None and pkce_challenge(verifier) != self.expected_challenge:
            return "code_verifier does not match the code_challenge"
        return ""

    def _issue(self, handler: http.server.BaseHTTPRequestHandler, *, rotate: bool) -> None:
        with self._lock:
            self.issued += 1
            self.access_token = f"AT-{self.issued}"
            payload: dict[str, Any] = {
                "access_token": self.access_token,
                "token_type": "Bearer",
                "expires_in": 3600,
                "scope": GRANTED_SCOPES,
            }
            if rotate:
                self.refresh_token = f"RT-{self.issued}"
                payload["refresh_token"] = self.refresh_token
        self._json(handler, 200, payload)

    # -------------------------------------------------------------------- API

    def _api(
        self,
        handler: http.server.BaseHTTPRequestHandler,
        path: str,
        query: dict[str, list[str]],
        headers: dict[str, str],
    ) -> None:
        quirk = self.quirk
        if self.delay_s > 0.0:
            time.sleep(self.delay_s)
        if quirk == QUIRK_HANG:
            time.sleep(HANG_SECONDS)
        if quirk == QUIRK_REDIRECT_302:
            handler.send_response(302)
            handler.send_header("Location", f"{self.base_url}/leak")
            handler.send_header("Content-Length", "0")
            handler.end_headers()
            return
        with self._lock:
            self._api_calls += 1
            first_call = self._api_calls == 1
        if quirk in (QUIRK_EXPIRED_TOKEN_ONCE,) and first_call:
            self._json(handler, 401, {"error": {"status": 401, "message": "The access token expired"}})
            return
        if quirk in (QUIRK_REFRESH_REVOKED, QUIRK_ALWAYS_401) or headers.get("authorization") != f"Bearer {self.access_token}":
            self._json(handler, 401, {"error": {"status": 401, "message": "Invalid access token"}})
            return
        if quirk == QUIRK_RATE_LIMITED:
            self._json(
                handler,
                429,
                {"error": {"status": 429, "message": "API rate limit exceeded"}},
                {"Retry-After": str(RETRY_AFTER_SECONDS)},
            )
            return
        if quirk == QUIRK_RATE_LIMITED_LONG:
            self._json(
                handler,
                429,
                {"error": {"status": 429, "message": "API rate limit exceeded"}},
                {"Retry-After": str(RETRY_AFTER_LONG_SECONDS)},
            )
            return
        if quirk == QUIRK_SERVER_ERROR:
            self._json(handler, 500, {"error": {"status": 500, "message": "Server error"}})
            return
        if quirk == QUIRK_MALFORMED_JSON:
            self._raw(handler, 200, b"{broken")
            return
        if quirk == QUIRK_OVERSIZED_BODY:
            self._oversized(handler)
            return
        payload = self._route(path, query)
        if payload is None:
            self._json(handler, 404, {"error": {"status": 404, "message": "Resource not found"}})
        elif isinstance(payload, tuple):
            status, body = payload
            self._json(handler, status, body)
        else:
            self._json(handler, 200, payload)

    def _oversized(self, handler: http.server.BaseHTTPRequestHandler) -> None:
        handler.send_response(200)
        handler.send_header("Content-Type", "application/json")
        handler.send_header("Content-Length", str(OVERSIZED_BYTES + 16))
        handler.end_headers()
        chunk = b"x" * 65536
        sent = 0
        handler.wfile.write(b'{"pad":"')
        while sent < OVERSIZED_BYTES:
            handler.wfile.write(chunk)
            sent += len(chunk)

    # ----------------------------------------------------------------- routes

    def _route(self, path: str, query: dict[str, list[str]]) -> dict[str, Any] | tuple[int, dict[str, Any]] | None:
        limit = int(query.get("limit", ["20"])[0])
        offset = int(query.get("offset", ["0"])[0])
        parts = [part for part in path.split("/") if part][1:]
        if parts == ["search"]:
            return self._search(query)
        if parts == ["me", "albums"]:
            return self._page("me/albums", ALBUM_TOTAL, limit, offset, self._saved_album)
        if parts == ["me", "playlists"]:
            return self._playlists(limit, offset)
        if parts == ["me", "shows"]:
            return self._page("me/shows", self.show_total, limit, offset, self._saved_show)
        if parts == ["me", "following"]:
            return self._following(limit, query.get("after", [None])[0])
        if len(parts) == 3 and parts[0] == "albums" and parts[2] == "tracks":
            return self._page(f"albums/{parts[1]}/tracks", ALBUM_TRACK_TOTAL, limit, offset, self._track)
        if len(parts) == 3 and parts[0] == "playlists" and parts[2] == "items":
            return self._playlist_items(parts[1], limit, offset)
        if len(parts) == 3 and parts[0] == "artists" and parts[2] == "albums":
            if limit > 10:
                return 400, {"error": {"status": 400, "message": "Invalid limit"}}
            groups = query.get("include_groups", [None])[0]
            if groups is not None and not set(groups.split(",")) <= {"album", "single", "appears_on", "compilation"}:
                return 400, {"error": {"status": 400, "message": "Invalid include_groups"}}  # only the documented groups
            if groups == "appears_on":
                return self._page(f"artists/{parts[1]}/albums", self.appears_total, limit, offset, self._appears_album)
            make = self._album if groups is None else self._artist_album
            return self._page(f"artists/{parts[1]}/albums", self._own_albums_total(), limit, offset, make)
        if len(parts) == 3 and parts[0] == "shows" and parts[2] == "episodes":
            return self._page(f"shows/{parts[1]}/episodes", EPISODE_TOTAL, limit, offset, self._episode)
        if len(parts) == 2 and parts[0] == "episodes":
            return self._episode_with_show(parts[1])
        if len(parts) == 2 and parts[0] in ("artists", "playlists", "shows"):
            return self._entity(parts[0], parts[1])
        return None

    def _entity(self, collection: str, entity_id: str) -> dict[str, Any] | tuple[int, dict[str, Any]]:
        """``GET /v1/artists|playlists|shows/{id}``: one entity, named like the list items when the id is one of ours."""
        if collection == "playlists" and self.quirk == QUIRK_PLAYLIST_HIDDEN_404:
            return 404, {"error": {"status": 404, "message": "Not found"}}
        if collection == "playlists" and self.quirk == QUIRK_PLAYLIST_HIDDEN_403:
            return 403, {"error": {"status": 403, "message": "Forbidden"}}
        kind = {"artists": "artist", "playlists": "playlist", "shows": "show"}[collection]
        label = kind.capitalize()
        prefix = PREFIXES[kind]
        index = int(entity_id[len(prefix) :]) if entity_id.startswith(prefix) and entity_id[len(prefix) :].isdigit() else None
        name = self._name(label, index) if index is not None else f"Looked up {kind} {entity_id[:6]}"
        body: dict[str, Any] = {"id": entity_id, "uri": f"spotify:{kind}:{entity_id}", "name": name}
        if kind == "artist":
            body["genres"] = ["indie rock", "indie folk"]
        elif kind == "playlist":
            body["public"] = False
            body["collaborative"] = False
            if index is not None and index % 3 == 2:  # not owned: no `items` object
                body["owner"] = {"id": "spotify", "display_name": "Spotify"}
            else:
                body["owner"] = {"id": "me", "display_name": "Me"}
                body["items"] = {"total": 5 + (index or 0)}
        else:
            body["description"] = f"Description of show {index if index is not None else entity_id[:6]}"
            body["total_episodes"] = 10 + (index or 0)
        return body

    def _episode_with_show(self, episode_id: str) -> dict[str, Any]:
        """``GET /v1/episodes/{id}``: the episode asked for, with the show it belongs to (always show 1)."""
        body: dict[str, Any] = {
            "id": episode_id,
            "uri": f"spotify:episode:{episode_id}",
            "name": self._name("Episode", 0),
            "release_date": "2026-04-01",
            "duration_ms": 1800000,
        }
        if self.quirk != QUIRK_EPISODE_WITHOUT_SHOW:
            body["show"] = {"id": make_id("show", 1), "uri": make_uri("show", 1), "name": self._name("Show", 1), "total_episodes": 11}
        return body

    def _search(self, query: dict[str, list[str]]) -> tuple[int, dict[str, Any]] | dict[str, Any]:
        """``GET /v1/search``: one paging object per requested type, with the 2026 limits enforced."""
        kinds = query.get("type", [""])[0].split(",")
        text = query.get("q", [""])[0]
        try:
            limit = int(query.get("limit", ["5"])[0])
            offset = int(query.get("offset", ["0"])[0])
        except ValueError:
            return 400, {"error": {"status": 400, "message": "Invalid limit or offset"}}
        if not text:
            return 400, {"error": {"status": 400, "message": "No search query"}}
        if not kinds or any(kind not in SEARCH_TOTALS for kind in kinds):
            return 400, {"error": {"status": 400, "message": "Invalid type"}}
        if not 0 <= limit <= SEARCH_MAX_LIMIT or not 0 <= offset <= SEARCH_MAX_OFFSET:
            return 400, {"error": {"status": 400, "message": "Invalid limit"}}
        result: dict[str, Any] = {}
        for kind in kinds:
            if self.quirk == QUIRK_SEARCH_OMITS_SECTIONS and kind in ("show", "episode"):
                continue
            result[SEARCH_KEYS[kind]] = self._search_page(kind, text, limit, offset)
        return result

    def _search_page(self, kind: str, text: str, limit: int, offset: int) -> dict[str, Any]:
        total = 0 if self.quirk == QUIRK_EMPTY else SEARCH_TOTALS[kind]
        end = min(offset + limit, total)
        items: list[Any] = [self._search_item(kind, index) for index in range(offset, end)]
        if self.quirk == QUIRK_SEARCH_NULLS and items:
            items[0] = None
        next_url = f"{self.base_url}/v1/search?q={text}&offset={end}&limit={limit}" if end < total else None
        return {"href": "x", "limit": limit, "offset": offset, "total": total, "next": next_url, "previous": None, "items": items}

    def _search_item(self, kind: str, index: int) -> dict[str, Any]:
        if kind == "track":
            album = {"id": make_id("album", index % 4), "name": self._name("Album", index % 4)}
            return self._track(index) | {"type": "track", "album": album}
        if kind == "album":
            return self._album(index) | {"type": "album"}
        if kind == "artist":
            return {
                "id": make_id("artist", index),
                "uri": make_uri("artist", index),
                "name": self._name("Artist", index),
                "genres": ["french house"] if index % 2 == 0 else [],
                "type": "artist",
            }
        if kind == "playlist":
            playlist: dict[str, Any] = {
                "id": make_id("playlist", index),
                "uri": make_uri("playlist", index),
                "name": self._name("Playlist", index),
                "owner": {"id": "someone", "display_name": "Someone"},
                "type": "playlist",
            }
            if index % 2 == 0:
                playlist["items"] = {"total": 20 + index}
            return playlist
        if kind == "show":
            return {
                "id": make_id("show", index),
                "uri": make_uri("show", index),
                "name": self._name("Show", index),
                "description": f"Description of show {index}",
                "total_episodes": 10 + index,
                "type": "show",
            }
        return self._episode(index) | {"type": "episode"}

    def _name(self, label: str, index: int) -> str:
        if self.quirk == QUIRK_HOSTILE_ANSI_NAMES:
            return f"{HOSTILE_NAME} {label} {index}{self.name_suffix}"
        return f"{label} {index}{self.name_suffix}"

    def _own_albums_total(self) -> int:
        """The `total` of the artist's own albums: the list can be made to change between two pages."""
        with self._lock:
            self._own_album_calls += 1
            calls = self._own_album_calls
        if self.artist_album_total_later is not None and calls > 1:
            return self.artist_album_total_later
        return self.artist_album_total

    def _page(self, endpoint: str, total: int, limit: int, offset: int, make: Any) -> dict[str, Any]:
        total = 0 if self.quirk == QUIRK_EMPTY else total
        end = min(offset + limit, total)
        items = [make(index) for index in range(offset, end)]
        next_url = f"{self.base_url}/v1/{endpoint}?offset={end}&limit={limit}" if end < total else None
        return {"href": "x", "limit": limit, "offset": offset, "total": total, "next": next_url, "items": items}

    def _album(self, index: int) -> dict[str, Any]:
        return {
            "id": make_id("album", index),
            "uri": make_uri("album", index),
            "name": self._name("Album", index),
            "album_type": "single" if index % 4 == 3 else "album",
            "release_date": f"20{10 + index % 15}-01-01",
            "total_tracks": 10 + index % 5,
            "artists": [{"id": make_id("artist", index % 5), "name": self._name("Artist", index % 5)}],
        }

    def _artist_album(self, index: int) -> dict[str, Any]:
        """An album in the list of an artist: newest first by index (so Album 0 is the first row of the table), one
        compilation, and the usual singles; the TUI shows Albums, Singles and Compilations in that order."""
        return self._album(index) | {
            "album_type": "compilation" if index == 13 else ("single" if index % 4 == 3 else "album"),
            "release_date": f"{2024 - index % 15}-01-01",
        }

    def _appears_album(self, index: int) -> dict[str, Any]:
        """An album of somebody else that the artist appears on (the id never clashes with the artist's own albums)."""
        return self._album(500 + index) | {"name": self._name("Appears", index), "album_type": "album", "release_date": "2025-01-01"}

    def _saved_album(self, index: int) -> dict[str, Any]:
        return {"added_at": "2026-03-15T10:00:00Z", "album": self._album(index)}

    def _saved_show(self, index: int) -> dict[str, Any]:
        show = {
            "id": make_id("show", index),
            "uri": make_uri("show", index),
            "name": self._name("Show", index),
            "description": f"Description of show {index}",
            "total_episodes": 10 + index,
        }
        return {"added_at": "2026-03-15T10:00:00Z", "show": show}

    def _track(self, index: int) -> dict[str, Any]:
        return {
            "id": make_id("track", index),
            "uri": make_uri("track", index),
            "name": self._name("Track", index),
            "duration_ms": 200000 + index * 1000 + (3600000 if index == 12 else 0),
            "track_number": index + 1,
            "disc_number": 1,
            "explicit": index % 6 == 5,
            "artists": [{"id": make_id("artist", 0), "name": self._name("Artist", 0)}],
        }

    def _episode(self, index: int) -> dict[str, Any]:
        return {
            "id": make_id("episode", index),
            "uri": make_uri("episode", index),
            "name": self._name("Episode", index),
            "release_date": f"2026-04-{1 + index % 28:02d}",
            "duration_ms": 1800000 + index * 1000,
            "resume_point": {"fully_played": index % 2 == 0, "resume_position_ms": 1000 * index},
        }

    def _playlists(self, limit: int, offset: int) -> dict[str, Any]:
        total = 0 if self.quirk == QUIRK_EMPTY else self.playlist_total

        def make(index: int) -> dict[str, Any]:
            playlist: dict[str, Any] = {
                "id": make_id("playlist", index),
                "uri": make_uri("playlist", index),
                "name": self._name("Playlist", index),
                "public": index % 2 == 0,
                "collaborative": False,
            }
            if index % 3 == 2:  # not owned: Development Mode omits the items object
                playlist["owner"] = {"id": "spotify", "display_name": "Spotify"}
            else:
                playlist["owner"] = {"id": "me", "display_name": "Me"}
                playlist["items"] = {"total": 5 + index}
            return playlist

        page = self._page("me/playlists", total, limit, offset, make)
        if self.quirk == QUIRK_BROKEN_NEXT_URL and page["next"] is not None:
            page["next"] = f"{self.base_url}/v1/users/evil/playlists?offset={offset + limit}"
        return page

    def _following(self, limit: int, after: str | None) -> dict[str, Any]:
        total = 0 if self.quirk == QUIRK_EMPTY else self.artist_total
        start = 0
        if after is not None:
            start = next((i + 1 for i in range(total) if make_id("artist", i) == after), total)
        end = min(start + limit, total)
        items = [
            {
                "id": make_id("artist", index),
                "uri": make_uri("artist", index),
                "name": self._name("Artist", index),
                "genres": ["indie rock", "indie folk"] if index % 2 == 0 else [],
            }
            for index in range(start, end)
        ]
        cursor = make_id("artist", end - 1) if end < total and items else None
        return {"artists": {"limit": limit, "total": total, "cursors": {"after": cursor}, "items": items}}

    def _playlist_items(self, playlist_id: str, limit: int, offset: int) -> dict[str, Any] | tuple[int, dict[str, Any]]:
        if self.quirk in (QUIRK_PLAYLIST_FORBIDDEN, QUIRK_PLAYLIST_HIDDEN_403):
            return 403, {"error": {"status": 403, "message": "Forbidden"}}
        if self.quirk in (QUIRK_PLAYLIST_NOT_FOUND, QUIRK_PLAYLIST_HIDDEN_404):
            return 404, {"error": {"status": 404, "message": "Not found"}}
        if self.quirk == QUIRK_PLAYLIST_NULL_AND_MIXED:
            return {
                "limit": limit,
                "offset": offset,
                "total": 3,
                "next": None,
                "items": [
                    {"added_at": "x", "is_local": False, "item": self._track(0) | {"type": "track"}},
                    {"added_at": "x", "is_local": False, "item": None},
                    {
                        "added_at": "x",
                        "is_local": False,
                        "item": self._episode(1) | {"type": "episode", "show": {"id": make_id("show", 1), "name": "Low Level FM"}},
                    },
                ],
            }
        total = 0 if self.quirk == QUIRK_EMPTY else PLAYLIST_ITEM_TOTAL

        def make(index: int) -> dict[str, Any]:
            return {"added_at": "x", "is_local": False, "item": self._track(index) | {"type": "track"}}

        return self._page(f"playlists/{playlist_id}/items", total, limit, offset, make)

    # ---------------------------------------------------------------- helpers

    @staticmethod
    def _json(
        handler: http.server.BaseHTTPRequestHandler,
        status: int,
        payload: dict[str, Any],
        headers: dict[str, str] | None = None,
    ) -> None:
        body = json.dumps(payload).encode("utf-8")
        handler.send_response(status)
        handler.send_header("Content-Type", "application/json")
        handler.send_header("Content-Length", str(len(body)))
        for key, value in (headers or {}).items():
            handler.send_header(key, value)
        handler.end_headers()
        handler.wfile.write(body)

    @staticmethod
    def _raw(handler: http.server.BaseHTTPRequestHandler, status: int, body: bytes) -> None:
        handler.send_response(status)
        handler.send_header("Content-Type", "application/json")
        handler.send_header("Content-Length", str(len(body)))
        handler.end_headers()
        handler.wfile.write(body)


def library_document(artists: int = ARTIST_TOTAL, playlists: int = PLAYLIST_TOTAL, shows: int = SHOW_TOTAL) -> dict[str, Any]:
    """What `spotic` would save after syncing from this mock: the same people, playlists and shows (Iteration 5.1).

    Names, owners, the playlists whose items are not readable (every third one) and the show texts match what
    the mock serves, so a test that seeds ``library.json`` sees the same screen the Web API used to fill.
    """
    return {
        "version": 1,
        "artists": [{"id": make_id("artist", i), "name": f"Artist {i}", "genres": "indie rock, indie folk" if i % 2 == 0 else ""} for i in range(artists)],
        "playlists": [
            {
                "id": make_id("playlist", i),
                "name": f"Playlist {i}",
                "owner": "Spotify" if i % 3 == 2 else "Me",
                "total_items": 0 if i % 3 == 2 else 5 + i,
                "play_only": i % 3 == 2,
                "public": i % 2 == 0,
                "collaborative": False,
            }
            for i in range(playlists)
        ],
        "podcasts": [
            {
                "id": make_id("show", i),
                "name": f"Show {i}",
                "total_episodes": 10 + i,
                "description": f"Description of show {i}",
            }
            for i in range(shows)
        ],
    }
