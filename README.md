# WolfClip

Lightweight replay-buffer clipper for FiveM, built on libobs (OBS's core library).
Captures the game on the GPU, encodes with AMD AMF (AV1/HEVC), keeps the last N seconds
of encoded packets in RAM, and writes an MP4 on a hotkey or an HTTP trigger. No re-encode on save.

## Layout

```
wolfclip/
  CMakeLists.txt
  README.md
  scripts/
    fetch-obs.ps1          # downloads OBS release binaries (libobs.dll, plugins, data)
  third_party/
    obs/                   # OBS source headers + import lib (libobs.lib) go here
    httplib.h              # cpp-httplib single header (localhost trigger API)
  src/
    main.cpp               # entry point, hotkey loop, wiring
    config.h               # all tunables in one place
    obs_engine.h/.cpp      # libobs startup, sources, encoders, replay buffer
    trigger_server.h/.cpp  # 127.0.0.1:47800  POST /clip  -> save replay
  fivem/
    wolfclip_trigger/      # drop into your server's resources folder
      fxmanifest.lua
      client.lua           # listens for kills/downs, pings NUI
      html/index.html      # NUI page that POSTs to the local app
```

## Build (Windows, VS 2022)

1. Run `scripts/fetch-obs.ps1`. It pulls an OBS release, copies the runtime
   (`bin/64bit`, `obs-plugins/64bit`, `data`) next to the exe output, and clones the
   matching OBS source tag for headers.
2. Generate `libobs.lib` from `obs.dll` if the release does not ship one
   (script does this with `dumpbin` + `lib`), or build libobs from source.
3. Drop `httplib.h` from github.com/yhirose/cpp-httplib into `third_party/`.
4. `cmake -B build -G "Visual Studio 17 2022" -A x64` then `cmake --build build --config Release`.

Runtime folder must look like OBS's own install (libobs resolves plugins and data
relative to the exe):

```
build/Release/
  bin/64bit/wolfclip.exe, obs.dll, libobs-d3d11.dll, ...
  obs-plugins/64bit/win-capture.dll, win-wasapi.dll, obs-ffmpeg.dll, ...
  data/libobs/..., data/obs-plugins/...
```

## Pipeline

| Stage   | What                                   | Where it runs        |
|---------|----------------------------------------|----------------------|
| Capture | `game_capture` (hooked, lowest cost)   | GPU                  |
| Convert | RGB to NV12 (`gpu_conversion = true`)  | GPU shader           |
| Encode  | `av1_texture_amf` / `h265_texture_amf` | AMF encoder block    |
| Buffer  | `replay_buffer` output, RAM ring       | CPU, negligible      |
| Audio   | WASAPI desktop + mic, AAC              | CPU, negligible      |

Game capture hooks the game's swapchain, which FiveM allows (it's how OBS works with it).
Do NOT add anything that reads FiveM/GTA memory: anti-cheat will ban.

## Resolution

Presets in `src/config.h`: 2560x1440 (default) or 1920x1080. Run FiveM at the same
resolution as `kRes` so capture needs no scaling. `kOut` can be set lower (e.g. record a
1440p game to 1080p clips) and the GPU handles the downscale.

## Triggers

* Hotkey: F9 saves a clip (in `main.cpp`).
* HTTP: `POST http://127.0.0.1:47800/clip` with optional JSON `{"reason":"kill"}`.
* FiveM resource: only works on servers where you can install it (your own).

## Roadmap

1. MVP: hotkey clip, AV1, 60s buffer.
2. Trigger API + FiveM resource; pre/post roll (wait N seconds after event before saving).
3. Tray UI, settings file, clip browser.
4. Optional: replace libobs with own D3D11 + AMF SDK pipeline once you know exactly what you need.
