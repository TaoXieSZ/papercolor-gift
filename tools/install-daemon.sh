#!/usr/bin/env bash
#
# Install the PaperColor BLE daemon (tools/push_pages.py) as a macOS launchd
# agent: make a Python venv with bleak, generate the launchd plist, and load it.
#
# Config is read from the environment (all optional):
#   PC_GH_USER       public GitHub username for the README page  (default: TaoXieSZ)
#   PC_GH_RBX_HOST   enterprise GitHub host for the optional 3rd page (e.g. ghe.example.com)
#   PC_GH_RBX_USER   username on that enterprise host
# Leave PC_GH_RBX_* unset to run with just the avatar + public README.
#
# Re-run any time to update config; it reloads the agent. See SETUP.md for the
# one manual step this can't do for you: the macOS Bluetooth permission.
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
LABEL="com.papercolor"
PLIST="$HOME/Library/LaunchAgents/$LABEL.plist"
VENV="${PC_VENV:-$HOME/.papercolor-venv}"
LOGDIR="$HOME/Library/Logs"

# Homebrew *framework* python — needed so bleak can get CoreBluetooth permission.
BREW_PREFIX="$(brew --prefix 2>/dev/null || echo /opt/homebrew)"
PY="${PC_PYTHON:-$BREW_PREFIX/bin/python3}"
[ -x "$PY" ] || { echo "ERROR: no Homebrew python3 at $PY — run 'brew install python' (see SETUP.md)"; exit 1; }

PC_GH_USER="${PC_GH_USER:-TaoXieSZ}"
PC_GH_RBX_HOST="${PC_GH_RBX_HOST:-}"
PC_GH_RBX_USER="${PC_GH_RBX_USER:-}"

echo "repo        : $REPO"
echo "python      : $PY"
echo "venv        : $VENV"
echo "PC_GH_USER  : $PC_GH_USER"
echo "enterprise  : ${PC_GH_RBX_HOST:-<disabled>} ${PC_GH_RBX_USER}"
echo

# 1. venv + deps -------------------------------------------------------------
[ -d "$VENV" ] || "$PY" -m venv "$VENV"
"$VENV/bin/pip" install --quiet --upgrade pip
"$VENV/bin/pip" install --quiet -r "$REPO/requirements.txt"
echo "✓ venv ready with bleak"

# 2. launchd plist -----------------------------------------------------------
mkdir -p "$HOME/Library/LaunchAgents" "$LOGDIR"
{
  cat <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key><string>$LABEL</string>
  <key>ProgramArguments</key>
  <array>
    <string>$VENV/bin/python3</string>
    <string>$REPO/tools/push_pages.py</string>
  </array>
  <key>RunAtLoad</key><true/>
  <key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>
  <key>StandardOutPath</key><string>$LOGDIR/papercolor.out.log</string>
  <key>StandardErrorPath</key><string>$LOGDIR/papercolor.err.log</string>
  <key>EnvironmentVariables</key>
  <dict>
    <key>PYTHONUNBUFFERED</key><string>1</string>
    <key>PATH</key><string>$BREW_PREFIX/bin:/usr/bin:/bin:/usr/sbin:/sbin</string>
    <key>PC_GH_USER</key><string>$PC_GH_USER</string>
PLIST
  if [ -n "$PC_GH_RBX_HOST" ] && [ -n "$PC_GH_RBX_USER" ]; then
    cat <<PLIST
    <key>PC_GH_RBX_HOST</key><string>$PC_GH_RBX_HOST</string>
    <key>PC_GH_RBX_USER</key><string>$PC_GH_RBX_USER</string>
PLIST
  fi
  cat <<PLIST
  </dict>
</dict>
</plist>
PLIST
} > "$PLIST"
echo "✓ wrote $PLIST"

# 3. (re)load ----------------------------------------------------------------
launchctl unload "$PLIST" 2>/dev/null || true
launchctl load "$PLIST"
echo "✓ loaded $LABEL"
echo
echo "Watch it:   tail -f $LOGDIR/papercolor.out.log"
echo "If the log shows POWERED_OFF / SIGABRT, do the one-time Bluetooth"
echo "permission step in SETUP.md → 'macOS Bluetooth permission'."
