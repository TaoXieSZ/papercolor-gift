#!/usr/bin/env python3
"""Feed the PaperColor gift board its GitHub page over a single BLE link.

This board is a gift: it shows three pages — a baked `smao` avatar (the
firmware's default "lock screen", no data) plus two profile READMEs. So this
daemon pushes two things on a timer, each cleaned for the board (emoji stripped,
links/bold flattened), each push also carrying @TIME (RTC):
  - README  public GitHub profile README (repos/<user>/<user>/readme, raw)
  - RBX     an OPTIONAL enterprise-GitHub profile README (set PC_GH_RBX_HOST +
            PC_GH_RBX_USER), fetched with this Mac's own `gh` auth — non-fatal,
            and skipped entirely when those env vars are unset

(Earlier TODO / stock / commit-list pages were removed; the firmware now renders
each README and pages through it with button B.)

Each message is:  @TIME <ts>\n@PAGE readme|rbx\n<body>\x04
The board routes by @PAGE and repaints the visible page when it changes.

    pip install bleak           # gh CLI must also be installed + authed
    python3 push_pages.py
"""

from __future__ import annotations

import argparse
import asyncio
import datetime as dt
import os
import re
import subprocess

from bleak import BleakClient, BleakScanner

NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"
EOT = b"\x04"
CHUNK = 180

DEVICE = os.environ.get("PC_DEVICE", "PaperColor-Todo")
# e-ink full-refreshes (flashes) on every repaint, so refresh rarely.
README_EVERY = 3600        # 60 min
# README sources, all configurable via env. The public profile README is shown
# always; the optional second "enterprise" README is shown only when both
# PC_GH_RBX_HOST and PC_GH_RBX_USER are set (it uses this Mac's own `gh`
# enterprise auth — no token is ever stored on the device).
# (Empty PC_GH_HOST => default github.com for `gh`.)
GH_HOST = os.environ.get("PC_GH_HOST", "")
GH_USER = os.environ.get("PC_GH_USER", "TaoXieSZ")
GH_RBX_HOST = os.environ.get("PC_GH_RBX_HOST", "")
GH_RBX_USER = os.environ.get("PC_GH_RBX_USER", "")

_send_lock = asyncio.Lock()


def now_ts() -> str:
    return dt.datetime.now().strftime("%Y-%m-%d %H:%M:%S")


def frame(page: str, body: str) -> bytes:
    head = f"@TIME {now_ts()}\n@PAGE {page}\n"
    return (head + body).encode("utf-8") + EOT


async def send(client: BleakClient, page: str, body: str) -> None:
    payload = frame(page, body)
    async with _send_lock:
        for i in range(0, len(payload), CHUNK):
            await client.write_gatt_char(NUS_RX, payload[i:i + CHUNK], response=False)
    print(f"[push] {page}: {len(payload)} bytes")


# ----------------------------------------------------------------- fetchers

def _gh(host: str, *args: str) -> str:
    cmd = ["gh", "api"] + (["--hostname", host] if host else []) + list(args)
    out = subprocess.run(cmd, capture_output=True, text=True, timeout=20)
    if out.returncode != 0:
        raise RuntimeError(out.stderr.strip() or "gh api failed")
    return out.stdout


# Emoji + variation selectors + ZWJ — the board's CJK font can't draw these, so
# strip them on the Mac (keeps 3-byte CJK, drops 4-byte emoji etc.).
_EMOJI_RE = re.compile(
    "[\U0001F000-\U0001FAFF\U00002600-\U000027BF\U0001F1E6-\U0001F1FF"
    "\U00002B00-\U00002BFF️‍]"
)


def _clean_md(text: str) -> str:
    """Flatten README markdown for the board: drop emoji, links->text, no bold."""
    text = _EMOJI_RE.sub("", text)
    text = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", text)   # [label](url) -> label
    text = text.replace("**", "").replace("__", "")
    lines = [re.sub(r"[ \t]{2,}", " ", ln).rstrip() for ln in text.splitlines()]
    return "\n".join(lines)


def fetch_readme_body() -> str:
    """The author's public GitHub profile README (repos/<user>/<user>/readme)."""
    raw = _gh(GH_HOST, f"repos/{GH_USER}/{GH_USER}/readme",
              "-H", "Accept: application/vnd.github.raw")
    return _clean_md(raw).strip() + "\n"


def fetch_rbx_body() -> str:
    """The optional enterprise-GitHub profile README (PC_GH_RBX_*), cleaned."""
    raw = _gh(GH_RBX_HOST, f"repos/{GH_RBX_USER}/{GH_RBX_USER}/readme",
              "-H", "Accept: application/vnd.github.raw")
    return _clean_md(raw).strip() + "\n"


# ----------------------------------------------------------------- loops

async def timer_loop(client: BleakClient, page: str, fetch, every: int) -> None:
    while client.is_connected:
        try:
            body = await asyncio.to_thread(fetch)
            await send(client, page, body)
        except Exception as e:  # noqa: BLE001
            print(f"[{page}] fetch/push failed: {e}")
        for _ in range(every):
            if not client.is_connected:
                return
            await asyncio.sleep(1)


async def run() -> None:
    while True:
        print(f'[ble] scanning for "{DEVICE}" ...')
        dev = await BleakScanner.find_device_by_name(DEVICE, timeout=15.0)
        if dev is None:
            print("[ble] not found, retry in 5s"); await asyncio.sleep(5); continue
        try:
            async with BleakClient(dev) as client:
                print(f"[ble] connected {dev.address}")
                loops = [timer_loop(client, "readme", fetch_readme_body, README_EVERY)]
                if GH_RBX_HOST and GH_RBX_USER:        # optional enterprise README
                    loops.append(timer_loop(client, "rbx", fetch_rbx_body, README_EVERY))
                await asyncio.gather(*loops)
        except Exception as e:  # noqa: BLE001
            print(f"[ble] disconnected ({e}); reconnecting"); await asyncio.sleep(3)


def main() -> None:
    ap = argparse.ArgumentParser()
    # Accepted but ignored — the launchd plist still passes the old todo path.
    ap.add_argument("todo", nargs="?", default=None, help=argparse.SUPPRESS)
    ap.add_argument("--device", default=DEVICE)
    ap.parse_args()
    try:
        asyncio.run(run())
    except KeyboardInterrupt:
        print("\n[push] bye")


if __name__ == "__main__":
    main()
