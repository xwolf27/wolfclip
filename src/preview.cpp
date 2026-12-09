// Preview window, like OBS's: libobs draws the canvas straight from the GPU
// into a swapchain on a child window (obs_display_create, as in
// frontend/widgets/OBSQTDisplay.cpp). No frame is copied to RAM.
//
// "Disable preview" destroys the display, so it costs nothing while off; the
// window stays open with its status bar. The choice is saved as
// preview_enabled. Closing the window also destroys the display.
//
// The window draws its own title bar and bottom bar (and hit-tests their
// buttons); only the video and its size badge are child windows.
#include "app.h"
#include "../res/resource.h"
#include "svg_icon.h"
#include "log.h"
#include "ui.h"

#include <obs.h>

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <string>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011  // Windows 10 2004+
#endif

namespace {

constexpr UINT_PTR kStatusTimer = 7;
constexpr int kTopH = 44, kBottomH = 56, kPad = 14;

// The painted buttons.
enum Hit : int { H_NONE = -1, H_DESKTOP, H_GAME, H_MIN, H_MAX, H_CLOSE, H_DETAILS, H_SOURCE, H_TOGGLE, H_SAVE, H_COUNT };

App* g_app = nullptr;
HWND g_wnd = nullptr;
HWND g_view = nullptr;  // child window that owns the swapchain
HWND g_meta = nullptr;  // "2560 x 1440 - 60 fps", over the video's corner
obs_display_t* g_display = nullptr;
ui::Fonts g_fonts{};

float g_scale = 1;
RECT g_hits[H_COUNT]{};
RECT g_frame{};  // the rounded viewport around the video
int g_hot = H_NONE;

int S(float v) { return (int)(v * g_scale + 0.5f); }

// Graphics thread. Letterboxes the canvas into the window.
void draw(void*, uint32_t cx, uint32_t cy) {
  obs_video_info ovi{};
  if (!obs_get_video_info(&ovi) || !ovi.base_width || !ovi.base_height || !cx || !cy) return;
  const double s = std::min(double(cx) / ovi.base_width, double(cy) / ovi.base_height);
  const int w = std::max(1, int(ovi.base_width * s)), h = std::max(1, int(ovi.base_height * s));
  const int x = (int(cx) - w) / 2, y = (int(cy) - h) / 2;
  gs_viewport_push();
  gs_projection_push();
  gs_ortho(0.0f, float(ovi.base_width), 0.0f, float(ovi.base_height), -100.0f, 100.0f);
  gs_set_viewport(x, y, w, h);
  // Colour only, as the OBS preview does (OBSBasic::RenderMain): the plain
  // variant blends with the canvas alpha, so an empty (transparent) canvas
  // would vanish into the background instead of showing as black.
  obs_render_main_texture_src_color_only();
  gs_projection_pop();
  gs_viewport_pop();
}

void createDisplay() {
  if (g_display || !g_view) return;
  RECT r;
  GetClientRect(g_view, &r);
  gs_init_data info{};
  info.window.hwnd = g_view;
  info.cx = (uint32_t)std::max<LONG>(1, r.right);
  info.cy = (uint32_t)std::max<LONG>(1, r.bottom);
  info.format = GS_BGRA;
  info.zsformat = GS_ZS_NONE;
  g_display = obs_display_create(&info, 0x16100D);  // ui::kViewport, as 0xBBGGRR
  if (g_display) obs_display_add_draw_callback(g_display, draw, nullptr);
  else wlog::warn("WolfClip: preview display could not be created");
}

void destroyDisplay() {
  if (!g_display) return;
  obs_display_remove_draw_callback(g_display, draw, nullptr);
  obs_display_destroy(g_display);
  g_display = nullptr;
}

HWND makeView(HWND parent) {
  return CreateWindowExW(0, L"WolfClipPreviewView", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0,
                         10, 10, parent, nullptr, g_app->instance(), nullptr);
}

std::wstring metaText() {
  const EngineStatus s = g_app->engineStatus();
  if (!s.outW) return L"";
  return std::to_wstring(s.outW) + L" × " + std::to_wstring(s.outH) + L" · " + std::to_wstring(s.fps) +
         L" fps";
}

// Largest 16:9 viewport that fits between the bars.
void layout(HWND w) {
  RECT r;
  GetClientRect(w, &r);
  const int availW = std::max<int>(1, r.right - 2 * S(kPad));
  const int availH = std::max<int>(1, r.bottom - S(kTopH) - S(kBottomH) - 2 * S(kPad));
  const int width = std::min(availW, availH * 16 / 9), height = width * 9 / 16;
  const int x = (r.right - width) / 2, y = S(kTopH) + S(kPad) + (availH - height) / 2;
  g_frame = {x, y, x + width, y + height};
  const int in = S(4);  // keeps the square video clear of the rounded corners
  const int vw = std::max(1, width - 2 * in), vh = std::max(1, height - 2 * in);
  MoveWindow(g_view, x + in, y + in, vw, vh, TRUE);
  SetWindowRgn(g_view, CreateRoundRectRgn(0, 0, vw + 1, vh + 1, S(14), S(14)), TRUE);  // rounded video

  HDC dc = GetDC(w);
  const std::wstring meta = metaText();
  const int mw = ui::textWidth(dc, meta, g_fonts.monoSmall) + S(18);
  ReleaseDC(w, dc);
  SetWindowPos(g_meta, HWND_TOP, x + width - in - S(8) - mw, y + in + S(8), mw, S(22),
               SWP_NOACTIVATE | (meta.empty() ? SWP_HIDEWINDOW : SWP_SHOWWINDOW));
  if (g_display) {
    RECT v;
    GetClientRect(g_view, &v);
    obs_display_resize(g_display, (uint32_t)std::max<LONG>(1, v.right), (uint32_t)std::max<LONG>(1, v.bottom));
  }
  InvalidateRect(w, nullptr, FALSE);
}

void button(HDC dc, int hit, const std::wstring& label, const std::wstring& key, bool enabled) {
  const RECT r = g_hits[hit];
  const bool hot = g_hot == hit && enabled;
  const bool primary = hit == H_SAVE, danger = hit == H_TOGGLE && g_display;
  COLORREF fill = primary ? (hot ? ui::kAccentHover : ui::kAccent) : hot ? ui::kHover : ui::kElevated;
  COLORREF line = primary ? fill : hot ? ui::kLineStrong : ui::kLine;
  COLORREF color = primary ? ui::kOnAccent : danger ? ui::kDim : ui::kText;
  if (danger && hot) {
    fill = ui::mix(ui::kSidebar, ui::kRecording, 0.14f);
    line = ui::mix(ui::kSidebar, ui::kRecording, 0.38f);
    color = ui::kDangerText;
  }
  if (!enabled) {
    fill = line = ui::mix(ui::kSidebar, fill, 0.45f);
    color = ui::mix(ui::kSidebar, color, 0.6f);
  }
  ui::roundRect(dc, r, S(8), fill, line);
  if (key.empty()) {
    ui::text(dc, label, r, g_fonts.medium, color, DT_CENTER);
    return;
  }
  const int kw = ui::textWidth(dc, key, g_fonts.monoSmall) + S(14);
  const int top = (r.top + r.bottom - S(20)) / 2;
  const RECT k{r.right - S(10) - kw, top, r.right - S(10), top + S(20)};
  ui::roundRect(dc, k, S(6), enabled ? ui::kKeyFill : ui::mix(fill, ui::kWhite, 0.12f),
                enabled ? ui::kKeyLine : ui::kNone);
  ui::text(dc, key, k, g_fonts.monoSmall, enabled ? ui::kKeyText : color, DT_CENTER);
  ui::text(dc, label, {r.left + S(14), r.top, k.left - S(6), r.bottom}, g_fonts.bold, color);
}

// What the bottom bar says, and whether there is more behind "Details".
std::wstring statusText(const EngineStatus& s, bool& details) {
  details = false;
  if (s.recording) {
    std::wstring codec = widen(s.codec);
    for (auto& c : codec) c = (wchar_t)towupper(c);
    return L"Recording · " + codec + (s.encoderFellBack ? L" (fallback)" : L"") + L" · " +
           std::to_wstring(s.bufferedSeconds) + L" of " + std::to_wstring(s.bufferSeconds) + L" s buffered";
  }
  if (!s.armed) return L"Recording is off";
  if (!s.lastError.empty()) {
    details = true;
    return s.lastError.find("encoder") != std::string::npos ? L"No GPU encoder available" : widen(s.lastError);
  }
  return s.hooked ? L"Starting…" : L"Waiting for the game";
}

void paint(HWND w, HDC target) {
  RECT cr;
  GetClientRect(w, &cr);
  ui::Buffer b(target, cr);
  HDC dc = b.dc;
  const int line = std::max(1, S(1));
  const EngineStatus s = g_app->engineStatus();
  const TrayState t = g_app->trayState();
  const bool desktop = g_app->showingDesktop();

  ui::fill(dc, cr, ui::kStage);
  ui::fill(dc, {0, 0, cr.right, S(kTopH)}, ui::kSidebar);
  ui::fill(dc, {0, S(kTopH) - line, cr.right, S(kTopH)}, ui::kLine);
  const int barTop = cr.bottom - S(kBottomH);
  ui::fill(dc, {0, barTop, cr.right, cr.bottom}, ui::kSidebar);
  ui::fill(dc, {0, barTop, cr.right, barTop + line}, ui::kLine);

  // Title bar: icon, name, live pill; source switch and window buttons.
  drawAppIcon(dc, g_app->instance(), IDI_LOGO, S(14), S(11), S(22));
  const int titleW = ui::textWidth(dc, L"WolfClip Preview", g_fonts.bold);
  ui::text(dc, L"WolfClip Preview", {S(46), 0, S(46) + titleW + S(2), S(kTopH)}, g_fonts.bold, ui::kText);

  int right = cr.right - S(10);
  for (int hit : {H_CLOSE, H_MAX, H_MIN}) {
    g_hits[hit] = {right - S(32), S(9), right, S(35)};
    right -= S(34);
  }
  right -= S(10);
  const int gameW = ui::textWidth(dc, L"FiveM", g_fonts.bold) + S(24);
  const int deskW = ui::textWidth(dc, L"Desktop", g_fonts.bold) + S(24);
  const RECT seg{right - gameW - deskW - S(10), S(5), right, S(39)};
  g_hits[H_GAME] = {seg.right - S(4) - gameW, S(9), seg.right - S(4), S(35)};
  g_hits[H_DESKTOP] = {seg.left + S(4), S(9), seg.left + S(4) + deskW, S(35)};

  const std::wstring state = s.recording ? (desktop ? L"Ready · Desktop" : L"Ready · FiveM")
                             : !s.armed  ? L"Recording off"
                             : !s.lastError.empty() ? L"Not recording"
                                                    : L"Waiting";
  const int pillLeft = S(46) + titleW + S(10);
  const int pillW = ui::textWidth(dc, state, g_fonts.note) + S(30);
  if (pillLeft + pillW < seg.left - S(8)) {
    const RECT pill{pillLeft, S(11), pillLeft + pillW, S(33)};
    ui::roundRect(dc, pill, S(11), ui::kCard, ui::kLine);
    ui::circle(dc, (float)(pill.left + S(12)), (float)S(22), 3 * g_scale, t.dot);
    ui::text(dc, state, {pill.left + S(21), pill.top, pill.right, pill.bottom}, g_fonts.note, ui::kDim);
  }

  ui::roundRect(dc, seg, S(9), ui::kCanvas, ui::kLine);
  for (int hit : {H_DESKTOP, H_GAME}) {
    const bool on = (hit == H_DESKTOP) == desktop;
    if (on) ui::roundRect(dc, g_hits[hit], S(6), ui::kAccent);
    ui::text(dc, hit == H_DESKTOP ? L"Desktop" : L"FiveM", g_hits[hit], on ? g_fonts.bold : g_fonts.text,
             on ? ui::kOnAccent : g_hot == hit ? ui::kText : ui::kDim, DT_CENTER);
  }
  for (int hit : {H_MIN, H_MAX, H_CLOSE}) {
    const RECT r = g_hits[hit];
    const bool hot = g_hot == hit;
    if (hot) ui::roundRect(dc, r, S(6), hit == H_CLOSE ? RGB(220, 38, 38) : ui::kHover);
    const int size = S(hit == H_MAX ? 11.0f : 12.0f);
    const int x = (r.left + r.right - size) / 2, y = (r.top + r.bottom - size) / 2;
    ui::icon(dc, hit == H_CLOSE ? ui::Icon::Close : hit == H_MIN ? ui::Icon::Minimize : ui::Icon::Maximize,
             {x, y, x + size, y + size}, hot ? (hit == H_CLOSE ? ui::kWhite : ui::kText) : ui::kDim, 2.4f);
  }

  ui::roundRect(dc, g_frame, S(10), ui::kViewport, ui::kVideoLine);

  // Bottom bar, right to left.
  int x = cr.right - S(16);
  auto place = [&](int hit, int width) {
    g_hits[hit] = {x - width, barTop + S(12), x, barTop + S(45)};
    x -= width + S(8);
  };
  const std::wstring key = widen(g_app->config().hotkey_clip);
  const int saveW = ui::textWidth(dc, L"Save Clip", g_fonts.bold) + S(28) +
                    (key.empty() ? 0 : ui::textWidth(dc, key, g_fonts.monoSmall) + S(24));
  const wchar_t* source = desktop ? L"Show FiveM" : L"Show desktop";
  const wchar_t* toggle = g_display ? L"Disable preview" : L"Enable preview";
  place(H_SAVE, saveW);
  place(H_TOGGLE, ui::textWidth(dc, toggle, g_fonts.medium) + S(28));
  place(H_SOURCE, ui::textWidth(dc, source, g_fonts.medium) + S(28));
  button(dc, H_SAVE, L"Save Clip", key, t.canSave);
  button(dc, H_TOGGLE, toggle, L"", true);
  button(dc, H_SOURCE, source, L"", true);

  // Status pill, left: dot, message and, for an error, "Details".
  bool details = false;
  const std::wstring msg = statusText(s, details);
  const int mid = barTop + S(kBottomH) / 2;
  const int detailsW = details ? ui::textWidth(dc, L"Details", g_fonts.note) + S(8) : 0;
  const int textLeft = S(39);
  const int msgRight = std::min<int>(textLeft + ui::textWidth(dc, msg, g_fonts.note) + S(2),
                                     x - S(16) - detailsW);
  SetRectEmpty(&g_hits[H_DETAILS]);
  ui::outline(w, dc, S(12), ui::kLine);
  if (msgRight <= textLeft) return;
  const int pillRight = msgRight + (details ? S(6) + detailsW : 0) + S(8);
  ui::roundRect(dc, {S(16), mid - S(15), pillRight, mid + S(15)}, S(15), ui::kCard, ui::kLine);
  ui::circle(dc, (float)S(28), (float)mid, 3 * g_scale, t.dot);
  ui::text(dc, msg, {textLeft, barTop, msgRight, cr.bottom}, g_fonts.note, ui::kDim);
  if (details) {
    g_hits[H_DETAILS] = {msgRight + S(6), mid - S(11), msgRight + S(6) + detailsW, mid + S(11)};
    const RECT d = g_hits[H_DETAILS];
    ui::text(dc, L"Details", d, g_fonts.note, g_hot == H_DETAILS ? ui::kDim : ui::kText, DT_CENTER);
    ui::fill(dc, {d.left + S(4), mid + S(8), d.right - S(4), mid + S(8) + line}, ui::kDim);
  }
}

int hitAt(POINT p) {
  for (int i = 0; i < H_COUNT; ++i)
    if (PtInRect(&g_hits[i], p)) return i;
  return H_NONE;
}

void refresh(HWND w) {
  static std::wstring meta;
  if (metaText() != meta) {
    meta = metaText();
    layout(w);
    InvalidateRect(g_meta, nullptr, FALSE);
  }
  InvalidateRect(w, nullptr, FALSE);  // follows auto mode and the hotkey
}

void togglePreview(HWND w) {
  if (g_display) {
    // Once a swapchain has presented into a window, Windows keeps showing its
    // last frame over GDI painting, so the "disabled" message needs a fresh
    // child window.
    destroyDisplay();
    DestroyWindow(g_view);
    g_view = makeView(w);
    layout(w);
  } else {
    createDisplay();
  }
  InvalidateRect(g_view, nullptr, TRUE);
  Config c = g_app->config();
  c.preview_enabled = g_display != nullptr;
  g_app->saveAndApply(c);  // remembered for next time
}

void click(HWND w, int hit) {
  switch (hit) {
    case H_DESKTOP: g_app->setCaptureSource("desktop"); break;
    case H_GAME: g_app->setCaptureSource("game"); break;
    case H_SOURCE: g_app->setCaptureSource(g_app->showingDesktop() ? "game" : "desktop"); break;
    case H_MIN: ShowWindow(w, SW_MINIMIZE); return;
    case H_MAX: ShowWindow(w, IsZoomed(w) ? SW_RESTORE : SW_MAXIMIZE); return;
    case H_CLOSE: DestroyWindow(w); return;
    case H_DETAILS: {
      const std::string why = "Not recording: " + g_app->engineStatus().lastError;
      MessageBoxW(w, widen(why).c_str(), L"WolfClip", MB_OK | MB_ICONWARNING);
      return;
    }
    case H_TOGGLE: togglePreview(w); break;
    case H_SAVE:
      if (g_app->engineStatus().recording) g_app->trayCommand(ID_SAVE);
      return;
    default: return;
  }
  refresh(w);
}

// The view paints only while the preview is off (libobs owns it otherwise).
LRESULT CALLBACK viewProc(HWND v, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_ERASEBKGND) return 1;
  if (msg == WM_PAINT) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(v, &ps);
    if (!g_display) {
      RECT r;
      GetClientRect(v, &r);
      ui::fill(dc, r, ui::kViewport);
      ui::text(dc, L"Preview disabled. Recording is not affected.", r, g_fonts.text, ui::kVideoMuted, DT_CENTER);
    }
    EndPaint(v, &ps);
    return 0;
  }
  return DefWindowProcW(v, msg, wp, lp);
}

LRESULT CALLBACK metaProc(HWND m, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_ERASEBKGND) return 1;
  if (msg == WM_PAINT) {
    PAINTSTRUCT ps;
    HDC target = BeginPaint(m, &ps);
    {
      RECT r;
      GetClientRect(m, &r);
      ui::Buffer b(target, r);
      ui::fill(b.dc, r, ui::kViewport);
      ui::roundRect(b.dc, r, S(7), ui::kVideoBadge, ui::kVideoLine);
      ui::text(b.dc, metaText(), r, g_fonts.monoSmall, ui::kVideoText, DT_CENTER);
    }
    EndPaint(m, &ps);
    return 0;
  }
  return DefWindowProcW(m, msg, wp, lp);
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  const int frame = GetSystemMetrics(SM_CYSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
  switch (msg) {
    case WM_NCCALCSIZE: {
      // Keep Windows' resize borders and snapping, drop its title bar.
      if (!wp) break;
      auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
      const LONG top = p->rgrc[0].top;
      DefWindowProcW(w, msg, wp, lp);
      p->rgrc[0].top = top + (IsZoomed(w) ? frame : 0);
      return 0;
    }
    case WM_NCHITTEST: {
      const LRESULT hit = DefWindowProcW(w, msg, wp, lp);
      if (hit != HTCLIENT) return hit;
      POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(w, &p);
      if (p.y < frame / 2 && !IsZoomed(w)) return HTTOP;
      if (p.y < S(kTopH) && hitAt(p) == H_NONE) return HTCAPTION;
      return HTCLIENT;
    }
    case WM_CREATE:
      g_wnd = w;  // CreateWindowExW has not returned yet
      g_view = makeView(w);
      g_meta = CreateWindowExW(0, L"WolfClipPreviewMeta", L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 10, 10, w,
                               nullptr, g_app->instance(), nullptr);
      layout(w);
      if (g_app->config().preview_enabled) createDisplay();
      SetTimer(w, kStatusTimer, 500, nullptr);
      return 0;
    case WM_SIZE:
      if (wp != SIZE_MINIMIZED) {
        ui::styleWindow(w, ui::kLine, S(12));
        layout(w);
      }
      return 0;
    case WM_SETTINGCHANGE:  // Windows switched between light and dark
      if (lp && lstrcmpW(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0) {
        ui::refreshTheme();
        ui::styleWindow(w, ui::kLine, S(12));
        InvalidateRect(w, nullptr, FALSE);
      }
      return 0;
    case WM_GETMINMAXINFO: {
      auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
      mm->ptMinTrackSize = {S(720), S(430)};
      return 0;
    }
    case WM_TIMER:
      if (wp == kStatusTimer) refresh(w);
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(w, &ps);
      paint(w, dc);
      EndPaint(w, &ps);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_MOUSEMOVE: {
      const int hit = hitAt({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
      if (hit != g_hot) {
        g_hot = hit;
        InvalidateRect(w, nullptr, FALSE);
      }
      TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, w, 0};
      TrackMouseEvent(&t);
      return 0;
    }
    case WM_MOUSELEAVE:
      g_hot = H_NONE;
      InvalidateRect(w, nullptr, FALSE);
      return 0;
    case WM_LBUTTONUP:
      click(w, hitAt({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}));
      return 0;
    case WM_CLOSE:
      DestroyWindow(w);
      return 0;
    case WM_DESTROY:
      KillTimer(w, kStatusTimer);
      destroyDisplay();  // before the child window and its swapchain go away
      g_wnd = g_view = g_meta = nullptr;
      return 0;
    case WM_NCDESTROY:
      ui::freeFonts(g_fonts);

      break;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

} // namespace

void showPreviewWindow(App& app) {
  if (g_wnd) {
    ShowWindow(g_wnd, SW_RESTORE);
    SetForegroundWindow(g_wnd);
    return;
  }
  g_app = &app;
  static bool registered = false;
  if (!registered) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = proc;
    wc.hInstance = app.instance();
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WolfClipPreview";
    wc.hIcon = LoadIconW(app.instance(), MAKEINTRESOURCEW(IDI_APP));
    RegisterClassExW(&wc);
    WNDCLASSEXW vc{sizeof(vc)};
    vc.lpfnWndProc = viewProc;
    vc.hInstance = app.instance();
    vc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    vc.lpszClassName = L"WolfClipPreviewView";
    vc.style = CS_HREDRAW | CS_VREDRAW;
    RegisterClassExW(&vc);
    vc.lpfnWndProc = metaProc;
    vc.lpszClassName = L"WolfClipPreviewMeta";
    RegisterClassExW(&vc);
    registered = true;
  }
  ui::refreshTheme();
  g_scale = GetDpiForSystem() / 96.0f;
  g_fonts = ui::makeFonts(g_scale);

  g_hot = H_NONE;
  RECT work;
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  const int cx = std::min<int>(S(960), work.right - work.left), cy = std::min<int>(S(600), work.bottom - work.top);
  g_wnd = CreateWindowExW(0, L"WolfClipPreview", L"WolfClip Preview", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                          work.left + (work.right - work.left - cx) / 2,
                          work.top + (work.bottom - work.top - cy) / 2, cx, cy, nullptr, nullptr,
                          app.instance(), nullptr);
  if (!g_wnd) return;
  // Apply the title bar removal now that the window exists.
  SetWindowPos(g_wnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
  ui::styleWindow(g_wnd, ui::kLine, S(12));
  // Leave the preview out of every screen capture (desktop duplication,
  // Windows Graphics Capture, screenshots). Otherwise desktop mode would
  // record the preview showing itself, an endless mirror. You still see it.
  if (!SetWindowDisplayAffinity(g_wnd, WDA_EXCLUDEFROMCAPTURE))
    wlog::warn("WolfClip: preview could not be excluded from capture (%lu)", GetLastError());
  ShowWindow(g_wnd, SW_SHOW);
  SetForegroundWindow(g_wnd);
}

void closePreviewWindow() {
  if (g_wnd) DestroyWindow(g_wnd);
}
