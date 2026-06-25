# PaperColor companion

A glanceable desk companion for the **M5Stack PaperColor** (ESP32-S3, 4" E-Ink
Spectra 6, 400×600, 6 colors). It shows a **color avatar "lock screen"** plus your
**GitHub profile README(s)** as readable text — a small, always-on, zero-glare
window into "what someone's up to". All content is pushed **over BLE** (no WiFi)
by one small daemon on your Mac.

| Page | Shows |
| ---- | ----- |
| **① avatar** | a baked **6-color** avatar — the default boot/"lock" screen, holds at zero power |
| **② README** | your **public** GitHub profile README, rendered as paginated text |
| **③ enterprise** | *optional* — a second profile README from an enterprise GitHub host |

> **Why e-paper:** a profile/avatar changes a few times a day, not a few times a
> second. The panel holds the image at zero power between refreshes — exactly the
> slow, ambient display e-paper is best at. The avatar even stays on with the
> device powered off.
>
> **Why BLE, not WiFi:** no SSID/password baked into firmware, no captive
> portals, no IP that changes when you move. The board just pairs with your Mac.

## How it works

```
  gh api (public README) ───┐
  gh api (enterprise, opt.) ┤
                            ▼
                   tools/push_pages.py ──BLE (Nordic UART)──> PaperColor
                   (one daemon, owns the link)               (routes by page,
                    each README hourly                        repaints on change)
```

The avatar is **baked into the firmware** (a PROGMEM PNG), so the board shows it
on boot even with no daemon and no BLE. The daemon only feeds the README pages.

## Buttons

| Action | Result |
| ------ | ------ |
| **Short press A** | Next page (avatar → README → enterprise → avatar) |
| **Short press B** | When on a README: next page of it (it can be longer than one screen) |
| **Short press C** | One-shot **color** refresh of the current page (de-ghost) |

The display is **always on** — no idle screensaver. It sits on the current page
and only repaints on a data change, page switch, or button C.

## The refresh story (important for e-ink)

Spectra 6 is a **color** e-ink panel: every repaint is a full refresh that cycles
through the colors — it flashes several times and takes a few seconds. **There is
no fast/partial/no-flicker mode** (the "fast" modes only drop to black & white).
So the only real lever is *how often*, and *in which mode*, it refreshes:

- **READMEs render in monochrome fast mode** (`epd_fastest`) — the least-flashy
  option; text reads fine in B&W.
- **The avatar is the one color page:** it is static, so it's worth a single
  full-color `epd_quality` flash when shown, then holds for free.
- **Refresh rarely:** each README hourly, and only the page you're looking at
  repaints. Untouched, the board basically never flashes on its own.

## Pages

### ① Avatar (the "lock screen")

A 6-color image baked into the firmware (`src/smao_img.h`). Generate it from any
source image with `tools/gen_smao.py`, which quantizes to the panel's six colors
(black/white/red/green/blue/yellow, flat — no dithering) and writes both a preview
(`tools/preview/`) and the PROGMEM header. Approve the preview, then reflash.

### ② / ③ README pages

The daemon fetches a GitHub **profile README** (`repos/<user>/<user>/readme`) via
the `gh` CLI, cleans it for the panel on the Mac (strips emoji, flattens
`[text](url)` → `text`, removes `**`), and pushes it. The firmware renders the
markdown as text — headings, bullets, a `---` rule, wrapped paragraphs — and
**button B pages through it** when it's taller than one screen.

Page ③ is the same thing against an **enterprise GitHub** host and is shown only
when configured (see below). It uses the daemon Mac's own `gh` auth — **no token
is ever stored on the device**.

## Setup

1. **Flash the firmware** (PlatformIO):
   ```bash
   pio run -e papercolor -t upload --upload-port /dev/cu.usbmodem*
   ```
   On boot the screen shows the avatar and advertises as `PaperColor-Todo`.

2. **Prereqs on the Mac:**
   - `gh` CLI installed and authenticated (`gh auth login`).
   - A Homebrew **framework** Python with `bleak` (see the Bluetooth note).

3. **Configure** (env vars read by `tools/push_pages.py`):
   - `PC_GH_USER` — your public GitHub username (page ②).
   - `PC_GH_RBX_HOST` + `PC_GH_RBX_USER` — set **both** to enable page ③ against
     an enterprise GitHub host (e.g. your company's GHE). Leave unset to run with
     just the avatar + public README.

4. **Run the daemon** — directly, or as a macOS launchd agent (recommended; it
   sidesteps the Bluetooth-permission issue below). Put the env vars in the
   agent's `EnvironmentVariables`; keep them out of the repo.
   ```bash
   python3 tools/push_pages.py        # one BLE link; only run one instance
   ```

### macOS Bluetooth permission (the painful part)

bleak (CoreBluetooth) **SIGABRTs** unless the Python running it has an
`NSBluetoothAlwaysUsageDescription` in its Info.plist *and* the responsible app
has Bluetooth permission. What actually worked:

- **Conda Python aborts** (no usage-description). Use Homebrew framework Python;
  add the key to its `Python.app/Contents/Info.plist`, then re-sign:
  `codesign --force --sign - <…>/Python.app`.
- Some terminals are the "responsible process" and can't surface the prompt →
  abort. **Terminal.app / iTerm work**, or **run under launchd** (sidesteps it).
  Grant Bluetooth in System Settings → Privacy & Security → Bluetooth if asked.

## Wire protocol

Host → board, written to the Nordic-UART RX characteristic (`6E400002-…`),
terminated by a `0x04` (EOT) byte. Optional leading control lines:

```
@TIME 2026-06-25 14:30:00     set the RTC (no NTP needed)
@PAGE readme|rbx              route the body to a README page
<cleaned README markdown>
\x04
```

The board reassembles bytes until `0x04`, routes by `@PAGE`, and repaints if that
page is visible. It acks `OK <PAGE>` on TX (`6E400003-…`). Service = NUS
`6E400001-…`. The avatar page carries no data. Bodies are cleaned README markdown
(`#` headings, `-` bullets, `---` rule, paragraphs).

## Repo layout

```
src/main.cpp          firmware: page state machine, BLE, e-ink refresh,
                      avatar drawPng, README markdown→paginated-text renderer
src/smao_img.h        baked 6-color avatar PNG (PROGMEM) — generated
platformio.ini        env "papercolor" (M5Unified/M5GFX/NimBLE from git)
tools/push_pages.py   the one BLE daemon (README fetch/clean/push)
tools/gen_smao.py     source image → 6-color avatar preview + src/smao_img.h
tools/preview/        the approved avatar preview
```

## Status / caveats

- **Brand-new hardware.** PaperColor's M5Unified/M5GFX panel support is on **git
  master** (hence the GitHub `lib_deps`). Verified working on real hardware.
- **6 colors, no grayscale.** The avatar is quantized to the panel's six colors,
  flat (no dithering), which keeps a flat cartoon clean.
- **Enterprise GitHub** hosts can be flaky (e.g. intermittent HTTP 4xx from a
  gateway); the daemon degrades gracefully and the public README keeps flowing.
- **Power.** Stays awake (BLE peripheral + button polling) — meant to sit on USB.

## License

MIT.
