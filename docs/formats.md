# Data formats

Everything here was worked out from the Steam version of the game and is
implemented in `src/`, unless marked as open. All of the 13920 files in
`typhoon.dat` are accounted for, and every mesh, material, texture, height map,
hierarchy and animation in it passes the parsers. Numbers are little-endian.

## Overview

| Type | Count | Content |
|------|-------|---------|
| `.fvf` | 6157 | Mesh, vertices in Direct3D layout |
| (none), in `mats\` | 1667 | Material |
| `.dds`, `.bmp` | 583, 473 | Textures (DXT1, DXT2, DXT3), GUI and scene images |
| `.dmf` | 1869 | Text: levels of detail of one part |
| `.hmf` | 316 | Text: hierarchy of parts, i.e. a whole model |
| `.ani` | 163 | Text: keyframes for the parts of a hierarchy |
| `.dem` | 1182 | Height map of a terrain tile |
| `.wav` | 336 | Sound |
| `.ase` | 43 | 3ds Max text export, used for the cameras of cutscenes |
| other | 1131 | Text (campaign, weapons, GUI, news, translations), 3 forgotten Word documents, 3 unidentified |

Outside of the archive: `avi/*.asf` is MS-MPEG4 v3 with MP3 audio,
`avi/intro.avi` and `avi/outro*.avi` are Indeo 5 with PCM audio.

A model lives in a base directory such as `obj\aircraft\typhoon\`, with
the subdirectories `hmf`, `dmf`, `bmf` (meshes), `mats` and `textures`.
Cutscenes use `scenes\`, terrain `worlds\ice\`. Text files refer to meshes as
`.bmf`, the game loads the `.fvf` of the same name instead.

## Archive: typhoon.dat, Audio/speech.xfs

| Offset | Type | Content |
|--------|------|---------|
| 0x00 | char[8] | `DID DAT\x1a` |
| 0x08 | u16, u16 | 0x40 (size of the section table), 0xffff |
| 0x0c | u32 | Number of sections, 8 |
| 0x10 | (i32, u32)[8] | Section id and offset, id -1 is unused |

| Section | Content |
|---------|---------|
| 0 | u32 12, u32 number of files, two u32 0 |
| 1 | About 18 bytes per file, looks random. Presumably the encrypted names, the game never reads it |
| 2 | Index: (u32 hash, u32 offset) per file, sorted by hash as a *signed* number |
| 3 | File data |

At its offset, each file has a u32 size, a u32 compression type (0 none, 1 RA)
and the data. The shipped archives do not use compression.

### Names

Only hashes of the names are stored. The path is in lower case with
backslashes, `c` are its `n` signed characters, arithmetic is modulo 2^32:

    hash = sum over j < n-1, j <= i < n of (c[j]+7) (c[j]+j) (c[i]+i) (c[i]+19)
    hash = hash mod 0xEE6B2800

`gui\typhoon.gui` gives 0x0835f3fe.

`typhoondat recover-names` guesses paths from strings in the game and in the
files and keeps those whose hash exists. The result is `data/typhoon.paths`, which
names about three quarters of the files. The rest is extracted as
`unknown/HASH.TYPE`. One file, `pdl\kots6.pdl`, exists a second time as
`pdl\\kots6.pdl`.

## Mesh: .fvf

A memory dump, including stale pointers and uninitialized bytes. Coordinates are
left-handed: x right, y up, z forward. Front faces are clockwise.

| Offset | Type | Content |
|--------|------|---------|
| 0x04 | u32 | Size of everything before the vertices |
| 0x08 | u8 | Number of vertex buffers |
| 0x09 | u8 | Number of materials |
| 0x0a | u16[3] | Number of collision planes, indices, vertices |
| 0x10 | vec3 | Bounding box minimum, maximum at 0x20 |
| 0x30 | vec3, f32 | Center, squared radius |
| 0x78 | | Vertex buffers, 32 bytes each |

Vertex buffer: Direct3D FVF code at +0x10, u16 vertex size at +0x14, u16 vertex
count at +0x16, u16 triangle count at +0x18, u16 submesh count at +0x1a. The FVF
codes in use are 0x12, 0x52, 0x112, 0x152 and 0x252: position and normal,
optionally followed by a color and one or two texture coordinates. Their V
counts from the bottom of the image, unlike usual in Direct3D.

Then, for each buffer, its submeshes of 32 bytes, followed by their u16 indices:

| Offset | Type | Content |
|--------|------|---------|
| 0x00 | u16 | Material, the next two bytes can be garbage (0xadad) |
| 0x04 | vec3, f32 | Bounding sphere |
| 0x14 | u16, u16 | First vertex, number of vertices |
| 0x18 | u16, u16 | Number of indices, number of triangles |

Indices form a triangle list and are relative to the first vertex *of the
submesh*. After that come collision data (planes of 16 bytes, u16 indices, vec3
vertices, mostly in terrain), the vertices of all buffers, and the material
names with 16 bytes each.

The game also has a loader for binary `.bmf` files, none are in the archive.

## Material

A table of (u32 id, u16 offset, u16 size), ended by id 0:

| Id | Content |
|----|---------|
| 6 | Diffuse, ambient, specular, emissive as RGBA floats, power |
| 3 | Older form of the colors: specular, diffuse, emissive as RGB floats, alpha. 252 materials only have this one |
| 5 | Meaning open |
| 4 | Texture stages of 72 bytes, name at +0x28 (16 bytes) |
| 2 | u32 flags, u32 mask of textures |
| 1 | u32 1 |

| Flag | Meaning |
|------|---------|
| 0x4 | No lighting |
| 0x10 | No fog (never used) |
| 0x20 | Additive blending (ONE, ONE), e.g. reflections on glass |
| 0x40 | Alpha blending (SRCALPHA, INVSRCALPHA) |
| 0x100 | Specular highlights |
| 0x200 | Do not write to the depth buffer |
| 0x400 | Use the alpha of the diffuse color, otherwise it is 1 |
| 0x800 | Glow: the color goes into emissive |
| 0x1000 | A third way of blending (never used) |

0x40 is also set on most opaque materials, it only selects how to blend in case
the texture or color is transparent. 0x2 is always set and ignored by the game.

The game looks for the texture as `textures\NAME.dds`, `NAME_AB.dds` and
`NAME_AT.dds`, in that order. `_AB` files are all DXT2 or DXT3 and thus have
gradual alpha, `_AT` files are all DXT1 with on/off alpha. The names presumably
stand for alpha blend and alpha test.

Texture stages (section 4), offsets within the 72 bytes:

| Offset | Type | Meaning |
| --- | --- | --- |
| 0x00 | u32 | Flags, see below |
| 0x04 | u32 | Bit 0: offset, scale and movement are valid, otherwise they are garbage |
| 0x08 | 2 f32 | Offset |
| 0x10 | 2 f32 | Scale |
| 0x18 | 2 f32 | Movement of the texture coordinates, taken to be per second |
| 0x20 | 2 f32 | Meaning open |
| 0x28 | char[16] | Name of the texture |

Flags: 0x8 repeat instead of clamp, 0x80 mipmaps, and for the second stage how it
is combined with the first: 0x100 add, 0x400 multiply, 0x800 blend by a constant
factor (the second texture is not lit), 0x1000 multiply by two. Only two materials
have a second stage: the sea (`seal_m`, blend) and `x_chrhor2` in the cockpit. The
factor of the sea is about 0.2, measured in the game; where it is stored is open.

## Text formats: .dmf, .hmf, .ani

- **DMF**: `LOD mesh.bmf distance`, each mesh is used from that distance on.
  `none` hides the part.
- **HMF**: components (`ComponentShape name file.dmf`) and objects with
  `Identifier`, `ComponentShape`, `Parent` and `Translation` relative to the
  parent. Rotation angles exist, but are 0 in all files.
- **ANI**: one `FrameList` per part, named like the object. A frame is a 3x3 matrix for row vectors and a translation, both relative to the parent. The
  game plays those of vehicles with 10 frames per second. Cutscene scripts set
  their own speed with `FPS`, mostly 30, the default is 60.

The game places control surfaces by their deflection: 0 is the first frame of
the animation, 1 the last one. Some meshes, like the slats of the Typhoon, are not
in place without that. The tools use the frame with the least rotation as rest
pose if none of the animations reaches the unrotated mesh.

Units: meshes in `obj\` are in meters, but translations in HMF and ANI are in
centimeters. In `scenes\`, both have the same unit.

## World: worlds\ice

The map is Iceland with 100 x 100 tiles of 8500 x 8500 m. X is east, Z is north
and Y is up from sea level, in meters. Everything is described by text files:

- `scripts\800\800.wld`: size of the grid (`LANDSCAPE`), the tile to use for the
  sea (`DEFAULT_TILE`), the environments to load (`ENV`), clouds, roads.
- `environments\NAME.env`: 6986 objects, with names of the airfields and towns.
  `ADDOBJ model.HMF SCALE s AT x, y, z ROT x, y, z`. The height is absolute, a full
  turn is 65536 and the heading is clockwise. The scale is for translations inside
  of the HMF, as meshes already are in meters.
- `scripts\roads.spd`: center lines of roads in km. The roads themselves are part
  of the tiles.
- `sea.dat`: 100 x 100 bytes, 0 for tiles with land.

`bmf\genNNNN.fvf` is the mesh of a tile, `genNNNN.dem` its height map. The number is
row * 100 + column, counted from the south west, and the mesh is relative to the
center of the tile: tile 4033 is centered at x = 33.5 * 8500, z = 40.5 * 8500.

Airfields, towns and fields are flat models (scale 1.00, `overlay.env`), and the
terrain below them is not part of the tile. It is in `burnNNNN.fvf` instead, for
the 260 tiles listed in `burnt.dat` (u32 each).

DEM: u32 sample type (0 u8, 1 u16), u32 width, u32 height, f32 cell width, f32
cell height, the reciprocals of both, samples. The value -2 (0xfe, 0xfffe) seems
to mark missing data (open).

### Airfields

`campaign\airbase.dat` describes 39 airfields. `AIRBASE_TYPE` is the name of the
group `_AF_NAME` in the environments, to which all positions are relative:

- `AIRBASE_NODE` type, size, heading, x, z, number of connections, connections: a
  graph for taxiing with `RUNEND`, `RUNWAY`, `TAXI` and `APRON`
- `RUNWAY` x, z, length, width, heading, number of nodes, nodes: position of the
  center in meters, heading clockwise from north with 65536 for a full turn
- `HELIPAD` size, heading, x, z

### Aircraft and cockpit

The models of aircraft point forward along z. Parts are moved by animations with
100 frames, for `typhoon.hmf`: `elevon_li`, `elevon_lo`, `elevon_ri`,
`elevon_ro` and `foreplanes` (trailing edge down to up), `rudder` (to the right at
the end), `le_flaps`, `air_brake` and `x_wheels` (gear retracted to down).

`scripts\fx.txt` has a `PLANEFX` entry for each aircraft with the offsets of
damage trails, contrails, afterburners and the landing light in meters.

`obj\aircraft\cockpit` is the cockpit in meters with the eye of the pilot at the
origin:

- `hmf\cpt_tst.hmf` is the cockpit itself. The node `X_HORZ` is the ball of the
  artificial horizon, which the game turns with pitch and roll.
- The materials `x_cptmfd` (left), `x_cptmfd2` (center) and `x_cptmfd3` (right)
  are the screens. Their textures only contain dummies, the visible part is
  about 0.165 to 0.835 in both directions, the rest is the frame with buttons.
- Each lamp has a material of its own, such as `x_abrake`, `x_aburn` or `x_gup`.
- `dmf\larm.dmf` and `dmf\rarm.dmf` are the arms. The left one turns around x by
  0.01 (8 throttle - 4) radians, the right one by 0.01 (2 pitch - 4.1) around x and
  0.01 (2 (1 - roll) - 14.269) around z, with all controls from 0 to 1.
- `dmf\d1_1-8.dmf` and `dmf\d2_9-16.dmf` contain nine models each, `d1` to `d9`
  and `d010` to `d018`. These are the stages of the round engine gauges.

### Missions

There are no mission files, the game makes up its missions while playing. These
tables in `campaign\` are used by `typhoonfly`:

- `wptasks.txt` has routes for tasks. `WP_TASK` name, then for each `SUB_ROUTE` a
  list of `POINT` index, x, z, height, index of the next point, command. Positions
  are in meters relative to the target. Each `WINGMAN` line is an aircraft that
  flies this route.
- `pref.txt` lists the aircraft for each `ROLE` in order of preference.
- `callsign.txt` has the callsigns of each aircraft for the USA and Europe, Russia,
  China and Arabia, `NONE` if that side does not have it.

- `cfg\weapons\*.txt` are loadouts: `PYLON` number, weapon. The `.pak` file of an
  aircraft tells which one is for which kind of mission. `typhoonfly` always has
  the missiles of `typhoona2a.txt`.

Others are `baseman.txt` (how often airfields start missions), `sector.txt` (areas
of the front) and `stratval.txt` (value of targets). The highest point of the
terrain is at 3315 m.

In the animations of all aircraft except the Typhoon the landing gear is down at
the start and retracted at the end.

### Weather and time of day

`scripts\800\` has a set of files for `clear` and `cloudy`:

- `.atm`: `FOG_RANGE` start,end in meters (linear), `CLOUDTILE` mesh, height and
  thickness in feet for a closed cover with one mesh per tile, `CLOUDDEF` with the
  name of a `.cld`. The keywords `SKY_*` are not known to the game, and
  `FOG_COLOUR` is overridden by the color of the hour.
- `.cld`: clouds below the cover. `CLOUDMAP` and `HEIGHTMAP` are images with one
  pixel per tile, first the upper and then the lower layer. The color in the map
  selects a `CLOUD`, black is none; a step of gray in the height map is 100 feet.
  The meshes are scaled by 3 (first layer) and 5 (second layer) horizontally.
- `NAME_bot.raw`, `NAME_top.raw`, with the name from `CLOUDTOD`: 24 RGB colors, one
  for each hour and interpolated in between, for a camera below or above the cover.
  The same color is used for the fog, the clouds and the sun.
- `.lts`: lights. The color and direction of the sun are overridden: its elevation
  is always 30 degrees, and it goes around once a day, being in the south at noon.
  The ambient light is a quarter of the color of the sun.
- `.sun`: sun, moon and lens flares, not used by the viewer yet.

The sky is `horz.fvf`, half a dome with vertex colors: gray up to 9 degrees above
the horizon and dark blue from 17 degrees. Below the cover the sky has just the color
of the fog. This was compared with the demo mode of the original game: the sky there is
exactly the color of `clear_cld_bot.raw` for 8:00. The view from above the cover was
not compared.

## Comparison with EF2000

EF2000 (1995) was looked at through its `DID.DAT` and the existing
`tfx3view` and `ef2000-port` projects.

| | EF2000 | Eurofighter Typhoon |
|---|---|---|
| Archive | `DID.DAT`, 8416 files, no magic number | `typhoon.dat`, 13920 files, `DID DAT\x1a`, sections |
| Index | (hash, offset, size), sorted by signed hash | (hash, offset), sorted by signed hash |
| Names | Hashed, but tables of directories and extensions are readable | Hashed, name table unreadable |
| Hash | Of directory number, name, extension number | Of the whole path, different algorithm |
| Compression | RA for 5383 files | RA supported, but unused |
| Models | `.3`: bytecode for a virtual machine that issues draw commands | `.fvf`: static vertex and index buffers |
| Moving parts, damage | Parameters evaluated by the bytecode | HMF hierarchy with ANI keyframes, separate meshes |
| Level of detail | Inside of the `.3` file | List of meshes in a DMF file |
| Visibility | Painter's algorithm, order set by the bytecode | Depth buffer |
| Textures | 256x192, 8 bit with palette (`.tm`, `.col`) | DDS with DXT compression, materials |
| Images | `.lbm` | `.bmp`, `.dds` |
| Music | `.xmi` | No `.xmi` found |
| Configuration | Text in `cfg\` | Text in `cfg\` and many more places |

What stayed is the general idea of the archive (one big file, signed sorted
hashes, RA) and the habit of configuring the game with text files. Of all files,
only one is identical in both games: the weapon list, `cfg\weapons\list.txt`.
Text files also still contain paths of the predecessor, such as
`n:\3dshapes\tfx2\cfg\weapons\`. The 3D formats have nothing in common, so the
EF2000 tools cannot read them and hardly any code can be shared.
