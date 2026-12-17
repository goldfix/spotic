"""One-off: prints the search screens of the TUI (tests/tools, not part of the suite)."""

from __future__ import annotations

import asyncio
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, "tests")
from mock_soloist import MockSoloist
from mock_web_api import INITIAL_ACCESS_TOKEN, MockWebApi
from pty_harness import KEY_DOWN, KEY_UP, PtySession
from spotic_harness import SPOTIC_BIN, clean_env, mock_soloist_env

TRACK = {
    "uri": "spotify:track:2JRo0gjbX4GrCqBYdRohoo",
    "entity_type": "track",
    "decorations": {"identity": {"name": "Mock Song"}, "playback": {"duration_ms": 210000}},
}


async def main() -> None:
    cols, rows = int(sys.argv[1]), int(sys.argv[2])
    root = Path("tmp/view")
    (root / "data").mkdir(parents=True, exist_ok=True)
    (root / "data" / "web_auth.json").write_text(
        json.dumps(
            {"version": 1, "client_id": "t", "access_token": INITIAL_ACCESS_TOKEN, "refresh_token": "RT", "expires_at": int(time.time()) + 3600, "scope": "s"}
        ),
        encoding="utf-8",
    )
    with MockWebApi() as api:
        async with MockSoloist() as soloist:
            soloist.item = TRACK
            env = {**clean_env(), **mock_soloist_env(), "SPOTIC_WEB_API_URL": api.base_url, "SPOTIC_ACCOUNTS_URL": api.base_url}
            command = [str(SPOTIC_BIN.resolve()), "--spotic-dir", str(root.resolve()), "--addr", soloist.addr, "--port", str(soloist.port)]
            session = PtySession(command, env, cols=cols, rows=rows)
            try:

                async def shot(label: str, keys: list[bytes], wait: str) -> None:
                    for key in keys:
                        session.send(key)
                        await asyncio.sleep(0.05)
                    await asyncio.to_thread(session.wait_for, wait, 6.0)
                    await asyncio.sleep(0.3)
                    print(f"=== {label}")
                    print(session.snapshot())

                await shot("artists", [], "Artist 14")
                await shot("search box", [b"f", "caf\u00e9 mix".encode()], "mix")
                await shot("results", [b"\r"], "Duration")
                await shot("down x12", [KEY_DOWN] * 12, "Albums")
                await shot("down to the end", [KEY_DOWN] * 20, "Load more")
                await shot("open an episode", [KEY_UP] * 6 + [b"\r"], "Show 1")
            finally:
                session.close()


asyncio.run(main())
