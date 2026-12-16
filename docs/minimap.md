# VI HUD minimap (VIMinimap.asi)

`tools/lift.sh` lifts `VIMinimap.asi` together with `GTAIV.exe` when the
plugin sits in the game folder (the 1.0.8.0 build of the plugin, which hooks
the radar at 0x00D498A0). The plugin keeps its own code; only what cannot
work here is replaced:

- `manifest/viminimap.manifest`: MinHook's `MH_Initialize`, `MH_CreateHook`
  and `MH_EnableHook` become host stubs (`src/minimap.cpp`).
- `manifest/gtaiv.manifest`: `replace 00D498A0 Radar`. `Radar()` calls the
  plugin's detour once it has enabled its hook; the detour's call to the
  original runs the lifted radar. Without the plugin it is the lifted radar.
- The plugin loads its PNGs through WIC; x86recomp provides it (`recomp_wic`,
  needs ffmpeg).

Rebuild after lifting (`cmake --build`): CMake sees `generated/gen_viminimap_000.cpp`
and defines `GTAIV_MINIMAP_MODULE`. `GTAIV_MINIMAP=0` turns it off.

Not done: the plugin is fed each frame by `VIMinimap.cs` (ScriptHookDotNet),
which cannot run here. Blips, GPS and wanted tints need a native feeder
calling the plugin's exports `MM_Frame`, `MM_Blips`, `MM_Want` and `MM_Text`.
Untested on a Mac: nothing here has run the game.
