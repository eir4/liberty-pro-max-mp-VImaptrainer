#!/bin/bash
# rebuild.sh: rebuild Liberty Pro Max with your mods, for the Mac, the iPad,
# the iPhone, or both, after the first ./install.sh (and ./install-ios.sh).
#   ./rebuild.sh [--mac] [--ios | --ipad | --iphone | --tv] [--device ID]
#                [--icon FILE] [--no-game] [--lift]
# With neither --mac nor an iOS option: the Mac only.
#   --lift     translate the game's code again. Done by itself whenever the
#              manifests, the lifter's pin, GTAIV.exe or VIMinimap.asi changed
#              since the last time (a stamp in out/lift.stamp).
#   --icon     your own picture as the app's icon (remembered: APP_ICON)
#   --no-game  on iOS, do not check the 15 GB of game files again; the mods
#              and the minimap's files still go
# What it carries over: the mods folder (the Mac reads it where it is; iOS
# gets a copy), and VIMinimap.asi with its VIMinimap/ data when they are in
# the game folder (docs/minimap.md).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
cd "$here"
say() { printf '\n\033[1m==> %s\033[0m\n' "$*"; }
die() { printf '\n\033[31merror:\033[0m %s\n' "$*" >&2; exit 1; }

mac=0 ios=() lift=0 icon= device=() nogame=()
while [ $# -gt 0 ]; do
  case $1 in
    --mac) mac=1 ;;
    --ios) ios=(--ipad) ;;
    --ipad|--iphone|--tv) ios=("$1") ;;
    --device) device=(--device "${2:?--device needs an identifier}"); shift ;;
    --icon) icon=${2:?--icon needs a picture}; shift ;;
    --no-game) nogame=(--no-game) ;;
    --lift) lift=1 ;;
    *) die "unknown option $1 (see the top of this file)" ;;
  esac
  shift
done
[ "$mac" = 1 ] || [ ${#ios[@]} -gt 0 ] || mac=1

[ -f tools/local.env ] && . tools/local.env
. tools/local_env.sh
[ -n "${GTAIV_GAME_DIR:-}" ] && [ -f "$GTAIV_GAME_DIR/GTAIV.exe" ] || die "run ./install.sh first (it remembers the game folder)"
if [ -n "$icon" ]; then
  [ -f "$icon" ] || die "no icon picture at $icon"
  set_local APP_ICON "$icon"
  APP_ICON=$icon
  export APP_ICON
fi

# The runtime library: the commit named in X86RECOMP (install.sh does this too,
# but a rebuild after a pull must not keep an older checkout).
pin=$(cut -d' ' -f2 X86RECOMP)
if [ -d vendor/x86recomp/.git ] && [ "$(git -C vendor/x86recomp rev-parse HEAD)" != "$pin" ]; then
  say "x86recomp -> ${pin:0:7}"
  git -C vendor/x86recomp fetch --quiet origin liberty || die "could not fetch x86recomp"
  git -C vendor/x86recomp checkout --quiet "$pin" || die "x86recomp has no commit $pin"
fi

# The translated code: again when what it is made from changed.
stamp_now=$( { cat manifest/*.manifest manifest/native.list tools/lift.sh X86RECOMP;
               [ -f "$GTAIV_GAME_DIR/VIMinimap.asi" ] && cat "$GTAIV_GAME_DIR/VIMinimap.asi";
               git rev-parse HEAD:symbols 2>/dev/null || true; } | shasum -a 256 | cut -d' ' -f1)
if [ "$lift" = 1 ] || [ ! -f out/lift.stamp ] || [ "$(cat out/lift.stamp)" != "$stamp_now" ] || [ ! -d generated/native ]; then
  say "The game's code (changed since the last time)"
  tools/lift.sh
  mkdir -p out && printf '%s' "$stamp_now" > out/lift.stamp
else
  say "The game's code: unchanged, kept"
fi

if [ "$mac" = 1 ]; then
  say "Mac"
  cmake --preset release > /dev/null
  cmake --build --preset release
  app="out/build/release/Liberty Pro Max.app"
  [ -d "$app" ] || die "the build made no app: $app"
  # The icon: the build puts it in only when it links the game anew.
  if [ -n "${APP_ICON:-}" ] || [ ! -f out/icons/AppIcon.icns ]; then
    icon_args=(); [ -n "${APP_ICON:-}" ] && icon_args=(--icon "$APP_ICON")
    { python3 -m venv out/venv && out/venv/bin/pip -q install pillow &&
      out/venv/bin/python -I tools/make_ios_icon.py "$GTAIV_GAME_DIR" out/icons --mac ${icon_args[@]+"${icon_args[@]}"}; } ||
      echo "No icon could be made: the app keeps the one it has."
  fi
  rm -rf "/Applications/Liberty Pro Max.app"
  ditto "$app" "/Applications/Liberty Pro Max.app"
  if [ -f out/icons/AppIcon.icns ]; then
    mkdir -p "/Applications/Liberty Pro Max.app/Contents/Resources"
    cp -f out/icons/AppIcon.icns "/Applications/Liberty Pro Max.app/Contents/Resources/"
  fi
  codesign --force --sign - "/Applications/Liberty Pro Max.app" > /dev/null 2>&1 || true
  echo "Installed: /Applications/Liberty Pro Max.app"
fi

if [ ${#ios[@]} -gt 0 ]; then
  say "iOS (${ios[0]#--})"
  [ -n "${APPLE_TEAM_ID:-}" ] || die "run ./install-ios.sh TEAM_ID once first (it remembers the team)"
  /bin/zsh ./install-ios.sh "${ios[@]}" ${device[@]+"${device[@]}"} ${nogame[@]+"${nogame[@]}"} "$APPLE_TEAM_ID"
fi
say "Done"
