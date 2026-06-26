# papercolor-todo — project context for future sessions

A desk **companion** on the **M5Stack PaperColor** (ESP32-S3, 4" E-Ink Spectra 6,
400×600, **6 colors**). Built as a gift: it shows **3 pages**, cycled with button
A, always on — no screensaver. Data is pushed **over BLE** by one Mac daemon.

User is Chinese — reply in Chinese. README is English (forker audience).

## Pages

| Page | Shows |
| ---- | ----- |
| **① smao**   | a baked 6-color avatar — the default "lock screen", color-rendered, no data |
| **② README** | the owner's **public** GitHub profile README, rendered as paginated text |
| **③ RBX**    | an **optional** enterprise-GitHub profile README (only if `PC_GH_RBX_*` set) |

Button **A** cycles the pages; **B** pages through whichever README is shown; **C**
forces a one-shot color refresh of the current page.

## Layout

```
src/main.cpp        firmware: page state machine, BLE (NimBLE), e-ink refresh,
                    smao drawPng, README markdown→paginated-text renderer
src/smao_img.h      baked 6-color avatar PNG (PROGMEM) — generated, do not edit
platformio.ini      env "papercolor" — M5Unified/M5GFX/NimBLE-Arduino from git
tools/push_pages.py the ONE BLE daemon: fetch READMEs via `gh` → push over BLE
tools/gen_smao.py   smao.jpg → 400×600 6-color (flat) → preview + src/smao_img.h
tools/preview/      smao6.png (the approved avatar preview)
```

Build/flash: `pio run -e papercolor -t upload --upload-port /dev/cu.usbmodemXXXX`

## Setup / config

End-user setup is in **`SETUP.md`**; the one-command path is
`./tools/install-daemon.sh` (makes a venv, generates + loads the launchd agent).
Config is env vars read by the daemon (the installer bakes them into the agent's
`EnvironmentVariables` — never in the repo):

- `PC_GH_USER` — public GitHub username for page ②README (default a sample handle)
- `PC_GH_RBX_HOST` + `PC_GH_RBX_USER` — set BOTH to enable page ③ (an enterprise
  GitHub host + username). Unset → page ③ is simply not pushed. The enterprise
  fetch uses the daemon Mac's own `gh` auth; **no token is stored on the device**.

## Common changes (where to edit)

- **Different avatar** → `python3 tools/gen_smao.py <image>` → reflash. The art is
  baked in `src/smao_img.h`; never hand-edit that file.
- **Which README** → `PC_GH_USER` / `PC_GH_RBX_*` (re-run the installer).
- **Refresh interval** → `README_EVERY` in `tools/push_pages.py`.
- **Greeting under the avatar** → `renderSmao()` in `src/main.cpp` (a `drawString`
  after `drawPng`) → reflash.
- **Markdown the renderer handles** → `renderReadme()` in `src/main.cpp` (the
  `RKind` switch). Text munging belongs on the Mac (`_clean_md` in the daemon),
  layout on the device.
- After any `src/` change: `pio run` to verify → reflash → restart the daemon.

## Hard-won gotchas (don't relearn these)

- **E-ink refresh is the central constraint.** Spectra 6 has **no fast/partial/
  no-flicker mode** — every repaint full-refreshes (flashes ~seconds). The M5GFX
  "fast" modes only drop to **monochrome**. → READMEs render in `epd_fastest`
  (mono); the static **smao** page is the only one rendered in color
  (`epd_quality`) — it flashes once when shown, then holds for free. Minimize
  *frequency*: READMEs refresh hourly; only the visible page repaints.
- **smao is baked, not pushed.** It lives in `src/smao_img.h` (PROGMEM PNG) so the
  board shows the avatar on boot even with no daemon/BLE. Regenerate with
  `tools/gen_smao.py` (needs the source `smao.jpg`), then reflash.
- **The board accepts ONE BLE connection.** Two push processes fight over it and
  the symptom is "a page won't update". Always `pkill -f push_pages.py` strays;
  only the launchd agent should run.
- **Markdown cleanup happens on the Mac.** The daemon strips emoji, flattens
  `[text](url)`→`text`, removes `**`; the firmware only formats `#`/`-`/`---` +
  wraps. The board's CJK font can't draw emoji, so they must be stripped host-side.
- **macOS Bluetooth + bleak is a minefield:**
  - Conda Python SIGABRTs (no `NSBluetoothAlwaysUsageDescription`). Use Homebrew
    framework Python; add the plist key + `codesign --force --sign - Python.app`.
  - Some terminals are the TCC "responsible process" and can't surface the BT
    prompt; **launchd sidesteps it** (why the daemon is a launchd agent).
- **ESP32-S3 native USB re-enumerates on reset** — the `/dev/cu.usbmodem*` port
  name can change or briefly disappear after a flash; re-plug / re-check before
  the next upload.

## Wire protocol

`@TIME <ts>\n` + `@PAGE readme|rbx\n` + body, terminated by `0x04`. The board
routes by `@PAGE`, repaints if visible, acks `OK <PAGE>`. Bodies are cleaned
README markdown. NUS UUIDs `6E40000{1,2,3}-…`. The `smao` page carries no data.

## Working norms

- Don't flash for trial-and-error; batch changes, verify `pio run` compiles first.
- After flashing, the board resets → restart the daemon so it reconnects + pushes.
- clang LSP errors on `src/main.cpp` (Arduino.h not found etc.) are false
  positives — the real check is `pio run`.
