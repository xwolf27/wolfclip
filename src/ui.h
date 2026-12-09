#pragma once
// Shared look of the tray popover and the Settings window: colours, fonts and
// the few drawing helpers both need. Sizes passed in are pixels; each window
// does its own DPI scaling.
#include <windows.h>

#include <string>

namespace ui {

// The colours of the current theme (dark until refreshTheme() says otherwise).
inline COLORREF kCanvas, kSidebar, kPopover, kPopLine, kCard, kElevated, kHover, kLine, kLineStrong,
    kFocus, kText, kDim, kMuted;
// Primary actions: Save, the active pill and a switch that is on.
inline COLORREF kAccent, kAccentHover, kOnAccent, kKeyFill, kKeyLine, kKeyText;  // kKey*: keycap on an accent button
inline COLORREF kSwitchOff, kSwitchKnob, kDangerText, kStage, kPaused, kSaved;
inline bool light = false;
// Follows the Windows "app mode" setting. Call before drawing a window and
// when Windows reports ImmersiveColorSet.
void refreshTheme();

constexpr COLORREF kWhite = RGB(255, 255, 255);
// The video area stays dark in both themes.
constexpr COLORREF kViewport = RGB(13, 16, 22), kVideoLine = RGB(35, 39, 48), kVideoText = RGB(154, 162, 177),
                   kVideoMuted = RGB(104, 112, 128), kVideoBadge = RGB(14, 16, 19);
constexpr COLORREF kReady = RGB(16, 185, 129);
constexpr COLORREF kRecording = RGB(239, 68, 68);
constexpr COLORREF kNone = 0xFFFFFFFF;

// a towards b by t (0..1).
COLORREF mix(COLORREF a, COLORREF b, float t);

struct Fonts {
  HFONT text, medium, bold, note, head, brand, title, mono, monoSmall;
};
Fonts makeFonts(float scale);
void freeFonts(Fonts& f);

// Anti-aliased rounded rectangle. fill or line may be kNone.
void roundRect(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF line = kNone);
void fill(HDC dc, const RECT& r, COLORREF c);
void circle(HDC dc, float cx, float cy, float radius, COLORREF c);
void text(HDC dc, const std::wstring& s, RECT r, HFONT f, COLORREF c, UINT align = DT_LEFT);
int textWidth(HDC dc, const std::wstring& s, HFONT f);

enum class Icon {
  Gear, Copy, Folder, Record, Power, ChevronRight, ChevronDown, Eye,
  Video, Mic, Keyboard, Sliders, Minimize, Maximize, Close
};
// Line icon on a 24 x 24 grid, drawn into the square r.
void icon(HDC dc, Icon which, const RECT& r, COLORREF c, float stroke = 1.8f);

// Rounded window corners and a border. Windows 11 does both on a normal PC;
// without a real graphics driver (virtual machines, the basic display adapter)
// it keeps corners square, so the window is clipped to a rounded shape instead.
// Call again when the window is resized; paint outline() last.
void styleWindow(HWND w, COLORREF border, int radius);
void outline(HWND w, HDC dc, int radius, COLORREF line);

// Slide and fade. animateIn() replaces ShowWindow: the window rises (dy > 0)
// or drops into place. animateOut() plays it backwards, then destroys the
// window. Both do it at once when Windows animations are switched off.
void animateIn(HWND w, int dy);
void animateOut(HWND w, int dy);
bool closing(HWND w);        // animateOut() is running
void stopAnimation(HWND w);  // call from WM_DESTROY

// Paints into a memory bitmap and copies it out at the end, so nothing
// flickers. r must start at 0,0 (a client rect).
struct Buffer {
  HDC target, dc;
  HBITMAP bmp;
  HGDIOBJ old;
  RECT r;
  Buffer(HDC t, const RECT& rc);
  ~Buffer();
};

}  // namespace ui
