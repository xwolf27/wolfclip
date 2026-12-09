// Draws the tray SVGs (res/icons/*.svg, embedded as RCDATA) at the exact size
// Windows asks for. Only what those files use is understood: <g> with fill and
// translate/scale, <path> with M L C Z, <circle>, <rect> and one circular
// knockout mask. Check a new SVG against this list.
#include "svg_icon.h"

#include <algorithm>
#include <cstdlib>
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

std::string attr(const std::string& tag, const char* name) {
  const std::string key = std::string(" ") + name + "=\"";
  size_t a = tag.find(key);
  if (a == std::string::npos) return {};
  a += key.size();
  return tag.substr(a, tag.find('"', a) - a);
}

float num(const std::string& tag, const char* name) { return std::strtof(attr(tag, name).c_str(), nullptr); }

Gdiplus::Color colour(const std::string& s) {  // "#RRGGBB"
  return Gdiplus::Color(0xFF000000u | (Gdiplus::ARGB)std::strtoul(s.c_str() + 1, nullptr, 16));
}

// "translate(x y) scale(s) translate(x y)", applied left to right as in SVG.
void applyTransform(Gdiplus::Graphics& g, const std::string& t) {
  for (size_t open = t.find('('); open != std::string::npos; open = t.find('(', open + 1)) {
    char* end = nullptr;
    float a = std::strtof(t.c_str() + open + 1, &end);
    float b = std::strtof(end, nullptr);
    size_t name = t.rfind(' ', open);
    name = name == std::string::npos ? 0 : name + 1;
    if (t.compare(name, 5, "scale") == 0) g.ScaleTransform(a, a);
    else g.TranslateTransform(a, b);
  }
}

void addPath(Gdiplus::GraphicsPath& path, const std::string& d) {
  Gdiplus::PointF at;
  char cmd = 0;
  const char* p = d.c_str();
  auto point = [&p] {
    char* end = nullptr;
    float x = std::strtof(p, &end);
    float y = std::strtof(end, &end);
    p = end;
    return Gdiplus::PointF(x, y);
  };
  while (*p) {
    if (*p == ' ') { ++p; continue; }
    if (*p == 'M' || *p == 'L' || *p == 'C' || *p == 'Z') cmd = *p++;
    if (cmd == 'Z') {
      path.CloseFigure();
      cmd = 0;
    } else if (cmd == 'M') {
      path.StartFigure();
      at = point();
      cmd = 'L';
    } else if (cmd == 'L') {
      Gdiplus::PointF to = point();
      path.AddLine(at, to);
      at = to;
    } else if (cmd == 'C') {
      Gdiplus::PointF c1 = point(), c2 = point(), to = point();
      path.AddBezier(at, c1, c2, to);
      at = to;
    } else {
      break;
    }
  }
}

void addRoundRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
  const float d = 2 * r;
  path.AddArc(x, y, d, d, 180, 90);
  path.AddArc(x + w - d, y, d, d, 270, 90);
  path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
  path.AddArc(x, y + h - d, d, d, 90, 90);
  path.CloseFigure();
}

void draw(Gdiplus::Graphics& g, const std::string& svg, int size) {
  struct Level { Gdiplus::GraphicsState state; std::string fill; bool masked; };
  std::vector<Level> stack;
  std::string fill = "#000000";
  std::string knockout;  // the black <circle> inside <mask>
  bool inMask = false;

  g.ScaleTransform(size / 512.0f, size / 512.0f);  // all files use a 512 viewBox

  for (size_t a = svg.find('<'); a != std::string::npos; a = svg.find('<', a + 1)) {
    const std::string tag = svg.substr(a, svg.find('>', a) - a);
    auto is = [&tag](const char* name) {
      const std::string s = std::string("<") + name;
      return tag.compare(0, s.size(), s) == 0 &&
             (tag.size() == s.size() || tag[s.size()] == ' ' || tag[s.size()] == '/');
    };
    if (is("mask")) { inMask = true; continue; }
    if (is("/mask")) { inMask = false; continue; }
    if (inMask) {
      if (is("circle")) knockout = tag;
      continue;
    }
    if (is("g")) {
      stack.push_back({g.Save(), fill, !attr(tag, "mask").empty()});
      if (!attr(tag, "fill").empty()) fill = attr(tag, "fill");
      applyTransform(g, attr(tag, "transform"));
      continue;
    }
    if (is("/g") && !stack.empty()) {
      g.Restore(stack.back().state);
      fill = stack.back().fill;
      if (stack.back().masked && !knockout.empty()) {
        // Punch the hole the badge sits in.
        const float cx = num(knockout, "cx"), cy = num(knockout, "cy"), r = num(knockout, "r");
        Gdiplus::SolidBrush clear(Gdiplus::Color(0, 0, 0, 0));
        g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
        g.FillEllipse(&clear, cx - r, cy - r, 2 * r, 2 * r);
        g.SetCompositingMode(Gdiplus::CompositingModeSourceOver);
      }
      stack.pop_back();
      continue;
    }

    Gdiplus::GraphicsPath path(Gdiplus::FillModeWinding);
    const std::string own = attr(tag, "fill");
    const std::string paint = own.empty() ? fill : own;
    if (is("path")) {
      addPath(path, attr(tag, "d"));
    } else if (is("circle")) {
      const float cx = num(tag, "cx"), cy = num(tag, "cy"), r = num(tag, "r");
      path.AddEllipse(cx - r, cy - r, 2 * r, 2 * r);
    } else if (is("rect")) {
      addRoundRect(path, num(tag, "x"), num(tag, "y"), num(tag, "width"), num(tag, "height"), num(tag, "rx"));
    } else {
      continue;
    }

    if (paint != "none") {
      Gdiplus::SolidBrush brush(colour(paint));
      g.FillPath(&brush, &path);
    }
    const std::string stroke = attr(tag, "stroke");
    if (!stroke.empty()) {
      Gdiplus::Pen pen(colour(stroke), num(tag, "stroke-width"));
      pen.SetStartCap(Gdiplus::LineCapRound);
      pen.SetEndCap(Gdiplus::LineCapRound);
      pen.SetLineJoin(Gdiplus::LineJoinRound);
      g.DrawPath(&pen, &path);
    }
  }
}

bool ensureGdiplus() {
  static const bool started = [] {
    Gdiplus::GdiplusStartupInput in;
    ULONG_PTR token = 0;
    return Gdiplus::GdiplusStartup(&token, &in, nullptr) == Gdiplus::Ok;  // for the life of the process
  }();
  return started;
}

std::string loadSvgResource(HINSTANCE inst, int resourceId) {
  HRSRC res = FindResourceW(inst, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
  HGLOBAL data = res ? LoadResource(inst, res) : nullptr;
  if (!data) return {};
  return std::string(static_cast<const char*>(LockResource(data)), SizeofResource(inst, res));
}

}  // namespace

HICON loadSvgIcon(HINSTANCE inst, int resourceId, int size) {
  if (!ensureGdiplus() || size <= 0) return nullptr;
  const std::string svg = loadSvgResource(inst, resourceId);
  if (svg.empty()) return nullptr;

  // Render at 4x supersampling, then downsample with high-quality bicubic into
  // a true 32-bit ARGB DIBSection so Windows preserves full 8-bit alpha edges
  // (Bitmap::GetHICON produces a legacy 1-bit mask with jagged edges).
  const int hiSize = size * 4;
  Gdiplus::Bitmap hiBmp(hiSize, hiSize, PixelFormat32bppPARGB);
  {
    Gdiplus::Graphics g(&hiBmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
    draw(g, svg, hiSize);
  }

  BITMAPV5HEADER bi{};
  bi.bV5Size = sizeof(bi);
  bi.bV5Width = size;
  bi.bV5Height = -size;  // top-down
  bi.bV5Planes = 1;
  bi.bV5BitCount = 32;
  bi.bV5Compression = BI_BITFIELDS;
  bi.bV5RedMask = 0x00FF0000;
  bi.bV5GreenMask = 0x0000FF00;
  bi.bV5BlueMask = 0x000000FF;
  bi.bV5AlphaMask = 0xFF000000;

  void* bits = nullptr;
  HDC screen = GetDC(nullptr);
  HBITMAP colorBmp = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
  ReleaseDC(nullptr, screen);
  if (!colorBmp || !bits) {
    if (colorBmp) DeleteObject(colorBmp);
    return nullptr;
  }

  // Downsample into premultiplied ARGB (prevents dark halos during bicubic
  // filtering), then un-premultiply into straight 32-bit BGRA for Windows HICON.
  Gdiplus::Bitmap downBmp(size, size, PixelFormat32bppPARGB);
  {
    Gdiplus::Graphics g(&downBmp);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
    g.DrawImage(&hiBmp, 0, 0, size, size);
  }

  Gdiplus::BitmapData src{};
  Gdiplus::Rect full(0, 0, size, size);
  if (downBmp.LockBits(&full, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &src) == Gdiplus::Ok) {
    auto* dst = static_cast<BYTE*>(bits);
    for (int y = 0; y < size; ++y) {
      const auto* srow = static_cast<const BYTE*>(src.Scan0) + y * src.Stride;
      BYTE* drow = dst + y * size * 4;
      for (int x = 0; x < size; ++x) {
        const BYTE a = srow[x * 4 + 3];
        if (a == 0) {
          drow[x * 4 + 0] = 0;
          drow[x * 4 + 1] = 0;
          drow[x * 4 + 2] = 0;
          drow[x * 4 + 3] = 0;
        } else if (a == 255) {
          drow[x * 4 + 0] = srow[x * 4 + 0];
          drow[x * 4 + 1] = srow[x * 4 + 1];
          drow[x * 4 + 2] = srow[x * 4 + 2];
          drow[x * 4 + 3] = 255;
        } else {
          drow[x * 4 + 0] = static_cast<BYTE>(std::min(255, srow[x * 4 + 0] * 255 / a));
          drow[x * 4 + 1] = static_cast<BYTE>(std::min(255, srow[x * 4 + 1] * 255 / a));
          drow[x * 4 + 2] = static_cast<BYTE>(std::min(255, srow[x * 4 + 2] * 255 / a));
          drow[x * 4 + 3] = a;
        }
      }
    }
    downBmp.UnlockBits(&src);
  }

  // Explicitly zero-initialize the monochrome AND mask (passing nullptr leaves
  // uninitialized memory that corrupts taskbar icon pixels).
  const int maskStride = ((size + 15) / 16) * 2;
  std::vector<BYTE> maskBits(static_cast<size_t>(maskStride) * size, 0);
  HBITMAP maskBmp = CreateBitmap(size, size, 1, 1, maskBits.data());
  ICONINFO ii{};
  ii.fIcon = TRUE;
  ii.hbmColor = colorBmp;
  ii.hbmMask = maskBmp;
  HICON icon = CreateIconIndirect(&ii);
  DeleteObject(colorBmp);
  if (maskBmp) DeleteObject(maskBmp);
  return icon;
}

void drawSvgIcon(HDC dc, HINSTANCE inst, int resourceId, int x, int y, int size) {
  if (!ensureGdiplus() || !dc || size <= 0) return;
  const std::string svg = loadSvgResource(inst, resourceId);
  if (svg.empty()) return;

  Gdiplus::Graphics g(dc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
  g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
  g.TranslateTransform(static_cast<float>(x), static_cast<float>(y));
  draw(g, svg, size);
}

void drawAppIcon(HDC dc, HINSTANCE inst, int logoResourceId, int x, int y, int size) {
  if (!ensureGdiplus() || !dc || size <= 0) return;
  const std::string svg = loadSvgResource(inst, logoResourceId);

  Gdiplus::Graphics g(dc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
  g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);

  const float fx = static_cast<float>(x);
  const float fy = static_cast<float>(y);
  const float fs = static_cast<float>(size);
  const float radius = fs * 0.23f;

  // Matte-obsidian squircle body
  Gdiplus::GraphicsPath sq;
  addRoundRect(sq, fx + 0.5f, fy + 0.5f, fs - 1.0f, fs - 1.0f, radius);
  Gdiplus::LinearGradientBrush bg(
      Gdiplus::PointF(fx, fy), Gdiplus::PointF(fx, fy + fs),
      Gdiplus::Color(255, 42, 44, 48), Gdiplus::Color(255, 18, 19, 22));
  g.FillPath(&bg, &sq);

  // Subtle metallic rim border
  Gdiplus::Pen rim(Gdiplus::Color(115, 130, 136, 148), std::max(1.0f, fs * 0.025f));
  g.DrawPath(&rim, &sq);

  // Precision crimson REC dot in top-right corner
  const float dotD = std::max(3.0f, fs * 0.115f);
  const float dotX = fx + fs * 0.75f - dotD * 0.5f;
  const float dotY = fy + fs * 0.22f - dotD * 0.5f;
  Gdiplus::SolidBrush dotBrush(Gdiplus::Color(255, 229, 43, 37));
  g.FillEllipse(&dotBrush, dotX, dotY, dotD, dotD);

  // Crisp satin-white wolf mark centered inside the squircle
  if (!svg.empty()) {
    const float inset = fs * 0.16f;
    const float inner = fs - inset * 2.0f;
    Gdiplus::GraphicsState st = g.Save();
    g.TranslateTransform(fx + inset, fy + inset + fs * 0.02f);
    draw(g, svg, static_cast<int>(inner + 0.5f));
    g.Restore(st);
  }
}
