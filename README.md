# PokeHub Sync

A 3DS homebrew app that sends the saves of the Pokémon games on the console to
[PokeHub](../../RiderProjects/PokeHub), so they sync without copying files by hand
(PokeHub's roadmap, Phase 16).

What it does now (step 16c): lists the Pokémon 3DS games on the console, on the cartridge
or installed, and sends the chosen game's save to PokeHub as a new backup (labelled
"Do 3DS"). It only reads saves; it never writes one.

The first time a game is sent, the app shows a code to approve in PokeHub's sign-in page on
another device (sign-in by code, through PokeHub's `api/games/device/*`). The console then
keeps that game's sign-in in `/3ds/pokehub-sync/<client id>.token` on the SD card; X on the
game forgets it.

PokeHub's address defaults to `http://192.168.0.100:5100/api/`. To use another, put it on
the first line of `/3ds/pokehub-sync/server.txt` on the SD card.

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
