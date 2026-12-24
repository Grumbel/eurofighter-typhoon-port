# Eurofighter Typhoon on Linux

An effort to bring *Eurofighter Typhoon* (Digital Image Design / Rage, 2000) to
Linux. You need your own copy of the game, e.g. from
[Steam](https://store.steampowered.com/app/283350). No game data is included.

    nix run .                              # finds the Steam installation itself
    nix run . -- --game-dir /path/to/game
    nix run . -- --resolution 1280x960
    nix run . -- --help

The game starts in a demo flight: **click the mouse** to get to the player
selection, type a name into the field at the bottom and press OK.

Saves and the Wine prefix live in `~/.local/share/eurofighter-typhoon`. The game
installation itself is never modified.

## Roadmap

1. Run the original under Wine: see [docs/wine.md](docs/wine.md)
2. Reverse engineer the data formats: see [docs/formats.md](docs/formats.md)
3. Asset extractor and model viewer
4. Native C++ port with SDL3 and OpenGL or Vulkan
5. Gamepads, VR through OpenXR and other enhancements
