#include "ui.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

// GDI+ uses min/max, which NOMINMAX removes.
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <objidl.h>
#include <gdiplus.h>

namespace ui {
namespace {

void startGdiplus() {
  static const bool started = [] {
    Gdiplus::GdiplusStartupInput in;
    ULONG_PTR token = 0;
    return Gdiplus::GdiplusStartup(&token, &in, nullptr) == Gdiplus::Ok;  // for the life of the process
  }();
  (void)started;
}

Gdiplus::Color gc(COLORREF c) { return Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)); }

void smooth(Gdiplus::Graphics& g) {
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
}

bool hasFont(const wchar_t* face) {
  LOGFONTW lf{};
  lf.lfCharSet = DEFAULT_CHARSET;
  lstrcpynW(lf.lfFaceName, face, LF_FACESIZE);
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

// ---- SVG path data (M L H V C A Z, absolute and relative) ----

// An SVG elliptical arc (no rotation needed by these icons) as Beziers.
void addArc(Gdiplus::GraphicsPath& path, float x0, float y0, float rx, float ry, bool large, bool sweep,
            float x1, float y1) {
  if (rx <= 0 || ry <= 0 || (x0 == x1 && y0 == y1)) {
    path.AddLine(x0, y0, x1, y1);
    return;
  }
  const float px = (x0 - x1) / 2, py = (y0 - y1) / 2;
  const float grow = px * px / (rx * rx) + py * py / (ry * ry);
  if (grow > 1) {
    rx *= std::sqrt(grow);
    ry *= std::sqrt(grow);
  }
  const float num = rx * rx * ry * ry - rx * rx * py * py - ry * ry * px * px;
  const float den = rx * rx * py * py + ry * ry * px * px;
  const float k = (large == sweep ? -1.0f : 1.0f) * std::sqrt(std::max(0.0f, num / den));
  const float cxp = k * rx * py / ry, cyp = -k * ry * px / rx;
  const float cx = cxp + (x0 + x1) / 2, cy = cyp + (y0 + y1) / 2;
  float a = std::atan2((py - cyp) / ry, (px - cxp) / rx);
  float delta = std::atan2((-py - cyp) / ry, (-px - cxp) / rx) - a;
  constexpr float kPi = 3.14159265f;
  if (sweep && delta < 0) delta += 2 * kPi;
  if (!sweep && delta > 0) delta -= 2 * kPi;
  const int steps = std::max(1, (int)std::ceil(std::fabs(delta) / (kPi / 2) - 0.001f));
  const float step = delta / steps, h = 4.0f / 3.0f * std::tan(step / 4);
  for (int i = 0; i < steps; ++i, a += step) {
    const float b = a + step;
    path.AddBezier(cx + rx * std::cos(a), cy + ry * std::sin(a),
                   cx + rx * (std::cos(a) - h * std::sin(a)), cy + ry * (std::sin(a) + h * std::cos(a)),
                   cx + rx * (std::cos(b) + h * std::sin(b)), cy + ry * (std::sin(b) - h * std::cos(b)),
                   cx + rx * std::cos(b), cy + ry * std::sin(b));
  }
}

void addPath(Gdiplus::GraphicsPath& path, const char* p) {
  float x = 0, y = 0, startX = 0, startY = 0;
  char cmd = 0;
  auto num = [&p] {
    while (*p == ' ' || *p == ',') ++p;
    char* end = nullptr;
    const float v = std::strtof(p, &end);
    p = end;
    return v;
  };
  while (*p) {
    if (*p == ' ' || *p == ',') { ++p; continue; }
    if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) cmd = *p++;
    const bool rel = cmd >= 'a';
    const float ox = rel ? x : 0, oy = rel ? y : 0;
    switch (cmd) {
      case 'M': case 'm':
        x = ox + num(); y = oy + num();
        startX = x; startY = y;
        path.StartFigure();
        cmd = rel ? 'l' : 'L';
        break;
      case 'L': case 'l': case 'H': case 'h': case 'V': case 'v': {
        float nx = x, ny = y;
        if (cmd == 'H' || cmd == 'h') nx = ox + num();
        else if (cmd == 'V' || cmd == 'v') ny = oy + num();
        else { nx = ox + num(); ny = oy + num(); }
        path.AddLine(x, y, nx, ny);
        x = nx; y = ny;
        break;
      }
      case 'C': case 'c': {
        const float ax = ox + num(), ay = oy + num(), bx = ox + num(), by = oy + num();
        const float nx = ox + num(), ny = oy + num();
        path.AddBezier(x, y, ax, ay, bx, by, nx, ny);
        x = nx; y = ny;
        break;
      }
      case 'A': case 'a': {
        const float rx = num(), ry = num();
        num();  // x-axis rotation, always 0 here
        const bool large = num() != 0, sweep = num() != 0;
        const float nx = ox + num(), ny = oy + num();
        addArc(path, x, y, rx, ry, large, sweep, nx, ny);
        x = nx; y = ny;
        break;
      }
      case 'Z': case 'z':
        path.CloseFigure();
        x = startX; y = startY;
        cmd = 0;
        break;
      default:
        return;
    }
  }
}

// The icons of the design, as path data. `solid` is filled instead of stroked.
struct Glyph { const char* line; const char* solid; };

Glyph glyph(Icon i) {
  switch (i) {
    case Icon::Gear:
      return {"M9 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0z "
              "M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 "
              "1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06"
              "a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09"
              "A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 "
              "1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33"
              "l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9c.26.604.852.997 1.51 1H21a2 2 0 1 1 "
              "0 4h-.09a1.65 1.65 0 0 0-1.51 1z", nullptr};
    case Icon::Copy:
      return {"M11 9h9a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2h-9a2 2 0 0 1-2-2v-9a2 2 0 0 1 2-2z "
              "M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1", nullptr};
    case Icon::Folder:
      return {"M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z", nullptr};
    case Icon::Record:
      return {"M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0z", "M9 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0z"};
    case Icon::Power:
      return {"M18.36 6.64a9 9 0 1 1-12.73 0 M12 2v10", nullptr};
    case Icon::ChevronRight:
      return {"M9 18l6-6-6-6", nullptr};
    case Icon::ChevronDown:
      return {"M6 9l6 6 6-6", nullptr};
    case Icon::Eye:
      return {"M2 12C4.5 7.5 8 5 12 5C16 5 19.5 7.5 22 12C19.5 16.5 16 19 12 19C8 19 4.5 16.5 2 12Z "
              "M9 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0z", nullptr};
    case Icon::Video:
      return {"M4.5 6h9a2.5 2.5 0 0 1 2.5 2.5v7a2.5 2.5 0 0 1-2.5 2.5h-9a2.5 2.5 0 0 1-2.5-2.5v-7"
              "a2.5 2.5 0 0 1 2.5-2.5z M16 10l6-3v10l-6-3z", nullptr};
    case Icon::Mic:
      return {"M12 2a3 3 0 0 0-3 3v7a3 3 0 0 0 6 0V5a3 3 0 0 0-3-3z M19 10v2a7 7 0 0 1-14 0v-2 M12 19v3", nullptr};
    case Icon::Keyboard:
      return {"M4.5 5h15a2.5 2.5 0 0 1 2.5 2.5v9a2.5 2.5 0 0 1-2.5 2.5h-15a2.5 2.5 0 0 1-2.5-2.5v-9"
              "a2.5 2.5 0 0 1 2.5-2.5z M6 9h.01 M10 9h.01 M14 9h.01 M18 9h.01 M8 15h8", nullptr};
    case Icon::Sliders:
      return {"M4 21v-7 M4 10V3 M12 21v-9 M12 8V3 M20 21v-5 M20 12V3 M1 14h6 M9 8h6 M17 16h6", nullptr};
    case Icon::Minimize:
      return {"M4 12h16", nullptr};
    case Icon::Maximize:
      return {"M4 4h16v16H4z", nullptr};
    case Icon::Close:
      return {"M5 5l14 14 M19 5L5 19", nullptr};
  }
  return {nullptr, nullptr};
}

}  // namespace

void refreshTheme() {
  DWORD v = 0, size = sizeof(v);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
               L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &size);
  light = v != 0;
  auto set = [](COLORREF& c, int dark, int lightRgb) {
    const int x = light ? lightRgb : dark;
    c = RGB(x >> 16, (x >> 8) & 0xFF, x & 0xFF);
  };
  set(kCanvas, 0x0E1013, 0xF6F7F9);
  set(kSidebar, 0x111317, 0xF0F2F5);
  set(kPopover, 0x121418, 0xFFFFFF);
  set(kPopLine, 0x232730, 0xE2E5EC);
  set(kCard, 0x15181D, 0xFFFFFF);
  set(kElevated, 0x1C2027, 0xF3F4F7);
  set(kHover, 0x21262F, 0xE9ECF1);
  set(kLine, 0x232730, 0xE2E5EC);
  set(kLineStrong, 0x323846, 0xCDD3DE);
  set(kFocus, 0x323846, 0xCDD3DE);
  set(kText, 0xF5F7FA, 0x111318);
  set(kDim, 0x9AA2B1, 0x576071);
  set(kMuted, 0x687080, 0x7C8596);
  set(kAccent, 0xF5F7FA, 0x111318);
  set(kAccentHover, 0xFFFFFF, 0x222630);
  set(kOnAccent, 0x0E1013, 0xFFFFFF);
  set(kKeyFill, 0xE3E6EC, 0x323439);
  set(kKeyLine, 0xCFD4DE, 0x45474B);
  set(kKeyText, 0x363C48, 0xE4E7EE);
  set(kSwitchOff, 0x252A34, 0xDDE1E8);
  set(kSwitchKnob, 0x8B93A2, 0xFFFFFF);
  set(kDangerText, 0xFCA5A5, 0xB91C1C);
  set(kStage, 0x090A0D, 0x14171D);
  set(kPaused, 0xF59E0B, 0xD97706);
  set(kSaved, 0x38BDF8, 0x0284C7);
}

COLORREF mix(COLORREF a, COLORREF b, float t) {
  auto ch = [t](int x, int y) { return (int)(x + (y - x) * t + 0.5f); };
  return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
}

Fonts makeFonts(float scale) {
  static const bool variable = hasFont(L"Segoe UI Variable Text");
  static const bool cascadia = hasFont(L"Cascadia Code");
  const wchar_t* body = variable ? L"Segoe UI Variable Text" : L"Segoe UI";
  const wchar_t* display = variable ? L"Segoe UI Variable Display" : L"Segoe UI";
  const wchar_t* mono = cascadia ? L"Cascadia Code" : L"Consolas";
  auto make = [scale](const wchar_t* face, float px, int weight) {
    return CreateFontW(-(int)(px * scale + 0.5f), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
  };
  return {make(body, 13.5f, FW_NORMAL),   make(body, 13.5f, FW_MEDIUM),  make(body, 13, FW_SEMIBOLD),
          make(body, 12, FW_NORMAL),      make(body, 14.5f, FW_SEMIBOLD), make(display, 16, FW_SEMIBOLD), make(display, 20, FW_SEMIBOLD),
          make(mono, 12.5f, FW_NORMAL),   make(mono, 11, FW_NORMAL)};
}

void freeFonts(Fonts& f) {
  for (HFONT h : {f.text, f.medium, f.bold, f.note, f.head, f.brand, f.title, f.mono, f.monoSmall})
    if (h) DeleteObject(h);
  f = {};
}

void roundRect(HDC dc, const RECT& r, int radius, COLORREF fillColor, COLORREF line) {
  startGdiplus();
  Gdiplus::Graphics g(dc);
  smooth(g);
  const float x = (float)r.left, y = (float)r.top;
  const float w = (float)(r.right - r.left - 1), h = (float)(r.bottom - r.top - 1);
  const float d = std::max(1.0f, std::min((float)radius * 2, std::min(w, h)));
  Gdiplus::GraphicsPath p;
  p.AddArc(x, y, d, d, 180, 90);
  p.AddArc(x + w - d, y, d, d, 270, 90);
  p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
  p.AddArc(x, y + h - d, d, d, 90, 90);
  p.CloseFigure();
  if (fillColor != kNone) {
    Gdiplus::SolidBrush b(gc(fillColor));
    g.FillPath(&b, &p);
  }
  if (line != kNone || fillColor != kNone) {
    // A pen in the fill colour keeps the edge the same size with or without a border.
    Gdiplus::Pen pen(gc(line != kNone ? line : fillColor), 1.0f);
    g.DrawPath(&pen, &p);
  }
}

void fill(HDC dc, const RECT& r, COLORREF c) {
  SetBkColor(dc, c);
  ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &r, nullptr, 0, nullptr);
}

void circle(HDC dc, float cx, float cy, float radius, COLORREF c) {
  startGdiplus();
  Gdiplus::Graphics g(dc);
  smooth(g);
  Gdiplus::SolidBrush b(gc(c));
  g.FillEllipse(&b, cx - radius, cy - radius, radius * 2, radius * 2);
}

void text(HDC dc, const std::wstring& s, RECT r, HFONT f, COLORREF c, UINT align) {
  SetBkMode(dc, TRANSPARENT);
  HGDIOBJ old = SelectObject(dc, f);
  SetTextColor(dc, c);
  DrawTextW(dc, s.c_str(), -1, &r, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
  SelectObject(dc, old);
}

int textWidth(HDC dc, const std::wstring& s, HFONT f) {
  HGDIOBJ old = SelectObject(dc, f);
  SIZE size{};
  GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &size);
  SelectObject(dc, old);
  return size.cx;
}

void icon(HDC dc, Icon which, const RECT& r, COLORREF c, float stroke) {
  startGdiplus();
  Gdiplus::Graphics g(dc);
  smooth(g);
  g.TranslateTransform((float)r.left, (float)r.top);
  g.ScaleTransform((r.right - r.left) / 24.0f, (r.bottom - r.top) / 24.0f);
  const Glyph gl = glyph(which);
  Gdiplus::GraphicsPath line;
  addPath(line, gl.line);
  Gdiplus::Pen pen(gc(c), stroke);
  pen.SetStartCap(Gdiplus::LineCapRound);
  pen.SetEndCap(Gdiplus::LineCapRound);
  pen.SetLineJoin(Gdiplus::LineJoinRound);
  g.DrawPath(&pen, &line);
  if (gl.solid) {
    Gdiplus::GraphicsPath solid;
    addPath(solid, gl.solid);
    Gdiplus::SolidBrush b(gc(c));
    g.FillPath(&b, &solid);
  }
}

namespace {

// True when the primary display runs on an AMD, NVIDIA or Intel graphics chip,
// where Windows rounds corners itself.
bool windowsRounds() {
  static const bool yes = [] {
    DISPLAY_DEVICEW d{sizeof(d)};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &d, 0); ++i) {
      if (!(d.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)) continue;
      const std::wstring id = d.DeviceID;
      for (const wchar_t* vendor : {L"VEN_1002", L"VEN_10DE", L"VEN_8086"})
        if (id.find(vendor) != std::wstring::npos) return true;
      return false;
    }
    return false;
  }();
  return yes;
}

}  // namespace

void styleWindow(HWND w, COLORREF border, int radius) {
  const DWORD round = 2;  // DWMWCP_ROUND
  DwmSetWindowAttribute(w, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
  DwmSetWindowAttribute(w, 34 /* DWMWA_BORDER_COLOR */, &border, sizeof(border));
  if (windowsRounds()) return;
  HRGN shape = nullptr;  // none while maximised
  if (!IsZoomed(w)) {
    RECT r;
    GetWindowRect(w, &r);
    RECT c;
    GetClientRect(w, &c);
    POINT origin{0, 0};
    ClientToScreen(w, &origin);
    const int x = origin.x - r.left, y = origin.y - r.top;  // resize borders stay outside
    shape = CreateRoundRectRgn(x, y, x + c.right + 1, y + c.bottom + 1, radius * 2, radius * 2);
  }
  SetWindowRgn(w, shape, TRUE);  // Windows owns the region from here
}

void outline(HWND w, HDC dc, int radius, COLORREF line) {
  if (windowsRounds() || IsZoomed(w)) return;
  RECT r;
  GetClientRect(w, &r);
  roundRect(dc, r, radius, kNone, line);
}

namespace {

constexpr wchar_t kAnimProp[] = L"wolfclip.anim";
constexpr UINT_PTR kAnimTimer = 0xA41;
constexpr float kOpenMs = 240, kCloseMs = 180;

struct Anim {
  LARGE_INTEGER start;
  int x, y, dy;  // where the window rests, and how far away it starts
  bool closing;
};

Anim* animOf(HWND w) { return static_cast<Anim*>(GetPropW(w, kAnimProp)); }

void setLayered(HWND w, bool on) {
  const LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
  SetWindowLongPtrW(w, GWL_EXSTYLE, on ? ex | WS_EX_LAYERED : ex & ~(LONG_PTR)WS_EX_LAYERED);
}

// One frame; t runs from 0 to 1.
void frame(HWND w, const Anim& a, float t) {
  // Ease out on the way in, ease in on the way out. `shown` is 0 (gone) to 1.
  const float shown = a.closing ? 1 - t * t : 1 - (1 - t) * (1 - t) * (1 - t);
  SetLayeredWindowAttributes(w, 0, (BYTE)(255 * shown + 0.5f), LWA_ALPHA);
  SetWindowPos(w, nullptr, a.x, a.y + (int)(a.dy * (1 - shown) + (a.dy > 0 ? 0.5f : -0.5f)), 0, 0,
               SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void CALLBACK animTick(HWND w, UINT, UINT_PTR, DWORD) {
  Anim* a = animOf(w);
  if (!a) return;
  LARGE_INTEGER now, hz;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&hz);
  const float ms = (now.QuadPart - a->start.QuadPart) * 1000.0f / hz.QuadPart;
  const float t = std::min(1.0f, ms / (a->closing ? kCloseMs : kOpenMs));
  frame(w, *a, t);
  if (t < 1) return;
  const bool close = a->closing;
  stopAnimation(w);
  if (close) {
    DestroyWindow(w);
  } else {
    setLayered(w, false);  // back to an ordinary window
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
  }
}

bool animationsOn() {
  BOOL on = TRUE;
  SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
  return on != FALSE;
}

void startAnimation(HWND w, int dy, bool close) {
  RECT r;
  GetWindowRect(w, &r);
  Anim* a = animOf(w);
  const int x = a ? a->x : r.left, y = a ? a->y : r.top;  // keep the resting place if interrupted
  stopAnimation(w);
  a = new Anim{{}, x, y, dy, close};
  SetPropW(w, kAnimProp, a);
  setLayered(w, true);
  frame(w, *a, 0);
  SetTimer(w, kAnimTimer, 10, animTick);
}

// Paint everything first, then start the clock: a window full of controls
// takes long enough to draw that the animation would otherwise be skipped.
void paintThenStart(HWND w) {
  RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
  if (Anim* a = animOf(w)) QueryPerformanceCounter(&a->start);
}

}  // namespace

void animateIn(HWND w, int dy) {
  if (animationsOn()) startAnimation(w, dy, false);
  ShowWindow(w, SW_SHOW);
  paintThenStart(w);
}

void animateOut(HWND w, int dy) {
  if (closing(w)) return;
  if (!animationsOn() || !IsWindowVisible(w) || IsIconic(w)) {
    DestroyWindow(w);
    return;
  }
  startAnimation(w, dy, true);
  // Clicks pass through while it fades.
  SetWindowLongPtrW(w, GWL_EXSTYLE, GetWindowLongPtrW(w, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
  paintThenStart(w);
}

bool closing(HWND w) {
  const Anim* a = animOf(w);
  return a && a->closing;
}

void stopAnimation(HWND w) {
  if (Anim* a = animOf(w)) {
    KillTimer(w, kAnimTimer);
    RemovePropW(w, kAnimProp);
    delete a;
  }
}

Buffer::Buffer(HDC t, const RECT& rc) : target(t), r(rc) {
  dc = CreateCompatibleDC(t);
  bmp = CreateCompatibleBitmap(t, std::max<LONG>(1, r.right), std::max<LONG>(1, r.bottom));
  old = SelectObject(dc, bmp);
}

Buffer::~Buffer() {
  BitBlt(target, 0, 0, r.right, r.bottom, dc, 0, 0, SRCCOPY);
  SelectObject(dc, old);
  DeleteObject(bmp);
  DeleteDC(dc);
}

}  // namespace ui
