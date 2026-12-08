#include "screenshot.h"
#include "config.h"
#include "log.h"

#include <obs.h>
#include <graphics/vec4.h>
#include <util/platform.h>

#include <windows.h>
#include <wincodec.h>

#include <chrono>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace screenshot {
namespace {

std::atomic<bool> g_busy{false};

struct Job {
  Request req;
  int stage = 0;  // 0 render, 1 stage, 2 map
  uint32_t w = 0, h = 0;
  gs_texrender_t* tex = nullptr;
  gs_stagesurf_t* surf = nullptr;
  std::vector<uint8_t> bgr;  // 24-bit BGR, bottom-up not needed: WIC takes top-down rows
};

void release(Job* j) {
  // Graphics context is held by the caller.
  if (j->surf) gs_stagesurface_destroy(j->surf);
  if (j->tex) gs_texrender_destroy(j->tex);
  j->surf = nullptr;
  j->tex = nullptr;
}

HRESULT encode(const std::wstring& path, const Job& j) {
  IWICImagingFactory* f = nullptr;
  IWICStream* stream = nullptr;
  IWICBitmapEncoder* enc = nullptr;
  IWICBitmapFrameEncode* frame = nullptr;
  IPropertyBag2* props = nullptr;
  const bool jpg = j.req.format == "jpg";
  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&f));
  if (SUCCEEDED(hr)) hr = f->CreateStream(&stream);
  if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
  if (SUCCEEDED(hr))
    hr = f->CreateEncoder(jpg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, nullptr, &enc);
  if (SUCCEEDED(hr)) hr = enc->Initialize(stream, WICBitmapEncoderNoCache);
  if (SUCCEEDED(hr)) hr = enc->CreateNewFrame(&frame, &props);
  if (SUCCEEDED(hr) && jpg && props) {
    wchar_t name[] = L"ImageQuality";
    PROPBAG2 opt{};
    opt.pstrName = name;
    VARIANT v{};
    v.vt = VT_R4;
    v.fltVal = 0.95f;
    props->Write(1, &opt, &v);
  }
  if (SUCCEEDED(hr)) hr = frame->Initialize(props);
  if (SUCCEEDED(hr)) hr = frame->SetSize(j.w, j.h);
  WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
  if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&fmt);
  if (SUCCEEDED(hr) && !IsEqualGUID(fmt, GUID_WICPixelFormat24bppBGR)) hr = E_FAIL;
  const UINT stride = j.w * 3;
  if (SUCCEEDED(hr))
    hr = frame->WritePixels(j.h, stride, stride * j.h, const_cast<BYTE*>(j.bgr.data()));
  if (SUCCEEDED(hr)) hr = frame->Commit();
  if (SUCCEEDED(hr)) hr = enc->Commit();
  if (props) props->Release();
  if (frame) frame->Release();
  if (enc) enc->Release();
  if (stream) stream->Release();
  if (f) f->Release();
  return hr;
}

void finish(std::unique_ptr<Job> j) {
  // Worker thread: encode to a temporary name, then rename into place.
  std::thread([j = std::move(j)]() mutable {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const std::string ext = j->req.format == "jpg" ? "jpg" : "png";
    os_mkdirs(j->req.dir.c_str());
    std::string final = j->req.dir + "/" + j->req.fileStem + "." + ext;
    std::string part = final + ".part";
    HRESULT hr = encode(widen(part), *j);
    if (SUCCEEDED(hr) &&
        MoveFileExW(widen(part).c_str(), widen(final).c_str(), MOVEFILE_WRITE_THROUGH)) {
      wlog::info("WolfClip: screenshot %ux%u saved %s", j->w, j->h, final.c_str());
      if (j->req.done) j->req.done(final);
    } else {
      DeleteFileW(widen(part).c_str());
      char buf[64];
      std::snprintf(buf, sizeof(buf), "0x%08lX", (unsigned long)hr);
      std::string why = SUCCEEDED(hr) ? "could not rename the image file" : std::string("image encoder failed (") + buf + ")";
      wlog::error("WolfClip: screenshot failed: %s", why.c_str());
      if (j->req.failed) j->req.failed(why);
    }
    CoUninitialize();
    g_busy = false;
  }).detach();
}

void tickCb(void* param, float) {
  Job* j = static_cast<Job*>(param);
  obs_enter_graphics();
  bool done = false, fail = false;
  switch (j->stage) {
    case 0: {
      j->tex = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
      j->surf = gs_stagesurface_create(j->w, j->h, GS_RGBA);
      if (!j->tex || !j->surf ||
          !gs_texrender_begin_with_color_space(j->tex, j->w, j->h, GS_CS_SRGB)) {
        fail = true;
        break;
      }
      vec4 zero;
      vec4_zero(&zero);
      gs_clear(GS_CLEAR_COLOR, &zero, 0.0f, 0);
      gs_viewport_push();
      gs_projection_push();
      gs_ortho(0.0f, (float)j->w, 0.0f, (float)j->h, -100.0f, 100.0f);
      gs_set_viewport(0, 0, (int)j->w, (int)j->h);
      gs_blend_state_push();
      gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
      obs_render_main_texture();  // the composed canvas, same as OBS without a source
      gs_blend_state_pop();
      gs_projection_pop();
      gs_viewport_pop();
      gs_texrender_end(j->tex);
      j->stage = 1;
      break;
    }
    case 1:
      gs_stage_texture(j->surf, gs_texrender_get_texture(j->tex));
      j->stage = 2;
      break;
    case 2: {
      uint8_t* data = nullptr;
      uint32_t line = 0;
      if (!gs_stagesurface_map(j->surf, &data, &line)) {
        fail = true;
        break;
      }
      j->bgr.resize((size_t)j->w * j->h * 3);
      for (uint32_t y = 0; y < j->h; ++y) {
        const uint8_t* src = data + (size_t)y * line;
        uint8_t* dst = j->bgr.data() + (size_t)y * j->w * 3;
        for (uint32_t x = 0; x < j->w; ++x) {
          dst[x * 3 + 0] = src[x * 4 + 2];
          dst[x * 3 + 1] = src[x * 4 + 1];
          dst[x * 3 + 2] = src[x * 4 + 0];
        }
      }
      gs_stagesurface_unmap(j->surf);
      done = true;
      break;
    }
  }
  if (done || fail) release(j);
  obs_leave_graphics();

  if (done || fail) {
    obs_remove_tick_callback(tickCb, j);
    std::unique_ptr<Job> owned(j);
    if (fail) {
      wlog::error("WolfClip: screenshot render failed");
      if (owned->req.failed) owned->req.failed("could not read the frame from the GPU");
      g_busy = false;
    } else {
      finish(std::move(owned));
    }
  }
}

} // namespace

bool take(Request req, std::string& err) {
  obs_video_info ovi{};
  if (!obs_get_video_info(&ovi) || !ovi.base_width || !ovi.base_height) {
    err = "video is not running";
    return false;
  }
  bool expected = false;
  if (!g_busy.compare_exchange_strong(expected, true)) {
    err = "a screenshot is already being saved";
    return false;
  }
  auto* j = new Job;
  j->req = std::move(req);
  j->w = ovi.base_width;  // full canvas resolution, not the scaled clip size
  j->h = ovi.base_height;
  obs_add_tick_callback(tickCb, j);
  return true;
}

void drain(int timeoutMs) {
  for (int t = 0; t < timeoutMs && g_busy; t += 10)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

} // namespace screenshot
