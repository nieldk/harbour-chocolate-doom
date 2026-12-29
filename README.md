# harbour-chocolate-doom

Chocolate Doom 3.1.1 for Sailfish OS. Always landscape, on the side the phone is held.
Two icons: Doom (doom.wad or freedoom1.wad) and Doom II (doom2.wad or freedoom2.wad).
Touch: floating stick (left), look swipe (right). Buttons on the right bar in the
game: M menu, < > weapons, U use, F fire. In menus: M close, B back, Y yes, E enter.
In menus: swipe moves the cursor (repeats while held), tap selects.

## Build and test

On an Apple Silicon Mac with the OrbStack container `sfos-native`:

    scripts/build-rpm.sh
    python3 tests/phone/run_tests.py RPMS/harbour-chocolate-doom-3.1.1-4.aarch64.rpm

The tests play the package in a stand-in for the Sailfish OS compositor. Run them
before anything goes on the phone.

## Repo setup

    git init -b main
    git submodule add https://github.com/chocolate-doom/chocolate-doom chocolate-doom
    git -C chocolate-doom checkout chocolate-doom-3.1.1
    git submodule add https://github.com/libsdl-org/SDL_mixer SDL_mixer
    git -C SDL_mixer checkout release-2.8.2
    git add -A && git commit -m "Initial package"
    git tag 3.1.1-1

Push, then create the OBS package with `_service` (tar_git, revision is the tag).

## Notes

- SDL_mixer is built static and minimal inside the spec (no Jolla package found).
- IWAD goes in ~/.local/share/games/doom/ (no game data shipped).
- Options: `-notouch` disables the overlay, `-touch` forces it, `-touchdebug` prints touch and key events,
  `-rotate 90` or `-rotate 270` fixes the landscape side, `-rotate 0` disables rotation.
- The patch also applies to upstream HEAD a2dfd51.
