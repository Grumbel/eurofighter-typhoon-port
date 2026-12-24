# Running under Wine

Tested with Wine 11.0 (`wineWow64Packages.stableFull`) and typhoon.exe 1.0.4.4 from
Steam (build 242461).

## Problems and what the launcher does about them

| Problem | Cause | Handling |
| --- | --- | --- |
| Crash at start, call to address 0 | The game wants a 640x480 fullscreen mode; if the display does not offer one, its fatal error handler calls a NULL pointer | Wine virtual desktop, which emulates the usual modes |
| Settings and saves are lost | `HovAppData` registry value missing (normally set by Steam's `installscript.vdf`) | Value is set, game is mirrored to `C:\Typhoon` |
| Freeze when a news video is played | Wine bug: `midiOutGetNumDevs()` never returns with the pulse audio driver. DirectShow calls it while looking for an audio renderer | `HKCU\Software\Wine\Drivers`, `Audio=alsa` |
| Crash when a news video is played | Wine built without GStreamer (`wineWow64Packages.stable`) has no media splitters, and the game does not handle that | `wineWow64Packages.stableFull` |
| Whole monitor turns dark, also outside the game | The game sets a gamma ramp, which on X11 applies to the entire monitor | `NoGamma=1` in the game's registry key and `UseXVidMode=N` for Wine |
| Black screen instead of the intro | Uses the DirectShow Overlay Mixer (`CLSID_OverlayMixer`), which Wine does not implement | `-nointro` |

`avi/outrowin.avi` and `avi/outrolost.avi`, shown at the end of the campaign, may
be affected by the intro problem as well; this is untested.

The MIDI hang needs nothing but a call to `midiOutGetNumDevs()` to reproduce.
winmm unloads mmdevapi again, whose `DRV_FREE` then waits forever for the
`mmdevapi_midi_notify` thread, which is spinning.

If the monitor is dark because of an older version of the launcher, run
`nix run .#reset-gamma`. `xrandr --gamma` does not help: Wine sets the ramp
through XF86VidMode, which the X server stores separately from RandR's gamma, and
`xrandr` reports a gamma of 1.0 even while the dark ramp is loaded.

## Input

DirectInput joysticks work, an Xbox 360 pad was picked up as joystick 0 without
any setup. Wine also delivers its input while the game is in the background, so
using the pad in another program at the same time will steer and fire here too.

## Status

Played through: player selection, starting a wartime campaign, news videos,
mission roster, take-off and flight from the cockpit. Tested in a virtual
display with software rendering and muted sound. Not tested yet: `--fullscreen`,
audible sound, performance on a real GPU, multiplayer.

If left alone after the start, the game shows a demo mode that flies through the world.
It needs no player or menus, which makes it a good reference to compare the port
with: run it in Xvfb with `--data-dir` set to a temporary directory.

## Command line switches of typhoon.exe

Found in the executable; pass them after `--`. Only those with a description
have been tried.

- `-nointro`: skip the intro video
- `-menu`: developer dialog to select a world
- `-campaign`: crashes at 0x4fbc8a, probably because no player is selected
- `-nosound`, `-nomusic`, `-nospeech`, `-nogui`, `-nohelp`, `-nomission`,
  `-net`, `-stub`, `-qshapes`, `-qstatics`, `-camp_log`, `-lowbandwidth`,
  `-debug_on`, `-debug_graphwindow`, `-debug_textwindow`, `-dumpdxtc`,
  `-fpuexceptions`, `-nokatmai`, `-willamette`, `-forcewillamette`

The game logs through `OutputDebugString`, which is visible with
`WINEDEBUG=-all,+debugstr`.
