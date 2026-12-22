#!/bin/sh
# LevelUP R36S - dArkOS / ArkOS port launcher (v@VERSION@)
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
APP="$ROOT/levelup"
# SDL 2.30 enumerates the GO-Super pad through udev already; forcing js0 duplicates it.
unset SDL_JOYSTICK_DEVICE
export LEVELUP_RESOURCE_DIR="$APP/resources"
export LD_LIBRARY_PATH="$APP/lib:$APP/lib/ffmpeg-fallback:${LD_LIBRARY_PATH:-}"
export SDL_AUDIODRIVER="${SDL_AUDIODRIVER:-alsa}"
exec "$APP/bin/levelup" "$@"
