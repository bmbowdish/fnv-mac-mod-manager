# FNV Mod Manager

A mod manager for the Apple Silicon Mac port of Fallout: New Vegas ([fnv-mac](https://github.com/bmbowdish/fnv-mac)).

- **Add** a mod by dropping a 7z, zip or rar archive, or an unpacked folder, on the window.
- Each mod is kept in its own folder, `Mods/<name>` inside the game folder, laid out like the game's `Data` folder.
  The app finds the part of the download that belongs in `Data` by itself; when a mod ships several option folders
  it asks which to use.
- **Install** copies the mod's files into `Data`. Files it replaces are kept and put back by **Uninstall**. A mod's
  plugins (`.esp`, `.esm`) are turned on in the load order, and loose textures and meshes are allowed to replace the
  game's own (`bInvalidateOlderFiles` in `Fallout.ini`; a setting).
- **Remove** uninstalls a mod and moves its folder to the Trash.
- **Generate LOD** makes the game's distant view (far buildings, pylons, roads, rocks) for the plugins that are
  turned on and installs it as a mod of its own, "Generated LOD". Press it again after adding, removing or
  reordering mods that change the world. It can only show what has a LOD model: installing a set of LOD models
  first (FNVLODGen Resources, for one) nearly doubles what appears in the distance. The generator is `fnv-lodgen`, in the `lodgen` folder (see its README); it
  can also be run on its own from a terminal.
- **Load Order** lists the plugins in `Data`: tick the ones to load and move them into order. Changes are saved as
  they are made. Opened from the port, it also shows which plugins the port's script extension can run.

It works on the game folder used by the port and on the port's settings: `userdata` in the port's folder, or
`~/Library/Application Support/fnv-recomp`, as the port's "Settings and saves" choice says. It contains no mods and
no game files.

## Install

Needs macOS 14 or later and the Xcode command line tools (`xcode-select --install`).

It is a submodule of the port, [fnv-mac](https://github.com/bmbowdish/fnv-mac), at `fnv-mac-mod-manager`. In the
port's folder:

```
git submodule update --init fnv-mac-mod-manager
fnv-mac-mod-manager/build.sh
```

That builds `fnv-mac-mod-manager/build/FNV Mod Manager.app`, where the port's **Mods…** button finds it. It can also
be cloned and built on its own (`git clone https://github.com/bmbowdish/fnv-mac-mod-manager`, then `./build.sh`) and
moved to `Applications` or next to the game's app. Then either:

- open the port (Fallout New Vegas.app) and press **Mods…** in its settings window, which opens this app and tells
  it where the game is; or
- open this app on its own. It asks for the game folder (the one with `FalloutNV.exe` and `Data`) once.

To add a mod, download it from its author's page and drop the archive on the window, then press **Install**.
Archives (7z, zip, rar, and the old `.fomod` packages) and unpacked folders both work, as does a loose Data subfolder
such as `Textures` or `nvse`. A folder that holds several mods side by side (copied out of a Windows game folder, say)
is split: each mod in it is added on its own.

## Limits

- Installer scripts (FOMOD) are not run: option folders are offered as a list to tick.
- Windows script extender plugins (`.dll`) inside a mod are not used on the Mac; the port has its own script
  extension, [FNV-Mac-Extension](https://github.com/bmbowdish/FNV-Mac-Extension).
- When two installed mods have the same file, the one installed last is the one in the game.

## License

GPL-3.0-or-later, Copyright (C) 2026 Braden Bowdish. See `LICENSE`. Versions published before this line changed
were under the MIT license.

Fallout and Fallout: New Vegas are trademarks of ZeniMax Media Inc. This project is not affiliated with or endorsed
by ZeniMax, Bethesda Softworks or Obsidian Entertainment.
