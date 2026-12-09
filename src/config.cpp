#include "config.h"

#include <obs.h>
#include <util/platform.h>
#include <util/bmem.h>

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cstring>

std::wstring widen(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
  return w;
}

std::string narrow(const std::wstring& w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string s(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
  return s;
}

static std::string knownFolder(REFKNOWNFOLDERID id) {
  PWSTR p = nullptr;
  std::string out;
  if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p))) out = narrow(p);
  CoTaskMemFree(p);
  for (auto& c : out) if (c == '\\') c = '/';
  return out;
}

namespace paths {
std::string appDir() {
  std::string d = knownFolder(FOLDERID_RoamingAppData) + "/WolfClip";
  os_mkdirs(d.c_str());
  return d;
}
std::string configFile() { return appDir() + "/config.json"; }
std::string logDir() {
  std::string d = appDir() + "/logs";
  os_mkdirs(d.c_str());
  return d;
}
} // namespace paths

template <typename T>
static T clampv(T v, T lo, T hi) { return std::min(std::max(v, lo), hi); }

static std::string lower(std::string s) {
  for (auto& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

void Config::validate() {
  resolution = lower(resolution);
  if (resolution != "2160p" && resolution != "1440p" && resolution != "1080p" && resolution != "auto") resolution = "1440p";
  if (output_scale != 100 && output_scale != 75 && output_scale != 67 && output_scale != 50)
    output_scale = 100;
  fps = fps >= 120 ? 120 : fps >= 60 ? 60 : 30;
  adapter = clampv(adapter, 0, 8);
  // "Game audio only" narrows the desktop track to the game; it reads as a
  // choice of its own, so ticking it on its own must still record the game.
  if (game_audio_only) desktop_audio = true;

  codec = lower(codec);
  if (codec != "av1" && codec != "hevc" && codec != "h264") codec = "av1";
  for (auto& c : rate_control) c = (char)std::toupper((unsigned char)c);
  if (rate_control != "CQP" && rate_control != "VBR" && rate_control != "CBR") rate_control = "CQP";
  cqp = clampv(cqp, 1, 51);
  bitrate_kbps = clampv(bitrate_kbps, 2000, 150000);
  keyint_sec = clampv(keyint_sec, 1, 10);
  if (amf_preset != "quality" && amf_preset != "balanced" && amf_preset != "speed" &&
      amf_preset != "highQuality")
    amf_preset = "quality";
  bframes = clampv(bframes, 0, 3);
  audio_bitrate_kbps = clampv(audio_bitrate_kbps, 64, 320);
  if (desktop_device.empty()) desktop_device = "default";
  if (mic_device.empty()) mic_device = "default";

  capture_source = lower(capture_source);
  if (capture_source != "game" && capture_source != "desktop" && capture_source != "auto")
    capture_source = "game";
  if (capture_mode != "window" && capture_mode != "any_fullscreen") capture_mode = "window";
  if (window_class.empty()) window_class = "grcWindow";

  buffer_seconds = clampv(buffer_seconds, 10, 600);
  buffer_max_mb = clampv(buffer_max_mb, 256, 16384);
  if (filename_format.empty()) filename_format = "FiveM %CCYY-%MM-%DD %hh-%mm-%ss";
  container = lower(container);
  if (container != "mp4" && container != "mkv" && container != "mov") container = "mp4";

  post_roll_ms = clampv(post_roll_ms, 0, 30000);
  // A merged clip must still contain the first event, so cap the extension
  // well inside the buffer.
  merge_max_ms = clampv(merge_max_ms, 0, std::max(0, buffer_seconds * 1000 - 10000));
  unsigned m, v;
  if (!parseHotkey(hotkey_clip, m, v)) hotkey_clip = "F12";
  if (!hotkey_screenshot.empty() && !parseHotkey(hotkey_screenshot, m, v)) hotkey_screenshot = "F11";
  if (!hotkey_switch.empty() && !parseHotkey(hotkey_switch, m, v)) hotkey_switch = "Ctrl+F11";
  screenshot_format = lower(screenshot_format);
  if (screenshot_format == "jpeg") screenshot_format = "jpg";
  if (screenshot_format != "png" && screenshot_format != "jpg") screenshot_format = "png";
  if (!hotkey_toggle.empty() && !parseHotkey(hotkey_toggle, m, v)) hotkey_toggle = "Ctrl+F10";
  port = clampv(port, 1024, 65535);
}

std::string Config::effectiveScreenshotDir() const {
  return screenshot_dir.empty() ? effectiveClipDir() + "/Screenshots" : screenshot_dir;
}

std::string Config::effectiveClipDir() const {
  if (!clip_dir.empty()) return clip_dir;
  return knownFolder(FOLDERID_Videos) + "/WolfClip";
}

// ---- JSON via libobs obs_data (no extra dependency; works before obs_startup) ----

#define FIELDS(X)                                                                        \
  X(resolution, string) X(output_scale, int) X(fps, int) X(adapter, int)                 \
  X(codec, string) X(rate_control, string) X(cqp, int) X(bitrate_kbps, int)              \
  X(keyint_sec, int) X(amf_preset, string) X(bframes, int) X(skip_encoders, string)     \
  X(desktop_audio, bool) X(desktop_device, string) X(mic_audio, bool)                    \
  X(mic_device, string) X(audio_bitrate_kbps, int) X(game_audio_only, bool)              \
  X(mixed_audio_track, bool) X(container, string) X(mp4_faststart, bool)                 \
  X(capture_source, string) X(desktop_monitor, string) X(desktop_cursor, bool) \
  X(hotkey_switch, string) X(capture_mode, string) X(window_class, string) X(capture_cursor, bool)                \
  X(record_only_when_hooked, bool)                                                       \
  X(buffer_seconds, int) X(buffer_max_mb, int) X(clip_dir, string)                       \
  X(filename_format, string) X(post_roll_ms, int) X(merge_max_ms, int)                   \
  X(hotkey_clip, string) X(hotkey_toggle, string) X(hotkey_fallback_hook, bool) X(hotkey_screenshot, string) \
  X(screenshot_format, string) X(screenshot_dir, string) X(port, int) X(notify_on_save, bool) \
  X(sound_on_save, bool) X(start_with_windows, bool) X(arm_on_launch, bool) X(preview_enabled, bool)

static void setField(obs_data_t* d, const char* k, const std::string& v) { obs_data_set_string(d, k, v.c_str()); }
static void setField(obs_data_t* d, const char* k, int v) { obs_data_set_int(d, k, v); }
static void setField(obs_data_t* d, const char* k, bool v) { obs_data_set_bool(d, k, v); }

static void getField(obs_data_t* d, const char* k, std::string& v) {
  if (obs_data_has_user_value(d, k)) v = obs_data_get_string(d, k);
}
static void getField(obs_data_t* d, const char* k, int& v) {
  if (obs_data_has_user_value(d, k)) v = (int)obs_data_get_int(d, k);
}
static void getField(obs_data_t* d, const char* k, bool& v) {
  if (obs_data_has_user_value(d, k)) v = obs_data_get_bool(d, k);
}

bool Config::load(const std::string& path, std::string* err) {
  *this = Config{};
  if (!os_file_exists(path.c_str())) {
    validate();
    return save(path, err);  // first run: write defaults so the user can see them
  }
  obs_data_t* d = obs_data_create_from_json_file_safe(path.c_str(), "bak");
  if (!d) {
    if (err) *err = "config.json is not valid JSON, using defaults";
    validate();
    return false;
  }
#define GET(name, type) getField(d, #name, name);
  FIELDS(GET)
#undef GET
  obs_data_release(d);
  validate();
  return true;
}

bool Config::save(const std::string& path, std::string* err) const {
  obs_data_t* d = obs_data_create();
#define SET(name, type) setField(d, #name, name);
  FIELDS(SET)
#undef SET
  bool ok = obs_data_save_json_pretty_safe(d, path.c_str(), "tmp", "bak");
  obs_data_release(d);
  if (!ok && err) *err = "could not write " + path;
  return ok;
}

// ---- Hotkeys ----

static const struct { const char* name; unsigned vk; } kKeys[] = {
    {"F1", VK_F1},   {"F2", VK_F2},   {"F3", VK_F3},   {"F4", VK_F4},   {"F5", VK_F5},
    {"F6", VK_F6},   {"F7", VK_F7},   {"F8", VK_F8},   {"F9", VK_F9},   {"F10", VK_F10},
    {"F11", VK_F11}, {"F12", VK_F12}, {"F13", VK_F13}, {"F14", VK_F14}, {"F15", VK_F15},
    {"F16", VK_F16}, {"F17", VK_F17}, {"F18", VK_F18}, {"F19", VK_F19}, {"F20", VK_F20},
    {"F21", VK_F21}, {"F22", VK_F22}, {"F23", VK_F23}, {"F24", VK_F24},
    {"Insert", VK_INSERT}, {"Delete", VK_DELETE}, {"Home", VK_HOME}, {"End", VK_END},
    {"PageUp", VK_PRIOR}, {"PageDown", VK_NEXT}, {"Pause", VK_PAUSE},
    {"ScrollLock", VK_SCROLL}, {"PrintScreen", VK_SNAPSHOT},
    {"Num0", VK_NUMPAD0}, {"Num1", VK_NUMPAD1}, {"Num2", VK_NUMPAD2}, {"Num3", VK_NUMPAD3},
    {"Num4", VK_NUMPAD4}, {"Num5", VK_NUMPAD5}, {"Num6", VK_NUMPAD6}, {"Num7", VK_NUMPAD7},
    {"Num8", VK_NUMPAD8}, {"Num9", VK_NUMPAD9},
};

bool parseHotkey(const std::string& s, unsigned& mods, unsigned& vk) {
  mods = 0;
  vk = 0;
  size_t start = 0;
  while (start <= s.size()) {
    size_t end = s.find('+', start);
    std::string tok = s.substr(start, end == std::string::npos ? std::string::npos : end - start);
    tok.erase(0, tok.find_first_not_of(' '));
    if (auto p = tok.find_last_not_of(' '); p != std::string::npos) tok.erase(p + 1);
    std::string lt = lower(tok);
    if (lt == "ctrl" || lt == "control") mods |= MOD_CONTROL;
    else if (lt == "alt") mods |= MOD_ALT;
    else if (lt == "shift") mods |= MOD_SHIFT;
    else if (lt == "win") mods |= MOD_WIN;
    else {
      if (vk) return false;  // two non-modifier keys
      for (auto& k : kKeys)
        if (lower(k.name) == lt) vk = k.vk;
      if (!vk && tok.size() == 1 && std::isalnum((unsigned char)tok[0]))
        vk = (unsigned)std::toupper((unsigned char)tok[0]);  // VK for 0-9 and A-Z equals ASCII
      if (!vk) return false;
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return vk != 0;
}

std::string formatHotkey(unsigned mods, unsigned vk) {
  std::string s;
  if (mods & MOD_CONTROL) s += "Ctrl+";
  if (mods & MOD_ALT) s += "Alt+";
  if (mods & MOD_SHIFT) s += "Shift+";
  if (mods & MOD_WIN) s += "Win+";
  for (auto& k : kKeys)
    if (k.vk == vk) return s + k.name;
  if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return s + (char)vk;
  return {};
}
