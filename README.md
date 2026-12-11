# RR Turbo launcher: source for review

This is the source of `RRTurbo.exe`, the launcher of RR Turbo, a mod tool for Total War: ROME REMASTERED (Steam app
885970). The launcher is the program that loads RR Turbo into the game (the "injector"). It is published so that anyone
(players, antivirus analysts, Microsoft's submission reviewers) can read what it does on a PC.

It is here to be read, not built: see `LICENSE`. RR Turbo itself, the game module `rtwturbo.dll`, is not published.

## What the launcher does

It starts the game through Steam, waits for the game process, and loads `rtwturbo.dll` into it with the standard
LoadLibrary remote-thread method. Around that it has a settings window, a crash reporter that only sends anything if the
player agreed at the first start, an updater that checks the RR Turbo GitHub releases, and optional downloads (DLSS/FSR
runtimes, ReShade, a shader add-on). `SECURITY.md` describes the files it writes and the network connections it makes.

The launcher contains no anti-debugging or string-hiding code.

## Where to look

| To check | Read |
|---|---|
| How it loads a DLL into the game | `inject()` in `launcher/RRTurbo.cpp` |
| Which process it loads into | `find_game_checked()` in `launcher/RRTurbo.cpp`: only a process with the game's exe name |
| Which DLLs it loads into the game | The calls to `inject()`: `rtwturbo.dll`; `rsload.dll` in `preload_reshade()`, for development only |
| How it checks its own package | `launcher/pack.inc`, `launcher/integrity.inc` |
| How it updates itself | `launcher/update.inc`: an update must carry a valid signature under the key in `launcher/update_key.inc` |
| What the crash reporter collects and sends | `launcher/crashreport.inc` and the `launcher/cr_*.inc` files |
| What it downloads | `launcher/upscaler.inc`, `launcher/reshade.inc`, `launcher/risaddon.inc` |
| Which rights it asks Windows for | `launcher/RRTurbo.manifest`: it does not ask for administrator rights |

## What is not here

- **The game module** (`rtwturbo.dll`) and the other files packed into the release exe, such as AI watch, the settings,
  data tables and translations.
- **`crchannel.dll`**: a small closed DLL that holds the crash reporter's upload address. The crash reporter loads it
  into the launcher's own process, in `default_webhook()` in `launcher/crashreport.inc`.
- **The contents of `shared/genuine.h`**: the check that the game is a genuine Steam copy. The game module shares it. The
  file here says what it does.
- **Development-only additions** (`devlaunch/`, included in `launcher/RRTurbo.cpp` only when the file exists): release
  builds do not have them.
- **The build scripts.**

## Check a download

`python tools/verify_release.py RRTurbo.exe` (Python 3, nothing else needed) checks that a downloaded release is complete
and unaltered, and prints the SHA-256 of the launcher inside it. Compare that with the `stub` line in the release's
`SHA256SUMS.txt`.

This shows that the download matches the release. It does not prove that the release was compiled from this source: that
needs your own build to compare with, which is not offered yet.

## Reporting a security problem

See `SECURITY.md`.
