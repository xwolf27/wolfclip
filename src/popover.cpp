// The panel a click on the tray icon opens: status, Save Clip, Screenshot and
// the everyday actions. One window, painted and hit-tested here.
#include "app.h"
#include "../res/resource.h"
#include "svg_icon.h"
#include "ui.h"

#include <windowsx.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

constexpr int kWidth = 368, kHeight = 383;

struct Item { RECT r; UINT cmd; bool enabled; };

App* g_app = nullptr;
HWND g_wnd = nullptr;
NOTIFYICONIDENTIFIER g_icon{};
ui::Fonts g_fonts{};
float g_scale = 1;
std::vector<Item> g_items;
int g_hot = -1;
int g_slide = 0;  // pixels it slides, away from the taskbar side
bool g_dismissed = false;         // lost focus, about to close
ULONGLONG g_iconDismissTick = 0;  // closed by a press on our own tray icon

int S(float v) { return (int)(v * g_scale + 0.5f); }
RECT box(float x, float y, float w, float h) { return {S(x), S(y), S(x + w), S(y + h)}; }

void layout(const TrayState& t) {
  const float aw = (kWidth - 36 - 10) / 2.25f;  // the action row is 1.25 : 1
  g_items = {
      {box(kWidth - 48, 18, 30, 30), ID_SETTINGS, true},
      {box(18, 66, aw * 1.25f, 40), ID_SAVE, t.canSave},
      {box(18 + aw * 1.25f + 10, 66, aw, 40), ID_SHOT, true},
      {box(10, 133, kWidth - 20, 36), ID_COPY_LAST, t.canCopy},
      {box(10, 172, kWidth - 20, 36), ID_OPEN_CLIPS, true},
      {box(10, 211, kWidth - 20, 36), ID_CYCLE_SOURCE, true},
      {box(10, 250, kWidth - 20, 36), ID_PREVIEW, true},
      {box(10, 289, kWidth - 20, 36), ID_TOGGLE, true},
      {box(12, 346, 66, 27), ID_SETTINGS, true},
      {box(kWidth - 12 - 100, 346, 100, 27), ID_EXIT, true},
  };
}

// A keycap badge whose right edge is `right`. Returns its left edge.
int badge(HDC dc, const std::wstring& s, int right, const RECT& row, COLORREF fill, COLORREF line,
          COLORREF color, float pad) {
  if (s.empty()) return right;
  const int w = ui::textWidth(dc, s, g_fonts.monoSmall) + S(pad * 2);
  const int h = S(20), top = (row.top + row.bottom - h) / 2;
  const RECT r{right - w, top, right, top + h};
  ui::roundRect(dc, r, S(6), fill, line);
  ui::text(dc, s, r, g_fonts.monoSmall, color, DT_CENTER);
  return r.left;
}

void paint(HDC target) {
  RECT cr;
  GetClientRect(g_wnd, &cr);
  ui::Buffer b(target, cr);
  HDC dc = b.dc;
  const TrayState t = g_app->trayState();
  layout(t);
  ui::fill(dc, cr, ui::kPopover);

  // Header (draw SVG directly onto DC for crisp anti-aliased edges).
  drawSvgIcon(dc, g_app->instance(), ui::light ? IDI_LOGO_DARK : IDI_LOGO, S(18), S(19), S(28));
  ui::text(dc, L"WolfClip", box(56, 15, 240, 21), g_fonts.head, ui::kText);
  ui::circle(dc, (float)S(59), (float)S(45), 3 * g_scale, t.dot);
  ui::text(dc, t.status, box(68, 36, 246, 18), g_fonts.note, ui::kDim);

  for (int i = 0; i < (int)g_items.size(); ++i) {
    const Item& it = g_items[i];
    const RECT r = it.r;
    const bool hot = i == g_hot && it.enabled;
    if (i == 0) {  // gear
      if (hot) ui::roundRect(dc, r, S(8), ui::kHover);
      RECT g = r;
      InflateRect(&g, -S(7), -S(7));
      ui::icon(dc, ui::Icon::Gear, g, hot ? ui::kText : ui::kDim);
    } else if (it.cmd == ID_SAVE || it.cmd == ID_SHOT) {
      const bool primary = it.cmd == ID_SAVE;
      COLORREF fill = primary ? (hot ? ui::kAccentHover : ui::kAccent) : hot ? ui::kHover : ui::kElevated;
      COLORREF line = primary ? fill : hot ? ui::kLineStrong : ui::kLine;
      COLORREF color = primary ? ui::kOnAccent : ui::kText;
      COLORREF kFill = primary ? ui::kKeyFill : ui::kElevated;
      COLORREF kLine = primary ? ui::kKeyLine : ui::kLineStrong;
      COLORREF kColor = primary ? ui::kKeyText : ui::kDim;
      if (!it.enabled) {  // 45 % opacity
        fill = ui::mix(ui::kPopover, fill, 0.45f);
        line = fill;
        color = ui::mix(ui::kPopover, color, 0.6f);
        kFill = ui::mix(ui::kPopover, kFill, 0.45f);
        kLine = ui::mix(ui::kPopover, kLine, 0.45f);
        kColor = ui::mix(ui::kPopover, kColor, 0.7f);
      }
      ui::roundRect(dc, r, S(10), fill, line);
      const wchar_t* label = primary ? L"Save Clip" : L"Screenshot";
      const int right = badge(dc, primary ? t.clipBadge : t.shotKey, r.right - S(10), r, kFill, kLine, kColor, 6);
      ui::text(dc, label, {r.left + S(13), r.top, right - S(4), r.bottom}, g_fonts.bold, color);
    } else if (r.top < S(335)) {  // menu rows
      if (hot) ui::roundRect(dc, r, S(9), ui::kHover);
      const COLORREF color = it.enabled ? ui::kText : ui::kMuted;
      const int top = (r.top + r.bottom - S(16)) / 2;
      const ui::Icon icon = it.cmd == ID_COPY_LAST      ? ui::Icon::Copy
                            : it.cmd == ID_OPEN_CLIPS   ? ui::Icon::Folder
                            : it.cmd == ID_CYCLE_SOURCE ? ui::Icon::Record
                            : it.cmd == ID_PREVIEW      ? ui::Icon::Eye
                                                        : ui::Icon::Power;
      ui::icon(dc, icon, {r.left + S(10), top, r.left + S(26), top + S(16)}, it.enabled ? ui::kDim : ui::kMuted);
      std::wstring label = it.cmd == ID_COPY_LAST      ? L"Copy last clip"
                           : it.cmd == ID_OPEN_CLIPS   ? L"Open clips folder"
                           : it.cmd == ID_CYCLE_SOURCE ? L"Capture: " + t.source
                           : it.cmd == ID_PREVIEW      ? L"Show preview"
                           : t.armed                   ? L"Stop recording"
                                                       : L"Start recording";
      int right = r.right - S(10);
      if (it.cmd == ID_CYCLE_SOURCE) {
        const int c = (r.top + r.bottom - S(14)) / 2;
        ui::icon(dc, ui::Icon::ChevronRight, {right - S(14), c, right, c + S(14)}, ui::kMuted, 2);
        right -= S(18);
      } else if (it.cmd == ID_TOGGLE) {
        right = badge(dc, t.toggleKey, right, r, ui::kElevated, ui::kLineStrong, ui::kDim, 7);
      }
      ui::text(dc, label, {r.left + S(37), r.top, right - S(8), r.bottom}, g_fonts.text, color);
    } else {  // footer links
      if (hot) ui::roundRect(dc, r, S(6), ui::kHover);
      const wchar_t* label = it.cmd == ID_SETTINGS ? L"Settings" : L"Exit WolfClip";
      ui::text(dc, label, r, g_fonts.note, hot ? ui::kText : ui::kMuted, DT_CENTER);
    }
  }

  ui::fill(dc, box(18, 122, kWidth - 36, 1), ui::kLine);
  ui::fill(dc, box(0, 335, kWidth, 1), ui::kLine);
  ui::outline(g_wnd, dc, S(12), ui::kPopLine);
}

// Closes with the animation; closeTrayPopover() is the immediate version.
void dismiss() {
  if (!g_wnd) return;
  g_dismissed = true;
  ui::animateOut(g_wnd, g_slide);
}

void activate(int i) {
  if (g_dismissed || i < 0 || i >= (int)g_items.size() || !g_items[i].enabled) return;
  App& app = *g_app;
  const UINT cmd = g_items[i].cmd;
  if (cmd == ID_CYCLE_SOURCE || cmd == ID_TOGGLE) {  // stay open and show the new state
    app.trayCommand(cmd);
    refreshTrayPopover();
  } else if (cmd == ID_SETTINGS || cmd == ID_PREVIEW) {
    app.trayCommand(cmd);  // open first, so the new window can take the focus from us
    dismiss();
  } else {
    // A screenshot must not catch the popover, so it goes at once.
    if (cmd == ID_SHOT || cmd == ID_EXIT) closeTrayPopover();
    else dismiss();
    app.trayCommand(cmd);
  }
}

void setHot(int i) {
  if (i == g_hot) return;
  g_hot = i;
  InvalidateRect(g_wnd, nullptr, FALSE);
}

int itemAt(POINT p) {
  for (int i = 0; i < (int)g_items.size(); ++i)
    if (PtInRect(&g_items[i].r, p)) return g_items[i].enabled ? i : -1;
  return -1;
}

void step(int by) {
  const int n = (int)g_items.size();
  int i = g_hot < 0 ? (by > 0 ? -1 : n) : g_hot;
  for (int tries = 0; tries < n; ++tries) {
    i = (i + by + n) % n;
    if (g_items[i].enabled) break;
  }
  setHot(i);
}

bool cursorOnTrayIcon() {
  RECT r;
  POINT p;
  return Shell_NotifyIconGetRect(&g_icon, &r) == S_OK && GetCursorPos(&p) && PtInRect(&r, p);
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(w, &ps);
      paint(dc);
      EndPaint(w, &ps);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_ACTIVATE:
      // A press on the tray icon takes the focus first and reports the click
      // afterwards; remember it so that click does not open the popover again.
      if (LOWORD(wp) == WA_INACTIVE && !g_dismissed) {
        if (cursorOnTrayIcon()) g_iconDismissTick = GetTickCount64();
        dismiss();
      }
      return 0;
    case WM_MOUSEMOVE: {
      const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      setHot(itemAt(p));
      TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, w, 0};
      TrackMouseEvent(&t);
      return 0;
    }
    case WM_MOUSELEAVE:
      setHot(-1);
      return 0;
    case WM_LBUTTONUP:
      activate(itemAt({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}));
      return 0;
    case WM_KEYDOWN:
      if (wp == VK_ESCAPE) dismiss();
      else if (wp == VK_DOWN || wp == VK_RIGHT || (wp == VK_TAB && GetKeyState(VK_SHIFT) >= 0)) step(1);
      else if (wp == VK_UP || wp == VK_LEFT || wp == VK_TAB) step(-1);
      else if (wp == VK_RETURN || wp == VK_SPACE) activate(g_hot);
      return 0;
    case WM_CLOSE:
      dismiss();
      return 0;
    case WM_DESTROY:
      ui::stopAnimation(w);
      g_wnd = nullptr;
      ui::freeFonts(g_fonts);
      return 0;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

// Next to the tray icon, 12 px clear of the taskbar.
POINT place(int w, int h) {
  RECT icon{};
  if (Shell_NotifyIconGetRect(&g_icon, &icon) != S_OK) {
    POINT p;
    GetCursorPos(&p);
    icon = {p.x, p.y, p.x, p.y};
  }
  const POINT c{(icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2};
  MONITORINFO mi{sizeof(mi)};
  GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi);
  const RECT work = mi.rcWork;
  const int m = S(12);
  const int loX = work.left + m, hiX = std::max<int>(loX, work.right - w - m);
  const int loY = work.top + m, hiY = std::max<int>(loY, work.bottom - h - m);
  const int x = std::clamp<int>(c.x - w / 2, loX, hiX);
  int y = hiY;  // bottom taskbar (and the hidden-icons flyout above it)
  if (c.y < work.top) y = loY;
  else if (c.x < work.left || c.x >= work.right) y = std::clamp<int>(c.y - h / 2, loY, hiY);
  return {x, y};
}

}  // namespace

void toggleTrayPopover(App& app, const NOTIFYICONIDENTIFIER& icon, bool keyboard) {
  if (g_wnd && !g_dismissed) {
    // Enter on the icon reports twice, so the keyboard only ever opens.
    if (!keyboard) dismiss();
    return;
  }
  closeTrayPopover();
  const bool sameClick = g_iconDismissTick && GetTickCount64() - g_iconDismissTick < 1500;
  g_iconDismissTick = 0;
  if (sameClick && !keyboard) return;

  g_app = &app;
  g_icon = icon;
  ui::refreshTheme();
  g_scale = GetDpiForSystem() / 96.0f;
  static bool registered = false;
  if (!registered) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = proc;
    wc.hInstance = app.instance();
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WolfClipPopover";
    registered = RegisterClassExW(&wc) != 0;
  }
  g_fonts = ui::makeFonts(g_scale);
  g_dismissed = false;
  layout(app.trayState());
  g_hot = keyboard ? 2 : -1;

  const int w = S(kWidth), h = S(kHeight);
  const POINT at = place(w, h);
  g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"WolfClipPopover", L"WolfClip", WS_POPUP,
                          at.x, at.y, w, h, nullptr, nullptr, app.instance(), nullptr);
  if (!g_wnd) return;
  ui::styleWindow(g_wnd, ui::kPopLine, S(12));
  RECT work;
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  g_slide = at.y <= work.top + S(12) ? -S(16) : S(16);
  ui::animateIn(g_wnd, g_slide);
  SetForegroundWindow(g_wnd);
}

void refreshTrayPopover() {
  if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
}

void closeTrayPopover() {
  if (!g_wnd) return;
  g_dismissed = true;
  DestroyWindow(g_wnd);
}
