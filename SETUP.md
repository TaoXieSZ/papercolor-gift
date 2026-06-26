# Setup — backend (Mac daemon) + first flash

This walks you from a fresh clone to a working board. It's written to be
**copy-paste** and **AI-friendly**: if you're using Claude Code / Cursor, you can
ask it to "follow SETUP.md and configure the backend" and it has everything it
needs. The architecture and customization knobs are in [`CLAUDE.md`](CLAUDE.md).

```
 your Mac                                            PaperColor (USB or on a shelf)
 ┌────────────────────────────────────────┐         ┌───────────────────────────┐
 │ gh CLI (your GitHub auth)               │         │ firmware (flashed once):  │
 │   └─ tools/push_pages.py  ──BLE──────────────────▶│  smao avatar + README page│
 │       run by launchd (com.papercolor)   │         │  + optional enterprise pg │
 └────────────────────────────────────────┘         └───────────────────────────┘
```

You configure **two** things: the **firmware** (flashed once over USB) and the
**daemon** (runs on your Mac, pushes your README over BLE).

---

## 0. Prerequisites

```bash
# Homebrew framework Python (NOT conda — see the Bluetooth note in step 4)
brew install python

# PlatformIO (to flash firmware) — via pipx or pip
brew install pipx && pipx install platformio        # or: pip install platformio

# GitHub CLI, logged in to the account whose README you want to show
brew install gh
gh auth login                                        # github.com
# optional: an enterprise host for the 3rd page
gh auth login --hostname ghe.your-company.com
```

---

## 1. Flash the firmware (once, over USB)

```bash
# plug the PaperColor into USB, then:
pio run -e papercolor -t upload --upload-port /dev/cu.usbmodem*
```

On boot the screen shows the **avatar** and advertises over BLE as
`PaperColor-Todo`. The avatar is baked in, so this works even before the daemon
is running. (ESP32-S3 native USB re-enumerates on reset — if the upload port
"disappears", unplug/replug and re-run.)

To use **your own** avatar image instead of the bundled one:

```bash
pip install Pillow
python3 tools/gen_smao.py path/to/your-image.jpg   # writes preview + src/smao_img.h
open tools/preview/smao6.png                        # eyeball it, then reflash (step 1)
```

---

## 2. Configure which README(s) to show

The daemon reads these from the environment (the installer in step 3 bakes them
into the launchd agent):

| env var | meaning | default |
| --- | --- | --- |
| `PC_GH_USER` | public GitHub username → page ② README | `TaoXieSZ` |
| `PC_GH_RBX_HOST` | enterprise GitHub host → page ③ (optional) | *(unset = page ③ off)* |
| `PC_GH_RBX_USER` | username on that enterprise host | *(unset)* |

Set both `PC_GH_RBX_*` only if you have access to that enterprise host; the fetch
uses **your** `gh` auth, and the board never stores any token.

---

## 3. Install the daemon (one command)

```bash
# from the repo root; set env inline if you want the enterprise page
PC_GH_USER=yourname \
PC_GH_RBX_HOST=ghe.your-company.com PC_GH_RBX_USER=yourname \
  ./tools/install-daemon.sh
```

This creates a Python venv with `bleak`, generates
`~/Library/LaunchAgents/com.papercolor.plist`, and loads it. Re-run any time to
change config. Watch it connect and push:

```bash
tail -f ~/Library/Logs/papercolor.out.log
# expect:  [ble] connected …   [push] readme: NNNN bytes   [push] rbx: NNNN bytes
```

Then on the board: **A** cycles avatar → README → (enterprise) → avatar, **B**
pages through a README, **C** forces a one-shot color refresh.

---

## 4. macOS Bluetooth permission (the one manual gotcha)

If the log shows `POWERED_OFF` or the process `SIGABRT`s with a message about
`NSBluetoothAlwaysUsageDescription`, macOS is blocking CoreBluetooth. This is a
known bleak-on-macOS issue. What works:

1. **Use Homebrew framework Python** (not conda). Add the usage-description key to
   its app bundle and re-sign it:
   ```bash
   PYAPP="$(brew --prefix)/Frameworks/Python.framework/Versions/Current/Resources/Python.app"
   /usr/libexec/PlistBuddy -c \
     'Add :NSBluetoothAlwaysUsageDescription string "PaperColor BLE"' \
     "$PYAPP/Contents/Info.plist" 2>/dev/null || true
   codesign --force --sign - "$PYAPP"
   ```
2. **Reload the agent** and grant Bluetooth if prompted
   (System Settings → Privacy & Security → Bluetooth):
   ```bash
   launchctl unload ~/Library/LaunchAgents/com.papercolor.plist
   launchctl load   ~/Library/LaunchAgents/com.papercolor.plist
   ```

Running under launchd (which the installer sets up) avoids the separate problem
where some terminals can't surface the Bluetooth prompt.

---

## Troubleshooting

| Symptom | Fix |
| --- | --- |
| `[ble] not found, retry` forever | Board not powered / already connected to another Mac. The board accepts **one** BLE link — `pkill -f push_pages.py` any strays. |
| `POWERED_OFF` though BT is on | The permission dance in step 4. |
| Page ③ never appears | `PC_GH_RBX_HOST` / `PC_GH_RBX_USER` not set, or no `gh` auth for that host. |
| README page shows `等待数据…` | Daemon hasn't pushed yet (first push is ~15–30s after connect) or the fetch failed — check the log. |
| Upload port not found | ESP32-S3 re-enumeration — unplug/replug, re-run the flash. |
| Garbled/■ characters | Emoji the font can't draw; the daemon strips most — open an issue with the README that triggered it. |

---

## Customizing with AI

This repo is set up so an agent can change it safely. Good prompts:

- *"Change the avatar to `~/Pictures/me.png` and reflash."* → it runs
  `tools/gen_smao.py` then the flash in step 1.
- *"Show my README from `ghe.acme.com` as the third page."* → it re-runs the
  installer with `PC_GH_RBX_*`.
- *"Add a one-line greeting under the avatar."* → see `renderSmao()` in
  `src/main.cpp` (a `drawString` after the `drawPng`), then reflash.
- *"Refresh the READMEs every 15 minutes instead of hourly."* → `README_EVERY`
  in `tools/push_pages.py`.

See [`CLAUDE.md`](CLAUDE.md) for where each piece lives and the e-ink/BLE
constraints to respect.
