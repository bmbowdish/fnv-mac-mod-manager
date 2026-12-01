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

It works on the game folder used by the port and on the port's settings in
`~/Library/Application Support/fnv-recomp`. It contains no mods and no game files.

## Build

Needs macOS 14 or later and the Xcode command line tools.

```
./build.sh          # builds build/FNV Mod Manager.app
```

Put the app in `Applications`, or next to the game's app. The port's settings window opens it with its Mods button and
tells it where the game is; started on its own, it asks for the game folder once.

## Limits

- Installer scripts (FOMOD) are not run: option folders are offered as a list to tick.
- Windows script extender plugins (`.dll`) inside a mod are not used on the Mac; the port has its own script
  extension, [FNV-Mac-Extension](https://github.com/bmbowdish/FNV-Mac-Extension).
- When two installed mods have the same file, the one installed last is the one in the game.

## License

MIT, Copyright (c) 2026 Braden Bowdish. See `LICENSE`.

Fallout and Fallout: New Vegas are trademarks of ZeniMax Media Inc. This project is not affiliated with or endorsed
by ZeniMax, Bethesda Softworks or Obsidian Entertainment.
