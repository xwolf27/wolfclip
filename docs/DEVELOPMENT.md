# WolfClip development notes

Building, internals, the full `config.json` reference and test status. To download and use WolfClip,
see the [README](../README.md).

Lightweight replay-buffer clipper for FiveM on Windows 11, built on libobs (the core of OBS Studio 33.0.3).
It captures the game on the GPU, encodes with AMD AMF or NVIDIA NVENC (AV1, falling back to HEVC and then H.264),
keeps the last N seconds of encoded packets in RAM and writes an MP4 on a hotkey, an HTTP call or a
FiveM event. Saving remuxes the buffered packets. Nothing is re-encoded.

## Build and run

Needs Windows 11, Visual Studio 2022 with the "Desktop development with C++" workload, CMake 3.24+, Git.

```powershell
git clone https://github.com/xwolf27/wolfclip.git
cd wolfclip
powershell -ExecutionPolicy Bypass -File scripts\fetch-obs.ps1
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
build\dist\Release\bin\64bit\wolfclip.exe
```

`fetch-obs.ps1` takes about 2 minutes. It:

1. Finds the latest stable OBS release (or `-Version 33.0.3`), downloads the Windows x64 zip and checks its SHA-256 against GitHub.
2. Copies only the parts WolfClip loads into `third_party/obs/runtime` (about 53 MB).
3. Clones the OBS source at the same tag into `third_party/obs/src` for headers.
4. Builds `third_party/obs/lib/obs.lib` from `obs.dll` with `dumpbin` and `lib` (found through `vswhere`).
5. Downloads cpp-httplib v0.70.0 into `third_party/httplib.h`.

Run it again with `-Force` after an OBS update. The build copies the runtime next to the exe, so
`build\dist\Release` is a self-contained folder you can move anywhere.

A tray icon appears (drawn from the SVGs in `res/icons` at the exact tray size, light or dark to match the taskbar). Its badge shows the state:

| Badge | Meaning |
|-------|---------|
| Pause bars | Recording switched off |
| None | Waiting for the game window |
| Green dot | Buffer running (also on a fallback codec) |
| Blue tick | Clip saved (2.5 s) |
| Red cross | Error (hover for the reason; the log has details) |

The test plan below names the older coloured dots: grey, amber, green, blue, red.

Click it (left or right) for: save clip, start/stop, clips folder, settings, config.json, log folder, exit.

Windows 11 puts new tray icons in the overflow (^). WolfClip pins its own icon to the taskbar the
first time Windows sees its exe (`IsPromoted` under `HKCU\Control Panel\NotifyIconSettings`). If you
drag it back into the overflow, that choice sticks; WolfClip only sets the value while it is unset.

## Runtime layout

OBS 33 changed its packaging: plugins now live in `core/<plugin>/`, not `obs-plugins/64bit`.
libobs finds `data/libobs` relative to the exe, so the exe must sit in `bin/64bit`:

```
build/dist/Release/
  bin/64bit/   wolfclip.exe, obs.dll, libobs-d3d11.dll, libobs-winrt.dll, av*/sw* ffmpeg DLLs,
               obs-ffmpeg-mux.exe (does the remux on save), obs-amf-test.exe, obs-nvenc-test.exe (capability probes)
  core/win-capture/   win-capture.dll + data/ (OBS's signed graphics-hook64.dll, inject-helper64.exe)
  core/win-wasapi/    win-wasapi.dll
  core/obs-ffmpeg/    obs-ffmpeg.dll (AMF encoders, AAC, replay_buffer)
  core/obs-nvenc/     obs-nvenc.dll (NVIDIA encoders; does not load on other GPUs)
  data/libobs/        shaders
```

Only those four plugins are loaded, by explicit path. `obs-outputs` is not needed: `replay_buffer` lives in `obs-ffmpeg`.

## Pipeline

| Stage   | What                                          | Where           |
|---------|-----------------------------------------------|-----------------|
| Capture | `game_capture`, shared texture (no shmem)     | GPU             |
| Compose | one scene; game scaled to fit the canvas      | GPU             |
| Convert | RGB to NV12, `gpu_conversion = true`          | GPU shader      |
| Scale   | optional output scale (bicubic)               | GPU shader      |
| Encode  | AMD `av1/h265/h264_texture_amf` or NVIDIA `obs_nvenc_av1/hevc/h264_tex` | GPU encode block |
| Buffer  | `replay_buffer` output, packets in RAM        | CPU, negligible |
| Audio   | WASAPI desktop or game-only + mic, AAC, up to 3 tracks | CPU, negligible |
| Save    | `obs-ffmpeg-mux.exe` remuxes packets to MP4/MKV/MOV | CPU, about 1 s  |
| Verify  | box/segment structure check, then move into the clip folder | CPU, milliseconds |

Frames never leave the GPU. AMF and NVENC have a hidden fallback: if the texture path fails, they quietly
switch to a CPU-copy encoder and only say so in the log. WolfClip watches the log for that,
treats it as a failure and moves on to the next codec, so the CPU copy is never used.

### Clips are never half-written

- Each clip is written into a hidden `.saving` folder inside the clip folder. It moves into the
  clip folder only after a structure check passes: for MP4/MOV the boxes must chain to the exact
  end of the file and include `ftyp`, `moov` and `mdat`; for MKV the Segment size must match the file.
- A file that fails goes to `damaged\` with a notification, never into the clip folder.
- One save runs at a time. Extra requests are queued (up to 4), not dropped.
- WolfClip names each clip itself and adds ` (2)`, ` (3)` when needed. OBS's replay buffer saves
  with overwrite on, so two clips in the same second would otherwise replace each other.
- Stopping the buffer (settings change, exit) waits up to 30 s for a clip that is still being written.
- After a crash, leftovers in `.saving` are checked at the next start and moved to the clip folder
  or to `damaged\`.
- MKV survives a PC crash mid-save better than MP4. MP4 with fast start is the best choice for sharing.

### Hotkeys

- The hotkeys use `RegisterHotKey`. Windows delivers these whatever window is in front, fullscreen
  games included. OBS instead polls key state every frame, which some games and setups miss.
- If another app already holds the key, WolfClip says so, retries every 5 s, and meanwhile watches
  the key with a low-level keyboard hook in its own process (`hotkey_fallback_hook`). Nothing is
  injected, and the key still reaches other apps.
- On a server that runs the WolfClip resource, it also adds a game key binding, "WolfClip: save clip".
- Windows reserves F12 for debuggers, so no app can register it as a hotkey. WolfClip watches F12
  with its keyboard hook instead (needs `hotkey_fallback_hook`, on by default). The game still gets
  F12; WolfClip only listens. If Steam is set to take screenshots with F12, change that in Steam.
- Keys WolfClip registers normally (F11 by default) are not passed to the game while WolfClip runs.
  If a server uses one of them, pick another key in Settings.
- Screenshots copy one frame from the GPU to RAM per keypress, the same way OBS takes screenshots.
  The recording pipeline is not affected and stays on the GPU. The image is written to a `.part`
  file and renamed when complete.
- A second save request within 1.5 s is ignored, so binding the same key in two places gives one clip.
- `GET /status` reports `"hotkey": "registered" | "fallback_hook" | "unavailable"`.

## Anti-cheat

`game_capture` works the way OBS does: it loads OBS's own signed `graphics-hook64.dll` into the game
to share the swapchain texture. WolfClip ships that file unmodified from the official release zip
and never builds or injects anything of its own. It does not read or write game memory. The FiveM
resource uses only public natives and game events. Never replace the files in
`core/win-capture/data`.

## FiveM or desktop

WolfClip can clip FiveM (game capture) or a whole monitor (OBS monitor capture: Windows desktop
duplication or Windows Graphics Capture, chosen by OBS; GPU only, no hook, nothing injected).
Flick between them with Ctrl+F11, the "Show desktop" / "Show FiveM" button in the preview window,
or the tray menu. Auto mode clips FiveM while it runs and the desktop otherwise.

Both sources sit in one scene and switching only changes which one is visible, so the buffer keeps
running. The part of the buffer recorded before the switch still shows the old source. A hidden monitor
capture is shut down completely by OBS, so clipping FiveM costs nothing extra. In desktop mode
everything on that monitor is recorded, including Discord or browser windows.

## Preview window

Tray popup > Show preview, or start WolfClip again while it runs. The window shows exactly what the
clips contain, drawn by libobs straight from the GPU like the OBS preview (no copy to RAM), with a
status line underneath: recording state, size, fps, encoder, buffered seconds and the hooked game.

"Disable preview" stops the drawing completely (the display is destroyed, so it costs nothing) but
keeps the window and status line. WolfClip remembers the choice (`preview_enabled`). Closing the
window also stops it. It cannot show over a game in exclusive fullscreen; use a second monitor or
check your setup before playing.

The preview window is excluded from screen capture (`WDA_EXCLUDEFROMCAPTURE`), so desktop mode never
records it and there is no endless mirror. It also stays out of screenshots and Discord screen shares.

## Settings

Everything is in `%APPDATA%\WolfClip\config.json`, written with defaults on first run. The settings
dialog covers the common fields; edit the file for the rest. Changes are picked up within a second,
no restart needed:

| Change | Effect |
|--------|--------|
| clip folder, post-roll, merge window, hotkeys, port, notifications | applied live |
| capture mode, window class, audio devices | applied live (`obs_source_update`) |
| container, fast start, sound, game-only audio | applied live (next clip) |
| codec, rate control, CQP, bitrate, preset, keyframe interval, audio tracks, mixed track, buffer length | buffer restarts; buffered footage is dropped |
| resolution, output scale, fps | buffer stops, video resets, buffer restarts |
| adapter | needs an app restart |

| Key | Default | Notes |
|-----|---------|-------|
| `resolution` | `1440p` | `1440p`, `1080p`, or `auto` (match the game window; resets video when the game size changes) |
| `output_scale` | `100` | 100, 75, 67 (1440p to 960p), 50 |
| `fps` | `60` | 60 or 120 |
| `codec` | `av1` | `av1`, `hevc`, `h264`. Falls back AV1 > HEVC > H.264 and says so in a notification |
| `rate_control` | `CQP` | `CQP`, `VBR`, `CBR` |
| `cqp` | `22` | lower is better quality and bigger files. Settings' Quality sets Standard CQP 28, High CQP 22, Ultra VBR 40000 kbps |
| `bitrate_kbps` | `40000` | VBR/CBR only |
| `amf_preset` | `quality` | `quality`, `balanced`, `speed`, `highQuality` (AV1 only on AMD). Also used on NVIDIA: p5, p4, p2, p6 |
| `keyint_sec` | `1` | |
| `bframes` | `0` | |
| `skip_encoders` | empty | comma list of encoder ids to treat as unavailable; for testing the fallback |
| `buffer_seconds` | `60` | |
| `buffer_max_mb` | `4096` | safety cap on buffer RAM |
| `clip_dir` | empty | empty means `%USERPROFILE%\Videos\WolfClip` |
| `post_roll_ms` | `4000` | event triggers keep recording this long before saving |
| `merge_max_ms` | `20000` | a burst of triggers becomes one clip, extended at most this far past the first |
| `hotkey_clip` | `F12` | saves right away (no post-roll) |
| `hotkey_screenshot` | `F11` | full canvas resolution image (2560x1440 with the 1440p preset, whatever the clip scale) |
| `screenshot_format` | `png` | `png` (lossless) or `jpg` (quality 95, much smaller) |
| `screenshot_dir` | empty | empty means `Screenshots` inside the clip folder |
| `hotkey_toggle` | `Ctrl+F10` | start/stop recording |
| `port` | `47800` | bound to 127.0.0.1 only |
| `capture_source` | `game` | `game` (FiveM), `desktop` (a monitor), `auto` (FiveM while running, else desktop). Applied live |
| `desktop_monitor` | empty | empty = primary monitor, or a device name such as `\\.\DISPLAY2` |
| `desktop_cursor` | `true` | show the mouse pointer in desktop mode |
| `hotkey_switch` | `Ctrl+F11` | flick between FiveM and desktop |
| `capture_mode` | `window` | `window` matches `window_class` (GTA's `grcWindow`); `any_fullscreen` hooks whatever is fullscreen |
| `record_only_when_hooked` | `true` | no encoding while the game is not running (FiveM mode only) |
| `desktop_audio`, `mic_audio` | `true` | |
| `mixed_audio_track` | `true` | with both on: track 1 = desktop + mic mixed, track 2 = desktop, track 3 = mic |
| `game_audio_only` | `false` | desktop track carries only the game (Windows per-process loopback of the `window_class` process). Discord, music and browser stay out. Turns `desktop_audio` on by itself |
| `container` | `mp4` | `mp4`, `mkv`, `mov` (AV1 clips use MP4 when `mov` is set) |
| `mp4_faststart` | `true` | index at the front of MP4/MOV, so Discord and browsers preview before the full download |
| `notify_on_save` | `true` | popup when a clip or screenshot is saved. WolfClip draws its own popup (bottom-right of the game's monitor, never takes focus, left out of screen capture) because Windows notifications are often off or hidden while a game runs. Click it to copy the file, then paste with Ctrl+V; the tray menu also has "Copy last clip" |
| `sound_on_save` | `true` | two short rising notes on save, one low note on failure |
| `start_with_windows` | `false` | adds `WolfClip` under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` |
| `arm_on_launch` | `true` | start the replay buffer as soon as WolfClip starts |
| `hotkey_fallback_hook` | `true` | see Hotkeys above |
| `preview_enabled` | `true` | the preview window draws the canvas; the window's "Disable preview" button sets this |

Clips are named `FiveM 2026-12-08 21-14-03 player_kill.mp4` (the reason is appended for API triggers).
Most players and Discord only play track 1, which is why it carries the mix by default. Editors such as
DaVinci Resolve or Premiere show every track. With desktop audio on, the save sound can end up in the
next clip; `game_audio_only` avoids that.

## HTTP API

```powershell
curl.exe -X POST http://127.0.0.1:47800/clip -d "{\"reason\":\"test\"}"
curl.exe -X POST http://127.0.0.1:47800/screenshot
curl.exe http://127.0.0.1:47800/status
```

`GET /status` example:

```json
{"recording":true,"armed":true,"hooked":true,"game":"FiveM_b3258_GTAProcess.exe",
 "encoder":"av1_texture_amf","codec":"av1","encoder_fallback":false,
 "resolution":"2560x1440","canvas":"2560x1440","fps":60,
 "buffer_seconds":60,"buffered_seconds":60,"clip_pending":false,
 "last_clip":"C:/Users/you/Videos/WolfClip/FiveM 2026-12-08 21-14-03 player_kill.mp4","error":""}
```

Safety: the server binds to 127.0.0.1 only, checks the `Host` header (blocks DNS rebinding) and
rejects browser origins other than FiveM's NUI (`https://cfx-nui-*`, `nui://*`). Requests with no
`Origin` header (curl, scripts) are allowed.

## FiveM resource

Optional, and only for a server you run yourself. On other people's servers you cannot install it,
and you should never add client-side scripts or mods there: that is what anti-cheat bans for.
WolfClip does not need the resource. On any server, clip with the hotkey (F12), screenshot with F11, the tray menu, or
anything on your own PC that can send `POST http://127.0.0.1:47800/clip` (Stream Deck, macro keys).
Without the resource there are no automatic clips on kills or deaths.

To use it on your own server: copy `fivem/wolfclip_trigger` into the server's `resources` folder
and add `ensure wolfclip_trigger` to `server.cfg`.
Edit `config.lua` to pick which events trigger a clip: `player_kill`, `npc_kill`, `death`, `command` (`/wclip`).
Other resources can call `exports.wolfclip_trigger:clip('reason')` on the client or
`TriggerClientEvent('wolfclip:clip', playerId, 'reason')` on the server.

## Robustness

| Situation | Behaviour |
|-----------|-----------|
| Game not running | game_capture keeps looking for a `grcWindow` window. The buffer starts when it hooks (amber to green) |
| Game closes or restarts | Buffer keeps running for 15 s, then stops; it starts again on the next hook |
| Game resolution changes | Scene scales the capture into the canvas. With `resolution: auto` the canvas follows the game after 3 stable seconds |
| Encoder unavailable | AV1 > HEVC > H.264, with a notification and a blue icon. If none start, the icon turns red and it retries every 20 s |
| Clip folder missing | Created on save. If it cannot be created, a notification says so |
| Disk full | Checked before saving (estimated clip size + 256 MB). Write errors and a 30 s save timeout also raise a notification |
| Hotkey taken by another app | Notification; pick another in Settings |
| Port in use | Notification; the app keeps running without the API |
| Explorer restarts | Tray icon is re-added |

Logs: `%APPDATA%\WolfClip\logs\` (the last 10 runs), including all libobs output at info level and above.

## Performance

Measured numbers go here after the in-game test (see "Test plan", step 3).

| Config | FPS off | FPS on | Loss | WolfClip CPU | RAM after 60 s | 60 s clip size |
|--------|---------|--------|------|--------------|----------------|----------------|
| AV1 CQP 22, quality, 1440p60 | | | | | | |
| AV1 CQP 22, balanced, 1440p60 | | | | | | |
| AV1 CQP 22, speed, 1440p60 | | | | | | |

Buffer RAM is roughly the size of a full-length clip (bitrate x buffer seconds), plus about 150 MB
for libobs. Expect 200 to 500 MB at 1440p60 AV1 CQP 22 for 60 s; the test confirms it.

Running WolfClip as administrator lets libobs raise its GPU scheduling priority, which helps
capture stay smooth when the game uses 100% of the GPU. Check the log for `D3D11 GPU priority setup success`.

## Test plan

Do these in order. Send back the numbered items under "Report".

### 1. Build and launch

1. Run the build commands above.
2. Start `wolfclip.exe`. A grey or amber dot appears in the tray.
3. Open the log folder from the tray menu.

Report: any build errors (copy the first one), and these lines from the newest log:
`libobs`, `video 2560x1440`, `D3D11`, `adapter`, and any line containing `AMF` or `amf`.

### 2. First clip (no game)

1. Set `"record_only_when_hooked": false` in config.json and save. The dot turns green within a few seconds.
2. Play a YouTube video with sound and talk into the mic for 70 seconds.
3. Press F12. A "Clip saved" notification appears.
4. Open the clip in VLC: Audio > Audio Track should list 2 tracks.
5. Set `record_only_when_hooked` back to `true`.

Report: the clip's length, resolution and codec (VLC: Tools > Codec Information), whether both
audio tracks play, and the `WolfClip: replay buffer running with ...` log line.

### 3. In-game recording and performance

1. Start FiveM at 2560x1440 borderless. The dot turns green within about 5 seconds.
2. Go somewhere GPU-heavy and stand still, facing a fixed direction (for example Legion Square at night, max settings, FPS uncapped, no VSync).
3. Close WolfClip. Record 60 s of FPS with the AMD Adrenalin overlay or CapFrameX: average and 1% low.
4. Start WolfClip, wait for green and 60 more seconds, then record 60 s of FPS again.
5. While it runs, in PowerShell:

   ```powershell
   $c = Get-Counter '\Process(wolfclip)\% Processor Time' -SampleInterval 1 -MaxSamples 30
   ($c.CounterSamples.CookedValue | Measure-Object -Average).Average / $env:NUMBER_OF_PROCESSORS
   (Get-Process wolfclip).PrivateMemorySize64 / 1MB
   ```

6. Press F12 and note the clip's file size.
7. Repeat steps 4 to 6 with `"amf_preset": "balanced"` and then `"speed"` (edit config.json; it reloads by itself).

Report: per preset, FPS average and 1% low (off vs on), CPU % from step 5, MB from step 5, clip size in MB.
Also: does the clip look sharp in fast motion? Any stutter in the clip?

### 4. Triggers

1. With the game running (green dot), from the repo folder:

   ```powershell
   powershell -ExecutionPolicy Bypass -File scripts\smoke-test.ps1
   ```

   It checks the API and its security rules, fires 3 triggers in a row and expects exactly one clip,
   then (if `ffprobe` is on PATH, `winget install Gyan.FFmpeg`) checks the clip's codec, resolution and audio tracks.

Report: the full output.

### 5. FiveM resource

1. Install the resource (see above). In `config.lua` set `Config.Debug = true`.
2. Join the server, press F8, type `wclip`. A clip should save.
3. Kill an NPC or a player. In the F8 console find the `CEventNetworkEntityDamage` line printed for that kill.
4. Die once.

Report: did `/wclip` save a clip; the full debug line for a kill and for a non-fatal hit (so the fatal index can be confirmed);
whether kill and death clips saved; any NUI or CORS errors in the F8 console.

### 6. Robustness

1. Quit FiveM while WolfClip runs. About 15 s later the dot turns amber. Start FiveM again: green.
2. With `"resolution": "auto"`, switch the game to 1920x1080. Within about 5 s `/status` shows `1920x1080`.
3. Set `"skip_encoders": "av1_texture_amf"` in config.json. A "Encoder fallback" notification appears and the dot turns blue; `/status` shows `h265_texture_amf`. Then set it to `"av1_texture_amf,h265_texture_amf,h264_texture_amf"`: the dot turns red. Set it back to `""`.
4. Set `clip_dir` to a folder that does not exist, press F12: the folder is created.

Report: anything that did not behave as described.

## Verified so far

On a Windows 11 25H2 VM (Proxmox, no GPU passthrough, MSVC 17 / VS 2022 Build Tools, OBS 33.0.3):

| Area | Result |
|------|--------|
| `fetch-obs.ps1` in Windows PowerShell 5.1 | all steps work, including `obs.lib` (dumpbin + lib via vswhere) |
| MSVC build, `/W4 /permissive-` | 0 warnings, 0 errors in WolfClip's code; 558 KB exe |
| libobs start, D3D11, plugin loading from `core/` | works |
| Encoder chain | AV1, HEVC, H.264 AMF each reported unavailable, falls through as designed |
| Tray icon, colour states, toasts | work (blue dot on fallback, warning toast on errors) |
| `scripts/smoke-test.ps1` (API, loopback bind, Origin/Host rules, NUI preflight, burst merge, clip streams) | all checks pass |
| Saved clip | 1 MP4 for a burst of 3 triggers, full buffer length, 2 audio tracks, name carries the reason |
| MP4 fast start | `ftyp moov free mdat`, moov before mdat, 3 audio tracks (mix, desktop, mic) |
| MKV container | hot reload to `mkv`, next clip is MKV with 1 video and 3 audio tracks |
| Double save request | two `hotkey` requests 200 ms apart give 1 clip, the duplicate is logged |
| Crash recovery | complete file in `.saving` moved to the clip folder; file cut at 60% moved to `damaged\` ("index points past the media data") |
| Screenshot | F11 (real key press) and `POST /screenshot`: 2560x1440 PNG, full canvas size, no `.part` left |
| F12 clip | real key press through the keyboard hook (Windows refuses `RegisterHotKey` for F12); clip saved and verified |
| Preview | opens from a second launch; draws the canvas letterboxed; Disable/Enable preview works and is saved |
| FiveM or desktop | "Show desktop" button switches to the monitor (preview and F11 screenshot show the desktop), Ctrl+F11 switches back, choice saved |
| Hot reload of resolution, scale and buffer length from config.json | applied within about 1 s |
| Missing clip folder | created on save |
| No encoder available | buffer stops, error in `/status` and a toast; recovers on its own when allowed again |
| Invalid config.json | ignored; keeps running on the last good config |

The VM has no AMD GPU, so the save path was tested with a test-only build
(`-DWOLFCLIP_TEST_CPU_ENCODER=ON`, which allows x264 as a last resort). The normal build never encodes on the CPU.

## Still unverified

NVIDIA (NVENC) has not run on any hardware. It needs a PC with an NVIDIA card: run
`fetch-obs.ps1`, build, and check the log for `replay buffer running with obs_nvenc_`. On laptops
with two GPUs, `adapter` must point at the one the game runs on.

These need the real PC with the RX 9070 XT and the game:

1. The AMF AV1 texture path on the RX 9070 XT (and that it never reroutes to AMF's CPU-copy fallback).
2. game_capture hooking FiveM by the `grcWindow` window class.
3. All performance and RAM numbers.
4. The CEventNetworkEntityDamage fatal argument index (6) on the current game build.
5. NUI `fetch` from inside FiveM to `http://127.0.0.1:47800` (the server side of CORS and Private Network Access is verified by the smoke test; FiveM's actual Origin string is not).
6. Save notifications while the game runs in exclusive fullscreen.
7. Game-only audio (`game_audio_only`) attaching to the FiveM game process.
8. The FiveM key binding "WolfClip: save clip" (only on a server running the resource).
9. The keyboard fallback hook while another app holds the hotkey, and whether FiveM's anti-cheat is fine with it (it is the same kind of hook Discord push-to-talk uses).
7. Settings dialog layout at display scaling above 100%.

## Releasing

1. Set the new version in `CMakeLists.txt` and `res/wolfclip.manifest`, then commit and push.
2. Tag it and push the tag, for example `git tag v0.3.4 && git push origin v0.3.4`.
3. GitHub builds `WolfClip.zip` and attaches it to a draft release (a few minutes).
4. Download the zip, test it, write "What's new" and click **Publish release**.
