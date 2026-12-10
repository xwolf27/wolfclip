# WolfClip

A lightweight clip recorder for FiveM. It records in the background, and one key press saves what just
happened. Built on OBS's recording engine.

**[Download the latest release](https://github.com/xwolf27/wolfclip/releases/latest)**

## What you need

- Windows 10 or 11, 64-bit
- **An AMD or NVIDIA graphics card.** WolfClip records with the card's hardware encoder. Intel graphics
  are not supported. Tested on a Radeon RX 9070 XT at 1440p and 60 fps. NVIDIA cards should work but
  haven't been tested yet.

## Get started

1. Download **WolfClip.zip** from the [latest release](https://github.com/xwolf27/wolfclip/releases/latest).
2. Unzip the whole folder somewhere it can stay. Keep `bin`, `core` and `data` next to `WolfClip.exe`.
3. Double-click **WolfClip.exe**. A wolf icon appears in the tray, next to the clock.
4. Start FiveM. When the icon gets a green dot, it's recording.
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

## Tray icon

| Badge on the wolf | Meaning |
|-------------------|---------|
| Green dot | Recording |
| None | Waiting for FiveM |
| Amber pause bars | Recording is off |
| Blue tick (briefly) | Clip saved |
| Red cross | Something is wrong. Hover over the icon to see what |

## Features

- **Instant clips.** The recording is already encoded, so saving doesn't re-encode anything.
- **Paste into Discord.** Click the "clip saved" popup to copy the clip, then press Ctrl+V.
- **Choose the sound.** Game only (no Discord or music), everything on the PC, or none. Your microphone
  can be recorded too.
- **FiveM or desktop.** Record the game, a monitor, or switch automatically. In desktop mode everything
  on that monitor is recorded, including Discord and browser windows.
- **Preview.** Click the icon, then **Show preview** to see what your clips will contain.

## Settings

Click the tray icon and choose **Settings**:

- Clip length: 15, 30 or 60 seconds, or 2 minutes
- Quality, resolution (4K, 1440p, 1080p or match the game) and 30, 60 or 120 fps
- Sound, microphone, save folder and video format (MP4, MKV or MOV)
- Hotkeys, popup and save sound, start with Windows

### Quality

Higher quality keeps more detail but makes bigger clips. Sizes are for 30 seconds at 1440p and
60 fps on the test card:

| Quality | Looks | 30 s clip |
|---------|-------|-----------|
| Standard | Softer, fine for sharing | smallest |
| High (default) | Good, some smearing in dark or busy scenes | about 30 MB in calm scenes, more in busy ones |
| Ultra | Sharp, keeps gravel, leaves and dark detail | about 155 MB, whatever's on screen |

Standard and High keep a fixed quality, so busy scenes make bigger files. Ultra records at a steady
40 Mbps, so clips stay a predictable size and play back smoothly. If you picked Ultra in an older
version, pick it again to get the new setting.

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

Click the tray icon, choose **Settings > Advanced > Open log folder**, and send the newest log along with what
happened.

## Uninstall

Turn off **Start with Windows** in Settings, exit WolfClip from the tray, then delete its folder. Your
settings and logs are in `%APPDATA%\WolfClip`; delete that too if you don't want to keep them.

## Code signing policy

Releases are **not signed yet**. We are preparing to apply to the SignPath Foundation. Once accepted:
free code signing provided by [SignPath.io](https://about.signpath.io), certificate by
[SignPath Foundation](https://signpath.org).

- Committer and reviewer: [xwolf27](https://github.com/xwolf27)
- Approver: [xwolf27](https://github.com/xwolf27)

**Privacy:** This program will not transfer any information to other networked systems unless
specifically requested by the user or the person installing or operating it. Its clip trigger listens
only on this PC (`127.0.0.1`).

## Licence

[GPL-2.0-or-later](LICENSE). See [third-party components](THIRD_PARTY.md).

## Build it yourself

See the [development notes](docs/DEVELOPMENT.md).
