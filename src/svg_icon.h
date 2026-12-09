#pragma once
#include <windows.h>

// A square icon of size x size pixels drawn from an SVG embedded as RCDATA.
// The caller owns it (DestroyIcon). Null if the resource is missing.
HICON loadSvgIcon(HINSTANCE inst, int resourceId, int size);

// Paints an embedded SVG directly onto a GDI DC with full GDI+ anti-aliasing
// (avoids HICON mask quantization for crisp in-window UI logos).
void drawSvgIcon(HDC dc, HINSTANCE inst, int resourceId, int x, int y, int size);

// Paints the matte-obsidian WolfClip app squircle + crimson REC dot + white
// wolf vector directly onto a GDI DC at any DPI with zero bitmap blur.
void drawAppIcon(HDC dc, HINSTANCE inst, int logoResourceId, int x, int y, int size);
