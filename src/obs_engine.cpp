#include "obs_engine.h"
#include "config.h"
#include <cstdio>

// NOTE: setting keys below follow OBS's own plugins (win-capture, win-wasapi,
// obs-ffmpeg texture-amf, replay_buffer). Verify against the OBS tag you build
// against; they occasionally get renamed between major versions.

bool ObsEngine::start() {
  if (!initCore() || !createSources() || !createEncoders() || !createReplayBuffer())
    return false;
  running_ = obs_output_start(replay_);
  if (!running_)
    std::fprintf(stderr, "replay buffer failed: %s\n", obs_output_get_last_error(replay_));
  return running_;
}

bool ObsEngine::initCore() {
  if (!obs_startup("en-US", nullptr, nullptr)) return false;

  obs_video_info ovi{};
  ovi.graphics_module = "libobs-d3d11.dll";
  ovi.fps_num = cfg::kFps;
  ovi.fps_den = 1;
  ovi.base_width  = cfg::kRes.w;
  ovi.base_height = cfg::kRes.h;
  ovi.output_width  = cfg::kOut.w;
  ovi.output_height = cfg::kOut.h;
  ovi.output_format = VIDEO_FORMAT_NV12;
  ovi.adapter = 0;
  ovi.gpu_conversion = true;            // RGB to NV12 on GPU
  ovi.colorspace = VIDEO_CS_709;
  ovi.range = VIDEO_RANGE_PARTIAL;
  ovi.scale_type = OBS_SCALE_BICUBIC;
  if (obs_reset_video(&ovi) != OBS_VIDEO_SUCCESS) return false;

  obs_audio_info ai{};
  ai.samples_per_sec = 48000;
  ai.speakers = SPEAKERS_STEREO;
  if (!obs_reset_audio(&ai)) return false;

  obs_load_all_modules();
  obs_post_load_modules();
  return true;
}

bool ObsEngine::createSources() {
  obs_data_t* s = obs_data_create();
  obs_data_set_string(s, "capture_mode", cfg::kCaptureMode);
  obs_data_set_bool(s, "capture_cursor", false);
  obs_data_set_bool(s, "allow_transparency", false);
  game_ = obs_source_create("game_capture", "game", s, nullptr);
  obs_data_release(s);

  desktop_ = obs_source_create("wasapi_output_capture", "desktop", nullptr, nullptr);
  mic_     = obs_source_create("wasapi_input_capture",  "mic",     nullptr, nullptr);

  // Channels: 0 = video, 1 = desktop audio, 3 = mic (mirrors OBS defaults).
  obs_set_output_source(0, game_);
  obs_set_output_source(1, desktop_);
  obs_set_output_source(3, mic_);
  return game_ != nullptr;
}

bool ObsEngine::createEncoders() {
  obs_data_t* v = obs_data_create();
  obs_data_set_string(v, "rate_control", cfg::kRateControl);
  obs_data_set_int(v, "cqp", cfg::kCqp);
  obs_data_set_int(v, "bitrate", cfg::kBitrateKbps);
  obs_data_set_int(v, "keyint_sec", cfg::kKeyintSec);
  obs_data_set_string(v, "preset", "quality");
  venc_ = obs_video_encoder_create(cfg::kVideoEncoder, "venc", v, nullptr);
  obs_data_release(v);
  if (!venc_) {
    std::fprintf(stderr, "encoder %s unavailable, falling back to HEVC\n", cfg::kVideoEncoder);
    venc_ = obs_video_encoder_create("h265_texture_amf", "venc", nullptr, nullptr);
  }
  if (!venc_) return false;
  obs_encoder_set_video(venc_, obs_get_video());

  obs_data_t* a = obs_data_create();
  obs_data_set_int(a, "bitrate", 192);
  aenc_ = obs_audio_encoder_create("ffmpeg_aac", "aenc", a, 0, nullptr);
  obs_data_release(a);
  if (!aenc_) return false;
  obs_encoder_set_audio(aenc_, obs_get_audio());
  return true;
}

bool ObsEngine::createReplayBuffer() {
  obs_data_t* r = obs_data_create();
  obs_data_set_string(r, "directory", cfg::kClipDir);
  obs_data_set_string(r, "format", "FiveM %CCYY-%MM-%DD %hh-%mm-%ss");
  obs_data_set_string(r, "extension", "mp4");
  obs_data_set_int(r, "max_time_sec", cfg::kBufferSeconds);
  obs_data_set_int(r, "max_size_mb", cfg::kBufferMaxMB);
  replay_ = obs_output_create("replay_buffer", "replay", r, nullptr);
  obs_data_release(r);
  if (!replay_) return false;

  obs_output_set_video_encoder(replay_, venc_);
  obs_output_set_audio_encoder(replay_, aenc_, 0);

  signal_handler_connect(obs_output_get_signal_handler(replay_), "saved", savedSignal, this);
  return true;
}

bool ObsEngine::saveReplay() {
  if (!running_) return false;
  calldata_t cd{};
  proc_handler_t* ph = obs_output_get_proc_handler(replay_);
  bool ok = proc_handler_call(ph, "save", &cd);
  calldata_free(&cd);
  return ok;
}

void ObsEngine::savedSignal(void* data, calldata_t*) {
  auto* self = static_cast<ObsEngine*>(data);
  calldata_t cd{};
  proc_handler_call(obs_output_get_proc_handler(self->replay_), "get_last_replay", &cd);
  const char* path = calldata_string(&cd, "path");
  if (self->savedCb_ && path) self->savedCb_(path);
  calldata_free(&cd);
}

void ObsEngine::stop() {
  if (replay_) { obs_output_stop(replay_); obs_output_release(replay_); }
  if (venc_) obs_encoder_release(venc_);
  if (aenc_) obs_encoder_release(aenc_);
  for (int ch : {0, 1, 3}) obs_set_output_source(ch, nullptr);
  if (game_) obs_source_release(game_);
  if (desktop_) obs_source_release(desktop_);
  if (mic_) obs_source_release(mic_);
  obs_shutdown();
  running_ = false;
}
