---
title: Console run record
tier: project
status: confirmed
sources:
  - https://github.com/StonedModder/PSDS
updated: 2026-12-15
tags: [ps5, console, devloop, deployment]
---

# Console run record

What was actually done on the console, what it proved, and what it did not.
Firmware 13.60. Host tooling: `ps5_devloop` (`tools/ps5loop.py`), FTP 2120, ELF
loader 9021.

## Deploying a build

Give every test its own title identity. `PPSA99999` is the template placeholder
and is excluded. `make init TITLE_ID=... APP_NAME=...` rewrites the metadata and
coordinates the content id; then `make` produces `dist/<TITLE_ID>/`.

Upload **one file at a time**, preserving relative paths:

```bash
cd dist/<TITLE_ID>
while IFS= read -r f; do
  curl -sS --ftp-create-dirs -T "$f" "ftp://$PS5_HOST:2120/data/homebrew/<TITLE_ID>/$f"
done < <(find . -type f -printf '%P\n')
```

Two traps:

- `curl -T "{a,b,c}"` uploads every file into the title root and silently
  flattens `sce_module/`, `sce_sys/` and `assets/`. The upload looks successful.
- `SITE CHMOD` is accepted by the FTP server but has no effect here. Set modes
  through the upload itself; directories arrive 0777, files 0666.

A finished upload shows the folders *and* the loose files that belong at the
root: `eboot.bin`, `param.json`, `sce_module sce_sys assets`.

## What the console did with it

ShadowMount+ scans `/data/homebrew` and installs on its own. Its log is the
evidence, not the tile:

```
[ACTION] Installing: PSDS Test PPSA07337 (PPSA07337)
[LINK]   nullfs mounted: /data/homebrew/PPSA07337 -> /system_ex/app/PPSA07337
[LINK]   mount.lnk created: /user/app/PPSA07337/mount.lnk
[SHELLCORE] AppInstallAll bridge consumed: PPSA07337 result=0x00000000
NOTIFY: installed game PPSA07337
```

`GET`-style `POST /api/v1/games` on port 10101 then lists the title, and the
tile appears on the Games row.

## Launching: what the tooling can and cannot do

ShadowMount+ has **no launch route** in this build. Reading the JavaScript it
serves at `127.0.0.1:10101` gives the complete set:

```
/api/v1/games            /api/v1/games/info        /api/v1/games/mount
/api/v1/games/unmount    /api/v1/games/uninstall   /api/v1/games/content/uninstall
/api/v1/games/storage/{status,cancel}              /api/v1/games/fakelib
/api/v1/packages{,/install,/queue,/stream,/icon}
```

`/games/launch`, `/api/v1/launch`, `/api/v1/start` answer `unknown API route`.

So a launch is a pad press on the tile. Two facts make that unreliable from an
agent:

- Each `shot` capture adds a screenshot, which opens the system's "Recently
  created" card and takes focus away from the tile row. Every verification step
  creates the thing that eats the next press.
- The Games row reorders with recency, so "three presses right" is not stable
  between attempts.

`seq` takes **space-separated** words, not bracketed groups:
`seq right wait:1200 cross wait:15000`. Brackets are parsed as part of a button
name.

## What this run proved

- The package builds with a fresh identity, uploads intact, and installs
  cleanly: mount, link, `AppInstallAll` all succeed.
- The title is listed and its tile renders in the shell.
- It did **not** prove that the title draws anything. The X01 stub carries no
  drawing code, so an immediate return to the home screen is expected.

## Next gate

Give the title the frame contract before judging it on screen:

1. It unlinks `/app0/devloop-shot` once every few frames.
2. On success it writes a picture of its next frame as a new file into its own
   folder.
3. `tools/ps5loop.py grab --title <name>` sends the newest picture and deletes
   it; register the title in `titles.json`.

That removes the screenshot card from the loop entirely, and it is the same hook
the coverflow needs to be judged frame by frame.

## Pad ownership on this console

`open` reports `klog did not list the controllers: if a real one is connected,
titles read it and not this pad (pad evict DEVICE)`. A physical controller holds
the pad device, so synthetic presses are unreliable: a launch attempt returns to
the home screen with the "Recently created" card holding focus, whichever tile is
under it. Launching by pad therefore needs either the physical controller
disconnected, or one press by the person at the console.

`shot` itself is what creates that card — each capture adds a screenshot. An
agent that verifies by screenshotting keeps manufacturing the thing that blocks
the next press.
