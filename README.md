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

## Tools

`typhoondat` lists and extracts the game's archives, `typhoonview` shows its 3D
models and `typhoonworld` flies over its map of Iceland. `typhoonfly` puts the
Typhoon into that world to be flown with keyboard or gamepad. All of them only read
the game files.

    nix run .#typhoonview                  # finds the Steam installation itself
    nix run .#typhoonview -- obj/aircraft/tornado/hmf/tornado.hmf
    nix run .#typhoonworld
    nix run .#typhoonworld -- --place Akureyri --time 18:00
    nix run .#typhoonfly                   # take off from Keflavik
    nix run .#typhoonfly -- --altitude 2000 --airfield Akureyri
    nix run .#typhoonfly -- --view cockpit --altitude 700
    nix run .#typhoondat -- list typhoon.dat '*.hmf'
    nix run .#typhoondat -- extract typhoon.dat -o out --png
    nix run .#typhoondat -- obj typhoon.dat -o out obj/aircraft/typhoon/hmf/typhoon.hmf

Use `--help` for all options and the keys of the viewers. Without Nix, build them
with CMake, a C++23 compiler, SDL3 and OpenGL.

### Weapons and the monster

`typhoonfly` has a cannon (Space), missiles (M) and X and Z to select a target.
`--help` lists everything, including the gamepad. Hostile aircraft do not shoot
back yet, but the giant lizard near the start does. It is almost a kilometer tall.
Its plates glow for four seconds before it breathes, and the breath can hardly
follow, so turn away as soon as you see it. Landing and stopping reloads the weapons and repairs
the aircraft. `--no-monster` leaves it at home.

### Virtual reality

    nix run .#typhoonfly -- --vr

This needs a running OpenXR runtime with OpenGL, such as SteamVR, Monado or
WiVRn. It starts in the cockpit, the other views work as well. C or a click with
the left stick makes the current position of the head the center. Keyboard and
gamepad are the same as without a headset, controllers for the hands are not
supported. The window needs the focus and shows what the left eye sees.

SteamVR needs GLX, so an X11 window is used if possible. Its runtime also loads
`libuuid`, `libGL`, `libEGL` and `libvulkan` by name, which are not in the usual
places on NixOS: the package has them in the search path of the program, the
development shell in `LD_LIBRARY_PATH`. If it still does not start, the reason
is in `logs/xrclient_typhoonfly.txt` of Steam.

To see what a headset would show without having one, here with the head turned to
the right by 30 degrees:

    nix run .#typhoonfly -- --vr-simulate 30,0,0

### Own models

The monster is not from the game. It is a Wavefront OBJ file, which Blender and
most other 3D programs can write. To use another one, or to look at it:

    nix run .#typhoonfly -- --monster my-model.obj --view monster
    nix run .#typhoonview -- my-model.obj

- One unit is a meter, Y is up and the model faces Z. These are the defaults of
  Blender for something that faces its front view.
- Materials come from the `.mtl` file: `Kd`, `Ke`, `d` and `map_Kd` with a PNG or
  BMP file.
- A `.rig` file with the same name connects the objects of the model with lines
  such as `joint head body 0 86 7`: name, parent (`-` for none) and the point
  around which it turns, in the coordinates of the OBJ file.
- Objects called `body`, `head`, `jaw`, `arm_l`, `arm_r`, `leg_l`, `leg_r` and
  `tail1` to `tail9` get animated, the material `plate` glows before it breathes.
  All of this is optional.

`data/models/kaiju.*` is an example, `tools/make_kaiju.py` makes it.

## Roadmap

1. Run the original under Wine: see [docs/wine.md](docs/wine.md)
2. Reverse engineer the data formats: see [docs/formats.md](docs/formats.md)
3. Asset extractor, model and terrain viewer: done, see above
4. Native C++ port with SDL3 and OpenGL or Vulkan: started with `typhoonfly`, in
   which one can fly, take off and land, from the original cockpit or from
   outside, among patrols and transports that follow their routes. There are
   weapons and a monster to use them on, but hostile aircraft do not shoot back
   yet. The flight model is a new one based on published figures, not that of the
   original.
5. Gamepads and VR through OpenXR: work in `typhoonfly`, see above
