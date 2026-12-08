// Settings window built from plain Win32 controls (no resource script needed).
// Everything not shown here is still editable in config.json.
#include "app.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

enum Ctl : int {
  C_RES = 200, C_SCALE, C_FPS, C_CODEC, C_RC, C_CQP, C_BITRATE, C_PRESET, C_BUFFER, C_POSTROLL,
  C_DIR, C_BROWSE, C_HK_CLIP, C_HK_TOGGLE, C_MIC, C_DESKTOP, C_TOAST, C_SAVE, C_CANCEL, C_CONFIG,
  C_CONTAINER, C_FASTSTART, C_GAMEAUDIO, C_MIXED, C_SOUND, C_AUTOSTART, C_ARM, C_HK_SHOT, C_SHOTFMT, C_SOURCE, C_HK_SWITCH,
  C_SOUNDSRC
};

struct Opt { const wchar_t* label; const char* value; };
const std::vector<Opt> kRes = {{L"2560 x 1440", "1440p"}, {L"1920 x 1080", "1080p"}, {L"Match game window", "auto"}};
const std::vector<Opt> kScale = {{L"100% (no scaling)", "100"}, {L"75%", "75"}, {L"67% (1440p to 960p)", "67"}, {L"50%", "50"}};
const std::vector<Opt> kFps = {{L"60", "60"}, {L"120", "120"}};
const std::vector<Opt> kCodec = {{L"AV1 (falls back to HEVC, then H.264)", "av1"}, {L"HEVC (falls back to H.264)", "hevc"}, {L"H.264", "h264"}};
const std::vector<Opt> kRc = {{L"CQP (constant quality)", "CQP"}, {L"VBR", "VBR"}, {L"CBR", "CBR"}};
const std::vector<Opt> kContainer = {{L"MP4 (plays everywhere)", "mp4"}, {L"MKV (safest if the PC crashes)", "mkv"}, {L"MOV", "mov"}};
const std::vector<Opt> kSource = {{L"FiveM (game capture)", "game"}, {L"Desktop (main monitor)", "desktop"}, {L"Auto: FiveM when running, else desktop", "auto"}};
const std::vector<Opt> kShotFmt = {{L"PNG (lossless)", "png"}, {L"JPG (smaller)", "jpg"}};
// Which sound goes in the clip besides the mic. Maps onto desktop_audio and
// game_audio_only: game = both on, all = desktop only, none = both off.
const std::vector<Opt> kSoundSrc = {{L"Game only (no Discord, music, browser)", "game"},
                                    {L"Everything on the PC", "all"},
                                    {L"None", "none"}};
const std::vector<Opt> kPreset ={{L"Quality", "quality"}, {L"Balanced", "balanced"}, {L"Speed", "speed"}, {L"High quality (AV1 only)", "highQuality"}};

App* g_app = nullptr;
HWND g_wnd = nullptr;
HFONT g_font = nullptr;

int dpiScale(int v) { return MulDiv(v, (int)GetDpiForSystem(), 96); }

HWND add(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w,
         int h, int id) {
  HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, dpiScale(x), dpiScale(y),
                           dpiScale(w), dpiScale(h), parent, (HMENU)(INT_PTR)id,
                           g_app->instance(), nullptr);
  SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
  return c;
}

void fillCombo(HWND parent, int id, const std::vector<Opt>& opts, const std::string& cur) {
  HWND c = GetDlgItem(parent, id);
  int sel = 0;
  for (size_t i = 0; i < opts.size(); ++i) {
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)opts[i].label);
    if (cur == opts[i].value) sel = (int)i;
  }
  SendMessageW(c, CB_SETCURSEL, sel, 0);
}

std::string comboValue(HWND parent, int id, const std::vector<Opt>& opts) {
  int i = (int)SendMessageW(GetDlgItem(parent, id), CB_GETCURSEL, 0, 0);
  return (i >= 0 && i < (int)opts.size()) ? opts[i].value : opts[0].value;
}

std::string text(HWND parent, int id) {
  wchar_t buf[1024];
  GetWindowTextW(GetDlgItem(parent, id), buf, 1024);
  return narrow(buf);
}

int number(HWND parent, int id, int fallback) {
  try { return std::stoi(text(parent, id)); } catch (...) { return fallback; }
}

// HOTKEY_CLASS uses HOTKEYF_* bits, RegisterHotKey uses MOD_* bits.
WORD toHotkeyCtl(const std::string& s) {
  unsigned mods, vk;
  if (!parseHotkey(s, mods, vk)) return 0;
  BYTE f = 0;
  if (mods & MOD_SHIFT) f |= HOTKEYF_SHIFT;
  if (mods & MOD_CONTROL) f |= HOTKEYF_CONTROL;
  if (mods & MOD_ALT) f |= HOTKEYF_ALT;
  return MAKEWORD(vk, f);
}

std::string fromHotkeyCtl(HWND parent, int id) {
  WORD w = (WORD)SendMessageW(GetDlgItem(parent, id), HKM_GETHOTKEY, 0, 0);
  unsigned vk = LOBYTE(w), f = HIBYTE(w), mods = 0;
  if (!vk) return "";
  if (f & HOTKEYF_SHIFT) mods |= MOD_SHIFT;
  if (f & HOTKEYF_CONTROL) mods |= MOD_CONTROL;
  if (f & HOTKEYF_ALT) mods |= MOD_ALT;
  return formatHotkey(mods, vk);
}

void browseFolder(HWND owner) {
  IFileOpenDialog* dlg = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&dlg))))
    return;
  DWORD opts = 0;
  dlg->GetOptions(&opts);
  dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
  if (SUCCEEDED(dlg->Show(owner))) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(dlg->GetResult(&item))) {
      PWSTR path = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        SetWindowTextW(GetDlgItem(owner, C_DIR), path);
        CoTaskMemFree(path);
      }
      item->Release();
    }
  }
  dlg->Release();
}

// The mixed track needs both PC sound and the mic, so it is greyed out otherwise.
void syncAudio(HWND w) {
  bool sound = comboValue(w, C_SOUNDSRC, kSoundSrc) != "none";
  EnableWindow(GetDlgItem(w, C_MIXED), sound && IsDlgButtonChecked(w, C_MIC) == BST_CHECKED);
}

void populate(HWND w, const Config& c) {
  fillCombo(w, C_RES, kRes, c.resolution);
  fillCombo(w, C_SCALE, kScale, std::to_string(c.output_scale));
  fillCombo(w, C_FPS, kFps, std::to_string(c.fps));
  fillCombo(w, C_CODEC, kCodec, c.codec);
  fillCombo(w, C_RC, kRc, c.rate_control);
  fillCombo(w, C_PRESET, kPreset, c.amf_preset);
  SetWindowTextW(GetDlgItem(w, C_CQP), std::to_wstring(c.cqp).c_str());
  SetWindowTextW(GetDlgItem(w, C_BITRATE), std::to_wstring(c.bitrate_kbps).c_str());
  SetWindowTextW(GetDlgItem(w, C_BUFFER), std::to_wstring(c.buffer_seconds).c_str());
  SetWindowTextW(GetDlgItem(w, C_POSTROLL), std::to_wstring(c.post_roll_ms).c_str());
  SetWindowTextW(GetDlgItem(w, C_DIR), widen(c.effectiveClipDir()).c_str());
  SendMessageW(GetDlgItem(w, C_HK_CLIP), HKM_SETHOTKEY, toHotkeyCtl(c.hotkey_clip), 0);
  SendMessageW(GetDlgItem(w, C_HK_TOGGLE), HKM_SETHOTKEY, toHotkeyCtl(c.hotkey_toggle), 0);
  SendMessageW(GetDlgItem(w, C_HK_SHOT), HKM_SETHOTKEY, toHotkeyCtl(c.hotkey_screenshot), 0);
  fillCombo(w, C_SHOTFMT, kShotFmt, c.screenshot_format);
  fillCombo(w, C_SOURCE, kSource, c.capture_source);
  SendMessageW(GetDlgItem(w, C_HK_SWITCH), HKM_SETHOTKEY, toHotkeyCtl(c.hotkey_switch), 0);
  fillCombo(w, C_SOUNDSRC, kSoundSrc, !c.desktop_audio ? "none" : c.game_audio_only ? "game" : "all");
  CheckDlgButton(w, C_MIC, c.mic_audio ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(w, C_TOAST, c.notify_on_save ? BST_CHECKED : BST_UNCHECKED);
  fillCombo(w, C_CONTAINER, kContainer, c.container);
  auto chk = [w](int id, bool on) { CheckDlgButton(w, id, on ? BST_CHECKED : BST_UNCHECKED); };
  chk(C_FASTSTART, c.mp4_faststart);
  chk(C_MIXED, c.mixed_audio_track);
  chk(C_SOUND, c.sound_on_save);
  chk(C_AUTOSTART, c.start_with_windows);
  chk(C_ARM, c.arm_on_launch);
  syncAudio(w);
}

Config collect(HWND w) {
  Config c = g_app->config();
  c.resolution = comboValue(w, C_RES, kRes);
  c.output_scale = std::stoi(comboValue(w, C_SCALE, kScale));
  c.fps = std::stoi(comboValue(w, C_FPS, kFps));
  c.codec = comboValue(w, C_CODEC, kCodec);
  c.rate_control = comboValue(w, C_RC, kRc);
  c.amf_preset = comboValue(w, C_PRESET, kPreset);
  c.cqp = number(w, C_CQP, c.cqp);
  c.bitrate_kbps = number(w, C_BITRATE, c.bitrate_kbps);
  c.buffer_seconds = number(w, C_BUFFER, c.buffer_seconds);
  c.post_roll_ms = number(w, C_POSTROLL, c.post_roll_ms);
  std::string dir = text(w, C_DIR);
  for (auto& ch : dir) if (ch == '\\') ch = '/';
  Config defaults;
  c.clip_dir = (dir == defaults.effectiveClipDir()) ? "" : dir;
  std::string hk = fromHotkeyCtl(w, C_HK_CLIP);
  if (!hk.empty()) c.hotkey_clip = hk;
  c.hotkey_toggle = fromHotkeyCtl(w, C_HK_TOGGLE);
  c.hotkey_screenshot = fromHotkeyCtl(w, C_HK_SHOT);
  c.screenshot_format = comboValue(w, C_SHOTFMT, kShotFmt);
  c.capture_source = comboValue(w, C_SOURCE, kSource);
  c.hotkey_switch = fromHotkeyCtl(w, C_HK_SWITCH);
  const std::string sound = comboValue(w, C_SOUNDSRC, kSoundSrc);
  c.desktop_audio = sound != "none";
  c.game_audio_only = sound == "game";
  c.mic_audio = IsDlgButtonChecked(w, C_MIC) == BST_CHECKED;
  c.notify_on_save = IsDlgButtonChecked(w, C_TOAST) == BST_CHECKED;
  c.container = comboValue(w, C_CONTAINER, kContainer);
  auto on = [w](int id) { return IsDlgButtonChecked(w, id) == BST_CHECKED; };
  c.mp4_faststart = on(C_FASTSTART);
  c.mixed_audio_track = on(C_MIXED);
  c.sound_on_save = on(C_SOUND);
  c.start_with_windows = on(C_AUTOSTART);
  c.arm_on_launch = on(C_ARM);
  return c;
}

void build(HWND w) {
  constexpr int L = 12, LW = 150, X = L + LW + 8, W = 300, RH = 28;
  int y = 12;
  auto row = [&](const wchar_t* label, const wchar_t* cls, DWORD style, int id, int w2 = -1, int h = 23) {
    if (w2 < 0) w2 = W;
    add(w, L"STATIC", label, SS_LEFT, L, y + 3, LW, 20, -1);
    add(w, cls, L"", style, X, y, w2, h, id);
    y += RH;
  };
  const DWORD combo = CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP;
  const DWORD edit = ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP;
  row(L"Clip what", WC_COMBOBOXW, combo, C_SOURCE, W, 200);
  row(L"Canvas resolution", WC_COMBOBOXW, combo, C_RES, W, 200);
  row(L"Clip size", WC_COMBOBOXW, combo, C_SCALE, W, 200);
  row(L"Frame rate", WC_COMBOBOXW, combo, C_FPS, W, 200);
  row(L"Codec", WC_COMBOBOXW, combo, C_CODEC, W, 200);
  row(L"Rate control", WC_COMBOBOXW, combo, C_RC, W, 200);
  row(L"CQP level (lower = better)", WC_EDITW, edit | ES_NUMBER, C_CQP, 80);
  row(L"Bitrate kbps (VBR/CBR)", WC_EDITW, edit | ES_NUMBER, C_BITRATE, 80);
  row(L"Encoder preset", WC_COMBOBOXW, combo, C_PRESET, W, 200);
  row(L"Buffer length (seconds)", WC_EDITW, edit | ES_NUMBER, C_BUFFER, 80);
  row(L"Post-roll (ms)", WC_EDITW, edit | ES_NUMBER, C_POSTROLL, 80);
  add(w, L"STATIC", L"Clip folder", SS_LEFT, L, y + 3, LW, 20, -1);
  add(w, WC_EDITW, L"", edit, X, y, W - 80, 23, C_DIR);
  add(w, WC_BUTTONW, L"Browse...", BS_PUSHBUTTON | WS_TABSTOP, X + W - 74, y - 1, 74, 25, C_BROWSE);
  y += RH;
  row(L"Save clip hotkey", HOTKEY_CLASSW, WS_BORDER | WS_TABSTOP, C_HK_CLIP, 160);
  row(L"Start/stop hotkey", HOTKEY_CLASSW, WS_BORDER | WS_TABSTOP, C_HK_TOGGLE, 160);
  row(L"Screenshot hotkey", HOTKEY_CLASSW, WS_BORDER | WS_TABSTOP, C_HK_SHOT, 160);
  row(L"FiveM/desktop hotkey", HOTKEY_CLASSW, WS_BORDER | WS_TABSTOP, C_HK_SWITCH, 160);
  const int leftBottom = y;

  // Right column: file, audio and startup options.
  constexpr int RX = X + W + 28, RW = 290;
  const DWORD cb = BS_AUTOCHECKBOX | WS_TABSTOP;
  int ry = 12;
  auto head = [&](const wchar_t* t) { add(w, L"STATIC", t, SS_LEFT, RX, ry + 3, RW, 20, -1); ry += 24; };
  auto check = [&](const wchar_t* t, int id, int indent = 0) {
    add(w, WC_BUTTONW, t, cb, RX + 8 + indent, ry, RW - 8 - indent, 22, id);
    ry += 24;
  };
  head(L"Clip file");
  add(w, WC_COMBOBOXW, L"", combo, RX + 8, ry, RW - 8, 200, C_CONTAINER);
  ry += RH;
  check(L"Fast start (MP4/MOV preview before full download)", C_FASTSTART);
  head(L"Screenshot format");
  add(w, WC_COMBOBOXW, L"", combo, RX + 8, ry, RW - 8, 200, C_SHOTFMT);
  ry += RH;
  ry += 8;
  head(L"Audio");
  add(w, L"STATIC", L"Sound", SS_LEFT, RX + 8, ry + 3, 50, 20, -1);
  add(w, WC_COMBOBOXW, L"", combo, RX + 60, ry, RW - 60, 200, C_SOUNDSRC);
  ry += RH;
  check(L"Microphone (your voice)", C_MIC);
  check(L"Mix desktop + mic into track 1 (what Discord plays)", C_MIXED);
  ry += 8;
  head(L"Notifications and startup");
  check(L"Show a popup when a clip is saved", C_TOAST);
  check(L"Play a sound when a clip is saved or fails", C_SOUND);
  check(L"Start WolfClip with Windows", C_AUTOSTART);
  check(L"Start recording when WolfClip starts", C_ARM);

  y = std::max(leftBottom, ry) + 12;
  constexpr int RIGHT = RX + RW;
  add(w, WC_BUTTONW, L"Edit config.json", BS_PUSHBUTTON | WS_TABSTOP, L, y, 120, 28, C_CONFIG);
  add(w, WC_BUTTONW, L"Save", BS_DEFPUSHBUTTON | WS_TABSTOP, RIGHT - 170, y, 80, 28, C_SAVE);
  add(w, WC_BUTTONW, L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, RIGHT - 80, y, 80, 28, C_CANCEL);
  y += 40;

  RECT r{0, 0, dpiScale(RIGHT + L), dpiScale(y)};
  AdjustWindowRectEx(&r, (DWORD)GetWindowLongW(w, GWL_STYLE), FALSE, 0);
  SetWindowPos(w, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE:
      build(w);
      populate(w, g_app->config());
      return 0;
    case WM_COMMAND:
      switch (LOWORD(wp)) {
        case C_BROWSE: browseFolder(w); return 0;
        case C_MIC:
          if (HIWORD(wp) == BN_CLICKED) syncAudio(w);
          return 0;
        case C_SOUNDSRC:
          if (HIWORD(wp) == CBN_SELCHANGE) syncAudio(w);
          return 0;
        case C_CONFIG:
          ShellExecuteW(nullptr, L"open", L"notepad.exe",
                        widen("\"" + paths::configFile() + "\"").c_str(), nullptr, SW_SHOWNORMAL);
          return 0;
        case C_SAVE: {
          Config c = collect(w);
          DestroyWindow(w);
          g_app->saveAndApply(c);
          return 0;
        }
        case C_CANCEL:
        case IDCANCEL:
          DestroyWindow(w);
          return 0;
      }
      break;
    case WM_CLOSE:
      DestroyWindow(w);
      return 0;
    case WM_DESTROY:
      g_wnd = nullptr;
      return 0;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

} // namespace

void showSettingsDialog(App& app) {
  if (g_wnd) {
    SetForegroundWindow(g_wnd);
    return;
  }
  g_app = &app;
  static bool registered = false;
  if (!registered) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_HOTKEY_CLASS};
    InitCommonControlsEx(&icc);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = proc;
    wc.hInstance = app.instance();
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"WolfClipSettings";
    RegisterClassExW(&wc);
    NONCLIENTMETRICSW ncm{sizeof(ncm)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, GetDpiForSystem());
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    registered = true;
  }
  g_wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"WolfClipSettings", L"WolfClip Settings",
                          WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 400, 400,
                          nullptr, nullptr, app.instance(), nullptr);
  RECT wr, work;
  GetWindowRect(g_wnd, &wr);
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  SetWindowPos(g_wnd, nullptr, (work.right - (wr.right - wr.left)) / 2,
               (work.bottom - (wr.bottom - wr.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
  ShowWindow(g_wnd, SW_SHOW);
  SetForegroundWindow(g_wnd);
}
