// Settings window built from plain Win32 controls (no resource script needed),
// drawn in WolfClip's dark style: the same colours as the clip popup.
// Everything not shown here is still editable in config.json.
#include "app.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <string>
#include <vector>

// GDI+ uses min/max, which NOMINMAX removes.
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <objidl.h>
#include <gdiplus.h>

namespace {

// The dialog shows only what people change. Codec, rate control, bitrate,
// encoder preset, output scale, post-roll and fast start stay in config.json
// ("Open config.json" opens it).
enum Ctl : int {
  C_SOURCE = 200, C_LENGTH, C_QUALITY, C_RES, C_FPS, C_SOUNDSRC, C_MIC, C_MIXED,
  C_HK_CLIP, C_HK_SHOT, C_HK_TOGGLE, C_HK_SWITCH, C_DIR, C_BROWSE, C_CONTAINER, C_SHOTFMT,
  C_TOAST, C_SOUND, C_AUTOSTART, C_ARM, C_CONFIG, C_SAVE, C_CANCEL
};

struct Opt { const wchar_t* label; const char* value; };
const std::vector<Opt> kSource = {{L"FiveM", "game"}, {L"Desktop", "desktop"}, {L"Auto (FiveM if running)", "auto"}};
// Every save writes the whole buffer, so the clip length is the buffer length.
// RAM use is about one clip: roughly 100 / 190 / 380 MB at 1440p60 AV1.
const std::vector<Opt> kLength = {{L"Last 30 seconds", "30"}, {L"Last 60 seconds", "60"}, {L"Last 2 minutes", "120"}};
// CQP levels. Lower is sharper and bigger.
const std::vector<Opt> kQuality = {{L"Best (larger files)", "18"}, {L"High", "22"}, {L"Smaller files", "28"}};
const std::vector<Opt> kRes = {{L"2560 x 1440", "1440p"}, {L"1920 x 1080", "1080p"}, {L"Match the game", "auto"}};
const std::vector<Opt> kFps = {{L"60 fps", "60"}, {L"120 fps", "120"}};
// Which PC sound goes in the clip. Maps onto desktop_audio and
// game_audio_only: game = both on, all = desktop only, none = both off.
const std::vector<Opt> kSoundSrc = {{L"Game only", "game"}, {L"Everything on the PC", "all"}, {L"None", "none"}};
const std::vector<Opt> kContainer = {{L"MP4", "mp4"}, {L"MKV (survives a PC crash)", "mkv"}, {L"MOV", "mov"}};
const std::vector<Opt> kShotFmt = {{L"PNG", "png"}, {L"JPG (smaller)", "jpg"}};

// ---- Look ----

constexpr COLORREF kBg = RGB(32, 32, 32);
constexpr COLORREF kCard = RGB(43, 43, 43);
constexpr COLORREF kCardLine = RGB(53, 53, 53);
constexpr COLORREF kInput = RGB(55, 55, 55);
constexpr COLORREF kInputHot = RGB(64, 64, 64);
constexpr COLORREF kInputDown = RGB(48, 48, 48);
constexpr COLORREF kInputLine = RGB(70, 70, 70);
constexpr COLORREF kList = RGB(44, 44, 44);
constexpr COLORREF kText = RGB(240, 240, 240);
constexpr COLORREF kDim = RGB(160, 160, 160);
constexpr COLORREF kOff = RGB(105, 105, 105);
constexpr COLORREF kAccent = RGB(60, 190, 100);  // the popup's "saved" green
constexpr COLORREF kAccentHot = RGB(80, 204, 118);
constexpr COLORREF kAccentDown = RGB(50, 165, 86);
constexpr COLORREF kOnAccent = RGB(16, 16, 16);
constexpr COLORREF kNone = 0xFFFFFFFF;

App* g_app = nullptr;
HWND g_wnd = nullptr;
HFONT g_font = nullptr, g_bold = nullptr, g_title = nullptr, g_small = nullptr;
HBRUSH g_bgBrush = nullptr, g_cardBrush = nullptr, g_inputBrush = nullptr, g_listBrush = nullptr;
// What the Length and Quality boxes showed on open. If the user leaves them,
// config values that are not one of the three choices (set in config.json)
// are kept instead of being rounded.
int g_lengthShown = -1, g_qualityShown = -1;

// Text and card backgrounds the window paints itself.
struct Label { std::wstring text; RECT r; HFONT font; COLORREF color; };
std::vector<RECT> g_cards;
std::vector<Label> g_labels;
RECT g_dirBox{};

int S(int v) { return MulDiv(v, (int)GetDpiForSystem(), 96); }
RECT box(int x, int y, int w, int h) { return {S(x), S(y), S(x + w), S(y + h)}; }

Gdiplus::Color gc(COLORREF c) { return Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)); }

void smooth(Gdiplus::Graphics& g) {
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
}

void roundPath(Gdiplus::GraphicsPath& p, const RECT& r, float radius) {
  const float x = (float)r.left, y = (float)r.top;
  const float w = (float)(r.right - r.left - 1), h = (float)(r.bottom - r.top - 1);
  const float d = std::min(radius * 2, std::min(w, h));
  p.AddArc(x, y, d, d, 180, 90);
  p.AddArc(x + w - d, y, d, d, 270, 90);
  p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
  p.AddArc(x, y + h - d, d, d, 90, 90);
  p.CloseFigure();
}

// Anti-aliased rounded rectangle. fill or line may be kNone.
void roundRect(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF line = kNone) {
  Gdiplus::Graphics g(dc);
  smooth(g);
  Gdiplus::GraphicsPath p;
  roundPath(p, r, (float)radius);
  if (fill != kNone) {
    Gdiplus::SolidBrush b(gc(fill));
    g.FillPath(&b, &p);
  }
  if (line != kNone) {
    Gdiplus::Pen pen(gc(line), 1.0f);
    g.DrawPath(&pen, &p);
  }
}

void circle(HDC dc, float cx, float cy, float radius, COLORREF c) {
  Gdiplus::Graphics g(dc);
  smooth(g);
  Gdiplus::SolidBrush b(gc(c));
  g.FillEllipse(&b, cx - radius, cy - radius, radius * 2, radius * 2);
}

void chevron(HDC dc, int cx, int cy, COLORREF c) {
  Gdiplus::Graphics g(dc);
  smooth(g);
  Gdiplus::Pen pen(gc(c), S(10) / 7.0f);
  pen.SetLineJoin(Gdiplus::LineJoinRound);
  pen.SetStartCap(Gdiplus::LineCapRound);
  pen.SetEndCap(Gdiplus::LineCapRound);
  const float s = (float)S(4), x = (float)cx, y = (float)cy;
  Gdiplus::PointF pts[] = {Gdiplus::PointF(x - s, y - s / 2), Gdiplus::PointF(x, y + s / 2),
                           Gdiplus::PointF(x + s, y - s / 2)};
  g.DrawLines(&pen, pts, 3);
}

void drawText(HDC dc, const std::wstring& s, RECT r, HFONT f, COLORREF c, UINT align = DT_LEFT) {
  SetBkMode(dc, TRANSPARENT);
  HGDIOBJ old = SelectObject(dc, f);
  SetTextColor(dc, c);
  DrawTextW(dc, s.c_str(), -1, &r, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
  SelectObject(dc, old);
}

int textHeight(HFONT f) {
  HDC dc = GetDC(nullptr);
  HGDIOBJ old = SelectObject(dc, f);
  TEXTMETRICW tm{};
  GetTextMetricsW(dc, &tm);
  SelectObject(dc, old);
  ReleaseDC(nullptr, dc);
  return tm.tmHeight;
}

// Paints into a memory bitmap and copies it out at the end, so nothing flickers.
// r must start at 0,0 (a client rect).
struct Buffer {
  HDC target, dc;
  HBITMAP bmp;
  HGDIOBJ old;
  RECT r;
  Buffer(HDC t, const RECT& rc) : target(t), r(rc) {
    dc = CreateCompatibleDC(t);
    bmp = CreateCompatibleBitmap(t, std::max<LONG>(1, r.right), std::max<LONG>(1, r.bottom));
    old = SelectObject(dc, bmp);
  }
  ~Buffer() {
    BitBlt(target, 0, 0, r.right, r.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
  }
};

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

LRESULT CALLBACK hoverProc(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
  trackHover(h, m);
  if (m == WM_ERASEBKGND) return 1;
  if (m == WM_NCDESTROY) RemoveWindowSubclass(h, hoverProc, 1);
  return DefSubclassProc(h, m, wp, lp);
}

// ---- Drop-down boxes: the closed box is painted here, list items in WM_DRAWITEM ----

void paintCombo(HWND h, HDC target) {
  RECT r;
  GetClientRect(h, &r);
  Buffer b(target, r);
  FillRect(b.dc, &r, g_cardBrush);
  const bool dropped = SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0) != 0;
  const bool focus = GetFocus() == h, on = IsWindowEnabled(h) != FALSE;
  roundRect(b.dc, r, S(5), isHot(h) || dropped ? kInputHot : kInput, focus || dropped ? kAccent : kInputLine);
  const int i = (int)SendMessageW(h, CB_GETCURSEL, 0, 0);
  if (i >= 0 && SendMessageW(h, CB_GETLBTEXTLEN, i, 0) < 255) {
    wchar_t buf[256] = {};
    SendMessageW(h, CB_GETLBTEXT, i, (LPARAM)buf);
    drawText(b.dc, buf, {r.left + S(11), r.top, r.right - S(30), r.bottom}, g_font, on ? kText : kOff);
  }
  chevron(b.dc, r.right - S(16), (r.top + r.bottom) / 2, on ? kDim : kOff);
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
  HBRUSH br = CreateSolidBrush(sel ? kInputHot : kList);
  FillRect(di->hDC, &r, br);
  DeleteObject(br);
  if (sel) roundRect(di->hDC, {r.left + S(3), r.top + S(8), r.left + S(6), r.bottom - S(8)}, S(2), kAccent);
  if (SendMessageW(di->hwndItem, CB_GETLBTEXTLEN, di->itemID, 0) < 255) {
    wchar_t buf[256] = {};
    SendMessageW(di->hwndItem, CB_GETLBTEXT, di->itemID, (LPARAM)buf);
    drawText(di->hDC, buf, {r.left + S(13), r.top, r.right - S(6), r.bottom}, g_font, kText);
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
  Buffer b(target, r);
  FillRect(b.dc, &r, g_cardBrush);
  const bool focus = GetFocus() == h;
  roundRect(b.dc, r, S(5), isHot(h) ? kInputHot : kInput, focus ? kAccent : kInputLine);
  std::wstring s = widen(keyBoxValue(h));
  COLORREF c = kText;
  if (focus) {
    if (unsigned m = heldMods()) {
      s = widen(formatHotkey(m, 'A'));  // "Ctrl+Shift+A" -> "Ctrl+Shift+..."
      s = s.substr(0, s.size() - 1) + L"…";
      c = kDim;
    } else if (s.empty()) {
      s = L"Press a key";
      c = kDim;
    }
    drawText(b.dc, L"Backspace clears", {r.left, r.top, r.right - S(10), r.bottom}, g_small, kOff, DT_RIGHT);
  } else if (s.empty()) {
    s = L"Not set";
    c = kOff;
  }
  drawText(b.dc, s, {r.left + S(11), r.top, r.right - S(10), r.bottom}, g_font, c);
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
        if ((vk == VK_BACK || vk == VK_DELETE) && !mods) keyBoxSet(h, 0, 0);
        else if (!formatHotkey(mods, vk).empty()) keyBoxSet(h, mods, vk);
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

bool showFocus(const DRAWITEMSTRUCT* di) {
  return (di->itemState & ODS_FOCUS) && !(di->itemState & ODS_NOFOCUSRECT);
}

// A label on the left and a switch on the right, like Windows Settings.
void drawToggle(const DRAWITEMSTRUCT* di) {
  const RECT r = di->rcItem;
  Buffer b(di->hDC, r);
  FillRect(b.dc, &r, g_cardBrush);
  const bool on = GetWindowLongPtrW(di->hwndItem, GWLP_USERDATA) != 0;
  const bool en = !(di->itemState & ODS_DISABLED);
  const bool hot = en && isHot(di->hwndItem);
  wchar_t label[128] = {};
  GetWindowTextW(di->hwndItem, label, 128);

  const int sw = S(40), sh = S(20), top = (r.top + r.bottom - sh) / 2;
  const RECT pill{r.right - sw - S(4), top, r.right - S(4), top + sh};
  drawText(b.dc, label, {r.left, r.top, pill.left - S(12), r.bottom}, g_font, en ? kText : kOff);
  if (showFocus(di)) {
    RECT f = pill;
    InflateRect(&f, S(3), S(3));
    roundRect(b.dc, f, (f.bottom - f.top) / 2, kNone, kText);
  }
  const float cy = (pill.top + pill.bottom) / 2.0f, knob = (float)S(hot ? 6 : 5);
  if (on) {
    roundRect(b.dc, pill, sh / 2, !en ? kOff : hot ? kAccentHot : kAccent);
    circle(b.dc, pill.right - sh / 2.0f, cy, knob, en ? kOnAccent : kCard);
  } else {
    const COLORREF line = en ? kDim : kOff;
    roundRect(b.dc, pill, sh / 2, hot ? kInputHot : kCard, line);
    circle(b.dc, pill.left + sh / 2.0f, cy, knob, line);
  }
}

void drawButton(const DRAWITEMSTRUCT* di) {
  const RECT r = di->rcItem;
  Buffer b(di->hDC, r);
  FillRect(b.dc, &r, di->CtlID == C_BROWSE || di->CtlID == C_CONFIG ? g_cardBrush : g_bgBrush);
  const bool primary = di->CtlID == C_SAVE;
  const bool down = (di->itemState & ODS_SELECTED) != 0, hot = isHot(di->hwndItem);
  const COLORREF fill = primary ? (down ? kAccentDown : hot ? kAccentHot : kAccent)
                                : (down ? kInputDown : hot ? kInputHot : kInput);
  roundRect(b.dc, r, S(5), fill, primary ? kNone : kInputLine);
  if (showFocus(di)) {
    RECT f = r;
    InflateRect(&f, -S(2), -S(2));
    roundRect(b.dc, f, S(4), kNone, primary ? kOnAccent : kText);
  }
  wchar_t label[64] = {};
  GetWindowTextW(di->hwndItem, label, 64);
  drawText(b.dc, label, r, primary ? g_bold : g_font, primary ? kOnAccent : kText, DT_CENTER);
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
  fillCombo(w, C_LENGTH, kLength, c.buffer_seconds <= 45 ? "30" : c.buffer_seconds <= 90 ? "60" : "120");
  fillCombo(w, C_QUALITY, kQuality, c.cqp <= 20 ? "18" : c.cqp <= 25 ? "22" : "28");
  g_lengthShown = comboIndex(w, C_LENGTH);
  g_qualityShown = comboIndex(w, C_QUALITY);
  fillCombo(w, C_RES, kRes, c.resolution);
  fillCombo(w, C_FPS, kFps, std::to_string(c.fps));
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
  if (comboIndex(w, C_LENGTH) != g_lengthShown) c.buffer_seconds = std::stoi(comboValue(w, C_LENGTH, kLength));
  if (comboIndex(w, C_QUALITY) != g_qualityShown) {
    c.cqp = std::stoi(comboValue(w, C_QUALITY, kQuality));
    c.rate_control = "CQP";  // the quality choice is a CQP level
  }
  c.resolution = comboValue(w, C_RES, kRes);
  c.fps = std::stoi(comboValue(w, C_FPS, kFps));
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

// Two columns of cards. Section titles and row labels are painted by the
// window; each row holds one control.
void build(HWND w) {
  constexpr int M = 24;     // window margin
  constexpr int TOP = 92;   // below the header
  constexpr int CW = 340;   // column width
  constexpr int GAP = 20;   // between the columns
  constexpr int P = 16;     // card padding
  constexpr int LW = 112;   // label width
  constexpr int RH = 38;    // row height
  constexpr int CH = 30;    // control height
  constexpr int FW = CW - 2 * P - LW;  // field width
  constexpr int RIGHT = M + 2 * CW + GAP;
  g_cards.clear();
  g_labels.clear();

  auto label = [&](const wchar_t* t, RECT r, HFONT f, COLORREF c) { g_labels.push_back({t, r, f, c}); };
  auto make = [&](const wchar_t* cls, const wchar_t* t, DWORD style, RECT r, int id) {
    HWND c = CreateWindowExW(0, cls, t, WS_CHILD | WS_VISIBLE | style, r.left, r.top, r.right - r.left,
                             r.bottom - r.top, w, (HMENU)(INT_PTR)id, g_app->instance(), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, FALSE);
    return c;
  };

  label(L"Settings", box(M, 16, 400, 40), g_title, kText);
  label(L"Changes take effect when you press Save.", box(M, 56, 500, 20), g_small, kDim);

  int x = M, y = TOP, cardTop = 0;
  auto section = [&](const wchar_t* t) {
    label(t, box(x + 2, y, CW, 20), g_bold, kText);
    y += 28;
    cardTop = y;
    y += 6;
  };
  auto endSection = [&] {
    y += 6;
    g_cards.push_back(box(x, cardTop, CW, y - cardTop));
    y += 20;
  };
  auto rowLabel = [&](const wchar_t* t) { label(t, box(x + P, y, LW, RH), g_font, kText); };
  auto field = [&] { return box(x + P + LW, y + (RH - CH) / 2, FW, CH); };
  auto combo = [&](const wchar_t* t, int id) {
    rowLabel(t);
    RECT r = field();
    r.bottom = r.top + S(300);  // a combo's height includes its drop list
    HWND c = make(WC_COMBOBOXW, L"",
                  CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, r, id);
    SetWindowSubclass(c, comboProc, 2, 0);
    RECT wr;
    GetWindowRect(c, &wr);  // centre the closed box in the row
    SetWindowPos(c, nullptr, r.left, S(y) + (S(RH) - (wr.bottom - wr.top)) / 2, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER);
    y += RH;
  };
  auto key = [&](const wchar_t* t, int id) {
    rowLabel(t);
    make(kKeyClass, L"", WS_TABSTOP, field(), id);
    y += RH;
  };
  auto button = [&](const wchar_t* t, RECT r, int id) {
    SetWindowSubclass(make(WC_BUTTONW, t, BS_OWNERDRAW | WS_TABSTOP, r, id), hoverProc, 1, 0);
  };
  auto toggle = [&](const wchar_t* t, int id) {
    button(t, box(x + P, y + (RH - CH) / 2, CW - 2 * P, CH), id);
    y += RH;
  };

  // Left column.
  section(L"Recording");
  combo(L"Record", C_SOURCE);
  combo(L"Clip length", C_LENGTH);
  combo(L"Quality", C_QUALITY);
  combo(L"Resolution", C_RES);
  combo(L"Frame rate", C_FPS);
  endSection();
  section(L"Audio");
  combo(L"PC sound", C_SOUNDSRC);
  toggle(L"Record my microphone", C_MIC);
  toggle(L"Mix PC sound and mic on track 1", C_MIXED);
  endSection();
  section(L"Files");
  {
    rowLabel(L"Save to");
    constexpr int BW = 70;
    g_dirBox = box(x + P + LW, y + (RH - CH) / 2, FW - BW - 6, CH);
    const int th = textHeight(g_font);
    make(WC_EDITW, L"", ES_AUTOHSCROLL | WS_TABSTOP,
         {g_dirBox.left + S(10), (g_dirBox.top + g_dirBox.bottom - th) / 2, g_dirBox.right - S(6),
          (g_dirBox.top + g_dirBox.bottom - th) / 2 + th},
         C_DIR);
    button(L"Browse", box(x + CW - P - BW, y + (RH - CH) / 2, BW, CH), C_BROWSE);
    y += RH;
  }
  combo(L"Video format", C_CONTAINER);
  combo(L"Screenshots", C_SHOTFMT);
  endSection();
  const int leftBottom = y;

  // Right column.
  x = M + CW + GAP;
  y = TOP;
  section(L"Hotkeys");
  key(L"Save clip", C_HK_CLIP);
  key(L"Screenshot", C_HK_SHOT);
  key(L"Start / stop", C_HK_TOGGLE);
  key(L"FiveM / desktop", C_HK_SWITCH);
  endSection();
  section(L"General");
  toggle(L"Show a popup when a clip is saved", C_TOAST);
  toggle(L"Play a sound when a clip is saved", C_SOUND);
  toggle(L"Start WolfClip with Windows", C_AUTOSTART);
  toggle(L"Start recording when WolfClip starts", C_ARM);
  endSection();
  section(L"Advanced");
  label(L"Codec, bitrate and more", box(x + P, y, CW - 2 * P - 140, RH), g_font, kDim);
  button(L"Open config.json", box(x + CW - P - 132, y + (RH - CH) / 2, 132, CH), C_CONFIG);
  y += RH;
  endSection();

  y = std::max(leftBottom, y);
  button(L"Save", box(RIGHT - 96 - 8 - 96, y, 96, 32), C_SAVE);
  button(L"Cancel", box(RIGHT - 96, y, 96, 32), C_CANCEL);
  y += 32 + M;

  RECT r{0, 0, S(RIGHT + M), S(y)};
  AdjustWindowRectEx(&r, (DWORD)GetWindowLongW(w, GWL_STYLE), FALSE, (DWORD)GetWindowLongW(w, GWL_EXSTYLE));
  SetWindowPos(w, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
}

void paintWindow(HWND w, HDC target) {
  RECT cr;
  GetClientRect(w, &cr);
  Buffer b(target, cr);
  FillRect(b.dc, &cr, g_bgBrush);
  for (const auto& r : g_cards) roundRect(b.dc, r, S(8), kCard, kCardLine);
  roundRect(b.dc, g_dirBox, S(5), kInput, GetFocus() == GetDlgItem(w, C_DIR) ? kAccent : kInputLine);
  for (const auto& l : g_labels) drawText(b.dc, l.text, l.r, l.font, l.color);
}

void save(HWND w) {
  Config c = collect(w);
  DestroyWindow(w);
  g_app->saveAndApply(c);
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE:
      build(w);
      populate(w, g_app->config());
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
    case WM_MEASUREITEM: {
      auto* mi = (MEASUREITEMSTRUCT*)lp;
      if (mi->CtlType != ODT_COMBOBOX) break;
      mi->itemHeight = mi->itemID == (UINT)-1 ? S(24) : S(32);  // closed box : list rows
      return TRUE;
    }
    case WM_DRAWITEM: {
      auto* di = (const DRAWITEMSTRUCT*)lp;
      if (di->CtlType == ODT_COMBOBOX) drawComboItem(di);
      else if (di->CtlType == ODT_BUTTON && isToggle((int)di->CtlID)) drawToggle(di);
      else if (di->CtlType == ODT_BUTTON) drawButton(di);
      else break;
      return TRUE;
    }
    case WM_CTLCOLORLISTBOX:
      SetBkColor((HDC)wp, kList);
      SetTextColor((HDC)wp, kText);
      return (LRESULT)g_listBrush;
    case WM_CTLCOLOREDIT:
      SetBkColor((HDC)wp, kInput);
      SetTextColor((HDC)wp, kText);
      return (LRESULT)g_inputBrush;
    case WM_COMMAND: {
      const int id = LOWORD(wp), code = HIWORD(wp);
      if (isToggle(id)) {
        if (code == BN_CLICKED || code == BN_DOUBLECLICKED) {
          setToggle(w, id, !toggled(w, id));
          if (id == C_MIC) syncAudio(w);
        }
        return 0;
      }
      if (code == CBN_DROPDOWN || code == CBN_CLOSEUP) InvalidateRect((HWND)lp, nullptr, FALSE);
      switch (id) {
        case C_DIR:
          if (code == EN_SETFOCUS || code == EN_KILLFOCUS) InvalidateRect(w, &g_dirBox, FALSE);
          return 0;
        case C_SOUNDSRC:
          if (code == CBN_SELCHANGE) syncAudio(w);
          return 0;
        case C_BROWSE:
          if (code == BN_CLICKED) browseFolder(w);
          return 0;
        case C_CONFIG:
          if (code == BN_CLICKED)
            ShellExecuteW(nullptr, L"open", L"notepad.exe",
                          widen("\"" + paths::configFile() + "\"").c_str(), nullptr, SW_SHOWNORMAL);
          return 0;
        case C_SAVE:
          if (code == BN_CLICKED) save(w);
          return 0;
        case IDOK:  // Enter
          save(w);
          return 0;
        case C_CANCEL:
        case IDCANCEL:  // Esc
          if (code == BN_CLICKED) DestroyWindow(w);
          return 0;
      }
      break;
    }
    case WM_CLOSE:
      DestroyWindow(w);
      return 0;
    case WM_DESTROY:
      g_wnd = nullptr;
      return 0;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

bool hasFont(const wchar_t* face) {
  LOGFONTW lf{};
  lf.lfCharSet = DEFAULT_CHARSET;
  wcsncpy_s(lf.lfFaceName, face, _TRUNCATE);
  bool found = false;
  HDC dc = GetDC(nullptr);
  EnumFontFamiliesExW(
      dc, &lf,
      [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int {
        *(bool*)p = true;
        return 0;
      },
      (LPARAM)&found, 0);
  ReleaseDC(nullptr, dc);
  return found;
}

HFONT makeFont(const wchar_t* face, int px, int weight) {
  return CreateFontW(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                     CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

void registerOnce(HINSTANCE inst) {
  static bool done = false;
  if (done) return;
  done = true;
  INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&icc);
  Gdiplus::GdiplusStartupInput gsi;
  ULONG_PTR token = 0;
  Gdiplus::GdiplusStartup(&token, &gsi, nullptr);  // kept for the life of the process

  WNDCLASSEXW wc{sizeof(wc)};
  wc.lpfnWndProc = proc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"WolfClipSettings";
  RegisterClassExW(&wc);
  WNDCLASSEXW kc{sizeof(kc)};
  kc.lpfnWndProc = keyBoxProc;
  kc.hInstance = inst;
  kc.hCursor = LoadCursorW(nullptr, IDC_HAND);
  kc.lpszClassName = kKeyClass;
  RegisterClassExW(&kc);

  const wchar_t* text = hasFont(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
  const wchar_t* display = hasFont(L"Segoe UI Variable Display") ? L"Segoe UI Variable Display" : L"Segoe UI";
  g_font = makeFont(text, 14, FW_NORMAL);
  g_bold = makeFont(text, 14, FW_SEMIBOLD);
  g_small = makeFont(text, 12, FW_NORMAL);
  g_title = makeFont(display, 28, FW_SEMIBOLD);
  g_bgBrush = CreateSolidBrush(kBg);
  g_cardBrush = CreateSolidBrush(kCard);
  g_inputBrush = CreateSolidBrush(kInput);
  g_listBrush = CreateSolidBrush(kList);
}

} // namespace

void showSettingsDialog(App& app) {
  if (g_wnd) {
    SetForegroundWindow(g_wnd);
    return;
  }
  g_app = &app;
  registerOnce(app.instance());
  g_wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"WolfClipSettings", L"WolfClip Settings",
                          WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 400,
                          400, nullptr, nullptr, app.instance(), nullptr);
  // Dark title bar in the window's own colour (Windows 11; ignored elsewhere).
  BOOL dark = TRUE;
  DwmSetWindowAttribute(g_wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
  COLORREF caption = kBg;
  DwmSetWindowAttribute(g_wnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
  RECT wr, work;
  GetWindowRect(g_wnd, &wr);
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  SetWindowPos(g_wnd, nullptr, work.left + (work.right - work.left - (wr.right - wr.left)) / 2,
               work.top + (work.bottom - work.top - (wr.bottom - wr.top)) / 2, 0, 0,
               SWP_NOSIZE | SWP_NOZORDER);
  ShowWindow(g_wnd, SW_SHOW);
  SetForegroundWindow(g_wnd);
}
