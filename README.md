# PokeHub Sync

A 3DS homebrew app that sends the saves of the Pokémon games on the console to
[PokeHub](../../RiderProjects/PokeHub), so they sync without copying files by hand
(PokeHub's roadmap, Phase 16).

What it does now (step 16b): lists the Pokémon 3DS games on the console, on the cartridge
or installed, and reads the chosen game's save to show it can. It only reads saves; it
never writes one.

## Building

The build runs in devkitPro's Docker image, so only Docker is needed:

```sh
./build.sh          # builds pokehub-sync.3dsx
./build.sh clean
```

## Running

- **On a console:** needs custom firmware and the Homebrew Launcher. Copy
  `pokehub-sync.3dsx` to `/3ds/` on the SD card and open it from the Homebrew Launcher.
- **In Azahar:** File → Load File, and pick `pokehub-sync.3dsx`.

Nothing from Nintendo is part of this app, and no save, ROM, key or token belongs in this
repository.
