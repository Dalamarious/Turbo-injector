# RR Turbo - what it does on your PC

For players, and for anyone who analyses RR Turbo for an antivirus or security product.

RR Turbo is a mod tool for Total War: ROME REMASTERED (Steam app 885970). It makes the game faster, fixes crashes and adds
options. It is not made by or affiliated with Feral Interactive, SEGA or Creative Assembly. Nothing here is a secret:
the points below can be checked in the program's own behaviour.

## How it works

- `RRTurbo.exe` (the launcher) starts the game through Steam (`steam://rungameid/885970`, the same as Steam's Play
  button), waits for the game process, and loads `rtwturbo.dll` into it with the standard LoadLibrary remote-thread
  method.
- That is also why antivirus programs can react to it: loading a DLL into another process is a technique malware uses
  too. Here it is the whole point - the DLL is the mod.
- The DLL changes the game in memory only, inside the game's own process. It does not touch any other program, and it
  does not change the game's installed files. (ReShade and the RIS shader add-on, below, are the exception: they put
  files in the game's folder, only when you ask for them in the launcher.)

## What is on disk

- The exe carries its files appended to itself. At start it writes them to `%LOCALAPPDATA%\RRTurbo`: the game
  module (`rtwturbo.dll`), the crash reporter's upload address (`crchannel.dll`), data tables and texts, the settings (`.ini` files), translations, AI watch (read-only reports about the game's AI turns) and a text-marker tool for modders.
- Uninstall in the launcher removes that folder, the exe and its README.
- Files it edits outside its own folder: Feral's own preferences file for the game (the game's command line options -
  logging switches and, if chosen, skipping the intro movies). Its own `.ini` files are edited when you change a setting.
- It never writes to the registry. It reads two things from it: where Steam is installed, and whether Windows is set to
  light or dark mode.

## Network

These are RR Turbo's own network connections:

- GitHub releases of the RR Turbo project, to check for a new version. It asks before installing, and checks the
  download's SHA-256 and its signature by RR Turbo's release key before it is used.
- NVIDIA DLSS and AMD FidelityFX runtime files, downloaded from those vendors' official public GitHub repositories when
  the upscaler needs them. The files must carry a valid signature from NVIDIA or AMD, or they are not used.
- ReShade, from reshade.me, only when you ask for it in the launcher.
- The RIS shader add-on, from its public GitHub repository, only when you ask for it.
- A reachability check (an HTTP HEAD request) of the RIS wiki, to decide whether its links are shown.
- An optional page for streamers that listens on 127.0.0.1 only (this PC, not the network). It is off by default.
- The crash reporter is built into the exe (it starts a hidden copy of itself, `RRTurbo.exe --crash-report`). It is off
  unless you agree when it asks at the first start, and it then sends crash reports to the RIS team (a Discord webhook,
  HTTPS). It also reads the Steam Workshop page of each enabled mod, to tell whether the mod is up to date. A separately
  installed RIS Crash Reporter is uninstalled (its own uninstaller) once its settings are taken over.

## Protection RR Turbo has, and why

- It checks that it runs on a genuine Steam copy of the game, with no cheat tools loaded. If not, it turns itself off and
  the game runs as the plain game.
- It checks that its own package files are unmodified (an integrity seal: SHA-256 of every packed file and of the
  launcher). A modified or half-copied package refuses to start.
- Releases are signed with the project's own key (not a Windows code-signing certificate), and the closed modules only
  run as the exact files of a signed release. The launcher's part in this is open and small: just before it loads the
  module it publishes its own file path in a named shared-memory section, `Local\RRTurbo.host.<game process id>`, so
  the module can find the release it came from and check it. Nothing else goes through it.
- The game module (`rtwturbo.dll`) resists debugging and keeps some of its own strings encoded. The launcher
  (`RRTurbo.exe`) does neither: its source is published so that it can be read and checked (see below).

These protect RR Turbo itself. They never touch your security software: RR Turbo never disables, configures or adds
exclusions to any antivirus, and it never runs with administrator rights by itself. The README describes how you can add
an exclusion yourself if your antivirus quarantines RR Turbo; that is your choice and done in Windows Security, not by
RR Turbo.

## Verify a download

- Every release has a `SHA256SUMS.txt` (also in the release notes for the exe and the `.7z`). Compare the file's
  SHA-256 with it, for example in PowerShell: `Get-FileHash RRTurbo.exe -Algorithm SHA256`. Lines starting with
  `packed/` are the files inside the exe, as they are unpacked to `%LOCALAPPDATA%\RRTurbo`.
- Signed builds show the publisher under the file's Properties > Digital Signatures. The code to sign is in place, but
  releases are not signed yet: until they are, an unsigned file is expected, and the SHA-256 is how to check it. Properties >
  Details shows the product name, publisher and version (`rtwturbo.dll` and `RRTurbo.exe` both have them).

## The launcher's source

The source of `RRTurbo.exe` is published for review (see `LICENSE`): anyone may read and analyse it. One file's contents
are withheld, `shared/genuine.h`, because the closed game module shares it; that file says what it does. The game module
and the other packed files are not published. Building the launcher yourself is not offered yet.

## Report a security problem

Use "Report a vulnerability" on the Security tab of the RR Turbo GitHub repository (github.com/Tarnholm/Turbo). The
report is private: only the maintainers see it.
