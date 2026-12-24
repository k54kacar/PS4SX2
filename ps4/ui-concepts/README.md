# Menu concepts

(AI-assisted) Five working designs for the PS4SX2 launcher and pause menu. Open `index.html` in a browser and use a
controller or the keyboard. Nothing here is part of the PS4 build.

| Concept | Idea | Borrowed from |
| --- | --- | --- |
| Stage | Cover flow on the game's own artwork | PS5SX2's shelf and in-game menu |
| Shelf | A real shelf, everything on one wall | PCSX2's cover grid |
| Crossbar | One cross, sky follows the clock | RetroArch's XMB, the PS3 |
| Index | Fast list with letter rail and details | PCSX2 and DuckStation's list |
| Four buttons | The start screen is the controller | PCSX2's TV start screen, the Wii |

- `draw.js` offers only what `ImDrawList` can do, so a chosen design can be ported to `GameMenu.cpp` call by call.
- No text is smaller than 24 px at 1080p.
- `tools/make-art.py` copies your own OPL artwork into `art/`. That folder is ignored by git: game artwork never goes
  into this repository. Without it the page draws example covers.
- Play history, save states and sizes on the page are examples.
- New compared with the current launcher: Cross continues from the newest save state, L2/R2 jump by letter, and the
  background, logo and screenshot artwork. These need new code on the PS4 as well.
