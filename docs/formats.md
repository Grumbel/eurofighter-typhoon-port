# Data formats

First observations only, nothing here is verified by a working parser yet.

- `typhoon.dat`, `Audio/speech.xfs`: archives starting with `DID DAT\x1a`,
  called "xfs" in the game's debug output. A table of (id, offset) pairs seems to
  start at 0x10, file contents follow from 0x50.
- `typhoon.dat` contains plain text files, among them the key bindings, GUI
  descriptions (`gui\typhoon.gui`) and translations, plus DDS textures.
- `avi/*.asf`: MS-MPEG4 v3 video with MP3 audio.
- `avi/intro.avi`, `avi/outro*.avi`: Indeo 5 video with PCM audio.
