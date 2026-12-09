# robrun

External ESP for Rob Run. Reads memory from outside the game, draws on a
transparent overlay. No injection, no driver, no DLL.

## Build

1. Go to the **Actions** tab.
2. Click **build** on the left, then **Run workflow** → **Run workflow**.
3. Wait about four minutes. Open the finished run, scroll to **Artifacts**,
   download **RobRun**, unzip it.

## Use

1. Launch Rob Run. Set the display mode to **borderless windowed**.
2. Run `RobRun.exe`. First time, Windows will say "unknown publisher" —
   click **More info** → **Run anyway**.
3. Press **INSERT** in game.

## Keys

| Key | Does |
|---|---|
| INSERT | open / close the menu |
| END | quit |

## Settings

Saved to `%APPDATA%\RobRun\config.json` and reloaded next launch.

Range goes to 600 m. Fade keeps far players dimmer than near ones.
No-recoil is off by default and lives in the second tab.

## FAQ

**It says "waiting" and nothing draws.**
The game is not running, or it is running elevated and we are not. Right-click
`RobRun.exe` → **Run as administrator**.

**Boxes are in the wrong place.**
Wrong game build. The offsets download at startup; if the game patched in the
last hour the published table may still be behind. Wait, or the run repairs
itself next launch.

**Nothing draws in exclusive fullscreen.**
Expected. Use borderless.

**Do I need to re-download every patch?**
No. Offsets are fetched fresh each launch, so the EXE keeps working.

## Risk

It reads memory and never writes to the game. That is the least intrusive kind
of cheat, and it still gets caught by pattern rather than by proof. Expect a
ban eventually, not tomorrow. Nothing here touches your account or your files.

## Layout

    .github/workflows/build.yml   builds the EXE on GitHub's machine
    src/offsets.h                 offset table + live updater
    src/mem.h                     attach, module walk, guarded reads
    src/main.cpp                  overlay, ESP, menu, no-recoil
