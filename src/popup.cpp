// WolfClip's own notification popup. Windows notifications are often off, and
// Windows 11 turns on Do Not Disturb while a game runs, so "Clip saved" would
// go unseen. This is a small topmost window in the bottom-right corner of the
// monitor the game is on. It never takes focus from the game, stays out of
// screen capture (so desktop-mode clips do not record it), and hides itself
// after a few seconds. Clicking a clip popup copies the file to the clipboard.
#include "app.h"
#include "log.h"

#include <shlobj.h>

#include <string>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011  // Windows 10 2004+
#endif

namespace {

constexpr UINT_PTR kHideTimer = 1;
constexpr UINT kShowMs = 5000, kErrorShowMs = 8000, kCopiedShowMs = 1500;

HWND g_popup = nullptr;
HFONT g_titleFont = nullptr, g_textFont = nullptr;
UINT g_fontDpi = 0;
std::wstring g_title, g_text, g_hint, g_copyPath;
bool g_error = false;

int scale(int v, UINT dpi) { return MulDiv(v, (int)dpi, 96); }

void makeFonts(UINT dpi) {
  if (g_fontDpi == dpi) return;
  if (g_titleFont) DeleteObject(g_titleFont);
  if (g_textFont) DeleteObject(g_textFont);
  g_titleFont = CreateFontW(-scale(15, dpi), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                            CLEARTYPE_QUALITY, 0, L"Segoe UI");
  g_textFont = CreateFontW(-scale(13, dpi), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                           CLEARTYPE_QUALITY, 0, L"Segoe UI");
  g_fontDpi = dpi;
}

void paint(HWND w) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(w, &ps);
  RECT r;
  GetClientRect(w, &r);
  const UINT dpi = GetDpiForWindow(w);
  makeFonts(dpi);

  HBRUSH bg = CreateSolidBrush(RGB(30, 30, 32));
  FillRect(dc, &r, bg);
  DeleteObject(bg);
  RECT bar{0, 0, scale(5, dpi), r.bottom};
  HBRUSH accent = CreateSolidBrush(g_error ? RGB(230, 160, 40) : RGB(60, 190, 100));
  FillRect(dc, &bar, accent);
  DeleteObject(accent);

  SetBkMode(dc, TRANSPARENT);
  const int pad = scale(14, dpi);
  RECT t{scale(5, dpi) + pad, scale(10, dpi), r.right - pad, r.bottom - scale(8, dpi)};

  HGDIOBJ old = SelectObject(dc, g_titleFont);
  SetTextColor(dc, RGB(240, 240, 240));
  RECT tt = t;
  DrawTextW(dc, g_title.c_str(), -1, &tt, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  t.top += scale(22, dpi);

  SelectObject(dc, g_textFont);
  SetTextColor(dc, RGB(185, 185, 190));
  RECT bt = t;
  DrawTextW(dc, g_text.c_str(), -1, &bt, DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
  if (!g_hint.empty()) {
    SetTextColor(dc, RGB(120, 170, 255));
    RECT ht = t;
    ht.top = r.bottom - scale(26, dpi);
    DrawTextW(dc, g_hint.c_str(), -1, &ht, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  }
  SelectObject(dc, old);
  EndPaint(w, &ps);
}

void hide() {
  if (!g_popup) return;
  KillTimer(g_popup, kHideTimer);
  ShowWindow(g_popup, SW_HIDE);
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;  // a click must not pull focus away from the game
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT:
      paint(w);
      return 0;
    case WM_LBUTTONUP:
      if (!g_copyPath.empty()) {
        if (copyFileToClipboard(w, g_copyPath)) {
          g_title = L"Copied";
          g_hint = L"Paste it with Ctrl+V";
          wlog::info("WolfClip: copied the last clip to the clipboard (popup)");
        } else {
          g_title = L"Could not copy";
          g_hint.clear();
          g_error = true;
        }
        g_copyPath.clear();
        InvalidateRect(w, nullptr, FALSE);
        SetTimer(w, kHideTimer, kCopiedShowMs, nullptr);
      } else {
        hide();
      }
      return 0;
    case WM_RBUTTONUP:
      hide();
      return 0;
    case WM_TIMER:
      if (wp == kHideTimer) hide();
      return 0;
    case WM_DESTROY:
      g_popup = nullptr;
      return 0;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

}  // namespace

bool copyFileToClipboard(HWND owner, std::wstring path) {
  // Same as Explorer's Copy: CF_HDROP plus "Preferred DropEffect" = copy, so
  // Ctrl+V pastes the file into Discord, a chat or a folder.
  for (auto& c : path) if (c == L'/') c = L'\\';
  const size_t chars = path.size() + 2;  // the file list ends with a double NUL
  HGLOBAL drop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + chars * sizeof(wchar_t));
  if (!drop) return false;
  auto* df = static_cast<DROPFILES*>(GlobalLock(drop));
  df->pFiles = sizeof(DROPFILES);
  df->fWide = TRUE;
  memcpy(reinterpret_cast<BYTE*>(df) + sizeof(DROPFILES), path.c_str(), path.size() * sizeof(wchar_t));
  GlobalUnlock(drop);

  HGLOBAL effect = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
  if (effect) {
    *static_cast<DWORD*>(GlobalLock(effect)) = DROPEFFECT_COPY;
    GlobalUnlock(effect);
  }

  if (!OpenClipboard(owner)) {
    GlobalFree(drop);
    if (effect) GlobalFree(effect);
    return false;
  }
  EmptyClipboard();
  bool ok = SetClipboardData(CF_HDROP, drop) != nullptr;
  if (!ok) GlobalFree(drop);
  if (effect && !SetClipboardData(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT), effect))
    GlobalFree(effect);
  CloseClipboard();
  return ok;
}

void showPopup(HINSTANCE inst, const std::string& title, const std::string& text, bool error,
               const std::string& copyPath) {
  if (!g_popup) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = L"WolfClipPopup";
    RegisterClassExW(&wc);
    g_popup = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName,
                              L"WolfClip", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, inst, nullptr);
    if (!g_popup) return;
    SetWindowDisplayAffinity(g_popup, WDA_EXCLUDEFROMCAPTURE);
  }

  g_title = widen(title);
  g_text = widen(text);
  g_error = error;
  g_copyPath = widen(copyPath);
  g_hint = copyPath.empty() ? L"" : L"Click to copy it, then paste with Ctrl+V";

  // Bottom-right of the monitor the game (or whatever is in front) is on.
  HMONITOR mon = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
  MONITORINFO mi{sizeof(mi)};
  GetMonitorInfoW(mon, &mi);
  UINT dpiX = 96, dpiY = 96;
  using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
  if (HMODULE shcore = LoadLibraryW(L"shcore.dll")) {
    if (auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor")))
      fn(mon, 0 /* MDT_EFFECTIVE_DPI */, &dpiX, &dpiY);
    FreeLibrary(shcore);
  }
  const int w = scale(360, dpiX), h = scale(copyPath.empty() ? 70 : 88, dpiX), m = scale(16, dpiX);
  const RECT& wa = mi.rcWork;
  SetWindowPos(g_popup, HWND_TOPMOST, wa.right - w - m, wa.bottom - h - m, w, h,
               SWP_NOACTIVATE | SWP_SHOWWINDOW);
  InvalidateRect(g_popup, nullptr, FALSE);
  SetTimer(g_popup, kHideTimer, error ? kErrorShowMs : kShowMs, nullptr);
}

void destroyPopup() {
  if (g_popup) DestroyWindow(g_popup);
  if (g_titleFont) DeleteObject(g_titleFont);
  if (g_textFont) DeleteObject(g_textFont);
  g_titleFont = g_textFont = nullptr;
  g_fontDpi = 0;
}
