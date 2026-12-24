# Menu themes on a PC

(AI-assisted) `preview.cpp` draws the menu themes (`ps4/vm/MenuThemes.cpp`) without a PS4: the same ImGui calls go to
a small software rasterizer that writes PNG files. It is not part of the PS4 build.

```
preview <font.ttf> <art folder> <library.txt> <output folder> [fonts folder] [stage|index|crossbar|stress|all]
```

- `library.txt`: one game per line, `SLES_511.56|title` (the OPL name without the ending).
- Art folder: PNG files with OPL names (`SLES_511.56_BG.png`, `_LGO`, `_SCR`, `_SCR2`, `_COV`). Game artwork never goes
  into this repository.
- `stress` draws 6000 frames with random input and reports draw commands, vertices, textures and leaked pictures.

Compile `preview.cpp`, `ps4/vm/MenuThemes.cpp` and the ImGui sources in `3rdparty/imgui` as C++17, with `ps4/vm`,
`3rdparty/imgui/include` and the folder of `stb_image.h` on the include path.

## Adding a theme

1. Add it to `PS4Theme::Id`, `Name`, `FromName`, `Pages` and `Home` in `ps4/vm/MenuThemes.cpp`.
2. Draw it in `DrawLauncher`, `DrawPause` and `DrawLoading`. Use `MenuCanvas.h`, keep text at 24 px or more (1080p) and
   never touch files: ask for pictures through `ArtSource`.
3. Add its name to the "Theme" option in `ps4/vm/SettingsPS4.cpp`.
