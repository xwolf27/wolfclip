#include "obs_engine.h"
#include "log.h"

#include <util/platform.h>

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <thread>
#include <vector>

// Every setting key and id below was checked against the OBS 33.0.3 source:
//   plugins/win-capture/game-capture.c       game_capture
//   plugins/win-wasapi/win-wasapi.cpp        wasapi_output_capture / wasapi_input_capture
//   plugins/obs-ffmpeg/texture-amf.cpp       av1/h265/h264_texture_amf
//   plugins/obs-ffmpeg/obs-ffmpeg-mux.c      replay_buffer
//   plugins/obs-ffmpeg/obs-ffmpeg-audio-encoders.c  ffmpeg_aac
// Re-check them when moving to a new OBS release.

namespace {

#ifdef WOLFCLIP_TEST_CPU_ENCODER
// Test builds also load obs-x264 if it is present (copy core/obs-x264 from the OBS zip by hand).
constexpr const char* kModules[] = {"win-capture", "win-wasapi", "obs-ffmpeg", "obs-x264"};
#else
constexpr const char* kModules[] = {"win-capture", "win-wasapi", "obs-ffmpeg"};
#endif

// game_capture keys (game-capture.c SETTING_*).
constexpr const char* kGcMode = "capture_mode";
constexpr const char* kGcWindow = "window";
constexpr const char* kGcPriority = "priority";
constexpr const char* kGcSliCompat = "sli_compatibility";  // true = shared memory (CPU copy): never
constexpr const char* kGcCursor = "capture_cursor";
constexpr const char* kGcTransparency = "allow_transparency";
constexpr const char* kGcLimitFps = "limit_framerate";
constexpr const char* kGcOverlays = "capture_overlays";
constexpr const char* kGcAntiCheatHook = "anti_cheat_hook";
constexpr const char* kGcHookRate = "hook_rate";
constexpr int kWindowPriorityClass = 0;  // enum window_priority (util/windows/window-helpers.h)
constexpr int kHookRateNormal = 1;       // enum hook_rate (game-capture.c)

constexpr std::chrono::seconds kSaveTimeout{30};
constexpr std::chrono::seconds kUnhookGrace{15};
constexpr std::chrono::seconds kRetryDelay{20};

std::string exeDir() {
  wchar_t buf[MAX_PATH];
  DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  std::wstring p(buf, n);
  p.resize(p.find_last_of(L"\\/"));
  std::string s = narrow(p);
  for (auto& c : s) if (c == '\\') c = '/';
  return s;
}

std::vector<const char*> encoderChain(const std::string& codec) {
  std::vector<const char*> chain;
  if (codec == "h264") chain = {"h264_texture_amf"};
  else if (codec == "hevc") chain = {"h265_texture_amf", "h264_texture_amf"};
  else chain = {"av1_texture_amf", "h265_texture_amf", "h264_texture_amf"};
#ifdef WOLFCLIP_TEST_CPU_ENCODER
  // Test builds only (machines without an AMD GPU, e.g. a VM). These are CPU
  // encoders and need a CPU readback, which the release build never allows.
  chain.push_back("obs_x264");
  chain.push_back("ffmpeg_openh264");
  chain.push_back("ffmpeg_svt_av1");
#endif
  return chain;
}

const char* codecOf(const std::string& id) {
  if (id.rfind("av1", 0) == 0) return "av1";
  if (id.rfind("h265", 0) == 0) return "hevc";
  if (id.rfind("h264", 0) == 0) return "h264";
  if (id == "ffmpeg_openh264" || id == "obs_x264") return "h264";
  if (id == "ffmpeg_svt_av1") return "av1";
  return "";
}

uint32_t even(double v) { return (uint32_t)v & ~1u; }

} // namespace

// ---------------------------------------------------------------------------
// Startup / shutdown

bool ObsEngine::startup(const Config& cfg, EngineEvents ev, std::string& err) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  cfg_ = cfg;
  ev_ = std::move(ev);

  // AMF reroutes a texture encoder to its CPU-copy fallback when the GPU path
  // fails, and only says so in the log. The fallback breaks the "frames stay on
  // the GPU" rule, so we watch for it and treat it as a failed encoder.
  // Muxer errors during save are also log-only.
  wlog::setWatcher([this](int lvl, const std::string& msg) {
    if (lvl == LOG_ERROR && msg.find("[texture-amf-") != std::string::npos &&
        msg.find("create_texencode") != std::string::npos)
      texFallbackSeen_ = true;
    if (msg.find("[ffmpeg muxer: 'wolfclip_replay']") != std::string::npos &&
        (msg.find("Could not write") != std::string::npos ||
         msg.find("Failed to create process pipe") != std::string::npos)) {
      if (savePending_.exchange(false) && ev_.saveFailed)
        ev_.saveFailed("Could not write the clip file (disk full or folder not writable). See log.");
    }
  });

  std::string cfgDir = paths::appDir() + "/plugin_config";
  if (!obs_startup("en-US", cfgDir.c_str(), nullptr)) {
    err = "obs_startup failed";
    return false;
  }
  started_ = true;
  wlog::info("WolfClip: libobs %s", obs_get_version_string());

  uint32_t w, h;
  canvasForConfig(w, h);
  if (!resetVideo(w, h, err)) return false;

  obs_audio_info ai{};
  ai.samples_per_sec = 48000;
  ai.speakers = SPEAKERS_STEREO;
  if (!obs_reset_audio(&ai)) {
    err = "obs_reset_audio failed";
    return false;
  }

  if (!loadModules(err)) return false;
  obs_post_load_modules();

  createSources();
  return true;
}

bool ObsEngine::loadModules(std::string& err) {
  // OBS 33 ships plugins as core/<name>/<name>.dll with data in core/<name>/data
  // (libobs/obs-core-modules-loader-win.c). We load exactly the three we need
  // instead of scanning, which keeps startup fast and the process small.
  std::string root = exeDir() + "/../../core/";
  for (const char* name : kModules) {
    std::string bin = root + name + "/" + name + ".dll";
    std::string data = root + name + "/data";
    obs_module_t* mod = nullptr;
    int code = obs_open_module(&mod, bin.c_str(), data.c_str());
    if (code != MODULE_SUCCESS && std::strcmp(name, "obs-x264") == 0) continue;  // test-only, optional
    if (code != MODULE_SUCCESS) {
      err = std::string("could not open plugin ") + name + " (code " + std::to_string(code) +
            "). Is the runtime tree complete? Expected " + bin;
      return false;
    }
    if (!obs_init_module(mod)) {
      err = std::string("plugin ") + name + " failed to initialise";
      return false;
    }
  }
  return true;
}

void ObsEngine::canvasForConfig(uint32_t& w, uint32_t& h) const {
  if (cfg_.resolution == "1080p") {
    w = 1920; h = 1080;
  } else if (cfg_.resolution == "auto" && baseW_ && baseH_) {
    w = baseW_; h = baseH_;  // keep whatever auto picked last
  } else {
    w = 2560; h = 1440;
  }
}

bool ObsEngine::resetVideo(uint32_t baseW, uint32_t baseH, std::string& err) {
  double s = cfg_.output_scale == 67 ? 2.0 / 3.0 : cfg_.output_scale / 100.0;

  obs_video_info ovi{};
  ovi.graphics_module = "libobs-d3d11.dll";
  ovi.fps_num = (uint32_t)cfg_.fps;
  ovi.fps_den = 1;
  ovi.base_width = baseW;
  ovi.base_height = baseH;
  ovi.output_width = even(baseW * s);
  ovi.output_height = even(baseH * s);
  ovi.output_format = VIDEO_FORMAT_NV12;  // 8-bit 4:2:0, what the texture encoders take
  ovi.adapter = (uint32_t)cfg_.adapter;
  ovi.gpu_conversion = true;              // RGB -> NV12 in a shader, no CPU readback
  ovi.colorspace = VIDEO_CS_709;
  ovi.range = VIDEO_RANGE_PARTIAL;
  ovi.scale_type = OBS_SCALE_BICUBIC;

  int r = obs_reset_video(&ovi);
  if (r != OBS_VIDEO_SUCCESS) {
    err = "obs_reset_video failed (" + std::to_string(r) + ")";
    if (r == OBS_VIDEO_NOT_SUPPORTED) err += ": D3D11 device could not be created";
    if (r == OBS_VIDEO_CURRENTLY_ACTIVE) err += ": an output is still running";
    return false;
  }
  baseW_ = baseW; baseH_ = baseH;
  outW_ = ovi.output_width; outH_ = ovi.output_height;
  wlog::info("WolfClip: video %ux%u -> %ux%u @ %d fps", baseW_, baseH_, outW_, outH_, cfg_.fps);
  fitGameToCanvas();
  return true;
}

void ObsEngine::createSources() {
  obs_data_t* s = obs_data_create();
  game_ = obs_source_create("game_capture", "wolfclip_game", s, nullptr);
  obs_data_release(s);
  applyCaptureSettings();

  signal_handler_t* sh = obs_source_get_signal_handler(game_);
  signal_handler_connect(sh, "hooked", onHooked, this);
  signal_handler_connect(sh, "unhooked", onUnhooked, this);

  // A scene lets the capture scale into the canvas when the game runs at a
  // different size than the preset (e.g. 1080p game, 1440p canvas).
  scene_ = obs_scene_create("wolfclip_scene");
  gameItem_ = obs_scene_add(scene_, game_);
  fitGameToCanvas();
  obs_set_output_source(0, obs_scene_get_source(scene_));

  applyAudioSources();
}

void ObsEngine::fitGameToCanvas() {
  if (!gameItem_) return;
  vec2 bounds;
  vec2_set(&bounds, (float)baseW_, (float)baseH_);
  vec2 pos;
  vec2_set(&pos, 0.0f, 0.0f);
  obs_sceneitem_set_pos(gameItem_, &pos);
  obs_sceneitem_set_alignment(gameItem_, OBS_ALIGN_LEFT | OBS_ALIGN_TOP);
  obs_sceneitem_set_bounds_type(gameItem_, OBS_BOUNDS_SCALE_INNER);
  obs_sceneitem_set_bounds_alignment(gameItem_, OBS_ALIGN_CENTER);
  obs_sceneitem_set_bounds(gameItem_, &bounds);
}

void ObsEngine::applyCaptureSettings() {
  obs_data_t* s = obs_data_create();
  if (cfg_.capture_mode == "window") {
    // Window string is "title:class:exe" (ms_build_window_strings). Empty title
    // and exe plus class priority = hook any window of that class. GTA V's
    // window class is grcWindow; the FiveM process name changes per game build,
    // so matching on exe would break.
    std::string win = ":" + cfg_.window_class + ":";
    obs_data_set_string(s, kGcMode, "window");
    obs_data_set_string(s, kGcWindow, win.c_str());
    obs_data_set_int(s, kGcPriority, kWindowPriorityClass);
  } else {
    obs_data_set_string(s, kGcMode, "any_fullscreen");
  }
  obs_data_set_bool(s, kGcSliCompat, false);
  obs_data_set_bool(s, kGcCursor, cfg_.capture_cursor);
  obs_data_set_bool(s, kGcTransparency, false);
  obs_data_set_bool(s, kGcLimitFps, false);
  obs_data_set_bool(s, kGcOverlays, false);
  obs_data_set_bool(s, kGcAntiCheatHook, true);  // OBS's signed hook path, as in OBS itself
  obs_data_set_int(s, kGcHookRate, kHookRateNormal);
  obs_source_update(game_, s);
  obs_data_release(s);
}

void ObsEngine::applyAudioSources() {
  // Channel numbers mirror OBS (1 = desktop, 3 = mic). Mixer bits pick the
  // track: desktop -> mixer 0, mic -> mixer 1, so they stay separate.
  auto ensure = [](obs_source_t*& src, bool enabled, const char* id, const char* name,
                   const std::string& device, uint32_t channel, uint32_t mixers) {
    if (!enabled) {
      if (src) {
        obs_set_output_source(channel, nullptr);
        obs_source_release(src);
        src = nullptr;
      }
      return;
    }
    obs_data_t* s = obs_data_create();
    obs_data_set_string(s, "device_id", device.c_str());
    if (src) {
      obs_source_update(src, s);
    } else {
      src = obs_source_create(id, name, s, nullptr);
      obs_source_set_audio_mixers(src, mixers);
      obs_set_output_source(channel, src);
    }
    obs_data_release(s);
  };
  ensure(desktop_, cfg_.desktop_audio, "wasapi_output_capture", "wolfclip_desktop",
         cfg_.desktop_device, 1, 1u << 0);
  ensure(mic_, cfg_.mic_audio, "wasapi_input_capture", "wolfclip_mic", cfg_.mic_device, 3,
         1u << 1);
}

void ObsEngine::shutdown() {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (!started_) return;
  stopBuffer();
  releaseOutputAndEncoders();
  wlog::setWatcher(nullptr);
  for (uint32_t ch : {0u, 1u, 3u}) obs_set_output_source(ch, nullptr);
  if (game_) {
    signal_handler_t* sh = obs_source_get_signal_handler(game_);
    signal_handler_disconnect(sh, "hooked", onHooked, this);
    signal_handler_disconnect(sh, "unhooked", onUnhooked, this);
  }
  if (scene_) obs_scene_release(scene_);
  if (game_) obs_source_release(game_);
  if (desktop_) obs_source_release(desktop_);
  if (mic_) obs_source_release(mic_);
  scene_ = nullptr; gameItem_ = nullptr; game_ = desktop_ = mic_ = nullptr;
  obs_shutdown();
  started_ = false;
}

// ---------------------------------------------------------------------------
// Encoders and the replay buffer

bool ObsEngine::bufferActive() const { return replay_ && obs_output_active(replay_); }

bool ObsEngine::startBuffer(std::string& err) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (bufferActive()) return true;
  releaseOutputAndEncoders();

  auto aac = [&](const char* name, size_t mixer) {
    obs_data_t* s = obs_data_create();
    obs_data_set_int(s, "bitrate", cfg_.audio_bitrate_kbps);
    obs_encoder_t* e = obs_audio_encoder_create("ffmpeg_aac", name, s, mixer, nullptr);
    obs_data_release(s);
    if (e) obs_encoder_set_audio(e, obs_get_audio());
    return e;
  };
  if (cfg_.desktop_audio) aencDesktop_ = aac("wolfclip_aac_desktop", 0);
  if (cfg_.mic_audio) aencMic_ = aac("wolfclip_aac_mic", 1);
  if ((cfg_.desktop_audio && !aencDesktop_) || (cfg_.mic_audio && !aencMic_)) {
    err = "AAC encoder (ffmpeg_aac) could not be created";
    releaseOutputAndEncoders();
    return false;
  }

  auto chain = encoderChain(cfg_.codec);
  std::string reasons;
  for (const char* id : chain) {
    std::string why;
    if (tryEncoder(id, why)) {
      encoderId_ = id;
      fellBack_ = std::strcmp(id, chain.front()) != 0;
      bufferStart_ = clock::now();
      stoppedUnexpectedly_ = false;
      wlog::info("WolfClip: replay buffer running with %s%s", id,
                 fellBack_ ? " (fallback)" : "");
      if (fellBack_) wlog::warn("WolfClip: preferred encoder unavailable: %s", reasons.c_str());
      return true;
    }
    wlog::warn("WolfClip: %s failed: %s", id, why.c_str());
    reasons += std::string(reasons.empty() ? "" : "; ") + id + ": " + why;
  }
  err = "no AMF texture encoder could start (" + reasons + ")";
  releaseOutputAndEncoders();
  return false;
}

bool ObsEngine::tryEncoder(const char* id, std::string& err) {
  // texture-amf only registers the codecs obs-amf-test.exe reported as
  // supported, so an unregistered id means this GPU/driver cannot do it.
  if (("," + cfg_.skip_encoders + ",").find(std::string(",") + id + ",") != std::string::npos) {
    err = "skipped by skip_encoders in config.json";
    return false;
  }
  if (!obs_get_encoder_codec(id)) {
    err = "not registered (no AMF support for this codec on this GPU/driver)";
    return false;
  }

  const bool av1 = std::strcmp(codecOf(id), "av1") == 0;
  const bool h264 = std::strcmp(codecOf(id), "h264") == 0;
  obs_data_t* v = obs_data_create();
  obs_data_set_string(v, "rate_control", cfg_.rate_control.c_str());
  obs_data_set_int(v, "cqp", cfg_.cqp);
  obs_data_set_int(v, "bitrate", cfg_.bitrate_kbps);
  obs_data_set_int(v, "keyint_sec", cfg_.keyint_sec);
  std::string preset = cfg_.amf_preset;
  if (!av1 && preset == "highQuality") preset = "quality";  // highQuality is AV1-only
  obs_data_set_string(v, "preset", preset.c_str());
  obs_data_set_int(v, "bf", cfg_.bframes);
  if (h264) obs_data_set_string(v, "profile", "high");
#ifdef WOLFCLIP_TEST_CPU_ENCODER
  if (std::strcmp(id, "obs_x264") == 0) {
    obs_data_set_string(v, "preset", "ultrafast");
    obs_data_set_string(v, "rate_control", "CBR");
    obs_data_set_int(v, "bitrate", 3000);
  } else if (std::strncmp(id, "ffmpeg_", 7) == 0) {
    // CPU test encoders: fastest preset and a low fixed bitrate so a small VM keeps up.
    // (SVT-AV1 reads "preset" as an int; the AMF string would become preset 0, its slowest.)
    obs_data_set_int(v, "preset", 12);
    obs_data_set_string(v, "rate_control", "CBR");
    obs_data_set_int(v, "bitrate", 3000);
  }
#endif
  venc_ = obs_video_encoder_create(id, "wolfclip_video", v, nullptr);
  obs_data_release(v);
  if (!venc_) {
    err = "obs_video_encoder_create returned null";
    return false;
  }
  obs_encoder_set_video(venc_, obs_get_video());

  if (!replay_) {
    obs_data_t* r = obs_data_create();
    std::string dir = cfg_.effectiveClipDir();
    obs_data_set_string(r, "directory", dir.c_str());
    obs_data_set_string(r, "format", cfg_.filename_format.c_str());
    obs_data_set_string(r, "extension", "mp4");
    obs_data_set_bool(r, "allow_spaces", true);
    obs_data_set_int(r, "max_time_sec", cfg_.buffer_seconds);
    obs_data_set_int(r, "max_size_mb", cfg_.buffer_max_mb);
    replay_ = obs_output_create("replay_buffer", "wolfclip_replay", r, nullptr);
    obs_data_release(r);
    if (!replay_) {
      err = "replay_buffer output could not be created";
      return false;
    }
    signal_handler_t* sh = obs_output_get_signal_handler(replay_);
    signal_handler_connect(sh, "saved", onSaved, this);
    signal_handler_connect(sh, "stop", onOutputStop, this);
  }

  obs_output_set_video_encoder(replay_, venc_);
  size_t track = 0;
  if (aencDesktop_) obs_output_set_audio_encoder(replay_, aencDesktop_, track++);
  if (aencMic_) obs_output_set_audio_encoder(replay_, aencMic_, track++);

  texFallbackSeen_ = false;
  stopping_ = false;
  if (!obs_output_start(replay_)) {
    const char* e = obs_output_get_last_error(replay_);
    err = (e && *e) ? e : "obs_output_start failed (encoder init error, see log)";
    obs_output_set_video_encoder(replay_, nullptr);
    obs_encoder_release(venc_);
    venc_ = nullptr;
    return false;
  }
  if (texFallbackSeen_) {
    stopping_ = true;
    obs_output_force_stop(replay_);
    obs_output_set_video_encoder(replay_, nullptr);
    obs_encoder_release(venc_);
    venc_ = nullptr;
    err = "GPU texture path failed and AMF fell back to a CPU copy (rejected)";
    return false;
  }
  return true;
}

void ObsEngine::stopBuffer() {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (!replay_) return;
  if (obs_output_active(replay_)) {
    stopping_ = true;
    obs_output_force_stop(replay_);
    for (int i = 0; i < 200 && obs_output_active(replay_); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    wlog::info("WolfClip: replay buffer stopped");
  }
  savePending_ = false;
  releaseOutputAndEncoders();
}

void ObsEngine::releaseOutputAndEncoders() {
  if (replay_) {
    signal_handler_t* sh = obs_output_get_signal_handler(replay_);
    signal_handler_disconnect(sh, "saved", onSaved, this);
    signal_handler_disconnect(sh, "stop", onOutputStop, this);
    obs_output_release(replay_);
    replay_ = nullptr;
  }
  if (venc_) obs_encoder_release(venc_);
  if (aencDesktop_) obs_encoder_release(aencDesktop_);
  if (aencMic_) obs_encoder_release(aencMic_);
  venc_ = aencDesktop_ = aencMic_ = nullptr;
  encoderId_.clear();
}

// ---------------------------------------------------------------------------
// Saving

bool ObsEngine::requestSave(const std::string& tag, std::string& err) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (!bufferActive()) {
    err = hooked_ ? "Replay buffer is not running" : "Replay buffer is not running (game not detected)";
    return false;
  }

  std::string dir = cfg_.effectiveClipDir();
  if (os_mkdirs(dir.c_str()) == MKDIR_ERROR) {
    err = "Clip folder cannot be created: " + dir;
    return false;
  }

  // Rough upper bound of the clip size. CQP has no fixed bitrate, so assume a
  // generous 80 Mbps at 1440p60 and scale by pixel rate.
  double mbps = cfg_.rate_control == "CQP"
                    ? 80.0 * (double(outW_) * outH_ * cfg_.fps) / (2560.0 * 1440 * 60)
                    : cfg_.bitrate_kbps / 1000.0;
  uint64_t need = (uint64_t)(mbps / 8.0 * cfg_.buffer_seconds * 1024 * 1024) + (256ull << 20);
  need = std::min<uint64_t>(need, (uint64_t)cfg_.buffer_max_mb * 1024 * 1024 + (256ull << 20));
  uint64_t freeBytes = os_get_free_disk_space(dir.c_str());
  if (freeBytes && freeBytes < need) {
    err = "Disk almost full: " + std::to_string(freeBytes >> 20) + " MB free in " + dir;
    return false;
  }

  std::string fmt = cfg_.filename_format;
  if (!tag.empty()) fmt += " " + tag;
  obs_data_t* r = obs_data_create();
  obs_data_set_string(r, "directory", dir.c_str());
  obs_data_set_string(r, "format", fmt.c_str());
  obs_output_update(replay_, r);
  obs_data_release(r);

  calldata_t cd{};
  proc_handler_t* ph = obs_output_get_proc_handler(replay_);
  bool ok = proc_handler_call(ph, "save", &cd);
  calldata_free(&cd);
  if (!ok) {
    err = "replay_buffer has no save procedure";
    return false;
  }
  saveRequested_ = clock::now();
  savePending_ = true;
  wlog::info("WolfClip: save requested (%s)", tag.empty() ? "manual" : tag.c_str());
  return true;
}

void ObsEngine::onSaved(void* data, calldata_t*) {
  auto* self = static_cast<ObsEngine*>(data);
  calldata_t cd{};
  std::string path;
  if (self->replay_ &&
      proc_handler_call(obs_output_get_proc_handler(self->replay_), "get_last_replay", &cd)) {
    if (const char* p = calldata_string(&cd, "path")) path = p;
  }
  calldata_free(&cd);
  self->savePending_ = false;
  {
    std::lock_guard<std::mutex> lk(self->strMu_);
    self->lastClip_ = path;
  }
  wlog::info("WolfClip: saved %s", path.c_str());
  if (self->ev_.saved) self->ev_.saved(path);
}

void ObsEngine::onOutputStop(void* data, calldata_t* cd) {
  auto* self = static_cast<ObsEngine*>(data);
  if (self->stopping_) return;
  long long code = calldata_int(cd, "code");
  const char* e = self->replay_ ? obs_output_get_last_error(self->replay_) : nullptr;
  std::string why = "Replay buffer stopped (code " + std::to_string(code) + ")";
  if (e && *e) why += std::string(": ") + e;
  wlog::warn("WolfClip: %s", why.c_str());
  self->stoppedUnexpectedly_ = true;
  self->setError(why);
  if (self->ev_.bufferFailed) self->ev_.bufferFailed(why);
}

// ---------------------------------------------------------------------------
// Hook state

void ObsEngine::onHooked(void* data, calldata_t* cd) {
  auto* self = static_cast<ObsEngine*>(data);
  const char* exe = calldata_string(cd, "executable");
  {
    std::lock_guard<std::mutex> lk(self->strMu_);
    self->hookedExe_ = exe ? exe : "";
  }
  self->hooked_ = true;
  wlog::info("WolfClip: hooked %s", exe ? exe : "?");
  if (self->ev_.stateChanged) self->ev_.stateChanged();
}

void ObsEngine::onUnhooked(void* data, calldata_t*) {
  auto* self = static_cast<ObsEngine*>(data);
  self->hooked_ = false;
  self->unhookedAt_ = clock::now();
  wlog::info("WolfClip: unhooked");
  if (self->ev_.stateChanged) self->ev_.stateChanged();
}

// ---------------------------------------------------------------------------
// Periodic reconcile (UI thread, ~1 Hz)

void ObsEngine::setArmed(bool on) {
  armed_ = on;
  retryAfter_ = {};
  tick();
}

void ObsEngine::tick() {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (!started_) return;
  auto now = clock::now();

  if (savePending_ && now - saveRequested_ > kSaveTimeout) {
    savePending_ = false;
    setError("Clip save timed out");
    if (ev_.saveFailed) ev_.saveFailed("Saving the clip timed out. See log.");
  }

  // Auto resolution: follow the game's real size once it is stable for 3 s.
  if (cfg_.resolution == "auto" && hooked_ && game_) {
    uint32_t w = obs_source_get_width(game_), h = obs_source_get_height(game_);
    if (w >= 640 && h >= 360 && (w != baseW_ || h != baseH_)) {
      if (++sizeMismatchTicks_ >= 3) {
        sizeMismatchTicks_ = 0;
        wlog::info("WolfClip: game is %ux%u, resetting canvas", w, h);
        bool was = bufferActive();
        stopBuffer();
        std::string err;
        if (!resetVideo(w, h, err)) setError(err);
        if (was) retryAfter_ = {};
      }
    } else {
      sizeMismatchTicks_ = 0;
    }
  }

  bool gameOk = !cfg_.record_only_when_hooked || hooked_ ||
                (unhookedAt_ != clock::time_point{} && now - unhookedAt_ < kUnhookGrace);
  bool want = armed_ && gameOk;
  bool active = bufferActive();

  if (stoppedUnexpectedly_ && !active) {
    stoppedUnexpectedly_ = false;
    releaseOutputAndEncoders();
    retryAfter_ = now + kRetryDelay;
  }

  if (want && !active && now >= retryAfter_) {
    std::string err;
    if (startBuffer(err)) {
      lastStartError_.clear();
      setError("");
      if (ev_.bufferStarted) ev_.bufferStarted(encoderId_, fellBack_);
    } else {
      retryAfter_ = now + kRetryDelay;
      setError(err);
      if (err != lastStartError_ && ev_.bufferFailed) ev_.bufferFailed(err);  // say it once
      lastStartError_ = err;
    }
    if (ev_.stateChanged) ev_.stateChanged();
  } else if (!want && active) {
    stopBuffer();
    if (ev_.stateChanged) ev_.stateChanged();
  }
}

// ---------------------------------------------------------------------------
// Config changes

std::string ObsEngine::applyConfig(const Config& next) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  const Config prev = cfg_;
  cfg_ = next;

  bool videoChanged = prev.resolution != next.resolution ||
                      prev.output_scale != next.output_scale || prev.fps != next.fps;
  bool encChanged = prev.codec != next.codec || prev.rate_control != next.rate_control ||
                    prev.cqp != next.cqp || prev.bitrate_kbps != next.bitrate_kbps ||
                    prev.keyint_sec != next.keyint_sec || prev.amf_preset != next.amf_preset ||
                    prev.bframes != next.bframes || prev.skip_encoders != next.skip_encoders || prev.desktop_audio != next.desktop_audio ||
                    prev.mic_audio != next.mic_audio ||
                    prev.audio_bitrate_kbps != next.audio_bitrate_kbps ||
                    prev.buffer_seconds != next.buffer_seconds ||
                    prev.buffer_max_mb != next.buffer_max_mb;
  bool captureChanged = prev.capture_mode != next.capture_mode ||
                        prev.window_class != next.window_class ||
                        prev.capture_cursor != next.capture_cursor;
  bool audioChanged = prev.desktop_audio != next.desktop_audio ||
                      prev.desktop_device != next.desktop_device ||
                      prev.mic_audio != next.mic_audio || prev.mic_device != next.mic_device;

  std::string note;
  if (captureChanged) applyCaptureSettings();

  if (videoChanged || encChanged) {
    bool was = bufferActive();
    stopBuffer();
    if (videoChanged) {
      uint32_t w, h;
      if (next.resolution == "auto") { w = baseW_; h = baseH_; }  // tick() adapts once hooked
      else canvasForConfig(w, h);
      std::string err;
      if (!resetVideo(w, h, err)) {
        setError(err);
        note = "Video reset failed: " + err;
      }
    }
    if (audioChanged) applyAudioSources();
    retryAfter_ = {};
    if (note.empty() && was) note = "Settings applied. The buffer restarted, so earlier footage was dropped.";
  } else if (audioChanged) {
    applyAudioSources();
  }

  if (prev.adapter != next.adapter)
    note = "GPU adapter change takes effect after restarting WolfClip.";
  tick();
  return note;
}

// ---------------------------------------------------------------------------

void ObsEngine::setError(const std::string& e) {
  std::lock_guard<std::mutex> lk(strMu_);
  lastError_ = e;
}

Config ObsEngine::config() {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  return cfg_;
}

EngineStatus ObsEngine::status() {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  EngineStatus s;
  s.armed = armed_;
  s.recording = bufferActive();
  s.hooked = hooked_;
  s.encoder = encoderId_;
  s.codec = codecOf(encoderId_);
  s.encoderFellBack = fellBack_ && s.recording;
  s.baseW = baseW_; s.baseH = baseH_; s.outW = outW_; s.outH = outH_;
  s.fps = (uint32_t)cfg_.fps;
  s.bufferSeconds = cfg_.buffer_seconds;
  if (s.recording) {
    auto secs = std::chrono::duration_cast<std::chrono::seconds>(clock::now() - bufferStart_).count();
    s.bufferedSeconds = (int)std::min<long long>(secs, cfg_.buffer_seconds);
  }
  std::lock_guard<std::mutex> lk2(strMu_);
  s.hookedExe = hookedExe_;
  s.lastClip = lastClip_;
  s.lastError = lastError_;
  return s;
}
