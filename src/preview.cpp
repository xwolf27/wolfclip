// Preview window, like OBS's: libobs draws the canvas straight from the GPU
// into a swapchain on a child window (obs_display_create, as in
// frontend/widgets/OBSQTDisplay.cpp). No frame is copied to RAM.
//
// "Disable preview" destroys the display, so it costs nothing while off; the
// window stays open with its status line. The choice is saved as
// preview_enabled. Closing the window also destroys the display.
#include "app.h"
#include "log.h"

#include <obs.h>

#include <commctrl.h>

#include <algorithm>
#include <string>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011  // Windows 10 2004+
#endif

namespace {

constexpr int ID_TOGGLE = 300;
constexpr int ID_STATUS = 301;
constexpr int ID_SOURCE = 302;
constexpr UINT_PTR kStatusTimer = 7;
constexpr int kBarH = 40;

App* g_app = nullptr;
HWND g_wnd = nullptr;
HWND g_view = nullptr;   // child window that owns the swapchain
HWND g_status = nullptr;
HWND g_button = nullptr;
HWND g_source = nullptr;  // flicks between FiveM and desktop
HFONT g_font = nullptr;
obs_display_t* g_display = nullptr;

int dpi(int v) { return MulDiv(v, (int)GetDpiForWindow(g_wnd ? g_wnd : GetDesktopWindow()), 96); }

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
  g_display = obs_display_create(&info, 0x101010);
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

void syncSource() {
  SetWindowTextW(g_source, g_app->showingDesktop() ? L"Show FiveM" : L"Show desktop");
}

void syncButton() {
  SetWindowTextW(g_button, g_display ? L"Disable preview" : L"Enable preview");
  InvalidateRect(g_view, nullptr, TRUE);
}

void layout(HWND w) {
  RECT r;
  GetClientRect(w, &r);
  const int bar = dpi(kBarH), pad = dpi(8), bw = dpi(130), bh = dpi(26);
  MoveWindow(g_view, 0, 0, r.right, std::max<LONG>(1, r.bottom - bar), TRUE);
  const int sw = dpi(110);
  MoveWindow(g_status, pad, r.bottom - bar + (bar - dpi(20)) / 2,
             std::max(10, (int)r.right - bw - sw - 4 * pad), dpi(20), TRUE);
  MoveWindow(g_source, r.right - bw - sw - 2 * pad, r.bottom - bar + (bar - bh) / 2, sw, bh, TRUE);
  MoveWindow(g_button, r.right - bw - pad, r.bottom - bar + (bar - bh) / 2, bw, bh, TRUE);
  if (g_display) {
    RECT v;
    GetClientRect(g_view, &v);
    obs_display_resize(g_display, (uint32_t)std::max<LONG>(1, v.right), (uint32_t)std::max<LONG>(1, v.bottom));
  }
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
      HBRUSH b = CreateSolidBrush(RGB(16, 16, 16));
      FillRect(dc, &r, b);
      DeleteObject(b);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, RGB(170, 170, 170));
      HGDIOBJ old = SelectObject(dc, g_font);
      DrawTextW(dc, L"Preview disabled. Recording is not affected.", -1, &r,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      SelectObject(dc, old);
    }
    EndPaint(v, &ps);
    return 0;
  }
  return DefWindowProcW(v, msg, wp, lp);
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      g_wnd = w;  // CreateWindowExW has not returned yet
      HINSTANCE inst = g_app->instance();
      g_view = makeView(w);
      g_status = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
                                 0, 0, 10, 10, w, (HMENU)(INT_PTR)ID_STATUS, inst, nullptr);
      g_button = CreateWindowExW(0, WC_BUTTONW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                 0, 0, 10, 10, w, (HMENU)(INT_PTR)ID_TOGGLE, inst, nullptr);
      g_source = CreateWindowExW(0, WC_BUTTONW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                 0, 0, 10, 10, w, (HMENU)(INT_PTR)ID_SOURCE, inst, nullptr);
      SendMessageW(g_source, WM_SETFONT, (WPARAM)g_font, TRUE);
      syncSource();
      SendMessageW(g_status, WM_SETFONT, (WPARAM)g_font, TRUE);
      SendMessageW(g_button, WM_SETFONT, (WPARAM)g_font, TRUE);
      layout(w);
      if (g_app->config().preview_enabled) createDisplay();
      syncButton();
      SetWindowTextW(g_status, widen(g_app->statusLine()).c_str());
      SetTimer(w, kStatusTimer, 500, nullptr);
      return 0;
    }
    case WM_SIZE:
      if (wp != SIZE_MINIMIZED) layout(w);
      return 0;
    case WM_GETMINMAXINFO: {
      auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
      mm->ptMinTrackSize = {dpi(360), dpi(260)};
      return 0;
    }
    case WM_TIMER:
      if (wp == kStatusTimer) {
        SetWindowTextW(g_status, widen(g_app->statusLine()).c_str());
        syncSource();  // follows auto mode and the hotkey
      }
      return 0;
    case WM_COMMAND:
      if (LOWORD(wp) == ID_SOURCE) {
        g_app->setCaptureSource(g_app->showingDesktop() ? "game" : "desktop");
        syncSource();
        SetWindowTextW(g_status, widen(g_app->statusLine()).c_str());
        return 0;
      }
      if (LOWORD(wp) == ID_TOGGLE) {
        if (g_display) {
          // Once a swapchain has presented into a window, Windows keeps
          // showing its last frame over GDI painting, so the "disabled"
          // message needs a fresh child window.
          destroyDisplay();
          DestroyWindow(g_view);
          g_view = makeView(w);
          layout(w);
        } else {
          createDisplay();
        }
        syncButton();
        Config c = g_app->config();
        c.preview_enabled = g_display != nullptr;
        g_app->saveAndApply(c);  // remembered for next time
        return 0;
      }
      break;
    case WM_CLOSE:
      DestroyWindow(w);
      return 0;
    case WM_DESTROY:
      KillTimer(w, kStatusTimer);
      destroyDisplay();  // before the child window and its swapchain go away
      g_wnd = g_view = g_status = g_button = g_source = nullptr;
      return 0;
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
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"WolfClipPreview";
    RegisterClassExW(&wc);
    WNDCLASSEXW vc{sizeof(vc)};
    vc.lpfnWndProc = viewProc;
    vc.hInstance = app.instance();
    vc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    vc.lpszClassName = L"WolfClipPreviewView";
    vc.style = CS_HREDRAW | CS_VREDRAW;
    RegisterClassExW(&vc);
    NONCLIENTMETRICSW ncm{sizeof(ncm)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, GetDpiForSystem());
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    registered = true;
  }
  const int w = MulDiv(960, (int)GetDpiForSystem(), 96), h = MulDiv(580, (int)GetDpiForSystem(), 96);
  g_wnd = CreateWindowExW(0, L"WolfClipPreview", L"WolfClip Preview",
                          WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, w, h,
                          nullptr, nullptr, app.instance(), nullptr);
  // Leave the preview out of every screen capture (desktop duplication,
  // Windows Graphics Capture, screenshots). Otherwise desktop mode would
  // record the preview showing itself, an endless mirror. You still see it.
  if (g_wnd && !SetWindowDisplayAffinity(g_wnd, WDA_EXCLUDEFROMCAPTURE))
    wlog::warn("WolfClip: preview could not be excluded from capture (%lu)", GetLastError());
  ShowWindow(g_wnd, SW_SHOW);
  SetForegroundWindow(g_wnd);
}

void closePreviewWindow() {
  if (g_wnd) DestroyWindow(g_wnd);
}
