# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Launch the original typhoon.exe under Wine.  The game installation is never
# written to: it is mirrored with symlinks into the data directory, where
# saves and configuration end up.  See docs/wine.md for the reasoning.

APPID=283350
DATA_DIR="${EUROFIGHTER_DATA_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/eurofighter-typhoon}"
GAME_DIR="${EUROFIGHTER_GAME_DIR:-}"
RESOLUTION=1024x768
MODE=desktop
INTRO=no
RUN=game

usage() {
  cat <<EOF
Usage: eurofighter-typhoon-wine [OPTION]... [-- GAME_ARG...]

  --game-dir DIR        Game installation (default: search Steam libraries)
  --data-dir DIR        Wine prefix and saves (default: $DATA_DIR)
  --resolution WxH      3D resolution (default: $RESOLUTION)
  --fullscreen          Change the real display mode instead of using a window
  --intro               Play the intro video (currently hangs, see docs/wine.md)
  --setup               Run the game's own config3dr2000.exe
  --help                Show this help
EOF
}

die() { echo "eurofighter-typhoon-wine: $*" >&2; exit 1; }

while [ $# -gt 0 ]; do
  case "$1" in
    --game-dir|--data-dir|--resolution)
      [ $# -ge 2 ] || die "$1 needs an argument"
      case "$1" in
        --game-dir) GAME_DIR="$2" ;;
        --data-dir) DATA_DIR="$2" ;;
        --resolution) RESOLUTION="$2" ;;
      esac
      shift 2 ;;
    --fullscreen) MODE=fullscreen; shift ;;
    --intro) INTRO=yes; shift ;;
    --setup) RUN=setup; shift ;;
    --help|-h) usage; exit 0 ;;
    --) shift; break ;;
    *) die "unknown option '$1', see --help" ;;
  esac
done

[[ "$RESOLUTION" =~ ^([0-9]+)x([0-9]+)$ ]] || die "invalid resolution '$RESOLUTION'"
WIDTH="${BASH_REMATCH[1]}"
HEIGHT="${BASH_REMATCH[2]}"

find_game() {
  local vdf lib dir
  for vdf in "${XDG_DATA_HOME:-$HOME/.local/share}/Steam/steamapps/libraryfolders.vdf" \
             "$HOME/.steam/steam/steamapps/libraryfolders.vdf"; do
    [ -f "$vdf" ] || continue
    while IFS= read -r lib; do
      [ -f "$lib/steamapps/appmanifest_$APPID.acf" ] || continue
      dir="$lib/steamapps/common/Eurofighter Typhoon"
      if [ -f "$dir/typhoon.exe" ]; then
        printf '%s\n' "$dir"
        return 0
      fi
    done < <(sed -n 's/^[[:space:]]*"path"[[:space:]]*"\(.*\)"[[:space:]]*$/\1/p' "$vdf")
  done
  return 1
}

if [ -z "$GAME_DIR" ]; then
  GAME_DIR="$(find_game)" || die "game not found in any Steam library, use --game-dir"
fi
[ -f "$GAME_DIR/typhoon.exe" ] || die "no typhoon.exe in '$GAME_DIR'"
GAME_DIR="$(realpath "$GAME_DIR")"

mkdir -p "$DATA_DIR"
DATA_DIR="$(realpath "$DATA_DIR")"

export WINEPREFIX="$DATA_DIR/prefix"
export WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d${WINEDLLOVERRIDES:+;$WINEDLLOVERRIDES}"
export WINEDEBUG="${WINEDEBUG:--all}"

# Wine compares timestamps to decide if a prefix needs updating, but those are
# all the same in the Nix store, so keep track of the Wine build here.
WINE_ID="$(realpath "$(command -v wine)")"
WINE_STAMP="$DATA_DIR/.wine-build"
if [ ! -f "$WINEPREFIX/system.reg" ] || [ "$(cat "$WINE_STAMP" 2>/dev/null)" != "$WINE_ID" ]; then
  echo "Setting up Wine prefix in $WINEPREFIX" >&2
  wineboot --update
  wineserver --wait
  echo "$WINE_ID" > "$WINE_STAMP"
fi

# Mirror the installation: real directories, symlinked files.  Files the game
# created itself (typhoon.cfg, players/) are regular files and left alone.
INSTALL_DIR="$WINEPREFIX/drive_c/Typhoon"
mkdir -p "$INSTALL_DIR"
(cd "$GAME_DIR" && find . -type d -print0) | (cd "$INSTALL_DIR" && xargs -0 mkdir -p)
while IFS= read -r -d "" file; do
  if [ -L "$INSTALL_DIR/$file" ] || [ ! -e "$INSTALL_DIR/$file" ]; then
    ln -sfn "$GAME_DIR/$file" "$INSTALL_DIR/$file"
  fi
done < <(cd "$GAME_DIR" && find . -type f -printf '%P\0')

if [ ! -f "$DATA_DIR/.defaults-imported" ]; then
  wine regedit /S 'C:\Typhoon\typhoon_2000.reg'
  touch "$DATA_DIR/.defaults-imported"
fi

if [ "$MODE" = desktop ]; then
  # Without a virtual desktop the game aborts on displays lacking a 640x480 mode.
  DESKTOP='"Desktop"="Typhoon"'
else
  DESKTOP='"Desktop"=-'
fi

# Wine 11.0 hangs in midiOutGetNumDevs() with the default pulse audio driver,
# which freezes the game on every news video.  The alsa driver is fine, and
# still ends up in PipeWire/PulseAudio through the ALSA default device.
#
# The game changes the gamma ramp, which on X11 affects the whole monitor and
# not just the window.  NoGamma stops the game, UseXVidMode stops Wine.
REGFILE="$DATA_DIR/launcher.reg"
cat > "$REGFILE" <<EOF
REGEDIT4

[HKEY_LOCAL_MACHINE\\Software\\Rage Software\\Eurofighter Typhoon\\1.00.000]
"InstallPath"="C:\\\\Typhoon"
"PatchVersion"=dword:000003e8

[HKEY_CURRENT_USER\\Software\\Digital Image Design\\Hovis]
"HovAppData"="C:\\\\Typhoon"

[HKEY_CURRENT_USER\\Software\\Digital Image Design\\Typhoon]
"Preferred BPP"=dword:00000020
"Preferred Width"=dword:$(printf %08x "$WIDTH")
"Preferred Height"=dword:$(printf %08x "$HEIGHT")
"maxxrez"=dword:$(printf %08x "$WIDTH")
"maxyrez"=dword:$(printf %08x "$HEIGHT")
"NoGamma"=dword:00000001

[HKEY_CURRENT_USER\\Software\\Wine\\Drivers]
"Audio"="alsa"

[HKEY_CURRENT_USER\\Software\\Wine\\X11 Driver]
"UseXVidMode"="N"

[HKEY_CURRENT_USER\\Software\\Wine\\Explorer]
$DESKTOP

[HKEY_CURRENT_USER\\Software\\Wine\\Explorer\\Desktops]
"Typhoon"="$RESOLUTION"
EOF
wine regedit /S "$(winepath -w "$REGFILE")"

cd "$INSTALL_DIR"
if [ "$RUN" = setup ]; then
  exec wine 'C:\Typhoon\config3dr2000.exe' "$@"
fi
if [ "$INTRO" = no ]; then
  set -- -nointro "$@"
fi
exec wine 'C:\Typhoon\typhoon.exe' "$@"
