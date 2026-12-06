"""End-to-end tests for the Spotify Web API plane (Iteration 3).

The real ``spotic`` binary talks to ``tests/mock_web_api.py`` (accounts + Web API on loopback) through
``SPOTIC_ACCOUNTS_URL`` / ``SPOTIC_WEB_API_URL``. Every test uses its own directory below ``tmp/webapi``;
the developer's ``~/.spotic`` is never touched and no Soloist is needed.

Coverage map (spec section 9.2 items in brackets):

* [9.2.1] full ``auth-login`` PKCE flow, ``auth-status``, ``auth-logout``; client id precedence
* [9.2.2] ``auth-login`` failures: state mismatch, denial, timeout, port in use, invalid client id,
  rejected exchange, no secret ever printed
* [9.2.3] proactive refresh, reactive 401 refresh + single retry, refresh without rotation, revoked refresh
* [9.2.4] albums / playlists / artists / shows: text and ``--json``, pagination, empty lists
* [9.2.5] album-tracks / playlist-items / artist-albums / show-episodes: ids and URIs, limits, 403 hint
* [9.2.6] cross-plane: a URI listed by the Web API plays through Soloist
* [9.2.7] every mock quirk
* [9.2.8] strict option scoping and validation with zero HTTP requests
* [3.1] ``search``: all six types, ``--type``/``--limit``/``--offset``, text and ``--json``, encoding of the
  query, null entries, failures, validation with zero requests, hand-over to ``spotic play``
"""

from __future__ import annotations

import asyncio
import contextlib
import http.client
import json
import re
import shutil
import socket
import sys
import time
from collections.abc import Iterator
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

import pytest
from mock_soloist import MockSoloist
from mock_web_api import (
    AUTH_CODE,
    INITIAL_ACCESS_TOKEN,
    INITIAL_REFRESH_TOKEN,
    QUIRK_ALWAYS_401,
    QUIRK_BROKEN_NEXT_URL,
    QUIRK_EMPTY,
    QUIRK_EXPIRED_TOKEN_ONCE,
    QUIRK_HANG,
    QUIRK_HOSTILE_ANSI_NAMES,
    QUIRK_MALFORMED_JSON,
    QUIRK_OVERSIZED_BODY,
    QUIRK_PLAYLIST_FORBIDDEN,
    QUIRK_PLAYLIST_NULL_AND_MIXED,
    QUIRK_RATE_LIMITED,
    QUIRK_RATE_LIMITED_LONG,
    QUIRK_REDIRECT_302,
    QUIRK_REFRESH_NO_ROTATE,
    QUIRK_REFRESH_REVOKED,
    QUIRK_SEARCH_NULLS,
    QUIRK_SEARCH_OMITS_SECTIONS,
    QUIRK_SERVER_ERROR,
    RETRY_AFTER_LONG_SECONDS,
    RETRY_AFTER_SECONDS,
    MockWebApi,
    make_id,
    make_uri,
)
from spotic_harness import SPOTIC_BIN, clean_env, run_spotic, scratch_root

WEB_ROOT = scratch_root("webapi")
CLIENT_ID = "4f8c9d0e1a2b3c4d5e6f7a8b9c0d1e2f"
IS_WINDOWS = sys.platform == "win32"
SCOPES = "user-library-read playlist-read-private playlist-read-collaborative user-follow-read user-read-playback-position"


# ------------------------------------------------------------------- fixtures


@pytest.fixture
def sdir(request: pytest.FixtureRequest) -> Iterator[Path]:
    """An empty, isolated spotic directory (``data`` holds web_auth.json)."""
    path = WEB_ROOT / re.sub(r"[^A-Za-z0-9_-]", "_", request.node.name)[:70]
    shutil.rmtree(path, ignore_errors=True)
    path.mkdir(parents=True)
    yield path
    shutil.rmtree(path, ignore_errors=True)


@pytest.fixture
def api() -> Iterator[MockWebApi]:
    with MockWebApi() as server:
        yield server


def web_env(server: MockWebApi) -> dict[str, str]:
    return {"SPOTIC_WEB_API_URL": server.base_url, "SPOTIC_ACCOUNTS_URL": server.base_url}


async def web(
    sdir: Path,
    server: MockWebApi,
    *args: str,
    env: dict[str, str] | None = None,
    stdin: bytes | None = None,
    limit_seconds: float = 20.0,
) -> tuple[int, str, str]:
    """Run one spotic command against the mock, inside ``sdir``."""
    return await run_spotic(
        *args,
        "--spotic-dir",
        str(sdir),
        env_extra={**web_env(server), **(env or {})},
        stdin_data=stdin,
        limit_seconds=limit_seconds,
    )


def credentials_path(sdir: Path) -> Path:
    return sdir / "data" / "web_auth.json"


def write_credentials(
    sdir: Path,
    *,
    access: str = INITIAL_ACCESS_TOKEN,
    refresh: str = INITIAL_REFRESH_TOKEN,
    expires_in: int = 3600,
    client_id: str = CLIENT_ID,
) -> Path:
    """Pretend a login happened (``expires_in`` may be negative: an already expired token)."""
    path = credentials_path(sdir)
    path.parent.mkdir(parents=True, exist_ok=True)
    document = {
        "version": 1,
        "client_id": client_id,
        "access_token": access,
        "refresh_token": refresh,
        "expires_at": int(time.time()) + expires_in,
        "scope": SCOPES,
    }
    path.write_text(json.dumps(document), encoding="utf-8")
    return path


def read_credentials(sdir: Path) -> dict[str, object]:
    return json.loads(credentials_path(sdir).read_text(encoding="utf-8"))


def unused_port() -> int:
    probe = socket.socket()
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
    probe.close()
    return port


def rows(stdout: str) -> list[str]:
    """The numbered rows of a text table."""
    return [line for line in stdout.splitlines() if re.match(r"^\d+\. ", line)]


# ------------------------------------------------------------------ auth-login


async def start_login(
    sdir: Path,
    server: MockWebApi,
    port: int,
    *extra: str,
    env: dict[str, str] | None = None,
    stdin: bytes | None = None,
) -> tuple[asyncio.subprocess.Process, dict[str, list[str]], str]:
    """Start ``auth-login`` and read its output until the authorization URL is printed."""
    process = await asyncio.create_subprocess_exec(
        str(SPOTIC_BIN),
        "auth-login",
        "--spotic-dir",
        str(sdir),
        "--redirect-port",
        str(port),
        *extra,
        stdin=asyncio.subprocess.PIPE,
        stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.PIPE,
        env=clean_env({**web_env(server), **(env or {})}),
    )
    assert process.stdin is not None
    if stdin is not None:
        process.stdin.write(stdin)
    process.stdin.close()
    assert process.stdout is not None
    transcript = ""
    while True:
        line = await asyncio.wait_for(process.stdout.readline(), 15)
        if not line:
            pytest.fail(f"auth-login ended before printing the authorization URL:\n{transcript}")
        text = line.decode()
        transcript += text
        if "/authorize?" in text:
            return process, parse_qs(urlsplit(text.strip()).query), transcript


async def browser_get(port: int, target: str) -> tuple[int, str]:
    """What a browser does after the user approved: GET the redirect URI."""

    def fetch() -> tuple[int, str]:
        connection = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
        try:
            connection.request("GET", target)
            response = connection.getresponse()
            return response.status, response.read().decode("utf-8", errors="replace")
        finally:
            connection.close()

    return await asyncio.to_thread(fetch)


async def finish(process: asyncio.subprocess.Process, limit: float = 20.0) -> tuple[int, str, str]:
    stdout, stderr = await asyncio.wait_for(process.communicate(), limit)
    assert process.returncode is not None
    return process.returncode, stdout.decode(errors="replace"), stderr.decode(errors="replace")


async def abort(process: asyncio.subprocess.Process) -> None:
    if process.returncode is None:
        process.kill()
    with contextlib.suppress(Exception):
        await process.communicate()


async def test_auth_login_full_flow(sdir: Path, api: MockWebApi) -> None:
    """[9.2.1] PKCE login, status, logout; Soloist's own files survive the logout."""
    soloist_key = sdir / "data" / "credentials" / "api_key"
    soloist_key.parent.mkdir(parents=True)
    soloist_key.write_text("soloist-secret", encoding="utf-8")
    soloist_pid = sdir / "data" / "soloist.pid"
    soloist_pid.write_text("123\n", encoding="utf-8")
    port = unused_port()

    process, params, header = await start_login(sdir, api, port, "--client-id", CLIENT_ID)
    assert params["client_id"] == [CLIENT_ID]
    assert params["response_type"] == ["code"]
    assert params["code_challenge_method"] == ["S256"]
    assert params["redirect_uri"] == [f"http://127.0.0.1:{port}/callback"]
    assert params["scope"] == [SCOPES]
    assert len(params["state"][0]) == 32
    assert len(params["code_challenge"][0]) == 43
    assert f"http://127.0.0.1:{port}/callback" in header  # the exact redirect URI to register
    assert "developer.spotify.com/dashboard" in header
    assert not credentials_path(sdir).exists()

    # The mock checks the S256 challenge against the verifier it receives in the exchange.
    api.expected_challenge = params["code_challenge"][0]
    api.expected_client_id = CLIENT_ID
    api.expected_redirect_uri = f"http://127.0.0.1:{port}/callback"
    status, _ = await browser_get(port, "/favicon.ico")
    assert status == 404
    status, page = await browser_get(port, f"/callback?code={AUTH_CODE}&state={params['state'][0]}")
    assert status == 200
    assert "authorization complete" in page

    code, out, err = await finish(process)
    assert code == 0, err
    assert "Authenticated with Spotify Web API" in out
    stored = read_credentials(sdir)
    assert stored["version"] == 1
    assert stored["client_id"] == CLIENT_ID
    assert stored["access_token"] == "AT-1"  # noqa: S105 - mock token
    assert stored["refresh_token"] == "RT-1"  # noqa: S105 - mock token
    assert int(stored["expires_at"]) > time.time() + 3000
    assert len(api.token_requests()) == 1
    assert not (sdir / "data" / "web_auth.json.tmp").exists()
    if not IS_WINDOWS:
        assert (credentials_path(sdir).stat().st_mode & 0o777) == 0o600

    # No secret ever reaches the terminal.
    verifier = parse_qs(api.token_requests()[0].body)["code_verifier"][0]
    for secret in (verifier, AUTH_CODE, "AT-1", "RT-1"):
        assert secret not in out + err + header

    code, out, err = await web(sdir, api, "auth-status")
    assert code == 0, err
    assert "logged in" in out
    assert "4f8c9d..." in out and CLIENT_ID not in out
    assert "AT-1" not in out and "RT-1" not in out
    assert "playlist-read-private" in out

    code, out, _ = await web(sdir, api, "auth-status", "--json")
    assert code == 0
    document = json.loads(out)
    assert document["logged_in"] is True
    assert document["client_id"] == "4f8c9d..."
    assert document["token_valid"] is True
    assert "AT-1" not in out and "RT-1" not in out
    assert len(api.api_requests()) == 0  # auth-status never touches the network beyond the login

    code, out, _ = await web(sdir, api, "auth-logout")
    assert code == 0 and "deleted" in out
    assert not credentials_path(sdir).exists()
    assert soloist_key.read_text(encoding="utf-8") == "soloist-secret"
    assert soloist_pid.exists()
    code, out, _ = await web(sdir, api, "auth-logout")  # idempotent
    assert code == 0 and "Already logged out" in out
    code, _, err = await web(sdir, api, "auth-status")
    assert code == 3 and "auth-login" in err


async def test_auth_login_client_id_precedence(sdir: Path, api: MockWebApi) -> None:
    """--client-id beats SPOTIC_CLIENT_ID, which beats the stdin / prompt input."""
    process, params, _ = await start_login(sdir, api, unused_port(), "--client-id", "from-flag", env={"SPOTIC_CLIENT_ID": "from-env"}, stdin=b"from-stdin\n")
    assert params["client_id"] == ["from-flag"]
    await abort(process)

    process, params, _ = await start_login(sdir, api, unused_port(), env={"SPOTIC_CLIENT_ID": "from-env"}, stdin=b"from-stdin\n")
    assert params["client_id"] == ["from-env"]
    await abort(process)

    process, params, header = await start_login(sdir, api, unused_port(), "--stdin", stdin=b"from-stdin\n")
    assert params["client_id"] == ["from-stdin"]
    assert "Client ID:" not in header  # --stdin never prompts
    await abort(process)

    process, params, header = await start_login(sdir, api, unused_port(), stdin=b"typed-id\n")  # prompt mode
    assert params["client_id"] == ["typed-id"]
    assert "Client ID:" in header
    await abort(process)


async def test_auth_login_port_from_environment(sdir: Path, api: MockWebApi) -> None:
    port = unused_port()
    process = await asyncio.create_subprocess_exec(
        str(SPOTIC_BIN),
        "auth-login",
        "--client-id",
        CLIENT_ID,
        "--spotic-dir",
        str(sdir),
        "--timeout",
        "1500",
        stdin=asyncio.subprocess.DEVNULL,
        stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.PIPE,
        env=clean_env({**web_env(api), "SPOTIC_OAUTH_PORT": str(port)}),
    )
    code, out, _ = await finish(process)
    assert code == 2  # nobody called back
    assert f"http://127.0.0.1:{port}/callback" in out


async def test_auth_login_default_port_is_8888(sdir: Path, api: MockWebApi) -> None:
    code, out, _ = await web(sdir, api, "auth-login", "--client-id", CLIENT_ID, "--timeout", "800")
    assert "http://127.0.0.1:8888/callback" in out  # the redirect URI to register in the dashboard
    assert code == 2  # nobody calls back (or 8888 is busy on this machine: also a network failure)


async def test_auth_login_state_mismatch(sdir: Path, api: MockWebApi) -> None:
    """[9.2.2] a forged callback aborts the login: exit 3, nothing stored, no token request."""
    port = unused_port()
    process, _params, _ = await start_login(sdir, api, port, "--client-id", CLIENT_ID)
    status, _ = await browser_get(port, f"/callback?code={AUTH_CODE}&state=FORGED")
    assert status == 400
    code, out, err = await finish(process)
    assert code == 3
    assert "state" in err
    assert AUTH_CODE not in out + err
    assert not credentials_path(sdir).exists()
    assert api.token_requests() == []


async def test_auth_login_missing_state_is_a_mismatch(sdir: Path, api: MockWebApi) -> None:
    port = unused_port()
    process, _, _ = await start_login(sdir, api, port, "--client-id", CLIENT_ID)
    status, _ = await browser_get(port, f"/callback?code={AUTH_CODE}")
    assert status == 400
    code, _, _ = await finish(process)
    assert code == 3
    assert api.token_requests() == []


async def test_auth_login_access_denied(sdir: Path, api: MockWebApi) -> None:
    port = unused_port()
    process, params, _ = await start_login(sdir, api, port, "--client-id", CLIENT_ID)
    status, page = await browser_get(port, f"/callback?error=access_denied&state={params['state'][0]}")
    assert status == 200
    assert "not granted" in page
    code, _, err = await finish(process)
    assert code == 3
    assert "access_denied" in err
    assert not credentials_path(sdir).exists()
    assert api.token_requests() == []


async def test_auth_login_callback_timeout(sdir: Path, api: MockWebApi) -> None:
    port = unused_port()
    started = time.monotonic()
    code, out, err = await web(sdir, api, "auth-login", "--client-id", CLIENT_ID, "--redirect-port", str(port), "--timeout", "1200")
    assert code == 2
    assert "timed out" in err
    assert "timeout: 1s" in out
    assert time.monotonic() - started < 10
    assert not credentials_path(sdir).exists()


async def test_auth_login_port_in_use(sdir: Path, api: MockWebApi) -> None:
    holder = socket.socket()
    holder.bind(("127.0.0.1", 0))
    holder.listen(1)
    port = holder.getsockname()[1]
    try:
        code, out, err = await web(sdir, api, "auth-login", "--client-id", CLIENT_ID, "--redirect-port", str(port))
    finally:
        holder.close()
    assert code == 2
    assert "cannot bind" in err and "--redirect-port" in err
    assert "authorize" not in out  # the user is never sent to the browser for a login that cannot finish


async def test_auth_login_callback_port_cannot_be_shared(sdir: Path, api: MockWebApi) -> None:
    """While a login waits, no other program may bind its port (even with SO_REUSEADDR) and steal the code."""
    port = unused_port()
    process, _params, _ = await start_login(sdir, api, port, "--client-id", CLIENT_ID)
    intruder = socket.socket()
    intruder.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        with pytest.raises(OSError):
            intruder.bind(("127.0.0.1", port))
    finally:
        intruder.close()
        await abort(process)


async def test_auth_login_rejected_exchange(sdir: Path, api: MockWebApi) -> None:
    """The token endpoint refuses the exchange (e.g. a wrong verifier): exit 3, nothing stored."""
    port = unused_port()
    process, params, _ = await start_login(sdir, api, port, "--client-id", CLIENT_ID)
    api.expected_challenge = "not-the-challenge"
    status, _ = await browser_get(port, f"/callback?code={AUTH_CODE}&state={params['state'][0]}")
    assert status == 200
    code, out, err = await finish(process)
    assert code == 3
    assert "invalid_grant" in err
    assert AUTH_CODE not in out + err
    assert not credentials_path(sdir).exists()


async def test_auth_login_unreachable_token_endpoint(sdir: Path, api: MockWebApi) -> None:
    port = unused_port()
    dead = {"SPOTIC_ACCOUNTS_URL": f"http://127.0.0.1:{unused_port()}"}
    process, params, _ = await start_login(sdir, api, port, "--client-id", CLIENT_ID, env=dead)
    status, _ = await browser_get(port, f"/callback?code={AUTH_CODE}&state={params['state'][0]}")
    assert status == 200
    code, out, err = await finish(process)
    assert code == 2
    assert "cannot reach the Spotify accounts service" in err
    assert AUTH_CODE not in out + err
    assert not credentials_path(sdir).exists()


# ------------------------------------------------------------ token lifecycle


async def test_proactive_refresh_when_the_token_is_expired(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir, expires_in=-10)
    code, out, err = await web(sdir, api, "albums", "--limit", "2")
    assert code == 0, err
    refreshes = api.token_requests()
    assert len(refreshes) == 1
    form = parse_qs(refreshes[0].body)
    assert form["grant_type"] == ["refresh_token"]
    assert form["refresh_token"] == [INITIAL_REFRESH_TOKEN]
    assert form["client_id"] == [CLIENT_ID]
    # The refresh happens before the API call, and the new token is the one that is sent.
    assert [r.headers["authorization"] for r in api.api_requests()] == ["Bearer AT-1"]
    stored = read_credentials(sdir)
    assert stored["access_token"] == "AT-1"  # noqa: S105 - mock token
    assert stored["refresh_token"] == "RT-1"  # noqa: S105 - mock token
    assert int(stored["expires_at"]) > time.time() + 3000
    assert "AT-1" not in out + err and "RT-0" not in out + err


async def test_token_close_to_expiry_is_refreshed_early(sdir: Path) -> None:
    """Within the 60 s safety margin the token is renewed before it can expire mid-request."""
    with MockWebApi() as api:
        write_credentials(sdir, expires_in=30)
        code, _, err = await web(sdir, api, "albums", "--limit", "1")
        assert code == 0, err
        assert len(api.token_requests()) == 1


async def test_valid_token_is_used_without_refreshing(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir, expires_in=3000)
    code, _, err = await web(sdir, api, "albums", "--limit", "1")
    assert code == 0, err
    assert api.token_requests() == []
    assert api.api_requests()[0].headers["authorization"] == f"Bearer {INITIAL_ACCESS_TOKEN}"


async def test_reactive_refresh_after_401_retries_once(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_EXPIRED_TOKEN_ONCE) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "albums", "--limit", "2")
        assert code == 0, err
        assert len(rows(out)) == 2
        assert [r.headers["authorization"] for r in api.api_requests()] == ["Bearer AT-0", "Bearer AT-1"]
        assert len(api.token_requests()) == 1
        assert read_credentials(sdir)["access_token"] == "AT-1"  # noqa: S105 - the refreshed session is kept


async def test_refresh_without_rotation_keeps_the_refresh_token(sdir: Path) -> None:
    """Spotify may omit refresh_token in a refresh answer: the stored one must survive."""
    with MockWebApi(quirk=QUIRK_REFRESH_NO_ROTATE) as api:
        write_credentials(sdir, expires_in=-10)
        code, _, err = await web(sdir, api, "shows", "--limit", "1")
        assert code == 0, err
        stored = read_credentials(sdir)
        assert stored["access_token"] == "AT-1"  # noqa: S105 - mock token
        assert stored["refresh_token"] == "RT-0"  # noqa: S105 - mock token
        code, _, err = await web(sdir, api, "shows", "--limit", "1")  # and it is still usable afterwards
        assert code == 0, err


async def test_revoked_refresh_fails_cleanly(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_REFRESH_REVOKED) as api:
        path = write_credentials(sdir)
        before = path.read_text(encoding="utf-8")
        code, out, err = await web(sdir, api, "albums")
        assert code == 3
        assert out == ""
        assert "auth-login" in err
        assert path.read_text(encoding="utf-8") == before  # the stored session is not touched
        assert len(api.api_requests()) == 1 and len(api.token_requests()) == 1  # no retry loop


async def test_second_401_after_a_refresh_is_final(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_ALWAYS_401) as api:
        write_credentials(sdir)
        code, _, err = await web(sdir, api, "albums")
        assert code == 3
        assert "auth-login" in err
        assert len(api.api_requests()) == 2 and len(api.token_requests()) == 1  # one refresh, one retry, no more


async def test_missing_credentials_exit_3_without_requests(sdir: Path, api: MockWebApi) -> None:
    for command in ("albums", "playlists", "artists", "shows"):
        code, out, err = await web(sdir, api, command)
        assert code == 3 and out == ""
        assert "auth-login" in err
    code, _, _ = await web(sdir, api, "album-tracks", make_id("album", 1))
    assert code == 3
    assert api.requests == []


@pytest.mark.parametrize(
    "content",
    ["", "{not json", '{"version":1}', '{"version":9,"client_id":"c","access_token":"a","refresh_token":"r","expires_at":1}'],
)
async def test_corrupt_credentials_exit_3(sdir: Path, api: MockWebApi, content: str) -> None:
    path = credentials_path(sdir)
    path.parent.mkdir(parents=True)
    path.write_text(content, encoding="utf-8")
    code, _, err = await web(sdir, api, "albums")
    assert code == 3
    assert "auth-login" in err
    assert api.requests == []


# ----------------------------------------------------------- library listings


async def test_albums_text_pages(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "albums")
    assert code == 0, err
    lines = rows(out)
    assert len(lines) == 20
    assert lines[0].startswith("1. Album 0 \u2014 Artist 0 (2010, 10 tracks)")
    assert lines[0].endswith(make_uri("album", 0))
    assert lines[19].endswith(make_uri("album", 19))
    assert "Showing 1-20 of 48 (next: --offset 20)" in out
    assert api.api_requests()[0].query == {"limit": ["20"], "offset": ["0"]}

    code, out, _ = await web(sdir, api, "albums", "--offset", "40", "--limit", "20")
    assert code == 0
    assert [line.split(". ")[0] for line in rows(out)] == [str(n) for n in range(41, 49)]  # absolute numbering
    assert "Showing 41-48 of 48 (end of list)" in out

    code, out, _ = await web(sdir, api, "albums", "--limit", "1", "--offset", "5")
    assert rows(out)[0].startswith("6. Album 5")
    assert "(next: --offset 6)" in out
    # The URIs are aligned in one column.
    code, out, _ = await web(sdir, api, "albums", "--limit", "12")
    columns = {line.index("spotify:album:") for line in rows(out)}
    assert len(columns) == 1


async def test_albums_json_envelope(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "albums", "--limit", "2", "--json")
    assert code == 0, err
    assert out.endswith(("}\n", "}\r\n"))  # a single document (the text-mode CRT on Windows adds the CR)
    assert len(out.splitlines()) == 1
    document = json.loads(out)
    assert document["kind"] == "albums"
    assert document["pagination"] == {
        "mode": "offset",
        "limit": 2,
        "offset": 0,
        "count": 2,
        "total": 48,
        "has_next": True,
        "next_offset": 2,
    }
    assert document["items"][0] == {
        "id": make_id("album", 0),
        "uri": make_uri("album", 0),
        "name": "Album 0",
        "artists": "Artist 0",
        "release_date": "2010-01-01",
        "album_type": "album",
        "total_tracks": 10,
    }
    code, out, _ = await web(sdir, api, "albums", "--json", "--offset", "46", "--limit", "5")
    pagination = json.loads(out)["pagination"]
    assert pagination["has_next"] is False and pagination["next_offset"] is None and pagination["count"] == 2


async def test_playlists_text_and_json(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "playlists", "--limit", "6")
    assert code == 0, err
    lines = rows(out)
    assert "Playlist 0 \u2014 Me (5 items)" in lines[0]
    assert "[restricted" in lines[2] and "Spotify" in lines[2]  # not owned: items are not listable
    assert "(5 items)" not in lines[2]
    assert "Showing 1-6 of 12 (next: --offset 6)" in out

    code, out, _ = await web(sdir, api, "playlists", "--limit", "3", "--json")
    document = json.loads(out)
    assert document["kind"] == "playlists"
    owned, _, restricted = document["items"]
    assert owned["items_restricted"] is False and owned["total_items"] == 5 and owned["owner"] == "Me"
    assert owned["public"] is True and owned["collaborative"] is False
    assert restricted["items_restricted"] is True and restricted["total_items"] == 0 and restricted["owner"] == "Spotify"
    assert api.api_requests()[-1].path == "/v1/me/playlists"


async def test_artists_cursor_pagination(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "artists", "--limit", "10")
    assert code == 0, err
    assert len(rows(out)) == 10
    assert f"Showing 10 artists (next: --after {make_id('artist', 9)})" in out
    assert "Artist 0 [indie rock, indie folk]" in rows(out)[0]
    assert api.api_requests()[0].query == {"type": ["artist"], "limit": ["10"]}

    code, out, _ = await web(sdir, api, "artists", "--limit", "10", "--after", make_id("artist", 9))
    assert code == 0
    assert len(rows(out)) == 5
    assert rows(out)[0].startswith("1. Artist 10")  # numbering restarts on every cursor page
    assert "Showing 5 artists (end of list)" in out
    assert api.api_requests()[-1].query["after"] == [make_id("artist", 9)]

    code, out, _ = await web(sdir, api, "artists", "--limit", "10", "--json")
    pagination = json.loads(out)["pagination"]
    assert pagination == {
        "mode": "cursor",
        "limit": 10,
        "count": 10,
        "total": 15,
        "has_next": True,
        "next_after": make_id("artist", 9),
    }
    code, out, _ = await web(sdir, api, "artists", "--limit", "50", "--json")
    pagination = json.loads(out)["pagination"]
    assert pagination["has_next"] is False and pagination["next_after"] is None and pagination["count"] == 15


async def test_shows_text_and_json(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "shows")
    assert code == 0, err
    assert "1. Show 0 (10 episodes)" in rows(out)[0]
    assert "Showing 1-5 of 5 (end of list)" in out
    code, out, _ = await web(sdir, api, "shows", "--json", "--limit", "2")
    document = json.loads(out)
    assert document["items"][0] == {
        "id": make_id("show", 0),
        "uri": make_uri("show", 0),
        "name": "Show 0",
        "description": "Description of show 0",
        "total_episodes": 10,
    }
    assert document["pagination"]["has_next"] is True


@pytest.mark.parametrize(
    ("command", "message"),
    [
        ("albums", "No saved albums found."),
        ("playlists", "No playlists found."),
        ("artists", "No followed artists found."),
        ("shows", "No saved shows found."),
    ],
)
async def test_empty_lists_are_a_friendly_success(sdir: Path, command: str, message: str) -> None:
    with MockWebApi(quirk=QUIRK_EMPTY) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, command)
        assert code == 0, err
        assert out.strip() == message
        code, out, _ = await web(sdir, api, command, "--json")
        document = json.loads(out)
        assert code == 0 and document["items"] == [] and document["pagination"]["count"] == 0
        assert document["pagination"]["has_next"] is False


async def test_offset_past_the_end_is_explained(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, _ = await web(sdir, api, "albums", "--offset", "100")
    assert code == 0
    assert "No items at offset 100 (total 48)." in out


# --------------------------------------------------------------- drill-downs


@pytest.mark.parametrize(
    ("command", "entity", "path_template"),
    [
        ("album-tracks", "album", "/v1/albums/{id}/tracks"),
        ("playlist-items", "playlist", "/v1/playlists/{id}/items"),
        ("artist-albums", "artist", "/v1/artists/{id}/albums"),
        ("show-episodes", "show", "/v1/shows/{id}/episodes"),
    ],
)
async def test_drill_down_accepts_ids_and_uris(sdir: Path, api: MockWebApi, command: str, entity: str, path_template: str) -> None:
    write_credentials(sdir)
    entity_id = make_id(entity, 7)
    code, by_id, err = await web(sdir, api, command, entity_id, "--limit", "3")
    assert code == 0, err
    code, by_uri, err = await web(sdir, api, command, f"spotify:{entity}:{entity_id}", "--limit", "3")
    assert code == 0, err
    assert by_id == by_uri
    assert len(rows(by_id)) == 3
    paths = {request.path for request in api.api_requests()}
    assert paths == {path_template.format(id=entity_id)}  # the removed /tracks endpoint is never used


async def test_album_tracks_text_and_json(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    album = make_id("album", 3)
    code, out, err = await web(sdir, api, "album-tracks", album, "--limit", "13")
    assert code == 0, err
    lines = rows(out)
    assert lines[0].startswith("1. Track 0 \u2014 Artist 0 [03:20]")
    assert lines[0].endswith(make_uri("track", 0))
    assert "[1:03:32]" in lines[12]  # more than an hour: H:MM:SS
    assert "(explicit)" in lines[5]
    assert "Showing 1-13 of 13 (end of list)" in out

    code, out, _ = await web(sdir, api, "album-tracks", album, "--limit", "5", "--offset", "5", "--json")
    document = json.loads(out)
    assert document["kind"] == "album-tracks"
    assert document["pagination"]["next_offset"] == 10
    assert document["items"][0] == {
        "id": make_id("track", 5),
        "uri": make_uri("track", 5),
        "name": "Track 5",
        "artists": "Artist 0",
        "album": "",  # only search results carry the album of a track
        "duration_ms": 205000,
        "track_number": 6,
        "disc_number": 1,
        "explicit": True,
    }


async def test_playlist_items_ask_for_episodes_too(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "playlist-items", make_id("playlist", 0))
    assert code == 0, err
    assert len(rows(out)) == 7
    assert api.api_requests()[0].query["additional_types"] == ["track,episode"]
    assert "Showing 1-7 of 7 (end of list)" in out


async def test_playlist_items_forbidden_explains_development_mode(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_PLAYLIST_FORBIDDEN) as api:
        write_credentials(sdir)
        playlist = make_id("playlist", 2)
        code, out, err = await web(sdir, api, "playlist-items", playlist)
        assert code == 3
        assert out == ""
        assert "denied access to this playlist's items (HTTP 403)" in err
        assert "Development Mode" in err
        assert f"spotic play spotify:playlist:{playlist}" in err
        assert len(api.api_requests()) == 1


async def test_artist_albums_limit_cap(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    artist = make_id("artist", 1)
    code, out, err = await web(sdir, api, "artist-albums", artist)
    assert code == 0, err
    assert api.api_requests()[0].query["limit"] == ["10"]  # the default is the cap
    assert "include_groups" not in api.api_requests()[0].query  # the CLI lists every group, as Spotify sends them
    assert len(rows(out)) == 10
    assert "single" in out
    assert "Showing 1-10 of 15 (next: --offset 10)" in out
    code, _, err = await web(sdir, api, "artist-albums", artist, "--limit", "10", "--offset", "10")
    assert code == 0, err
    count = len(api.api_requests())
    code, _, err = await web(sdir, api, "artist-albums", artist, "--limit", "11")
    assert code == 1
    assert "between 1 and 10" in err
    assert len(api.api_requests()) == count  # rejected before any request


async def test_show_episodes_text(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "show-episodes", make_id("show", 2), "--limit", "3")
    assert code == 0, err
    lines = rows(out)
    assert lines[0].startswith("1. Episode 0 (2026-04-01) [30:00] (played)")
    assert "(played)" not in lines[1]
    assert lines[0].endswith(make_uri("episode", 0))
    code, out, _ = await web(sdir, api, "show-episodes", make_id("show", 2), "--json", "--limit", "2")
    item = json.loads(out)["items"][1]
    assert item["fully_played"] is False and item["resume_position_ms"] == 1000 and item["duration_ms"] == 1801000


# ----------------------------------------------------------------- cross-plane


async def test_listed_uri_plays_through_soloist(sdir: Path, api: MockWebApi) -> None:
    """[9.2.6] album-tracks (Web API) -> spotic play (Soloist), joined by the canonical URI only."""
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "album-tracks", make_id("album", 1), "--json", "--limit", "1")
    assert code == 0, err
    track_uri = json.loads(out)["items"][0]["uri"]
    requests_before = len(api.requests)

    async with MockSoloist() as soloist:
        code, out, err = await run_spotic("play", track_uri, "--addr", soloist.addr, "--port", str(soloist.port), env_extra=web_env(api))
    assert code == 0, err
    assert soloist.received == [{"type": "command", "command": "play", "uri": track_uri}]
    assert len(api.requests) == requests_before  # playback never calls the Web API, no login needed


async def test_web_commands_do_not_need_soloist(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, _, err = await web(sdir, api, "albums", "--limit", "1")
    assert code == 0, err
    assert not (sdir / "soloist").exists() and not (sdir / "soloist.exe").exists()
    assert not (sdir / "data" / "ws.port").exists()


# ---------------------------------------------------------------------- quirks


async def test_broken_next_url_is_never_followed(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_BROKEN_NEXT_URL) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "playlists", "--limit", "5")
        assert code == 0, err
        assert "(next: --offset 5)" in out
        code, out, err = await web(sdir, api, "playlists", "--limit", "5", "--offset", "5")
        assert code == 0, err
        assert "Showing 6-10 of 12 (next: --offset 10)" in out
        requests = api.api_requests()
        assert {r.path for r in requests} == {"/v1/me/playlists"}  # nothing under /v1/users/evil
        assert [r.query for r in requests] == [
            {"limit": ["5"], "offset": ["0"]},
            {"limit": ["5"], "offset": ["5"]},
        ]


async def test_playlist_null_and_mixed_items(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_PLAYLIST_NULL_AND_MIXED) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "playlist-items", make_id("playlist", 0))
        assert code == 0, err
        lines = rows(out)
        assert len(lines) == 2  # the null entry is skipped, not fatal
        assert "(episode)" not in lines[0] and lines[0].endswith(make_uri("track", 0))
        assert "(episode)" in lines[1] and "Low Level FM" in lines[1] and lines[1].endswith(make_uri("episode", 1))
        assert "Showing 1-3 of 3 (end of list)" in out
        code, out, _ = await web(sdir, api, "playlist-items", make_id("playlist", 0), "--json")
        items = json.loads(out)["items"]
        assert [item["item_type"] for item in items] == ["track", "episode"]
        assert items[1]["subtitle"] == "Low Level FM" and items[0]["is_local"] is False


async def test_a_long_rate_limit_is_also_told_in_hours(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_RATE_LIMITED_LONG) as api:
        write_credentials(sdir)
        code, _, err = await web(sdir, api, "albums")
        assert code == 3
        assert f"Retry after {RETRY_AFTER_LONG_SECONDS}s (about 4h 44m)" in err


async def test_rate_limit_reports_retry_after(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_RATE_LIMITED) as api:
        write_credentials(sdir)
        started = time.monotonic()
        code, out, err = await web(sdir, api, "albums")
        assert code == 3
        assert out == ""
        assert "rate limit exceeded (HTTP 429)" in err
        assert f"Retry after {RETRY_AFTER_SECONDS}s" in err
        assert time.monotonic() - started < 10  # never sleeps for the advertised time
        assert len(api.api_requests()) == 1


async def test_redirects_are_never_followed(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_REDIRECT_302) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "albums")
        assert code == 3
        assert out == ""
        assert "redirect" in err
        assert api.requests_to("/leak") == []  # the Authorization header never travelled further
        assert len(api.api_requests()) == 1


async def test_oversized_body_is_aborted(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_OVERSIZED_BODY) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "albums")
        assert code == 2
        assert out == ""
        assert "larger than" in err


async def test_malformed_json_is_a_protocol_error(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_MALFORMED_JSON) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "albums")
        assert code == 3 and out == ""
        assert "unreadable" in err


async def test_hostile_names_cannot_inject_terminal_escapes(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_HOSTILE_ANSI_NAMES) as api:
        write_credentials(sdir)
        for command in ("albums", "shows", "artists", "playlists"):
            code, out, err = await web(sdir, api, command, "--limit", "2")
            assert code == 0, err
            assert "\x1b" not in out and "\x07" not in out
            assert "?[31mRED?" in out
        code, out, _ = await web(sdir, api, "album-tracks", make_id("album", 0), "--limit", "2", "--json")
        assert code == 0
        assert "\x1b" not in out and "\\u001b" not in out  # sanitized before serialization, too


async def test_unresponsive_api_times_out(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_HANG) as api:
        write_credentials(sdir)
        started = time.monotonic()
        code, out, err = await web(sdir, api, "albums", "--timeout", "800")
        assert code == 2 and out == ""
        assert "cannot reach the Spotify Web API" in err
        assert time.monotonic() - started < 4


async def test_server_error_is_a_network_failure(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_SERVER_ERROR) as api:
        write_credentials(sdir)
        code, _, err = await web(sdir, api, "albums")
        assert code == 2
        assert "HTTP 500" in err


async def test_unreachable_api_exits_2(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, _, err = await run_spotic(
        "albums",
        "--spotic-dir",
        str(sdir),
        env_extra={"SPOTIC_WEB_API_URL": f"http://127.0.0.1:{unused_port()}", "SPOTIC_ACCOUNTS_URL": api.base_url},
    )
    assert code == 2
    assert "cannot reach" in err


async def test_no_secret_in_any_output(sdir: Path) -> None:
    """Tokens never reach stdout or stderr, on success or failure."""
    with MockWebApi(quirk=QUIRK_EXPIRED_TOKEN_ONCE) as api:
        write_credentials(sdir, access="SECRET-ACCESS-0", refresh="SECRET-REFRESH-0")
        api.access_token = "SECRET-ACCESS-0"  # noqa: S105 - mock token
        api.refresh_token = "SECRET-REFRESH-0"  # noqa: S105 - mock token
        outputs = []
        for args in (("albums",), ("albums", "--json"), ("auth-status",), ("auth-status", "--json")):
            code, out, err = await web(sdir, api, *args)
            outputs.append(out + err)
            assert code == 0, err
        combined = "".join(outputs)
        for secret in ("SECRET-ACCESS-0", "SECRET-REFRESH-0", "AT-1", "RT-1"):
            assert secret not in combined


# -------------------------------------------------------------- CLI validation

BAD_ID = "../me/player"
ALBUM = make_id("album", 1)


@pytest.mark.parametrize(
    ("args", "message"),
    [
        (("artists", "--offset", "5"), "--offset is not valid with artists"),
        (("albums", "--after", "abc"), "--after is only valid with artists"),
        (("play", "--json"), "--json is only valid"),
        (("soloist-status", "--json"), "--json is only valid"),
        (("auth-logout", "--json"), "--json is only valid"),
        (("albums", "--limit", "0"), "--limit must be between 1 and 50"),
        (("albums", "--limit", "51"), "--limit must be between 1 and 50"),
        (("albums", "--limit", "many"), "--limit must be between"),
        (("albums", "--limit", "-1"), "--limit must be between"),
        (("albums", "--offset", "1000001"), "--offset must be between 0 and 1000000"),
        (("albums", "--offset", "-1"), "--offset must be between"),
        (("artists", "--limit", "51"), "--limit must be between 1 and 50"),
        (("artist-albums", make_id("artist", 1), "--limit", "11"), "--limit must be between 1 and 10"),
        (("auth-status", "--limit", "5"), "--limit is only valid"),
        (("play", "--limit", "5"), "--limit is only valid"),
        (("play", "--offset", "5"), "--offset is only valid"),
        (("albums", "--client-id", "x"), "only valid with auth-login"),
        (("albums", "--redirect-port", "9000"), "only valid with auth-login"),
        (("albums", "--stdin"), "--stdin is only valid"),
        (("album-tracks",), "missing album id or URI"),
        (("playlist-items",), "missing playlist id or URI"),
        (("artist-albums",), "missing artist id or URI"),
        (("show-episodes",), "missing show id or URI"),
        (("albums", ALBUM), "unexpected argument"),
        (("artists", "--after", "spotify:artist:" + make_id("artist", 1)), "invalid --after"),
        (("artists", "--after", "bad/cursor"), "invalid --after"),
        (("artists", "--after", ""), "invalid --after"),
        (("album-tracks", f"spotify:track:{make_id('track', 1)}"), "invalid album id or URI"),
        (("album-tracks", BAD_ID), "invalid album id or URI"),
        (("album-tracks", f"https://open.spotify.com/album/{make_id('album', 1)}"), "invalid album id or URI"),
        (("playlist-items", "id?foo=1"), "invalid playlist id or URI"),
        (("playlist-items", f"spotify:album:{ALBUM}"), "invalid playlist id or URI"),
        (("artist-albums", "a b"), "invalid artist id or URI"),
        (("show-episodes", f"spotify:episode:{make_id('episode', 1)}"), "invalid show id or URI"),
        (("show-episodes", "x" * 65), "invalid show id or URI"),
        (("album-tracks", ""), "invalid album id or URI"),
        (("auth-login", "--redirect-port", "80"), "--redirect-port must be between 1024 and 65535"),
        (("auth-login", "--redirect-port", "65536"), "--redirect-port must be between"),
        (("auth-login", "--redirect-port", "abc"), "--redirect-port must be between"),
        (("auth-login", "--client-id", "bad id"), "invalid --client-id"),
        (("auth-login", "--client-id", ""), "invalid --client-id"),
        (("auth-login", "--limit", "5"), "--limit is only valid"),
        (("auth-login", "--json"), "--json is only valid"),
    ],
)
async def test_invalid_usage_exits_1_without_side_effects(sdir: Path, api: MockWebApi, args: tuple[str, ...], message: str) -> None:
    write_credentials(sdir)
    before = credentials_path(sdir).read_text(encoding="utf-8")
    code, out, err = await web(sdir, api, *args)
    assert code == 1, (out, err)
    assert out == ""
    assert message in err
    assert api.requests == []
    assert credentials_path(sdir).read_text(encoding="utf-8") == before


async def test_invalid_environment_values_exit_1(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    for env, message in (
        ({"SPOTIC_CLIENT_ID": "bad id"}, "invalid SPOTIC_CLIENT_ID"),
        ({"SPOTIC_OAUTH_PORT": "80"}, "SPOTIC_OAUTH_PORT must be between"),
        ({"SPOTIC_OAUTH_PORT": "x"}, "SPOTIC_OAUTH_PORT must be between"),
    ):
        code, _, err = await web(sdir, api, "auth-login", env=env)
        assert code == 1 and message in err
    assert api.requests == []


@pytest.mark.parametrize(
    ("variable", "value"),
    [
        ("SPOTIC_WEB_API_URL", "http://evil.com:80"),
        ("SPOTIC_WEB_API_URL", "https://evil.com"),
        ("SPOTIC_WEB_API_URL", "https://api.spotify.com.evil.com"),
        ("SPOTIC_WEB_API_URL", "file:///etc/passwd"),
        ("SPOTIC_WEB_API_URL", "http://127.0.0.1"),
        ("SPOTIC_WEB_API_URL", "http://user:pass@127.0.0.1:80"),
        ("SPOTIC_WEB_API_URL", "http://127.0.0.1:80/v1"),
        ("SPOTIC_ACCOUNTS_URL", "http://evil.com:80"),
        ("SPOTIC_ACCOUNTS_URL", "ftp://accounts.spotify.com"),
    ],
)
async def test_unsafe_url_overrides_are_refused(sdir: Path, api: MockWebApi, variable: str, value: str) -> None:
    write_credentials(sdir)
    before = credentials_path(sdir).read_text(encoding="utf-8")
    for command in (("albums",), ("auth-status",), ("auth-logout",)):
        code, out, err = await web(sdir, api, *command, env={variable: value})
        assert code == 1, (command, out, err)
        assert variable in err
    code, _, err = await web(sdir, api, "auth-login", "--client-id", CLIENT_ID, env={variable: value})
    assert code == 1 and variable in err
    assert api.requests == []
    assert credentials_path(sdir).read_text(encoding="utf-8") == before  # even auth-logout refused first


async def test_timeout_option_applies_to_web_commands(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, _, err = await web(sdir, api, "albums", "--timeout", "5000", "--limit", "1")
    assert code == 0, err
    code, _, err = await web(sdir, api, "albums", "--timeout", "0")
    assert code == 1 and "--timeout" in err


async def test_help_lists_the_web_commands() -> None:
    code, out, _ = await run_spotic("--help")
    assert code == 0
    for word in (
        "auth-login",
        "auth-status",
        "auth-logout",
        "albums",
        "playlists",
        "artists",
        "shows",
        "album-tracks",
        "playlist-items",
        "artist-albums",
        "show-episodes",
        "--client-id",
        "--redirect-port",
        "--limit",
        "--offset",
        "--after",
        "--json",
    ):
        assert word in out


# ------------------------------------------------------------ search (3.1)

SEARCH_ALL = "track,album,artist,playlist,show,episode"


def section_rows(stdout: str, title: str) -> list[str]:
    """The numbered rows printed under the section called ``title``."""
    lines = stdout.splitlines()
    start = lines.index(title) + 1
    block: list[str] = []
    for line in lines[start:]:
        if not re.match(r"^\d+\. ", line):
            break
        block.append(line)
    return block


async def test_search_all_types_text(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "search", "daft punk")
    assert code == 0, err

    (request,) = api.api_requests()
    assert request.path == "/v1/search"
    assert request.query == {"q": ["daft punk"], "type": [SEARCH_ALL], "limit": ["5"], "offset": ["0"]}  # no `market`
    assert request.headers["authorization"] == f"Bearer {INITIAL_ACCESS_TOKEN}"

    titles = [line for line in out.splitlines() if line in {"Tracks", "Albums", "Artists", "Playlists", "Shows", "Episodes"}]
    assert titles == ["Tracks", "Albums", "Artists", "Playlists", "Shows", "Episodes"]
    track = section_rows(out, "Tracks")
    assert len(track) == 5 and track[0].startswith("1. Track 0 \u2014 Artist 0 (Album 0) [03:20]")
    assert track[0].endswith(make_uri("track", 0))
    assert "(explicit)" not in track[0]
    album = section_rows(out, "Albums")
    assert "1. Album 0 \u2014 Artist 0 (2010, album, 10 tracks)" in album[0] and album[0].endswith(make_uri("album", 0))
    artist = section_rows(out, "Artists")
    assert len(artist) == 4  # only four artists exist
    assert "1. Artist 0 [french house]" in artist[0] and "2. Artist 1" in artist[1] and "[" not in artist[1]
    playlist = section_rows(out, "Playlists")
    assert "1. Playlist 0 \u2014 Someone (20 items)" in playlist[0]
    assert "2. Playlist 1 \u2014 Someone" in playlist[1] and "items" not in playlist[1] and "restricted" not in playlist[1]
    show = section_rows(out, "Shows")
    assert "1. Show 0 (10 episodes)" in show[0] and show[0].endswith(make_uri("show", 0))
    episode = section_rows(out, "Episodes")
    assert "1. Episode 0 (2026-04-01) [30:00]" in episode[0] and episode[0].endswith(make_uri("episode", 0))
    assert out.rstrip().endswith("Next page: --offset 5")  # tracks, albums, playlists and episodes have more


async def test_search_type_subset_uses_the_canonical_order(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "search", "x", "--type", "episode,album,album")
    assert code == 0, err
    assert api.api_requests()[0].query["type"] == ["album,episode"]
    assert "Albums" in out and "Episodes" in out
    assert "Tracks" not in out and "Artists" not in out and "Playlists" not in out and "Shows" not in out


async def test_search_paging_and_end_of_results(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "search", "x", "--type", "track", "--limit", "10")
    assert code == 0, err
    assert len(section_rows(out, "Tracks")) == 10
    assert out.rstrip().endswith("Next page: --offset 10")

    code, out, err = await web(sdir, api, "search", "x", "--type", "track", "--limit", "10", "--offset", "30")
    assert code == 0, err
    numbered = section_rows(out, "Tracks")
    assert [line.split(".")[0] for line in numbered] == ["31", "32", "33", "34", "35", "36", "37"]
    assert out.rstrip().endswith("End of results.")
    assert api.api_requests()[-1].query == {"q": ["x"], "type": ["track"], "limit": ["10"], "offset": ["30"]}

    code, out, err = await web(sdir, api, "search", "x", "--type", "artist", "--offset", "5")
    assert code == 0, err
    assert out.strip() == 'No more results for "x" at offset 5.'

    # One --offset pages every type: the hint is offset + limit even when a type returned fewer rows.
    code, out, err = await web(sdir, api, "search", "x", "--type", "artist,show,episode", "--limit", "5", "--offset", "2")
    assert code == 0, err
    assert len(section_rows(out, "Artists")) == 2 and len(section_rows(out, "Shows")) == 1
    assert len(section_rows(out, "Episodes")) == 5
    assert out.rstrip().endswith("Next page: --offset 7")


async def test_search_json_envelope(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "search", "daft punk", "--type", "show,track", "--limit", "2", "--json")
    assert code == 0, err
    assert len(out.splitlines()) == 1  # a single document
    document = json.loads(out)
    assert list(document) == ["kind", "query", "limit", "offset", "has_next", "next_offset", "types", "results"]
    assert document["kind"] == "search" and document["query"] == "daft punk"
    assert document["types"] == ["track", "show"]
    assert document["limit"] == 2 and document["offset"] == 0
    assert document["has_next"] is True and document["next_offset"] == 2
    assert list(document["results"]) == ["tracks", "shows"]
    assert document["results"]["tracks"]["pagination"] == {
        "mode": "offset",
        "limit": 2,
        "offset": 0,
        "count": 2,
        "total": 37,
        "has_next": True,
        "next_offset": 2,
    }
    assert document["results"]["tracks"]["items"][0] == {
        "id": make_id("track", 0),
        "uri": make_uri("track", 0),
        "name": "Track 0",
        "artists": "Artist 0",
        "album": "Album 0",
        "duration_ms": 200000,
        "track_number": 1,
        "disc_number": 1,
        "explicit": False,
    }
    assert document["results"]["shows"]["items"][1] == {
        "id": make_id("show", 1),
        "uri": make_uri("show", 1),
        "name": "Show 1",
        "description": "Description of show 1",
        "total_episodes": 11,
    }

    # Last page: every "next" position is null, never missing.
    code, out, _ = await web(sdir, api, "search", "x", "--type", "track,show", "--offset", "35", "--json")
    document = json.loads(out)
    assert document["has_next"] is False and document["next_offset"] is None
    assert document["results"]["tracks"]["pagination"]["count"] == 2
    assert document["results"]["shows"]["items"] == [] and document["results"]["shows"]["pagination"]["next_offset"] is None


async def test_search_query_is_percent_encoded_and_cannot_inject_parameters(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    nasty = 'a&b=c d+e%20/\u00e9 "q" #frag?x=1'
    code, _out, err = await web(sdir, api, "search", nasty, "--type", "track")
    assert code == 0, err
    code, _out, err = await web(sdir, api, "search", "x&limit=50&type=playlist&offset=900", "--type", "track")
    assert code == 0, err

    first, second = api.api_requests()
    assert first.query["q"] == [nasty]
    assert second.query["q"] == ["x&limit=50&type=playlist&offset=900"]
    for request in (first, second):  # the rest of the request is untouched by the query text
        assert request.query["type"] == ["track"] and request.query["limit"] == ["5"] and request.query["offset"] == ["0"]
        assert set(request.query) == {"q", "type", "limit", "offset"}


async def test_search_longest_query_fits_the_request(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    query = "\u00e9" * 100  # 200 bytes, each one percent-encoded: the worst case for the URL buffer
    code, out, err = await web(sdir, api, "search", query, "--type", "artist")
    assert code == 0, err
    assert api.api_requests()[0].query["q"] == [query]
    assert "Artists" in out


@pytest.mark.parametrize(
    "query",
    [
        "\u65e5\u672c\u8a9e \u041c\u043e\u0441\u043a\u0432\u0430",  # no Western code page holds these
        "\U0001f3b5 M\u00f6tley Cr\u00fce",  # a surrogate pair on the Windows wide command line
    ],
)
async def test_search_non_latin_query_reaches_spotify_intact(sdir: Path, api: MockWebApi, query: str) -> None:
    write_credentials(sdir)
    code, _out, err = await web(sdir, api, "search", query, "--type", "track")
    assert code == 0, err
    assert api.api_requests()[0].query["q"] == [query]


async def test_search_query_limit_counts_utf8_bytes(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, _out, err = await web(sdir, api, "search", "\u65e5" * 66, "--type", "track")  # 198 bytes
    assert code == 0, err
    code, out, err = await web(sdir, api, "search", "\u65e5" * 67, "--type", "track")  # 201 bytes
    assert code == 1 and out == ""
    assert "invalid search query" in err
    assert len(api.api_requests()) == 1


async def test_search_skips_null_entries(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_SEARCH_NULLS) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "search", "x", "--limit", "3")
        assert code == 0, err
        assert len(section_rows(out, "Tracks")) == 2  # one of the three entries was null
        assert len(section_rows(out, "Playlists")) == 2
        code, out, _ = await web(sdir, api, "search", "x", "--type", "playlist", "--limit", "3", "--json")
        playlists = json.loads(out)["results"]["playlists"]
        assert playlists["pagination"]["count"] == 2 and len(playlists["items"]) == 2
        assert playlists["pagination"]["next_offset"] == 3  # the skipped entry still counts as fetched


async def test_search_missing_sections_are_reported_as_empty(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_SEARCH_OMITS_SECTIONS) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "search", "x")
        assert code == 0, err
        assert "Shows: no results" in out and "Episodes: no results" in out
        assert len(section_rows(out, "Tracks")) == 5


async def test_search_without_results(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_EMPTY) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "search", "nothing here")
        assert code == 0, err
        assert out.strip() == 'No results for "nothing here".'
        code, out, _ = await web(sdir, api, "search", "nothing here", "--json", "--type", "track,album")
        document = json.loads(out)
        assert document["has_next"] is False and document["next_offset"] is None
        assert document["results"]["tracks"]["items"] == [] and document["results"]["albums"]["pagination"]["total"] == 0


async def test_search_hostile_names_cannot_inject_terminal_escapes(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_HOSTILE_ANSI_NAMES) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "search", "x", "--limit", "2")
        assert code == 0, err
        assert "\x1b" not in out and "\x07" not in out
        assert "?[31mRED?" in out
        code, out, _ = await web(sdir, api, "search", "x", "--limit", "2", "--json")
        assert "\x1b" not in out and "\\u001b" not in out


async def test_search_requires_a_login(sdir: Path, api: MockWebApi) -> None:
    code, out, err = await web(sdir, api, "search", "x")
    assert code == 3 and out == ""
    assert "auth-login" in err
    assert api.requests == []


async def test_search_refreshes_an_expired_token_once(sdir: Path) -> None:
    with MockWebApi(quirk=QUIRK_EXPIRED_TOKEN_ONCE) as api:
        write_credentials(sdir)
        code, out, err = await web(sdir, api, "search", "x", "--type", "track", "--limit", "1")
        assert code == 0, err
        assert len(section_rows(out, "Tracks")) == 1
        assert len(api.token_requests()) == 1 and len(api.api_requests()) == 2  # 401, refresh, retry
        assert api.api_requests()[0].query == api.api_requests()[1].query


@pytest.mark.parametrize(
    ("quirk", "code", "message"),
    [
        (QUIRK_RATE_LIMITED, 3, f"Retry after {RETRY_AFTER_SECONDS}s"),
        (QUIRK_SERVER_ERROR, 2, "HTTP 500"),
        (QUIRK_MALFORMED_JSON, 3, "unreadable"),
        (QUIRK_REDIRECT_302, 3, "redirect"),
        (QUIRK_OVERSIZED_BODY, 2, "larger than"),
        (QUIRK_ALWAYS_401, 3, "auth-login"),
    ],
)
async def test_search_failures_map_onto_the_exit_codes(sdir: Path, quirk: str, code: int, message: str) -> None:
    with MockWebApi(quirk=quirk) as api:
        write_credentials(sdir)
        result, out, err = await web(sdir, api, "search", "x")
        assert result == code, err
        assert out == ""
        assert message in err
        assert api.requests_to("/leak") == []


@pytest.mark.parametrize(
    ("args", "message"),
    [
        (("search",), "missing search query"),
        (("search", ""), "invalid search query"),
        (("search", "   "), "invalid search query"),
        (("search", "a\nb"), "invalid search query"),
        (("search", "tab\there"), "invalid search query"),
        (("search", "x" * 201), "invalid search query"),
        (("search", "x", "y"), "unexpected argument"),
        (("search", "x", "--type", "tracks"), "invalid --type"),
        (("search", "x", "--type", ""), "invalid --type"),
        (("search", "x", "--type", "track,"), "invalid --type"),
        (("search", "x", "--type", "Track"), "invalid --type"),
        (("search", "x", "--type", "audiobook"), "invalid --type"),
        (("search", "x", "--limit", "0"), "--limit must be between 1 and 10"),
        (("search", "x", "--limit", "11"), "--limit must be between 1 and 10"),
        (("search", "x", "--limit", "50"), "--limit must be between 1 and 10"),
        (("search", "x", "--limit", "five"), "--limit must be between"),
        (("search", "x", "--offset", "1001"), "--offset must be between 0 and 1000"),
        (("search", "x", "--offset", "-1"), "--offset must be between 0 and 1000"),
        (("search", "x", "--after", "abc"), "--after is only valid with artists"),
        (("search", "x", "--client-id", "abc"), "only valid with auth-login"),
        (("search", "x", "--stdin"), "--stdin is only valid"),
        (("search", "x", "--force"), "--force is only valid"),
        (("search", "x", "--addr", "127.0.0.1"), "--addr and --port are only valid"),
        (("albums", "--type", "track"), "--type is only valid with search"),
        (("play", "--type", "track"), "--type is only valid with search"),
        (("auth-status", "--type", "track"), "--type is only valid with search"),
    ],
)
async def test_search_invalid_usage_exits_1_without_side_effects(sdir: Path, api: MockWebApi, args: tuple[str, ...], message: str) -> None:
    write_credentials(sdir)
    before = credentials_path(sdir).read_text(encoding="utf-8")
    code, out, err = await web(sdir, api, *args)
    assert code == 1, (out, err)
    assert out == ""
    assert message in err
    assert api.requests == []
    assert credentials_path(sdir).read_text(encoding="utf-8") == before


async def test_search_accepts_the_boundary_values(sdir: Path, api: MockWebApi) -> None:
    write_credentials(sdir)
    code, _out, err = await web(sdir, api, "search", "x" * 200, "--limit", "1", "--offset", "1000", "--type", "track")
    assert code == 0, err
    assert api.api_requests()[0].query["limit"] == ["1"] and api.api_requests()[0].query["offset"] == ["1000"]
    code, _out, err = await web(sdir, api, "search", "x", "--limit", "10")
    assert code == 0, err
    assert api.api_requests()[-1].query["limit"] == ["10"]


async def test_searched_uri_plays_through_soloist(sdir: Path, api: MockWebApi) -> None:
    """search (Web API) -> spotic play (Soloist), joined by the canonical URI only."""
    write_credentials(sdir)
    code, out, err = await web(sdir, api, "search", "x", "--type", "playlist", "--limit", "1", "--json")
    assert code == 0, err
    playlist_uri = json.loads(out)["results"]["playlists"]["items"][0]["uri"]
    requests_before = len(api.requests)

    async with MockSoloist() as soloist:
        code, _out, err = await run_spotic("play", playlist_uri, "--addr", soloist.addr, "--port", str(soloist.port), env_extra=web_env(api))
    assert code == 0, err
    assert soloist.received == [{"type": "command", "command": "play", "uri": playlist_uri}]
    assert len(api.requests) == requests_before


async def test_help_lists_search() -> None:
    code, out, _ = await run_spotic("--help")
    assert code == 0
    for word in ("search", "--type", "track,album,artist"):
        assert word in out
