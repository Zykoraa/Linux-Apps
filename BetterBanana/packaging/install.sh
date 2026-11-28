#!/usr/bin/env bash
# Installs betterbanana for the current user: binaries, icon, desktop entry, and a
# systemd user service so the engine is running before you need it.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$HOME/.local/bin"
SHARE="$HOME/.local/share"
APPS="$SHARE/applications"
ICONS="$SHARE/icons/hicolor"
UNITS="$HOME/.config/systemd/user"
ICON_SIZES="16 24 32 48 64 128 256"

[ -x "$ROOT/build/bb-engine" ] || { echo "run 'make' first"; exit 1; }
[ -x "$ROOT/build/bb-gui" ]    || { echo "run 'make gui' first"; exit 1; }

mkdir -p "$BIN" "$APPS" "$ICONS/scalable/apps" "$UNITS" \
         "$SHARE/mime/packages" "$SHARE/metainfo"
install -m755 "$ROOT/build/bb-engine" "$ROOT/build/bb-gui" "$ROOT/build/bb-ctl" "$BIN/"
install -m755 "$ROOT/tools/bb-health" "$BIN/bb-health"
install -m755 "$ROOT/tools/bb-stream-setup" "$BIN/bb-stream-setup"
install -m755 "$ROOT/tools/bb-autoeq" "$BIN/bb-autoeq"
install -m755 "$ROOT/tools/bb-vocal-chain" "$BIN/bb-vocal-chain"
install -m755 "$ROOT/tools/bb-vocal-daemon" "$BIN/bb-vocal-daemon"
# mic-gain is a sibling tool, not part of BetterBanana -- it shares no code and
# is useful on its own. But the mixer's "Engine -> Analyse microphone" menu
# opens it, so a BetterBanana install that skipped it would leave that menu
# dead-ending on "not installed". Installing from a repo clone puts it next to
# us, and it costs nothing extra: one script, and python3 is already required
# here by bb-health. A dist tarball ships BetterBanana
# alone, so this stays conditional.
MICGAIN="$ROOT/../mic-gain/mic-gain"
if [ -f "$MICGAIN" ]; then
    install -m755 "$MICGAIN" "$BIN/mic-gain"
    micgain_note="Mic analyzer:   mic-gain  (Engine -> Analyse microphone)"
else
    micgain_note="Mic analyzer:   not installed - run mic-gain/install.sh from https://github.com/Zykoraa/Linux-Apps"
fi
install -m644 "$ROOT/packaging/betterbanana.svg" "$ICONS/scalable/apps/betterbanana.svg"
# Sized PNGs as well as the SVG: the hicolor theme is searched by size, and a
# panel that does not link librsvg never looks in scalable/ at all -- which is
# how an app that ships a perfectly good icon still comes up as a placeholder.
for s in $ICON_SIZES; do
    install -Dm644 "$ROOT/packaging/icons/${s}x${s}/apps/betterbanana.png" \
                   "$ICONS/${s}x${s}/apps/betterbanana.png"
done
install -m644 "$ROOT/packaging/betterbanana.desktop"        "$APPS/betterbanana.desktop"
install -m644 "$ROOT/packaging/io.github.zykoraa.betterbanana.metainfo.xml" \
              "$SHARE/metainfo/io.github.zykoraa.betterbanana.metainfo.xml"
# The .bbp type, so a preset has a name and an icon in a file manager. The
# .desktop file does not claim to open one yet -- see the comment on its
# MimeType= line.
install -m644 "$ROOT/packaging/betterbanana.xml"            "$SHARE/mime/packages/betterbanana.xml"
# A bare Exec= name only resolves if the *graphical* session has $BIN on PATH,
# and it often does not: under uwsm, "uwsm aux prepare-env" rebuilds PATH from a
# POSIX login shell, so a ~/.local/bin added by a fish/bash rc (or by
# environment.d) is dropped. The launcher then fails with no error at all.
# Unanchored, so the four Desktop Actions get the same treatment as the entry
# itself; install overwrites the file first, so re-running never double-prefixes.
sed -i "s|^Exec=bb-gui|Exec=$BIN/bb-gui|" "$APPS/betterbanana.desktop"
install -m644 "$ROOT/packaging/betterbanana-engine.service" "$UNITS/betterbanana-engine.service"
install -m644 "$ROOT/packaging/betterbanana-health.service" "$UNITS/betterbanana-health.service"
install -m644 "$ROOT/packaging/betterbanana-vocal.service"  "$UNITS/betterbanana-vocal.service"
install -Dm644 "$ROOT/packaging/vocal-chain.carxp" "$SHARE/betterbanana/vocal-chain.carxp"

# The stream sink used to come from a PipeWire config file, which only took
# effect after logging out. The engine creates it itself now, so remove the
# file an older install left - only if it is ours - or the next login brings
# the old sink back. Until then the engine leaves that one in place and uses
# it, so nothing changes mid-session.
OLDCONF="$HOME/.config/pipewire/pipewire.conf.d/99-bb-stream.conf"
if [ -f "$OLDCONF" ] && grep -q betterbanana_stream "$OLDCONF"; then
    rm -f "$OLDCONF"
    echo "Removed $OLDCONF - the engine creates the stream sink now."
fi

command -v update-desktop-database >/dev/null && update-desktop-database "$APPS" || true
command -v gtk-update-icon-cache >/dev/null && \
  gtk-update-icon-cache -f -t "$ICONS" 2>/dev/null || true
command -v update-mime-database >/dev/null && update-mime-database "$SHARE/mime" || true

# The stream guard used to be a python service polling every two seconds; the
# engine does that job itself now, on graph events. Retire the old one so the
# two never fight over the same links.
if [ -f "$UNITS/betterbanana-stream-guard.service" ]; then
    systemctl --user disable --now betterbanana-stream-guard.service 2>/dev/null || true
    rm -f "$UNITS/betterbanana-stream-guard.service"
fi
rm -f "$BIN/bb-stream-guard"

systemctl --user daemon-reload
systemctl --user enable betterbanana-engine.service
# Watchdog: the engine can lose every node while still reporting healthy, and
# nothing else in the system notices.
systemctl --user enable betterbanana-health.service
# Restart rather than just start: installing replaces the binary's inode, so a
# service that is already running would keep executing the previous build.
systemctl --user restart betterbanana-engine.service
systemctl --user restart betterbanana-health.service

echo
echo "Installed to $BIN"
echo "Engine:         systemctl --user status betterbanana-engine"
echo "Stream:         bb-ctl stream"
echo "Watchdog:       systemctl --user status betterbanana-health"
echo "$micgain_note"
echo "Make sure $BIN is on your PATH."
echo
echo "Sharing your screen on Discord? Engine -> Discord stream... in the mixer"
echo "sets up the stream bus in one click (or: bb-ctl stream setup)."
