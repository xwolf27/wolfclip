# WolfClip

A lightweight clip recorder for FiveM. It records in the background, and one key press saves what just
happened. Built on OBS's recording engine.

**[Download the latest release](https://github.com/xwolf27/wolfclip/releases/latest)**

## What you need

- Windows 10 or 11, 64-bit
- **An AMD or NVIDIA graphics card.** WolfClip records with the card's hardware encoder. Intel graphics
  are not supported. Tested on a Radeon RX 9070 XT. NVIDIA support is new and not yet tested on a card,
  and the v0.1.0 download is AMD only.

## Get started

1. Download **WolfClip.zip** from the [latest release](https://github.com/xwolf27/wolfclip/releases/latest).
2. Unzip the whole folder somewhere it can stay. Keep `bin`, `core` and `data` next to `WolfClip.exe`.
3. Double-click **WolfClip.exe**. A dot appears in the tray, next to the clock.
4. Start FiveM. When the dot turns green, it's recording.
5. Press **F12** to save the last 60 seconds.

Clips go to `Videos\WolfClip`.

**Windows warns about an unknown publisher?** The app isn't signed. Choose **More info > Run anyway**.

**Nothing happens when you open it?** Install the
[Microsoft Visual C++ Redistributable (x64)](https://aka.ms/vs/17/release/vc_redist.x64.exe).

## Hotkeys

| Key | Does |
|-----|------|
| **F12** | Save a clip |
| **F11** | Take a screenshot |
| **Ctrl+F10** | Start or stop recording |
| **Ctrl+F11** | Switch between FiveM and desktop |

You can change them in Settings. If Steam also takes screenshots with F12, change the key in Steam or
in WolfClip. While WolfClip runs, F11, Ctrl+F10 and Ctrl+F11 don't reach the game.

## Tray dot

| Colour | Meaning |
|--------|---------|
| Green | Recording |
| Amber | Waiting for FiveM |
| Grey | Recording is off |
| Blue | Recording, but with a different video format than the one chosen |
| Red | Something is wrong. Hover over the dot to see what |

## Features

- **Instant clips.** The recording is already encoded, so saving doesn't re-encode anything.
- **Paste into Discord.** Click the "clip saved" popup to copy the clip, then press Ctrl+V.
- **Choose the sound.** Game only (no Discord or music), everything on the PC, or none. Your microphone
  can be recorded too.
- **FiveM or desktop.** Record the game, a monitor, or switch automatically. In desktop mode everything
  on that monitor is recorded, including Discord and browser windows.
- **Preview.** Right-click the dot, then **More > Show preview** to see what your clips will contain.

## Settings

Right-click the tray dot and choose **Settings**:

- Clip length: 30 seconds, 60 seconds or 2 minutes
- Quality, resolution (1440p, 1080p or match the game) and 60 or 120 fps
- Sound, microphone, save folder and video format (MP4, MKV or MOV)
- Hotkeys, popup and save sound, start with Windows

More options are in `config.json`, listed in the [development notes](docs/DEVELOPMENT.md#settings).

## Is it safe with anti-cheat?

WolfClip captures the game the same way OBS does: it loads OBS's own signed capture file, unmodified,
into the game. It does not read or write game memory. No one can promise how a particular server or
anti-cheat will react.

## Automatic clips (server owners)

If you run your own FiveM server, the resource in this repo can save clips on kills and deaths:

1. Copy `fivem/wolfclip_trigger` into the server's `resources` folder.
2. Add `ensure wolfclip_trigger` to `server.cfg`.
3. Pick the events in `config.lua`.

Don't add scripts or mods to your game to use this on other people's servers. WolfClip works there
without it: just press F12.

Stream Deck and macro tools can save a clip too, with `POST http://127.0.0.1:47800/clip`.

## Something not working?

Right-click the tray dot, choose **More > Open log folder**, and send the newest log along with what
happened.

## Build it yourself

See the [development notes](docs/DEVELOPMENT.md).
