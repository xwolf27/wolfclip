#include "app.h"
#include "log.h"
#include "screenshot.h"

#include <util/platform.h>
#include <util/bmem.h>

#include <shellapi.h>
#include <shlobj.h>

#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace {

constexpr UINT WM_APP_TRAY = WM_APP + 1;
constexpr UINT WM_APP_STATE = WM_APP + 2;
constexpr UINT WM_APP_TOAST = WM_APP + 3;
constexpr UINT WM_APP_SAVED = WM_APP + 4;
constexpr UINT WM_APP_SHOT = WM_APP + 5;
constexpr UINT WM_APP_SHOW_PREVIEW = WM_APP + 6;  // sent by a second launch (main.cpp)
constexpr UINT_PTR kTimer = 1;
constexpr int kHotkeyClip = 1;
constexpr int kHotkeyToggle = 2;
constexpr int kHotkeyShot = 3;
constexpr int kHotkeySwitch = 4;
constexpr UINT kTrayId = 1;

enum MenuId : UINT {
  ID_SAVE = 100, ID_SHOT, ID_PREVIEW, ID_SRC_GAME, ID_SRC_DESKTOP, ID_SRC_AUTO, ID_TOGGLE, ID_OPEN_CLIPS, ID_SETTINGS, ID_OPEN_LOGS, ID_OPEN_CONFIG, ID_EXIT, ID_COPY_LAST
};

App* g_hookApp = nullptr;  // for the low-level keyboard hook callback

struct ToastMsg {
  std::string title, text;
  bool error;
};

// Short sine tones built once as in-memory WAV files for PlaySound. Saved = two
// rising notes, failed = one low note. They are quiet and under 0.3 s so they
// do not stand out much if desktop audio records them into the next clip.
std::vector<uint8_t> makeTone(std::initializer_list<std::pair<float, int>> notes) {
  const int rate = 44100;
  std::vector<int16_t> pcm;
  for (auto [hz, ms] : notes) {
    int n = rate * ms / 1000;
    for (int i = 0; i < n; ++i) {
      float t = (float)i / rate;
      float env = std::min(1.0f, std::min(i, n - i) / (rate * 0.01f));  // 10 ms fade in and out
      pcm.push_back((int16_t)(std::sin(6.2831853f * hz * t) * env * 6000));
    }
  }
  auto put32 = [](std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back((uint8_t)(x >> (8 * i))); };
  auto put16 = [](std::vector<uint8_t>& v, uint16_t x) { v.push_back((uint8_t)x); v.push_back((uint8_t)(x >> 8)); };
  const uint32_t dataBytes = (uint32_t)(pcm.size() * 2);
  std::vector<uint8_t> w;
  w.insert(w.end(), {'R', 'I', 'F', 'F'}); put32(w, 36 + dataBytes);
  w.insert(w.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}); put32(w, 16);
  put16(w, 1); put16(w, 1); put32(w, rate); put32(w, rate * 2); put16(w, 2); put16(w, 16);
  w.insert(w.end(), {'d', 'a', 't', 'a'}); put32(w, dataBytes);
  const auto* b = reinterpret_cast<const uint8_t*>(pcm.data());
  w.insert(w.end(), b, b + dataBytes);
  return w;
}

void playCue(bool ok) {
  static const std::vector<uint8_t> good = makeTone({{880.f, 90}, {1320.f, 120}});
  static const std::vector<uint8_t> bad = makeTone({{330.f, 260}});
  const auto& w = ok ? good : bad;
  PlaySoundW(reinterpret_cast<LPCWSTR>(w.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

// Start with Windows: one value under HKCU Run. No admin rights needed.
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
void syncAutostart(bool on) {
  if (on) {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe, n) + L"\"";
    LSTATUS r = RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, L"WolfClip", REG_SZ, cmd.c_str(),
                                (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    if (r != ERROR_SUCCESS) wlog::warn("WolfClip: could not write the autostart entry (%ld)", (long)r);
  } else {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"WolfClip");  // absent is fine
  }
}

// Tray icon drawn at runtime: a filled dot whose colour shows the state.
HICON makeDotIcon(COLORREF rgb) {
  const int n = GetSystemMetrics(SM_CXSMICON);
  BITMAPV5HEADER bi{};
  bi.bV5Size = sizeof(bi);
  bi.bV5Width = n;
  bi.bV5Height = -n;
  bi.bV5Planes = 1;
  bi.bV5BitCount = 32;
  bi.bV5Compression = BI_BITFIELDS;
  bi.bV5RedMask = 0x00FF0000;
  bi.bV5GreenMask = 0x0000FF00;
  bi.bV5BlueMask = 0x000000FF;
  bi.bV5AlphaMask = 0xFF000000;
  void* bits = nullptr;
  HDC dc = GetDC(nullptr);
  HBITMAP color = CreateDIBSection(dc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  ReleaseDC(nullptr, dc);
  auto* px = static_cast<uint32_t*>(bits);
  const float c = (n - 1) / 2.0f, r = n * 0.42f;
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x) {
      float dx = x - c, dy = y - c;
      float d = r - std::sqrt(dx * dx + dy * dy);  // >0 inside
      float a = d >= 1 ? 1.f : (d <= 0 ? 0.f : d);
      uint8_t A = (uint8_t)(a * 255);
      // premultiplied BGRA
      uint8_t R = (uint8_t)(GetRValue(rgb) * a), G = (uint8_t)(GetGValue(rgb) * a),
              B = (uint8_t)(GetBValue(rgb) * a);
      px[y * n + x] = (uint32_t)A << 24 | (uint32_t)R << 16 | (uint32_t)G << 8 | B;
    }
  HBITMAP mask = CreateBitmap(n, n, 1, 1, nullptr);
  ICONINFO ii{TRUE, 0, 0, mask, color};
  HICON ico = CreateIconIndirect(&ii);
  DeleteObject(mask);
  DeleteObject(color);
  return ico;
}

std::string jsonEscape(const std::string& s) {
  std::string o;
  for (unsigned char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += (char)c;
    }
  }
  return o;
}

std::string fileName(const std::string& path) {
  auto p = path.find_last_of("/\\");
  return p == std::string::npos ? path : path.substr(p + 1);
}

bool fileMtime(const std::string& path, FILETIME& out) {
  WIN32_FILE_ATTRIBUTE_DATA d;
  if (!GetFileAttributesExW(widen(path).c_str(), GetFileExInfoStandard, &d)) return false;
  out = d.ftLastWriteTime;
  return true;
}

void copyTrunc(wchar_t* dst, size_t cap, const std::string& s) {
  std::wstring w = widen(s);
  wcsncpy_s(dst, cap, w.c_str(), _TRUNCATE);
}

} // namespace

// ---------------------------------------------------------------------------

int App::run(HINSTANCE inst) {
  inst_ = inst;
  std::string err;
  if (!init(err)) {
    wlog::error("WolfClip: startup failed: %s", err.c_str());
    MessageBoxW(nullptr, widen("WolfClip could not start:\n\n" + err + "\n\nLog: " + wlog::currentFile()).c_str(),
                L"WolfClip", MB_ICONERROR | MB_OK);
    shutdown();
    return 1;
  }
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) {
    if (HWND dlg = FindWindowW(L"WolfClipSettings", nullptr); dlg && IsDialogMessageW(dlg, &m))
      continue;
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  shutdown();
  return 0;
}

bool App::init(std::string& err) {
  wlog::init(paths::logDir());

  std::string cfgErr;
  if (!cfg_.load(paths::configFile(), &cfgErr) && !cfgErr.empty())
    wlog::warn("WolfClip: %s", cfgErr.c_str());
  fileMtime(paths::configFile(), cfgMtime_);
  wlog::info("WolfClip: config %s", paths::configFile().c_str());

  WNDCLASSEXW wc{sizeof(wc)};
  wc.lpfnWndProc = wndProc;
  wc.hInstance = inst_;
  wc.lpszClassName = L"WolfClipTray";
  RegisterClassExW(&wc);
  hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"WolfClip", WS_OVERLAPPED, 0, 0, 0, 0, nullptr,
                          nullptr, inst_, this);
  if (!hwnd_) { err = "could not create the tray window"; return false; }
  taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
  addTrayIcon();

  // Engine callbacks run on libobs threads: post to the UI thread.
  EngineEvents ev;
  HWND h = hwnd_;
  ev.stateChanged = [h] { PostMessageW(h, WM_APP_STATE, 0, 0); };
  ev.bufferStarted = [this](const std::string& id, bool fellBack) {
    if (fellBack)
      postToast("Encoder fallback", "Preferred codec unavailable. Recording with " + id + ".", true);
    PostMessageW(hwnd_, WM_APP_STATE, 0, 0);
  };
  ev.bufferFailed = [this](const std::string& why) { postToast("Recording problem", why, true); };
  ev.saved = [h](const std::string& path) {
    PostMessageW(h, WM_APP_SAVED, 0, (LPARAM) new std::string(path));
  };
  ev.saveFailed = [this](const std::string& why) {
    if (soundOn_) playCue(false);
    postToast("Clip not saved", why, true);
  };
  soundOn_ = cfg_.sound_on_save;
  syncAutostart(cfg_.start_with_windows);

  if (!engine_.startup(cfg_, std::move(ev), err)) return false;

  scheduler_.setTiming(cfg_.post_roll_ms, cfg_.merge_max_ms);
  scheduler_.start([this](const std::string& tag) {
    std::string e;
    if (!engine_.requestSave(tag, e)) {
      if (soundOn_) playCue(false);
      postToast("Clip not saved", e, true);
    }
  });

  restartServer();
  registerHotkeys();
  SetTimer(hwnd_, kTimer, 1000, nullptr);
  engine_.tick();
  updateTray();

  if (!serverError_.empty())
    toast("WolfClip", "Running, but the trigger API is off: " + serverError_, true);
  return true;
}

void App::shutdown() {
  closePreviewWindow();  // its display must go before obs_shutdown
  destroyPopup();
  if (hwnd_) {
    KillTimer(hwnd_, kTimer);
    UnregisterHotKey(hwnd_, kHotkeyClip);
    UnregisterHotKey(hwnd_, kHotkeyToggle);
    UnregisterHotKey(hwnd_, kHotkeyShot);
    UnregisterHotKey(hwnd_, kHotkeySwitch);
  }
  screenshot::drain(3000);
  if (llHook_) UnhookWindowsHookEx(llHook_);
  llHook_ = nullptr;
  g_hookApp = nullptr;
  server_.stop();
  scheduler_.stop();
  engine_.shutdown();
  if (hwnd_) {
    NOTIFYICONDATAW nid{sizeof(nid)};
    nid.hWnd = hwnd_;
    nid.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  if (icon_) DestroyIcon(icon_);
  icon_ = nullptr;
  wlog::info("WolfClip: exit");
  wlog::shutdown();
}

// ---------------------------------------------------------------------------
// Config

void App::saveAndApply(const Config& next) {
  Config c = next;
  c.validate();
  std::string err;
  if (!c.save(paths::configFile(), &err)) {
    toast("Settings not saved", err, true);
    return;
  }
  fileMtime(paths::configFile(), cfgMtime_);
  applyConfig(c, false);
}

void App::checkConfigFile() {
  FILETIME t;
  if (!fileMtime(paths::configFile(), t) || CompareFileTime(&t, &cfgMtime_) == 0) return;
  cfgMtime_ = t;
  Config c;
  std::string err;
  if (!c.load(paths::configFile(), &err)) {
    toast("config.json not applied", err.empty() ? "Could not read the file" : err, true);
    return;
  }
  wlog::info("WolfClip: config.json changed on disk, reloading");
  applyConfig(c, true);
}

void App::applyConfig(const Config& next, bool fromFile) {
  wlog::info("WolfClip: applying settings from %s", fromFile ? "config.json" : "the app (settings, preview or source switch)");
  Config prev = cfg_;
  cfg_ = next;
  std::string note = engine_.applyConfig(next);
  scheduler_.setTiming(next.post_roll_ms, next.merge_max_ms);
  soundOn_ = next.sound_on_save;
  if (prev.start_with_windows != next.start_with_windows) syncAutostart(next.start_with_windows);
  if (prev.port != next.port) restartServer();
  if (prev.hotkey_clip != next.hotkey_clip || prev.hotkey_toggle != next.hotkey_toggle ||
      prev.hotkey_screenshot != next.hotkey_screenshot || prev.hotkey_switch != next.hotkey_switch ||
      prev.hotkey_fallback_hook != next.hotkey_fallback_hook)
    registerHotkeys();
  updateTray();
  if (!note.empty()) toast("Settings applied", note);
  else if (fromFile) toast("Settings applied", "config.json reloaded");
}

void App::registerHotkeys(bool quiet) {
  // RegisterHotKey is delivered by Windows whatever window is in front,
  // fullscreen and elevated games included. It fails only when another app
  // already owns the same combination.
  const std::string keys[kHotkeys] = {cfg_.hotkey_clip, cfg_.hotkey_toggle, cfg_.hotkey_screenshot,
                                      cfg_.hotkey_switch};
  const int ids[kHotkeys] = {kHotkeyClip, kHotkeyToggle, kHotkeyShot, kHotkeySwitch};
  for (int i = 0; i < kHotkeys; ++i) {
    if (!quiet || !hkOk_[i]) UnregisterHotKey(hwnd_, ids[i]);
    if (quiet && hkOk_[i]) continue;
    unsigned mods, vk;
    hkOk_[i] = false;
    if (keys[i].empty() || !parseHotkey(keys[i], mods, vk)) {
      hkOk_[i] = true;  // nothing to register
      continue;
    }
    // Windows reserves F12 for debuggers, so RegisterHotKey refuses it on
    // every PC (seen on vm112). WolfClip watches F12 with the keyboard hook
    // instead, without a warning; the game still receives the key.
    if (vk == VK_F12) {
      hkOk_[i] = false;
      if (hkWarned_[i] != keys[i]) {
        hkWarned_[i] = keys[i];
        if (cfg_.hotkey_fallback_hook) {
          wlog::info("WolfClip: hotkey %s uses the keyboard hook (Windows reserves F12)", keys[i].c_str());
        } else {
          wlog::warn("WolfClip: hotkey %s needs hotkey_fallback_hook", keys[i].c_str());
          toast("Hotkey unavailable", keys[i] + " is reserved by Windows. Turn on hotkey_fallback_hook in "
                "config.json or pick another key in Settings.", true);
        }
      }
      continue;
    }
    hkOk_[i] = RegisterHotKey(hwnd_, ids[i], mods | MOD_NOREPEAT, vk) != 0;
    if (hkOk_[i]) {
      if (!hkWarned_[i].empty()) wlog::info("WolfClip: hotkey %s registered", keys[i].c_str());
      hkWarned_[i].clear();
    } else if (hkWarned_[i] != keys[i]) {
      hkWarned_[i] = keys[i];
      wlog::warn("WolfClip: hotkey %s is taken by another app", keys[i].c_str());
      toast("Hotkey in use by another app",
            keys[i] + (cfg_.hotkey_fallback_hook
                           ? " is held by another app. WolfClip watches the key another way "
                             "and takes it over when it is free."
                           : " is held by another app. Pick another key in Settings."),
            true);
    }
  }
  syncFallbackHook();
}


void App::syncFallbackHook() {
  bool want = cfg_.hotkey_fallback_hook && !allHotkeysOk();
  if (llHook_ && (!want || ticks_ % 10 == 0)) {
    // Also re-installed every 10 s: Windows silently drops a low-level hook
    // whose thread was busy for longer than LowLevelHooksTimeout.
    UnhookWindowsHookEx(llHook_);
    llHook_ = nullptr;
  }
  if (want && !llHook_) {
    g_hookApp = this;
    llHook_ = SetWindowsHookExW(WH_KEYBOARD_LL, llKeyboard, inst_, 0);
    if (!llHook_) wlog::warn("WolfClip: keyboard fallback hook failed (%lu)", GetLastError());
  }
}

LRESULT CALLBACK App::llKeyboard(int code, WPARAM wp, LPARAM lp) {
  App* a = g_hookApp;
  if (code == HC_ACTION && a) {
    const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
    const bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
    const bool up = wp == WM_KEYUP || wp == WM_SYSKEYUP;
    const std::string keys[kHotkeys] = {a->cfg_.hotkey_clip, a->cfg_.hotkey_toggle,
                                        a->cfg_.hotkey_screenshot, a->cfg_.hotkey_switch};
    const int ids[kHotkeys] = {kHotkeyClip, kHotkeyToggle, kHotkeyShot, kHotkeySwitch};
    for (int i = 0; i < kHotkeys; ++i) {
      if (a->hkOk_[i]) continue;
      unsigned mods, vk;
      if (keys[i].empty() || !parseHotkey(keys[i], mods, vk) || k->vkCode != vk) continue;
      if (up) { a->llDown_[i] = false; continue; }
      if (!down || a->llDown_[i]) continue;  // ignore auto-repeat
      auto held = [](int v) { return (GetAsyncKeyState(v) & 0x8000) != 0; };
      unsigned now = (held(VK_CONTROL) ? MOD_CONTROL : 0) | (held(VK_MENU) ? MOD_ALT : 0) |
                     (held(VK_SHIFT) ? MOD_SHIFT : 0) |
                     ((held(VK_LWIN) || held(VK_RWIN)) ? MOD_WIN : 0);
      if (now != mods) continue;
      a->llDown_[i] = true;
      PostMessageW(a->hwnd_, WM_HOTKEY, ids[i], 0);
    }
  }
  return CallNextHookEx(nullptr, code, wp, lp);  // never swallow the key
}

void App::manualClip(const char* source) {
  // One clip per press, even when the same key reaches us twice (WolfClip
  // hotkey plus a FiveM key binding on the same key, or a bouncy key).
  long long now = (long long)GetTickCount64();
  long long last = lastManualMs_.load();
  if (now - last < 1500 || !lastManualMs_.compare_exchange_strong(last, now)) {
    wlog::info("WolfClip: ignored duplicate clip request (%s)", source);
    return;
  }
  scheduler_.trigger(source, 0);
}

void App::takeScreenshot(const char* source) {
  const Config& c = cfg_;
  if (c.capture_source == "game" && c.record_only_when_hooked && !engine_.status().hooked) {
    if (c.sound_on_save) playCue(false);
    toast("Screenshot not saved", "Game not detected", true);
    return;
  }
  const std::string dir = c.effectiveScreenshotDir();
  const std::string ext = c.screenshot_format;
  char* gen = os_generate_formatted_filename(ext.c_str(), true, c.filename_format.c_str());
  std::string stem = gen ? gen : "screenshot";
  bfree(gen);
  if (stem.size() > ext.size() + 1) stem.resize(stem.size() - ext.size() - 1);
  std::string name = stem;
  for (int i = 2; GetFileAttributesW(widen(dir + "/" + name + "." + ext).c_str()) != INVALID_FILE_ATTRIBUTES; ++i)
    name = stem + " (" + std::to_string(i) + ")";

  screenshot::Request r;
  r.dir = dir;
  r.fileStem = name;
  r.format = ext;
  HWND h = hwnd_;
  r.done = [h](const std::string& path) {
    PostMessageW(h, WM_APP_SHOT, 0, (LPARAM) new std::string(path));
  };
  r.failed = [this](const std::string& why) {
    if (soundOn_) playCue(false);
    postToast("Screenshot not saved", why, true);
  };
  std::string err;
  if (!screenshot::take(std::move(r), err)) {
    wlog::warn("WolfClip: screenshot (%s) refused: %s", source, err.c_str());
    if (c.sound_on_save) playCue(false);
    toast("Screenshot not saved", err, true);
  }
}

void App::restartServer() {
  serverError_.clear();
  std::string err;
  if (!server_.start(
          cfg_.port,
          [this](const std::string& reason) {
            if (reason == "hotkey") manualClip("hotkey");  // FiveM key binding: save now
            else scheduler_.trigger(reason);
          },
          [this] { return statusJson(); },
          [this] { PostMessageW(hwnd_, WM_HOTKEY, kHotkeyShot, 1); }, err)) {
    serverError_ = err;
    wlog::warn("WolfClip: trigger API not started: %s", err.c_str());
  }
}

bool App::showingDesktop() { return engine_.status().view == "desktop"; }

void App::setCaptureSource(const std::string& src) {
  if (cfg_.capture_source == src) return;
  Config c = cfg_;
  c.capture_source = src;
  saveAndApply(c);  // applies live: only scene item visibility changes, the buffer keeps running
  updateTray();
}

std::string App::statusLine() {
  EngineStatus s = engine_.status();
  std::string t;
  if (s.recording) {
    t = "Recording  " + std::to_string(s.outW) + "x" + std::to_string(s.outH) + " " +
        std::to_string(s.fps) + " fps  " + s.encoder + (s.encoderFellBack ? " (fallback)" : "") +
        "  buffer " + std::to_string(s.bufferedSeconds) + "/" + std::to_string(s.bufferSeconds) + " s";
  } else if (!s.armed) {
    t = "Recording off";
  } else {
    t = s.lastError.empty() ? "Waiting for the game" : "Not recording: " + s.lastError;
  }
  t += s.view == "desktop" ? "  |  showing: desktop" : "  |  showing: FiveM";
  if (cfg_.capture_source == "auto") t += " (auto)";
  t += s.hooked ? "  |  game: " + s.hookedExe : "  |  game not detected";
  return t;
}

std::string App::statusJson() {
  EngineStatus s = engine_.status();
  char buf[1024];
  std::snprintf(buf, sizeof(buf),
                "{\"recording\":%s,\"armed\":%s,\"hooked\":%s,\"game\":\"%s\","
                "\"encoder\":\"%s\",\"codec\":\"%s\",\"encoder_fallback\":%s,"
                "\"resolution\":\"%ux%u\",\"canvas\":\"%ux%u\",\"fps\":%u,"
                "\"buffer_seconds\":%d,\"buffered_seconds\":%d,\"clip_pending\":%s,"
                "\"last_clip\":\"%s\",\"error\":\"%s\",\"hotkey\":\"%s\",\"view\":\"%s\"}",
                s.recording ? "true" : "false", s.armed ? "true" : "false",
                s.hooked ? "true" : "false", jsonEscape(s.hookedExe).c_str(),
                jsonEscape(s.encoder).c_str(), s.codec.c_str(),
                s.encoderFellBack ? "true" : "false", s.outW, s.outH, s.baseW, s.baseH, s.fps,
                s.bufferSeconds, s.bufferedSeconds, scheduler_.pending() ? "true" : "false",
                jsonEscape(s.lastClip).c_str(), jsonEscape(s.lastError).c_str(),
                hkOk_[0] ? "registered" : (llHook_ ? "fallback_hook" : "unavailable"), s.view.c_str());
  return buf;
}

// ---------------------------------------------------------------------------
// Tray

void App::addTrayIcon() {
  NOTIFYICONDATAW nid{sizeof(nid)};
  nid.hWnd = hwnd_;
  nid.uID = kTrayId;
  nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
  nid.uCallbackMessage = WM_APP_TRAY;
  if (!icon_) icon_ = makeDotIcon(RGB(140, 140, 140));
  nid.hIcon = icon_;
  wcscpy_s(nid.szTip, L"WolfClip");
  Shell_NotifyIconW(NIM_ADD, &nid);
  nid.uVersion = NOTIFYICON_VERSION_4;
  Shell_NotifyIconW(NIM_SETVERSION, &nid);
  iconState_ = -1;
  promoteTries_ = promoteTrayIcon() ? 0 : 30;
}

// Windows 11 puts new tray icons in the overflow. Explorer keeps one entry per
// exe under HKCU\Control Panel\NotifyIconSettings and only writes IsPromoted
// once the user picks a place, so promote ours only while that value is unset:
// if the user later drags the icon into the overflow, that choice sticks.
// The entry can appear a moment after NIM_ADD, hence the retries from the timer.
// Returns true once our entry was found (promoted now or already decided).
bool App::promoteTrayIcon() {
  wchar_t exe[MAX_PATH];
  DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (!n || n >= MAX_PATH) return true;

  HKEY root;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0,
                    KEY_ENUMERATE_SUB_KEYS, &root) != ERROR_SUCCESS)
    return false;
  bool found = false;
  wchar_t name[256];
  for (DWORD i = 0; !found; ++i) {
    DWORD len = 256;
    if (RegEnumKeyExW(root, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
    HKEY k;
    if (RegOpenKeyExW(root, name, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &k) != ERROR_SUCCESS) continue;
    wchar_t path[MAX_PATH];
    DWORD size = sizeof(path);
    if (RegGetValueW(k, nullptr, L"ExecutablePath", RRF_RT_REG_SZ, nullptr, path, &size) == ERROR_SUCCESS &&
        _wcsicmp(path, exe) == 0) {
      found = true;
      if (RegQueryValueExW(k, L"IsPromoted", nullptr, nullptr, nullptr, nullptr) == ERROR_FILE_NOT_FOUND) {
        DWORD one = 1;
        RegSetValueExW(k, L"IsPromoted", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
        wlog::info("WolfClip: tray icon pinned to the taskbar");
      }
    }
    RegCloseKey(k);
  }
  RegCloseKey(root);
  return found;
}

void App::updateTray() {
  EngineStatus s = engine_.status();
  // 0 stopped (grey), 1 waiting for game (amber), 2 recording (green),
  // 3 recording on fallback encoder (blue), 4 error (red)
  int state = !s.armed ? 0
              : s.recording ? (s.encoderFellBack ? 3 : 2)
              : !s.lastError.empty() ? 4
              : 1;
  NOTIFYICONDATAW nid{sizeof(nid)};
  nid.hWnd = hwnd_;
  nid.uID = kTrayId;
  nid.uFlags = NIF_TIP | NIF_SHOWTIP;
  if (state != iconState_) {
    static const COLORREF colors[] = {RGB(140, 140, 140), RGB(230, 160, 20), RGB(40, 190, 70),
                                      RGB(40, 120, 230), RGB(220, 50, 50)};
    if (icon_) DestroyIcon(icon_);
    icon_ = makeDotIcon(colors[state]);
    nid.uFlags |= NIF_ICON;
    nid.hIcon = icon_;
    iconState_ = state;
  }
  std::string tip;
  switch (state) {
    case 0: tip = "WolfClip: stopped"; break;
    case 1: tip = "WolfClip: waiting for the game"; break;
    case 4: tip = "WolfClip: " + s.lastError; break;
    default: {
      char b[128];
      std::snprintf(b, sizeof(b), "WolfClip: %s %ux%u@%u, %d/%ds", s.codec.c_str(), s.outW,
                    s.outH, s.fps, s.bufferedSeconds, s.bufferSeconds);
      tip = b;
    }
  }
  copyTrunc(nid.szTip, ARRAYSIZE(nid.szTip), tip);
  Shell_NotifyIconW(NIM_MODIFY, &nid);
}

// WolfClip's own popup (popup.cpp), not a Windows notification: those are
// often switched off, and Windows 11 hides them while a game runs.
void App::toast(const std::string& title, const std::string& text, bool error, const std::string& copyPath) {
  showPopup(inst_, title, text, error, copyPath);
}

void App::copyLastClip() {
  if (lastToastedClip_.empty()) {
    toast("Nothing to copy", "No clip or screenshot saved since WolfClip started.");
    return;
  }
  if (copyFileToClipboard(hwnd_, widen(lastToastedClip_))) {
    wlog::info("WolfClip: copied %s to the clipboard", fileName(lastToastedClip_).c_str());
    toast("Copied", fileName(lastToastedClip_) + "\nPaste it with Ctrl+V");
  } else {
    wlog::warn("WolfClip: could not copy the clip to the clipboard (%lu)", GetLastError());
    toast("Could not copy", "The clipboard is in use by another app. Try again.", true);
  }
}

void App::postToast(const std::string& title, const std::string& text, bool error) {
  PostMessageW(hwnd_, WM_APP_TOAST, 0, (LPARAM) new ToastMsg{title, text, error});
}

// Let the tray menu follow the Windows dark/light setting. uxtheme exports
// SetPreferredAppMode (ordinal 135) and FlushMenuThemes (136) on Windows 10
// 1903 and later; on older builds nothing changes and the menu stays light.
static void allowDarkMenus() {
  static bool done = false;
  if (done) return;
  done = true;
  HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!ux) return;
  using SetMode = int(WINAPI*)(int);
  using Flush = void(WINAPI*)();
  auto setMode = (SetMode)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(135));
  auto flush = (Flush)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(136));
  if (setMode) setMode(1 /* AllowDark */);
  if (flush) flush();
}

void App::showMenu() {
  EngineStatus s = engine_.status();
  allowDarkMenus();
  auto withKey = [](const std::string& label, const std::string& key) {
    return widen(key.empty() ? label : label + "\t" + key);
  };
  const std::string where = cfg_.capture_source == "desktop" ? "Desktop"
                            : cfg_.capture_source == "auto"  ? "Auto" : "FiveM";
  const std::string length = cfg_.buffer_seconds % 60 == 0 && cfg_.buffer_seconds >= 120
                                 ? std::to_string(cfg_.buffer_seconds / 60) + " min"
                                 : std::to_string(cfg_.buffer_seconds) + " s";

  HMENU m = CreatePopupMenu();
  // Status line, e.g. "Recording FiveM  ·  1440p 60 fps".
  std::string head = s.recording ? "Recording " + where + "  \xC2\xB7  " + std::to_string(s.outH) + "p " +
                                       std::to_string(s.fps) + " fps"
                     : !s.armed ? "Recording is off"
                     : "Waiting for the game";
  AppendMenuW(m, MF_STRING | MF_GRAYED, 0, widen(head).c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING | (s.recording ? 0 : MF_GRAYED), ID_SAVE,
              withKey("Save clip (last " + length + ")", cfg_.hotkey_clip).c_str());
  AppendMenuW(m, MF_STRING, ID_SHOT, withKey("Take screenshot", cfg_.hotkey_screenshot).c_str());
  AppendMenuW(m, MF_STRING | (lastToastedClip_.empty() ? MF_GRAYED : 0), ID_COPY_LAST, L"Copy last clip");
  AppendMenuW(m, MF_STRING, ID_OPEN_CLIPS, L"Open clips folder");
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);

  HMENU src = CreatePopupMenu();
  AppendMenuW(src, MF_STRING, ID_SRC_GAME, L"FiveM");
  AppendMenuW(src, MF_STRING, ID_SRC_DESKTOP, L"Desktop");
  AppendMenuW(src, MF_STRING, ID_SRC_AUTO, L"Auto (FiveM when running)");
  CheckMenuRadioItem(src, ID_SRC_GAME, ID_SRC_AUTO,
                     where == "Desktop" ? ID_SRC_DESKTOP : where == "Auto" ? ID_SRC_AUTO : ID_SRC_GAME,
                     MF_BYCOMMAND);
  AppendMenuW(m, MF_POPUP, (UINT_PTR)src, widen("Record: " + where).c_str());
  AppendMenuW(m, MF_STRING, ID_TOGGLE,
              withKey(s.armed ? "Stop recording" : "Start recording", cfg_.hotkey_toggle).c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);

  AppendMenuW(m, MF_STRING, ID_SETTINGS, L"Settings");
  HMENU more = CreatePopupMenu();
  AppendMenuW(more, MF_STRING, ID_PREVIEW, L"Show preview");
  AppendMenuW(more, MF_STRING, ID_OPEN_CONFIG, L"Edit config.json");
  AppendMenuW(more, MF_STRING, ID_OPEN_LOGS, L"Open log folder");
  AppendMenuW(m, MF_POPUP, (UINT_PTR)more, L"More");
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, ID_EXIT, L"Exit WolfClip");
  SetMenuDefaultItem(m, ID_SAVE, FALSE);

  POINT pt;
  GetCursorPos(&pt);
  // Open the menu next to the taskbar instead of over it: upward from a
  // bottom taskbar, downward from a top one.
  UINT align = TPM_LEFTALIGN | TPM_BOTTOMALIGN;
  MONITORINFO mi{sizeof(mi)};
  if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi)) {
    if (pt.y >= mi.rcWork.bottom) pt.y = mi.rcWork.bottom;
    else if (pt.y < mi.rcWork.top) { pt.y = mi.rcWork.top; align = TPM_LEFTALIGN | TPM_TOPALIGN; }
    if (pt.x >= mi.rcWork.right) pt.x = mi.rcWork.right;
    else if (pt.x < mi.rcWork.left) pt.x = mi.rcWork.left;
  }
  SetForegroundWindow(hwnd_);
  UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY | align, pt.x, pt.y, 0,
                            hwnd_, nullptr);
  DestroyMenu(m);
  PostMessageW(hwnd_, WM_NULL, 0, 0);

  switch (cmd) {
    case ID_SAVE: manualClip("manual"); break;
    case ID_SHOT: takeScreenshot("tray menu"); break;
    case ID_PREVIEW: showPreviewWindow(*this); break;
    case ID_SRC_GAME: setCaptureSource("game"); break;
    case ID_SRC_DESKTOP: setCaptureSource("desktop"); break;
    case ID_SRC_AUTO: setCaptureSource("auto"); break;
    case ID_TOGGLE:
      engine_.setArmed(!engine_.armed());
      wlog::info("WolfClip: recording %s (tray menu)", engine_.armed() ? "on" : "off");
      updateTray();
      break;
    case ID_OPEN_CLIPS: openClipsFolder(false); break;
    case ID_COPY_LAST: copyLastClip(); break;
    case ID_SETTINGS: showSettingsDialog(*this); break;
    case ID_OPEN_CONFIG:
      ShellExecuteW(nullptr, L"open", L"notepad.exe", widen("\"" + paths::configFile() + "\"").c_str(),
                    nullptr, SW_SHOWNORMAL);
      break;
    case ID_OPEN_LOGS:
      ShellExecuteW(nullptr, L"open", widen(paths::logDir()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      break;
    case ID_EXIT: PostQuitMessage(0); break;
  }
}

void App::openClipsFolder(bool selectLast) {
  std::string dir = cfg_.effectiveClipDir();
  CreateDirectoryW(widen(dir).c_str(), nullptr);
  if (selectLast && !lastToastedClip_.empty()) {
    std::wstring p = widen(lastToastedClip_);
    for (auto& c : p) if (c == L'/') c = L'\\';
    ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + p + L"\"").c_str(), nullptr,
                  SW_SHOWNORMAL);
  } else {
    ShellExecuteW(nullptr, L"open", widen(dir).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  }
}

// ---------------------------------------------------------------------------

LRESULT CALLBACK App::wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
    SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
  }
  auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (app && app->hwnd_ == h) return app->handle(msg, wp, lp);
  return DefWindowProcW(h, msg, wp, lp);
}

LRESULT App::handle(UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == taskbarCreatedMsg_ && taskbarCreatedMsg_) {  // Explorer restarted
    addTrayIcon();
    updateTray();
    return 0;
  }
  switch (msg) {
    case WM_APP_TRAY:
      switch (LOWORD(lp)) {
        case WM_CONTEXTMENU:
        case WM_RBUTTONUP: showMenu(); break;
        case WM_LBUTTONDBLCLK: openClipsFolder(false); break;
        case NIN_BALLOONUSERCLICK: openClipsFolder(true); break;
      }
      return 0;
    case WM_APP_STATE:
      engine_.tick();  // also issues the next queued save right away
      updateTray();
      return 0;
    case WM_APP_TOAST: {
      std::unique_ptr<ToastMsg> t(reinterpret_cast<ToastMsg*>(lp));
      toast(t->title, t->text, t->error);
      updateTray();
      return 0;
    }
    case WM_APP_SAVED: {
      std::unique_ptr<std::string> path(reinterpret_cast<std::string*>(lp));
      lastToastedClip_ = *path;
      if (cfg_.sound_on_save) playCue(true);
      if (!engine_.clipHadSound()) {
        // Notify even with notify_on_save off: a silent clip is worth knowing about.
        wlog::warn("WolfClip: no sound was recorded during this clip; it is probably silent");
        toast("Clip saved without sound", fileName(*path) +
              "\nNo audio was picked up. Check the audio options in Settings.", true, *path);
      } else if (cfg_.notify_on_save) {
        toast("Clip saved", fileName(*path), false, *path);
      }
      return 0;
    }
    case WM_APP_SHOW_PREVIEW:
      showPreviewWindow(*this);
      return 0;
    case WM_APP_SHOT: {
      std::unique_ptr<std::string> path(reinterpret_cast<std::string*>(lp));
      lastToastedClip_ = *path;
      if (cfg_.sound_on_save) playCue(true);
      if (cfg_.notify_on_save) toast("Screenshot saved", fileName(*path), false, *path);
      return 0;
    }
    case WM_HOTKEY:
      if (wp == kHotkeyClip) manualClip("manual");
      if (wp == kHotkeyShot) takeScreenshot("hotkey");
      if (wp == kHotkeySwitch) {
        bool desk = showingDesktop();
        setCaptureSource(desk ? "game" : "desktop");
        toast("WolfClip", desk ? "Clipping FiveM" : "Clipping the desktop");
      }
      if (wp == kHotkeyToggle) {
        engine_.setArmed(!engine_.armed());
        wlog::info("WolfClip: recording %s (hotkey %s%s)", engine_.armed() ? "on" : "off",
                   cfg_.hotkey_toggle.c_str(), lp == 0 ? ", fallback hook" : "");
        toast("WolfClip", engine_.armed() ? "Recording on" : "Recording off");
        updateTray();
      }
      return 0;
    case WM_TIMER:
      if (wp == kTimer) {
        engine_.tick();
        checkConfigFile();
        if (++ticks_ % 5 == 0 && !allHotkeysOk()) registerHotkeys(true);  // retry taken keys
        if (promoteTries_ > 0) promoteTries_ = promoteTrayIcon() ? 0 : promoteTries_ - 1;
        updateTray();
      }
      return 0;
    case WM_QUERYENDSESSION:
      return TRUE;
    case WM_ENDSESSION:
      if (wp) PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd_, msg, wp, lp);
}
