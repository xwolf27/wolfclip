#pragma once
// Every user setting lives here. Persisted as JSON in %APPDATA%/WolfClip/config.json.
#include <cstdint>
#include <string>
#include <vector>

struct Config {
  // Video canvas. "2160p", "1440p", "1080p" or "auto" (match the hooked game window).
  std::string resolution = "1440p";
  // Clip output size as a percentage of the canvas (100 = no scaling pass).
  int output_scale = 100;
  int fps = 60;                       // 30, 60 or 120
  int adapter = 0;                    // D3D11 adapter index (must be the GPU the game runs on)

  // Encoder. codec is the preferred one; the engine falls back AV1 -> HEVC -> H.264.
  std::string codec = "av1";          // "av1" | "hevc" | "h264"
  std::string rate_control = "CQP";   // "CQP" | "VBR" | "CBR"
  int cqp = 22;                       // used with CQP. AV1 range 0..63, HEVC/H.264 0..51
  int bitrate_kbps = 40000;           // used with VBR/CBR
  int keyint_sec = 1;                 // short GOP = clip starts close to the requested time
  std::string amf_preset = "quality"; // "quality" | "balanced" | "speed" (AV1 also "highQuality")
  int bframes = 0;                    // 0 keeps AMF latency and VRAM use lowest
  // Comma list of encoder ids to treat as unavailable, e.g. "av1_texture_amf".
  // Only for testing the fallback chain.
  std::string skip_encoders;

  // Audio. With mixed_audio_track and both sources on: track 1 = desktop + mic
  // mixed (what players and Discord play), track 2 = desktop, track 3 = mic.
  // Otherwise track 1 = desktop, track 2 = mic.
  bool desktop_audio = true;
  std::string desktop_device = "default";
  // true = capture only the game's own audio (Windows per-process loopback of
  // the window_class process), so Discord, music and browser stay out.
  bool game_audio_only = false;
  bool mixed_audio_track = true;
  bool mic_audio = true;
  std::string mic_device = "default";
  int audio_bitrate_kbps = 192;

  // Capture. "window" matches the GTA window class (survives alt-tab and windowed mode),
  // "any_fullscreen" hooks whatever fullscreen app is in front.
  // What the clips show: "game" (FiveM via game_capture), "desktop" (a
  // monitor, via Windows desktop duplication or Windows Graphics Capture, no
  // hook) or "auto" (game while it is running, desktop otherwise).
  std::string capture_source = "game";
  std::string desktop_monitor;        // empty = primary, or a device name like \\.\DISPLAY2
  bool desktop_cursor = true;
  std::string capture_mode = "window";
  std::string window_class = "grcWindow";
  bool capture_cursor = false;
  bool record_only_when_hooked = true;  // no encoding while the game is not running

  // Replay buffer.
  int buffer_seconds = 60;
  int buffer_max_mb = 4096;
  std::string clip_dir;               // empty = %USERPROFILE%/Videos/WolfClip
  std::string filename_format = "FiveM %CCYY-%MM-%DD %hh-%mm-%ss";
  // Clip file container: "mp4" | "mkv" | "mov". Packets are remuxed, never re-encoded.
  std::string container = "mp4";
  bool mp4_faststart = true;          // index at the front: previews and streams before full download
  std::string screenshot_format = "png";  // "png" (lossless) | "jpg" (quality 95, smaller)
  std::string screenshot_dir;         // empty = <clip folder>/Screenshots

  // Triggers.
  int post_roll_ms = 4000;            // event triggers: keep recording this long before saving
  int merge_max_ms = 20000;           // bursts merge into one clip, capped at this extension
  std::string hotkey_clip = "F12";
  std::string hotkey_toggle = "Ctrl+F10";
  std::string hotkey_screenshot = "F11";  // full canvas resolution image
  std::string hotkey_switch = "Ctrl+F11"; // flick between FiveM and desktop
  // If another app already owns a hotkey, also watch the keyboard with a
  // low-level hook in this process (no DLL, nothing injected) until the key
  // can be registered. Never blocks the key from reaching other apps.
  bool hotkey_fallback_hook = true;
  int port = 47800;

  // UI and startup.
  bool notify_on_save = true;
  bool sound_on_save = true;          // short tone on save, low tone on failure (toasts hide in fullscreen)
  bool start_with_windows = false;    // HKCU Run entry
  bool arm_on_launch = true;          // start the replay buffer as soon as WolfClip starts
  bool preview_enabled = true;        // preview window draws the canvas (off = no GPU cost)

  // Helpers.
  void validate();                    // clamp and normalise every field
  std::string effectiveClipDir() const;
  std::string effectiveScreenshotDir() const;
  bool load(const std::string& path, std::string* err);
  bool save(const std::string& path, std::string* err) const;
};

namespace paths {
std::string appDir();     // %APPDATA%/WolfClip (created on first call)
std::string configFile(); // appDir()/config.json
std::string logDir();     // appDir()/logs
}

// "Ctrl+Shift+F9" -> MOD_* flags and VK code. Returns false if unparseable.
bool parseHotkey(const std::string& s, unsigned& mods, unsigned& vk);
std::string formatHotkey(unsigned mods, unsigned vk);

// UTF-8 <-> UTF-16 for Win32 calls.
std::wstring widen(const std::string& s);
std::string narrow(const std::wstring& s);
