// Settings window: a frameless, dark, two-pane window drawn to WolfClip's
// design, built from plain Win32 controls (no resource script needed).
// Everything not shown here is still editable in config.json.
#include "app.h"
#include "../res/resource.h"
#include "svg_icon.h"
#include "ui.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

// The dialog shows only what people change. Codec, rate control, bitrate,
// encoder preset, output scale, post-roll and fast start stay in config.json
// ("Open config.json" opens it).
enum Ctl : int {
  C_SOURCE = 200, C_LENGTH, C_QUALITY, C_RES, C_FPS, C_SOUNDSRC, C_MIC, C_MIXED,
  C_HK_CLIP, C_HK_SHOT, C_HK_TOGGLE, C_HK_SWITCH, C_DIR, C_BROWSE, C_CONTAINER, C_SHOTFMT,
  C_TOAST, C_SOUND, C_AUTOSTART, C_ARM, C_CONFIG, C_SAVE, C_CANCEL, C_MIN, C_MAX, C_CLOSE,
  C_LOGS,
  C_NAV = 240  // + page number
};
constexpr UINT kChanged = 0x7001;  // WM_COMMAND code from our own controls
constexpr UINT kRoundList = WM_APP + 20;  // posted once a drop-down list has its size

struct Opt { const wchar_t* label; const char* value; };
const std::vector<Opt> kSource = {{L"Auto (FiveM if running)", "auto"}, {L"Game capture only", "game"}, {L"Desktop display", "desktop"}};
// Every save writes the whole buffer, so the clip length is the buffer length.
// RAM use is about one clip: roughly 50 / 100 / 190 / 380 MB at 1440p60 AV1.
const std::vector<Opt> kLength = {{L"15s", "15"}, {L"30s", "30"}, {L"60s", "60"}, {L"2m", "120"}};
// Standard and High are CQP levels (lower is sharper and bigger). Ultra is VBR
// at kUltraKbps: CQP low enough to keep fine detail reached 200 Mbps in bright,
// busy scenes, too heavy to play back smoothly. VBR caps the peak at 1.5x.
const std::vector<Opt> kQuality = {{L"Standard", "28"}, {L"High", "22"}, {L"Ultra", "ultra"}};
constexpr int kUltraKbps = 40000;
const std::vector<Opt> kRes = {{L"Match the game", "auto"}, {L"3840 × 2160 (4K)", "2160p"},
                               {L"2560 × 1440", "1440p"}, {L"1920 × 1080", "1080p"}};
const std::vector<Opt> kFps = {{L"30 fps", "30"}, {L"60 fps", "60"}, {L"120 fps", "120"}};
// Which PC sound goes in the clip. Maps onto desktop_audio and
// game_audio_only: game = both on, all = desktop only, none = both off.
const std::vector<Opt> kSoundSrc = {{L"Game only", "game"}, {L"All desktop audio", "all"}, {L"Muted", "none"}};
const std::vector<Opt> kContainer = {{L"MP4", "mp4"}, {L"MOV", "mov"}, {L"MKV", "mkv"}};
const std::vector<Opt> kShotFmt = {{L"PNG", "png"}, {L"JPG", "jpg"}};

// ---- Pages ----

enum class Kind { Combo, Segmented, Toggle, Key, Folder, Button };
struct Row {
  const wchar_t* label;
  const wchar_t* sub;  // may be null
  Kind kind;
  int id;
};
struct Page {
  const wchar_t* name;
  ui::Icon icon;
  const wchar_t* desc;
  const wchar_t* card;
  std::vector<Row> rows;
};

const std::vector<Page>& pages() {
  static const std::vector<Page> p = {
      {L"Capture", ui::Icon::Video, L"Configure recording source, clip duration, and video performance.", L"Recording",
       {{L"Capture mode", nullptr, Kind::Combo, C_SOURCE},
        {L"Clip length", nullptr, Kind::Segmented, C_LENGTH},
        {L"Frame rate", nullptr, Kind::Segmented, C_FPS},
        {L"Resolution", nullptr, Kind::Combo, C_RES},
        {L"Quality", nullptr, Kind::Combo, C_QUALITY}}},
      {L"Audio", ui::Icon::Mic, L"Choose which audio sources are captured in your clips.", L"Audio Sources",
       {{L"PC sound", nullptr, Kind::Combo, C_SOUNDSRC},
        {L"Record microphone", L"Captures your default Windows microphone input.", Kind::Toggle, C_MIC},
        {L"Mix PC sound and mic on track 1", L"Combine game audio and microphone into a single audio track.",
         Kind::Toggle, C_MIXED}}},
      {L"Hotkeys", ui::Icon::Keyboard, L"Click a shortcut and press a new key combination. Backspace clears it.",
       L"Global Shortcuts",
       {{L"Save clip", nullptr, Kind::Key, C_HK_CLIP},
        {L"Screenshot", nullptr, Kind::Key, C_HK_SHOT},
        {L"Start / stop recording", nullptr, Kind::Key, C_HK_TOGGLE},
        {L"Switch FiveM / desktop", nullptr, Kind::Key, C_HK_SWITCH}}},
      {L"Storage", ui::Icon::Folder, L"Choose where WolfClip saves clips and screenshots.", L"Files",
       {{L"Save to", nullptr, Kind::Folder, C_DIR},
        {L"Video format", nullptr, Kind::Combo, C_CONTAINER},
        {L"Screenshots", nullptr, Kind::Combo, C_SHOTFMT}}},
      {L"General", ui::Icon::Gear, L"Startup behavior and clip confirmation feedback.", L"Behavior",
       {{L"Show a popup when a clip is saved", L"Display a brief corner toast after capturing a clip.", Kind::Toggle, C_TOAST},
        {L"Play a sound when a clip is saved", L"Subtle audio chime confirming capture succeeded.", Kind::Toggle, C_SOUND},
        {L"Start WolfClip with Windows", nullptr, Kind::Toggle, C_AUTOSTART},
        {L"Start recording when WolfClip starts", nullptr, Kind::Toggle, C_ARM}}},
      {L"Advanced", ui::Icon::Sliders, L"Direct access to encoder, bitrate, and raw configuration.", L"Configuration",
       {{L"Codec, bitrate and more", L"Edit raw encoder flags directly in config.json.", Kind::Button, C_CONFIG},
        {L"Log files", L"What WolfClip did and why, for troubleshooting.", Kind::Button, C_LOGS}}},
  };
  return p;
}

// Design size and the fixed parts of it, in 96-dpi pixels.
constexpr int kW = 900, kH = 620, kTitleH = 36, kSideW = 224, kFooterH = 58, kPadX = 32;

App* g_app = nullptr;
HWND g_wnd = nullptr;
ui::Fonts g_fonts{};

HBRUSH g_canvasBrush = nullptr, g_listBrush = nullptr;
float g_scale = 1;
int g_page = 0;
bool g_dirty = false, g_ready = false;
// What Clip length and Quality showed on open. If the user leaves them, config
// values that are not one of the choices (set in config.json) are kept instead
// of being rounded.
int g_lengthShown = -1, g_qualityShown = -1;

// Filled by layout() for painting.
struct RowBox { RECT r; const Row* row; };
std::vector<RowBox> g_rows;
RECT g_card{}, g_dirBox{}, g_pill{};

int S(float v) { return (int)(v * g_scale + 0.5f); }

void changed(HWND control) {
  SendMessageW(GetParent(control), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(control), kChanged), (LPARAM)control);
}

// Hover state for the controls we draw ourselves.
bool isHot(HWND h) { return GetPropW(h, L"wolfclip.hot") != nullptr; }

void trackHover(HWND h, UINT m) {
  if (m == WM_MOUSEMOVE && !isHot(h)) {
    SetPropW(h, L"wolfclip.hot", (HANDLE)1);
    TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, h, 0};
    TrackMouseEvent(&t);
    InvalidateRect(h, nullptr, FALSE);
  } else if (m == WM_MOUSELEAVE) {
    RemovePropW(h, L"wolfclip.hot");
    InvalidateRect(h, nullptr, FALSE);
  } else if (m == WM_NCDESTROY) {
    RemovePropW(h, L"wolfclip.hot");
  }
}

// The switch slides for 150 ms. The property holds the knob position, 0..10,
// plus one so that "not animating" can be told from position 0.
constexpr wchar_t kSlide[] = L"wolfclip.slide";
constexpr UINT_PTR kSlideTimer = 3;

LRESULT CALLBACK buttonProc(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
  trackHover(h, m);
  if (m == WM_ERASEBKGND) return 1;
  if (m == WM_TIMER && wp == kSlideTimer) {
    const int target = GetWindowLongPtrW(h, GWLP_USERDATA) ? 10 : 0;
    int at = (int)(INT_PTR)GetPropW(h, kSlide) - 1;
    at += target > at ? 1 : target < at ? -1 : 0;
    if (at == target) {
      KillTimer(h, kSlideTimer);
      RemovePropW(h, kSlide);
    } else {
      SetPropW(h, kSlide, (HANDLE)(INT_PTR)(at + 1));
    }
    InvalidateRect(h, nullptr, FALSE);
    return 0;
  }
  if (m == WM_NCDESTROY) {
    RemovePropW(h, kSlide);
    RemoveWindowSubclass(h, buttonProc, 1);
  }
  return DefSubclassProc(h, m, wp, lp);
}

// ---- Drop-down boxes: the closed box is painted here, list items in WM_DRAWITEM ----

void paintCombo(HWND h, HDC target) {
  RECT r;
  GetClientRect(h, &r);
  ui::Buffer b(target, r);
  ui::fill(b.dc, r, ui::kCard);
  const bool dropped = SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0) != 0;
  const bool focus = GetFocus() == h, on = IsWindowEnabled(h) != FALSE;
  ui::roundRect(b.dc, r, S(8), isHot(h) || dropped ? ui::kHover : ui::kElevated,
                focus || dropped ? ui::kFocus : isHot(h) ? ui::kLineStrong : ui::kLine);
  const int i = (int)SendMessageW(h, CB_GETCURSEL, 0, 0);
  if (i >= 0 && SendMessageW(h, CB_GETLBTEXTLEN, i, 0) < 255) {
    wchar_t buf[256] = {};
    SendMessageW(h, CB_GETLBTEXT, i, (LPARAM)buf);
    ui::text(b.dc, buf, {r.left + S(12), r.top, r.right - S(30), r.bottom}, g_fonts.text, on ? ui::kText : ui::kMuted);
  }
  const int top = (r.top + r.bottom - S(14)) / 2;
  ui::icon(b.dc, ui::Icon::ChevronDown, {r.right - S(24), top, r.right - S(10), top + S(14)}, on ? ui::kDim : ui::kMuted, 2);
}

LRESULT CALLBACK comboProc(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
  switch (m) {
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      paintCombo(h, dc);
      EndPaint(h, &ps);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE: {
      LRESULT res = DefSubclassProc(h, m, wp, lp);
      InvalidateRect(h, nullptr, FALSE);
      return res;
    }
    case WM_NCDESTROY:
      RemoveWindowSubclass(h, comboProc, 2);
      break;
  }
  trackHover(h, m);
  return DefSubclassProc(h, m, wp, lp);
}

void drawComboItem(const DRAWITEMSTRUCT* di) {
  // The closed box is ours (comboProc); repaint it instead of letting Windows draw it.
  if (di->itemState & ODS_COMBOBOXEDIT) {
    InvalidateRect(di->hwndItem, nullptr, FALSE);
    return;
  }
  if (di->itemID == (UINT)-1) return;
  const RECT r = di->rcItem;
  const bool sel = (di->itemState & ODS_SELECTED) != 0;
  ui::fill(di->hDC, r, sel ? ui::kHover : ui::kElevated);
  if (sel) ui::fill(di->hDC, {r.left + S(3), r.top + S(8), r.left + S(5), r.bottom - S(8)}, ui::kText);
  if (SendMessageW(di->hwndItem, CB_GETLBTEXTLEN, di->itemID, 0) < 255) {
    wchar_t buf[256] = {};
    SendMessageW(di->hwndItem, CB_GETLBTEXT, di->itemID, (LPARAM)buf);
    ui::text(di->hDC, buf, {r.left + S(12), r.top, r.right - S(6), r.bottom}, g_fonts.text, ui::kText);
  }
}

// ---- Hotkey boxes: click, then press the keys. Backspace clears. ----

constexpr wchar_t kKeyClass[] = L"WolfClipKeyBox";

unsigned heldMods() {
  unsigned m = 0;
  if (GetKeyState(VK_CONTROL) < 0) m |= MOD_CONTROL;
  if (GetKeyState(VK_MENU) < 0) m |= MOD_ALT;
  if (GetKeyState(VK_SHIFT) < 0) m |= MOD_SHIFT;
  if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) m |= MOD_WIN;
  return m;
}

bool isModifierKey(unsigned vk) {
  switch (vk) {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: case VK_CONTROL: case VK_LCONTROL:
    case VK_RCONTROL: case VK_MENU: case VK_LMENU: case VK_RMENU: case VK_LWIN: case VK_RWIN:
      return true;
  }
  return false;
}

void keyBoxSet(HWND h, unsigned mods, unsigned vk) {
  SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((mods << 16) | vk));
  InvalidateRect(h, nullptr, FALSE);
}

std::string keyBoxValue(HWND h) {
  const auto v = (unsigned)GetWindowLongPtrW(h, GWLP_USERDATA);
  return (v & 0xFFFF) ? formatHotkey(v >> 16, v & 0xFFFF) : "";
}

void paintKeyBox(HWND h, HDC target) {
  RECT r;
  GetClientRect(h, &r);
  ui::Buffer b(target, r);
  ui::fill(b.dc, r, ui::kCard);
  const bool focus = GetFocus() == h;
  const COLORREF fill = focus ? ui::mix(ui::kCard, ui::kText, 0.08f) : isHot(h) ? ui::kHover : ui::kElevated;
  ui::roundRect(b.dc, r, S(8), fill, focus ? ui::kText : isHot(h) ? ui::kLineStrong : ui::kLine);
  std::wstring s = widen(keyBoxValue(h));
  COLORREF c = ui::kText;
  if (focus) {
    if (unsigned m = heldMods()) {
      s = widen(formatHotkey(m, 'A'));  // "Ctrl+Shift+A" -> "Ctrl+Shift+..."
      s = s.substr(0, s.size() - 1) + L"\u2026";
    } else {
      s = L"Press keys\u2026";
    }
  } else if (s.empty()) {
    s = L"Not set";
    c = ui::kMuted;
  }
  ui::text(b.dc, s, r, g_fonts.mono, c, DT_CENTER);
}

LRESULT CALLBACK keyBoxProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
  switch (m) {
    case WM_GETDLGCODE: {
      // Tab and Esc keep their window meaning; every other key is captured.
      auto* msg = (MSG*)lp;
      if (msg && msg->message == WM_KEYDOWN && (msg->wParam == VK_TAB || msg->wParam == VK_ESCAPE))
        return 0;
      return DLGC_WANTALLKEYS;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
      const unsigned vk = (unsigned)wp, mods = heldMods();
      if (!isModifierKey(vk)) {
        const bool clear = (vk == VK_BACK || vk == VK_DELETE) && !mods;
        if (clear || !formatHotkey(mods, vk).empty()) {
          keyBoxSet(h, clear ? 0 : mods, clear ? 0 : vk);
          changed(h);
          SetFocus(GetParent(h));  // done, as in the design
        }
      }
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP:
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_DEADCHAR:
    case WM_SYSDEADCHAR:
      return 0;
    case WM_LBUTTONDOWN:
      SetFocus(h);
      return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      paintKeyBox(h, dc);
      EndPaint(h, &ps);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
  }
  trackHover(h, m);
  return DefWindowProcW(h, m, wp, lp);
}

// ---- Segmented pills: one choice of a few, all visible ----

constexpr wchar_t kSegClass[] = L"WolfClipSegmented";
struct Seg {
  std::vector<std::wstring> items;
  std::vector<RECT> r;
  int sel = 0, hot = -1;
};
Seg* seg(HWND h) { return reinterpret_cast<Seg*>(GetWindowLongPtrW(h, GWLP_USERDATA)); }

int segIndex(HWND parent, int id) { return seg(GetDlgItem(parent, id))->sel; }

void segSelect(HWND h, int i) {
  Seg* s = seg(h);
  if (i < 0 || i >= (int)s->items.size() || i == s->sel) return;
  s->sel = i;
  InvalidateRect(h, nullptr, FALSE);
  changed(h);
}

// Fills the control and returns the width it needs.
int segFill(HWND h, const std::vector<Opt>& opts, const std::string& cur) {
  Seg* s = seg(h);
  s->items.clear();
  s->r.clear();
  HDC dc = GetDC(h);
  int x = S(4);
  for (size_t i = 0; i < opts.size(); ++i) {
    const int w = ui::textWidth(dc, opts[i].label, g_fonts.bold) + S(24);
    s->items.push_back(opts[i].label);
    s->r.push_back({x, S(4), x + w, S(31)});
    x += w + S(2);
    if (cur == opts[i].value) s->sel = (int)i;
  }
  ReleaseDC(h, dc);
  return x - S(2) + S(4);
}

LRESULT CALLBACK segProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
  Seg* s = seg(h);
  auto at = [&](LPARAM p) {
    const POINT pt{GET_X_LPARAM(p), GET_Y_LPARAM(p)};
    for (size_t i = 0; i < s->r.size(); ++i)
      if (PtInRect(&s->r[i], pt)) return (int)i;
    return -1;
  };
  switch (m) {
    case WM_NCCREATE:
      SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR) new Seg);
      break;
    case WM_NCDESTROY:
      delete s;
      SetWindowLongPtrW(h, GWLP_USERDATA, 0);
      break;
    case WM_GETDLGCODE:
      return DLGC_WANTARROWS;
    case WM_KEYDOWN:
      if (wp == VK_LEFT || wp == VK_UP) segSelect(h, s->sel - 1);
      if (wp == VK_RIGHT || wp == VK_DOWN) segSelect(h, s->sel + 1);
      return 0;
    case WM_LBUTTONDOWN:
      SetFocus(h);
      segSelect(h, at(lp));
      return 0;
    case WM_MOUSEMOVE: {
      const int i = at(lp);
      if (i != s->hot) {
        s->hot = i;
        InvalidateRect(h, nullptr, FALSE);
      }
      TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, h, 0};
      TrackMouseEvent(&t);
      return 0;
    }
    case WM_MOUSELEAVE:
      s->hot = -1;
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC target = BeginPaint(h, &ps);
      {
        RECT r;
        GetClientRect(h, &r);
        ui::Buffer b(target, r);
        ui::fill(b.dc, r, ui::kCard);
        ui::roundRect(b.dc, r, S(9), ui::kCanvas, GetFocus() == h ? ui::kLineStrong : ui::kLine);
        for (int i = 0; i < (int)s->items.size(); ++i) {
          const bool on = i == s->sel;
          if (on) ui::roundRect(b.dc, s->r[i], S(6), ui::kAccent);
          ui::text(b.dc, s->items[i], s->r[i], on ? g_fonts.bold : g_fonts.text,
                   on ? ui::kOnAccent : i == s->hot ? ui::kText : ui::kDim, DT_CENTER);
        }
      }
      EndPaint(h, &ps);
      return 0;
    }
  }
  return DefWindowProcW(h, m, wp, lp);
}

// ---- Switches and buttons (owner-drawn push buttons) ----

bool isToggle(int id) {
  return id == C_MIC || id == C_MIXED || id == C_TOAST || id == C_SOUND || id == C_AUTOSTART || id == C_ARM;
}
bool toggled(HWND w, int id) { return GetWindowLongPtrW(GetDlgItem(w, id), GWLP_USERDATA) != 0; }
void setToggle(HWND w, int id, bool on) {
  HWND h = GetDlgItem(w, id);
  SetWindowLongPtrW(h, GWLP_USERDATA, on ? 1 : 0);
  InvalidateRect(h, nullptr, FALSE);
}
void flipToggle(HWND w, int id) {
  HWND h = GetDlgItem(w, id);
  const bool on = !toggled(w, id);
  if (!GetPropW(h, kSlide)) SetPropW(h, kSlide, (HANDLE)(INT_PTR)((on ? 0 : 10) + 1));
  setToggle(w, id, on);
  SetTimer(h, kSlideTimer, 10, nullptr);
}

bool showFocus(const DRAWITEMSTRUCT* di) {
  return (di->itemState & ODS_FOCUS) && !(di->itemState & ODS_NOFOCUSRECT);
}

// 38 x 22 switch: white when on.
void drawToggle(const DRAWITEMSTRUCT* di) {
  const RECT r = di->rcItem;
  ui::Buffer b(di->hDC, r);
  ui::fill(b.dc, r, ui::kCard);
  const bool on = GetWindowLongPtrW(di->hwndItem, GWLP_USERDATA) != 0;
  const bool en = !(di->itemState & ODS_DISABLED);
  float t = on ? 1.0f : 0.0f;
  if (HANDLE slide = GetPropW(di->hwndItem, kSlide)) {
    t = ((int)(INT_PTR)slide - 1) / 10.0f;
    t = on ? 1 - (1 - t) * (1 - t) : t * t;  // ease out, in both directions
  }
  COLORREF track = ui::mix(ui::kSwitchOff, ui::kAccent, t);
  COLORREF line = showFocus(di) ? ui::kDim : ui::mix(ui::kLineStrong, ui::kAccent, t);
  COLORREF knob = ui::mix(ui::kSwitchKnob, ui::kOnAccent, t);
  if (!en) {
    track = ui::mix(ui::kCard, track, 0.4f);
    line = ui::mix(ui::kCard, line, 0.4f);
    knob = ui::mix(ui::kCard, knob, 0.6f);
  }
  ui::roundRect(b.dc, r, (r.bottom - r.top) / 2, track, line);
  const float x = S(11) + S(16) * t, y = (r.bottom - r.top) / 2.0f;
  if (ui::light) ui::circle(b.dc, x, y + g_scale, 8 * g_scale, ui::mix(track, RGB(0, 0, 0), 0.18f));  // soft shadow
  ui::circle(b.dc, x, y, 8 * g_scale, knob);
}

void drawNav(const DRAWITEMSTRUCT* di) {
  const RECT r = di->rcItem;
  ui::Buffer b(di->hDC, r);
  ui::fill(b.dc, r, ui::kSidebar);
  const int page = (int)di->CtlID - C_NAV;
  const bool on = page == g_page, hot = isHot(di->hwndItem);
  if (on || hot || showFocus(di))
    ui::roundRect(b.dc, r, S(8), on ? ui::kElevated : ui::kCard, showFocus(di) ? ui::kLineStrong : ui::kNone);
  if (on) ui::roundRect(b.dc, {0, S(7), S(3), r.bottom - S(7)}, S(1), ui::kAccent);
  const COLORREF c = on || hot ? ui::kText : ui::kDim;
  const int top = (r.bottom - S(16)) / 2;
  ui::icon(b.dc, pages()[page].icon, {S(11), top, S(27), top + S(16)}, on ? c : ui::mix(ui::kSidebar, c, 0.75f));
  ui::text(b.dc, pages()[page].name, {S(37), 0, r.right, r.bottom}, g_fonts.medium, c);
}

void drawWindowButton(const DRAWITEMSTRUCT* di) {
  const RECT r = di->rcItem;
  ui::Buffer b(di->hDC, r);
  ui::fill(b.dc, r, ui::kSidebar);
  const bool hot = isHot(di->hwndItem), close = di->CtlID == C_CLOSE;
  if (hot) ui::roundRect(b.dc, r, S(6), close ? RGB(220, 38, 38) : ui::kHover);
  const ui::Icon icon = close ? ui::Icon::Close : di->CtlID == C_MIN ? ui::Icon::Minimize : ui::Icon::Maximize;
  const int size = S(di->CtlID == C_MAX ? 11.0f : 12.0f), x = (r.right - size) / 2, y = (r.bottom - size) / 2;
  ui::icon(b.dc, icon, {x, y, x + size, y + size}, hot ? (close ? ui::kWhite : ui::kText) : ui::kDim, 2.4f);
}

void drawButton(const DRAWITEMSTRUCT* di) {
  const RECT r = di->rcItem;
  ui::Buffer b(di->hDC, r);
  const COLORREF behind = di->CtlID == C_BROWSE || di->CtlID == C_CONFIG || di->CtlID == C_LOGS ? ui::kCard : ui::kCanvas;
  ui::fill(b.dc, r, behind);
  const bool primary = di->CtlID == C_SAVE;
  const bool down = (di->itemState & ODS_SELECTED) != 0, hot = isHot(di->hwndItem);
  COLORREF fill = primary ? (down ? ui::kDim : hot ? ui::kAccentHover : ui::kAccent)
                          : (down ? ui::kCard : hot ? ui::kHover : ui::kElevated);
  COLORREF line = primary ? fill : hot || showFocus(di) ? ui::kLineStrong : ui::kLine;
  COLORREF color = primary ? ui::kOnAccent : ui::kText;
  if (di->itemState & ODS_DISABLED) {
    fill = line = ui::mix(behind, ui::kAccent, 0.45f);
    color = behind;
  }
  ui::roundRect(b.dc, r, S(8), fill, line);
  if (primary && showFocus(di)) {
    RECT f = r;
    InflateRect(&f, -S(2), -S(2));
    ui::roundRect(b.dc, f, S(6), ui::kNone, ui::kOnAccent);
  }
  wchar_t label[64] = {};
  GetWindowTextW(di->hwndItem, label, 64);
  ui::text(b.dc, label, r, primary ? g_fonts.bold : g_fonts.medium, color, DT_CENTER);
}

// ---- Values ----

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

int comboIndex(HWND parent, int id) { return (int)SendMessageW(GetDlgItem(parent, id), CB_GETCURSEL, 0, 0); }

std::string segValue(HWND parent, int id, const std::vector<Opt>& opts) {
  const int i = segIndex(parent, id);
  return (i >= 0 && i < (int)opts.size()) ? opts[i].value : opts[0].value;
}

std::string text(HWND parent, int id) {
  wchar_t buf[1024];
  GetWindowTextW(GetDlgItem(parent, id), buf, 1024);
  return narrow(buf);
}

void setKey(HWND w, int id, const std::string& s) {
  unsigned mods, vk;
  if (parseHotkey(s, mods, vk)) keyBoxSet(GetDlgItem(w, id), mods, vk);
  else keyBoxSet(GetDlgItem(w, id), 0, 0);
}

std::string getKey(HWND w, int id) { return keyBoxValue(GetDlgItem(w, id)); }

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
  HWND mixed = GetDlgItem(w, C_MIXED);
  EnableWindow(mixed, sound && toggled(w, C_MIC));
  InvalidateRect(mixed, nullptr, FALSE);
}

void populate(HWND w, const Config& c) {
  fillCombo(w, C_SOURCE, kSource, c.capture_source);
  // config.json may hold any length or CQP; show the nearest choice.
  segFill(GetDlgItem(w, C_LENGTH), kLength,
          c.buffer_seconds <= 22 ? "15" : c.buffer_seconds <= 45 ? "30" : c.buffer_seconds <= 90 ? "60" : "120");
  fillCombo(w, C_QUALITY, kQuality,
            c.rate_control != "CQP" || c.cqp <= 18 ? "ultra" : c.cqp <= 25 ? "22" : "28");
  g_lengthShown = segIndex(w, C_LENGTH);
  g_qualityShown = comboIndex(w, C_QUALITY);
  fillCombo(w, C_RES, kRes, c.resolution);
  segFill(GetDlgItem(w, C_FPS), kFps, std::to_string(c.fps));
  fillCombo(w, C_SOUNDSRC, kSoundSrc, !c.desktop_audio ? "none" : c.game_audio_only ? "game" : "all");
  setToggle(w, C_MIC, c.mic_audio);
  setToggle(w, C_MIXED, c.mixed_audio_track);
  setKey(w, C_HK_CLIP, c.hotkey_clip);
  setKey(w, C_HK_SHOT, c.hotkey_screenshot);
  setKey(w, C_HK_TOGGLE, c.hotkey_toggle);
  setKey(w, C_HK_SWITCH, c.hotkey_switch);
  SetWindowTextW(GetDlgItem(w, C_DIR), widen(c.effectiveClipDir()).c_str());
  fillCombo(w, C_CONTAINER, kContainer, c.container);
  fillCombo(w, C_SHOTFMT, kShotFmt, c.screenshot_format);
  setToggle(w, C_TOAST, c.notify_on_save);
  setToggle(w, C_SOUND, c.sound_on_save);
  setToggle(w, C_AUTOSTART, c.start_with_windows);
  setToggle(w, C_ARM, c.arm_on_launch);
  syncAudio(w);
}

Config collect(HWND w) {
  Config c = g_app->config();
  c.capture_source = comboValue(w, C_SOURCE, kSource);
  if (segIndex(w, C_LENGTH) != g_lengthShown) c.buffer_seconds = std::stoi(segValue(w, C_LENGTH, kLength));
  if (comboIndex(w, C_QUALITY) != g_qualityShown) {
    std::string q = comboValue(w, C_QUALITY, kQuality);
    if (q == "ultra") {
      c.rate_control = "VBR";
      c.bitrate_kbps = kUltraKbps;
    } else {
      c.cqp = std::stoi(q);
      c.rate_control = "CQP";
    }
  }
  c.resolution = comboValue(w, C_RES, kRes);
  c.fps = std::stoi(segValue(w, C_FPS, kFps));
  std::string dir = text(w, C_DIR);
  for (auto& ch : dir) if (ch == '\\') ch = '/';
  Config defaults;
  c.clip_dir = (dir == defaults.effectiveClipDir()) ? "" : dir;
  std::string hk = getKey(w, C_HK_CLIP);
  if (!hk.empty()) c.hotkey_clip = hk;  // saving clips always needs a key
  c.hotkey_toggle = getKey(w, C_HK_TOGGLE);
  c.hotkey_screenshot = getKey(w, C_HK_SHOT);
  c.screenshot_format = comboValue(w, C_SHOTFMT, kShotFmt);
  c.hotkey_switch = getKey(w, C_HK_SWITCH);
  const std::string sound = comboValue(w, C_SOUNDSRC, kSoundSrc);
  c.desktop_audio = sound != "none";
  c.game_audio_only = sound == "game";
  c.container = comboValue(w, C_CONTAINER, kContainer);
  c.mic_audio = toggled(w, C_MIC);
  c.notify_on_save = toggled(w, C_TOAST);
  c.mixed_audio_track = toggled(w, C_MIXED);
  c.sound_on_save = toggled(w, C_SOUND);
  c.start_with_windows = toggled(w, C_AUTOSTART);
  c.arm_on_launch = toggled(w, C_ARM);
  return c;
}

// ---- Layout ----

HWND make(HWND w, const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
  HWND c = CreateWindowExW(0, cls, text, WS_CHILD | style, 0, 0, 10, 10, w, (HMENU)(INT_PTR)id,
                           g_app->instance(), nullptr);
  SendMessageW(c, WM_SETFONT, (WPARAM)g_fonts.text, FALSE);
  return c;
}

// Creation order is tab order: sidebar, page rows, footer, window buttons.
void create(HWND w) {
  auto button = [&](const wchar_t* t, int id) {
    SetWindowSubclass(make(w, WC_BUTTONW, t, BS_OWNERDRAW | WS_TABSTOP, id), buttonProc, 1, 0);
  };
  for (int i = 0; i < (int)pages().size(); ++i) button(pages()[i].name, C_NAV + i);
  for (const Page& p : pages()) {
    for (const Row& row : p.rows) {
      switch (row.kind) {
        case Kind::Combo: {
          HWND c = make(w, WC_COMBOBOXW, L"",
                        CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, row.id);
          SetWindowSubclass(c, comboProc, 2, 0);
          break;
        }
        case Kind::Segmented: make(w, kSegClass, L"", WS_TABSTOP, row.id); break;
        case Kind::Toggle: button(row.label, row.id); break;
        case Kind::Key: make(w, kKeyClass, L"", WS_TABSTOP, row.id); break;
        case Kind::Folder: {
          HWND e = make(w, WC_EDITW, L"", ES_AUTOHSCROLL | WS_TABSTOP, row.id);
          SendMessageW(e, WM_SETFONT, (WPARAM)g_fonts.mono, FALSE);
          button(L"Browse", C_BROWSE);
          break;
        }
        case Kind::Button: button(row.id == C_LOGS ? L"Open log folder" : L"Open config.json", row.id); break;
      }
    }
  }
  button(L"Cancel", C_CANCEL);
  button(L"Save", C_SAVE);
  button(L"Minimize", C_MIN);
  button(L"Maximize", C_MAX);
  button(L"Close", C_CLOSE);
  for (int id : {C_CANCEL, C_SAVE, C_MIN, C_MAX, C_CLOSE}) ShowWindow(GetDlgItem(w, id), SW_SHOW);
  for (int i = 0; i < (int)pages().size(); ++i) ShowWindow(GetDlgItem(w, C_NAV + i), SW_SHOW);
}

void move(HWND w, int id, int x, int y, int cx, int cy) {
  SetWindowPos(GetDlgItem(w, id), nullptr, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
}

// Places everything for the current window size and page.
void layout(HWND w) {
  RECT cr;
  GetClientRect(w, &cr);
  if (!cr.right) return;

  move(w, C_CLOSE, cr.right - S(8 + 34), S(5), S(34), S(26));
  move(w, C_MAX, cr.right - S(8 + 70), S(5), S(34), S(26));
  move(w, C_MIN, cr.right - S(8 + 106), S(5), S(34), S(26));

  g_pill = {S(14), S(kTitleH + 68), S(kSideW - 14), S(kTitleH + 104)};
  for (int i = 0; i < (int)pages().size(); ++i)
    move(w, C_NAV + i, S(14), S((float)(kTitleH + 120 + i * 39)), S(kSideW - 28), S(36));

  const int left = S(kSideW + kPadX), right = cr.right - S(kPadX);
  const int footer = cr.bottom - S(kFooterH);
  move(w, C_SAVE, right - S(72), footer + S(13), S(72), S(33));
  move(w, C_CANCEL, right - S(72 + 10 + 80), footer + S(13), S(80), S(33));

  g_rows.clear();
  SetRectEmpty(&g_dirBox);
  const int cardTop = S(kTitleH + 98);
  int y = cardTop + S(41);  // below the card header
  for (int p = 0; p < (int)pages().size(); ++p) {
    for (const Row& row : pages()[p].rows) {
      const bool shown = p == g_page;
      const int show = shown ? SW_SHOWNA : SW_HIDE;
      ShowWindow(GetDlgItem(w, row.id), show);
      if (row.kind == Kind::Folder) ShowWindow(GetDlgItem(w, C_BROWSE), show);
      if (!shown) continue;

      const int h = S(row.sub ? 64.0f : row.kind == Kind::Toggle ? 49.0f : 59.0f);
      const RECT r{left, y, right, y + h};
      g_rows.push_back({r, &row});
      const int edge = r.right - S(18), mid = y + h / 2;
      switch (row.kind) {
        case Kind::Combo: {
          HWND c = GetDlgItem(w, row.id);
          SetWindowPos(c, nullptr, 0, 0, S(200), S(300), SWP_NOMOVE | SWP_NOZORDER);  // height includes the list
          RECT wr;
          GetWindowRect(c, &wr);  // centre the closed box in the row
          SetWindowPos(c, nullptr, edge - S(200), mid - (wr.bottom - wr.top) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
          break;
        }
        case Kind::Segmented: {
          const Seg* s = seg(GetDlgItem(w, row.id));
          const int width = s->r.empty() ? S(200) : s->r.back().right + S(4);
          move(w, row.id, edge - width, mid - S(35) / 2, width, S(35));
          break;
        }
        case Kind::Toggle: move(w, row.id, edge - S(38), mid - S(11), S(38), S(22)); break;
        case Kind::Key: move(w, row.id, edge - S(140), mid - S(16), S(140), S(32)); break;
        case Kind::Button: move(w, row.id, edge - S(140), mid - S(16), S(140), S(33)); break;
        case Kind::Folder: {
          move(w, C_BROWSE, edge - S(74), mid - S(16), S(74), S(33));
          g_dirBox = {edge - S(74 + 8 + 280), mid - S(16), edge - S(74 + 8), mid + S(17)};
          HDC dc = GetDC(w);
          HGDIOBJ old = SelectObject(dc, g_fonts.mono);
          TEXTMETRICW tm{};
          GetTextMetricsW(dc, &tm);
          SelectObject(dc, old);
          ReleaseDC(w, dc);
          move(w, row.id, g_dirBox.left + S(10), mid - tm.tmHeight / 2, g_dirBox.right - g_dirBox.left - S(18),
               tm.tmHeight);
          break;
        }
      }
      y += h;
    }
  }
  g_card = {left, cardTop, right, y};
  InvalidateRect(w, nullptr, FALSE);
}

void paintWindow(HWND w, HDC target) {
  RECT cr;
  GetClientRect(w, &cr);
  ui::Buffer b(target, cr);
  HDC dc = b.dc;
  const int line = std::max(1, S(1));
  ui::fill(dc, cr, ui::kCanvas);
  ui::fill(dc, {0, 0, cr.right, S(kTitleH)}, ui::kSidebar);
  ui::fill(dc, {0, S(kTitleH), S(kSideW), cr.bottom}, ui::kSidebar);
  ui::fill(dc, {0, S(kTitleH) - line, cr.right, S(kTitleH)}, ui::kLine);
  ui::fill(dc, {S(kSideW) - line, S(kTitleH), S(kSideW), cr.bottom}, ui::kLine);

  // Sidebar: brand and status.
  drawAppIcon(dc, g_app->instance(), IDI_LOGO, S(18), S(kTitleH + 20), S(34));
  ui::text(dc, L"WolfClip", {S(63), S(kTitleH + 20), S(kSideW - 10), S(kTitleH + 54)}, g_fonts.brand, ui::kText);
  const TrayState t = g_app->trayState();
  ui::roundRect(dc, g_pill, S(9), ui::kCard, ui::kLine);
  ui::circle(dc, (float)S(29), (g_pill.top + g_pill.bottom) / 2.0f, 3.5f * g_scale, t.dot);
  ui::text(dc, t.shortState, {S(40), g_pill.top, g_pill.right - S(8), g_pill.bottom}, g_fonts.note, ui::kText);

  // Page title and card.
  const Page& page = pages()[g_page];
  const int left = S(kSideW + kPadX), right = cr.right - S(kPadX);
  ui::text(dc, page.name, {left, S(kTitleH + 24), right, S(kTitleH + 54)}, g_fonts.title, ui::kText);
  ui::text(dc, page.desc, {left, S(kTitleH + 58), right, S(kTitleH + 78)}, g_fonts.text, ui::kDim);
  ui::roundRect(dc, g_card, S(12), ui::kCard, ui::kLine);
  ui::text(dc, page.card, {g_card.left + S(18), g_card.top, g_card.right, g_card.top + S(41)}, g_fonts.bold,
           ui::kText);

  for (const RowBox& rb : g_rows) {
    const RECT r = rb.r;
    ui::fill(dc, {r.left + 1, r.top, r.right - 1, r.top + line}, ui::kLine);
    const bool on = IsWindowEnabled(GetDlgItem(w, rb.row->id)) != FALSE;
    const COLORREF color = on ? ui::kText : ui::kMuted;
    const int textRight = r.right - S(240), mid = (r.top + r.bottom) / 2;
    const int labelRight = rb.row->kind == Kind::Toggle ? r.right - S(70)
                           : rb.row->kind == Kind::Folder ? g_dirBox.left - S(10)
                                                          : textRight;
    if (rb.row->sub) {
      ui::text(dc, rb.row->label, {r.left + S(18), mid - S(20), labelRight, mid}, g_fonts.medium, color);
      ui::text(dc, rb.row->sub, {r.left + S(18), mid + S(2), labelRight, mid + S(20)}, g_fonts.note, ui::kMuted);
    } else {
      ui::text(dc, rb.row->label, {r.left + S(18), r.top, labelRight, r.bottom}, g_fonts.medium, color);
    }
  }
  if (!IsRectEmpty(&g_dirBox))
    ui::roundRect(dc, g_dirBox, S(8), ui::kCanvas,
                  GetFocus() == GetDlgItem(w, C_DIR) ? ui::kFocus : ui::kLine);

  // Footer.
  const int footer = cr.bottom - S(kFooterH);
  ui::fill(dc, {S(kSideW), footer, cr.right, footer + line}, ui::kLine);
  if (g_dirty) {
    const int mid = footer + S(kFooterH) / 2;
    ui::circle(dc, (float)(left + S(3)), (float)mid, 3 * g_scale, ui::kDim);
    ui::text(dc, L"Unsaved changes", {left + S(13), footer, left + S(220), cr.bottom}, g_fonts.note, ui::kMuted);
  }
  ui::outline(w, dc, S(12), ui::kLine);
}

void setDirty(HWND w, bool dirty) {
  g_dirty = dirty;
  EnableWindow(GetDlgItem(w, C_SAVE), dirty);
  InvalidateRect(w, nullptr, FALSE);
}

// Brushes Windows asks for, in the current theme.
void applyTheme() {
  ui::refreshTheme();
  if (g_canvasBrush) DeleteObject(g_canvasBrush);
  if (g_listBrush) DeleteObject(g_listBrush);
  g_canvasBrush = CreateSolidBrush(ui::kCanvas);
  g_listBrush = CreateSolidBrush(ui::kElevated);
}

void save(HWND w) {
  if (!g_dirty) return;
  g_app->saveAndApply(collect(w));
  ui::animateOut(w, S(14));
}

constexpr UINT_PTR kStatusTimer = 1;

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE:
      g_ready = false;
      g_page = 0;
      create(w);
      populate(w, g_app->config());
      setDirty(w, false);
      layout(w);
      g_ready = true;
      SetTimer(w, kStatusTimer, 1000, nullptr);
      return 0;
    case WM_SIZE:
      if (wp != SIZE_MINIMIZED) {
        ui::styleWindow(w, ui::kLine, S(12));
        layout(w);
      }
      return 0;
    case WM_SETTINGCHANGE:  // Windows switched between light and dark
      if (lp && lstrcmpW(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0) {
        applyTheme();
        ui::styleWindow(w, ui::kLine, S(12));
        RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
      }
      return 0;
    case WM_TIMER:
      if (wp == kStatusTimer) InvalidateRect(w, &g_pill, FALSE);
      return 0;
    case kRoundList:
      ui::styleWindow(reinterpret_cast<HWND>(wp), ui::kLine, S(8));
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(w, &ps);
      paintWindow(w, dc);
      EndPaint(w, &ps);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_NCHITTEST: {  // the bar at the top drags the window
      POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(w, &p);
      return p.y < S(kTitleH) ? HTCAPTION : HTCLIENT;
    }
    case WM_GETMINMAXINFO: {  // maximise to the work area, not over the taskbar
      MONITORINFO mi{sizeof(mi)};
      GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi);
      auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
      mm->ptMaxPosition = {mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top};
      mm->ptMaxSize = {mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top};
      return 0;
    }
    case WM_LBUTTONDOWN:
      SetFocus(w);  // clicking empty space ends hotkey capture
      return 0;
    case WM_MEASUREITEM: {
      auto* mi = (MEASUREITEMSTRUCT*)lp;
      if (mi->CtlType != ODT_COMBOBOX) break;
      mi->itemHeight = mi->itemID == (UINT)-1 ? S(27) : S(32);  // closed box : list rows
      return TRUE;
    }
    case WM_DRAWITEM: {
      auto* di = (const DRAWITEMSTRUCT*)lp;
      const int id = (int)di->CtlID;
      if (di->CtlType == ODT_COMBOBOX) drawComboItem(di);
      else if (di->CtlType != ODT_BUTTON) break;
      else if (isToggle(id)) drawToggle(di);
      else if (id >= C_NAV) drawNav(di);
      else if (id == C_MIN || id == C_MAX || id == C_CLOSE) drawWindowButton(di);
      else drawButton(di);
      return TRUE;
    }
    case WM_CTLCOLORLISTBOX:
      SetBkColor((HDC)wp, ui::kElevated);
      SetTextColor((HDC)wp, ui::kText);
      return (LRESULT)g_listBrush;
    case WM_CTLCOLOREDIT:
      SetBkColor((HDC)wp, ui::kCanvas);
      SetTextColor((HDC)wp, ui::kDim);
      return (LRESULT)g_canvasBrush;
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      const UINT code = HIWORD(wp);
      const bool click = code == BN_CLICKED || code == BN_DOUBLECLICKED;
      if (code == kChanged) {
        setDirty(w, true);
        return 0;
      }
      if (isToggle(id)) {
        if (click) {
          flipToggle(w, id);
          if (id == C_MIC) syncAudio(w);
          setDirty(w, true);
        }
        return 0;
      }
      if (id >= C_NAV) {
        if (click && g_page != id - C_NAV) {
          g_page = id - C_NAV;
          layout(w);
          for (int i = 0; i < (int)pages().size(); ++i) InvalidateRect(GetDlgItem(w, C_NAV + i), nullptr, FALSE);
        }
        return 0;
      }
      if (code == CBN_DROPDOWN || code == CBN_CLOSEUP) InvalidateRect((HWND)lp, nullptr, FALSE);
      if (code == CBN_DROPDOWN) {  // round the drop-down list too
        COMBOBOXINFO info{sizeof(info)};
        if (GetComboBoxInfo((HWND)lp, &info)) PostMessageW(w, kRoundList, (WPARAM)info.hwndList, 0);
      }
      if (code == CBN_SELCHANGE && lp) {
        if (id == C_SOUNDSRC) syncAudio(w);
        setDirty(w, true);
        return 0;
      }
      switch (id) {
        case C_DIR:
          if (code == EN_SETFOCUS || code == EN_KILLFOCUS) InvalidateRect(w, &g_dirBox, FALSE);
          if (code == EN_CHANGE && g_ready) setDirty(w, true);
          return 0;
        case C_BROWSE:
          if (click) browseFolder(w);
          return 0;
        case C_CONFIG:
          if (click)
            ShellExecuteW(nullptr, L"open", L"notepad.exe",
                          widen("\"" + paths::configFile() + "\"").c_str(), nullptr, SW_SHOWNORMAL);
          return 0;
        case C_LOGS:
          if (click)
            ShellExecuteW(nullptr, L"open", widen(paths::logDir()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
          return 0;
        case C_SAVE:
          if (click) save(w);
          return 0;
        case IDOK:  // Enter
          save(w);
          return 0;
        case C_MIN:
          if (click) ShowWindow(w, SW_MINIMIZE);
          return 0;
        case C_MAX:
          if (click) ShowWindow(w, IsZoomed(w) ? SW_RESTORE : SW_MAXIMIZE);
          return 0;
        case C_CLOSE:
        case C_CANCEL:
        case IDCANCEL:  // Esc
          if (click) ui::animateOut(w, S(14));
          return 0;
      }
      break;
    }
    case WM_CLOSE:
      ui::animateOut(w, S(14));
      return 0;
    case WM_DESTROY:
      ui::stopAnimation(w);
      KillTimer(w, kStatusTimer);
      g_wnd = nullptr;
      return 0;
    case WM_NCDESTROY:  // children are gone, so their fonts can go too
      ui::freeFonts(g_fonts);

      break;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

void registerOnce(HINSTANCE inst) {
  static bool done = false;
  if (done) return;
  done = true;
  INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&icc);

  WNDCLASSEXW wc{sizeof(wc)};
  wc.lpfnWndProc = proc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"WolfClipSettings";
  wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
  RegisterClassExW(&wc);
  WNDCLASSEXW kc{sizeof(kc)};
  kc.lpfnWndProc = keyBoxProc;
  kc.hInstance = inst;
  kc.hCursor = LoadCursorW(nullptr, IDC_HAND);
  kc.lpszClassName = kKeyClass;
  RegisterClassExW(&kc);
  WNDCLASSEXW sc{sizeof(sc)};
  sc.lpfnWndProc = segProc;
  sc.hInstance = inst;
  sc.hCursor = LoadCursorW(nullptr, IDC_HAND);
  sc.lpszClassName = kSegClass;
  RegisterClassExW(&sc);
}

} // namespace

void showSettingsDialog(App& app) {
  if (g_wnd && ui::closing(g_wnd)) DestroyWindow(g_wnd);  // reopened while fading out
  if (g_wnd) {
    if (IsIconic(g_wnd)) ShowWindow(g_wnd, SW_RESTORE);
    SetForegroundWindow(g_wnd);
    return;
  }
  g_app = &app;
  registerOnce(app.instance());
  applyTheme();
  RECT work;
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  // Follow the display scaling, but never grow past the screen.
  g_scale = std::min({GetDpiForSystem() / 96.0f, (work.right - work.left) / (float)kW,
                      (work.bottom - work.top) / (float)kH});
  g_fonts = ui::makeFonts(g_scale);

  const int cx = S(kW), cy = S(kH);
  g_wnd = CreateWindowExW(WS_EX_APPWINDOW, L"WolfClipSettings", L"WolfClip Settings",
                          WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN,
                          work.left + (work.right - work.left - cx) / 2,
                          work.top + (work.bottom - work.top - cy) / 2, cx, cy, nullptr, nullptr,
                          app.instance(), nullptr);
  if (!g_wnd) return;
  ui::styleWindow(g_wnd, ui::kLine, S(12));
  ui::animateIn(g_wnd, S(14));
  SetForegroundWindow(g_wnd);
}
