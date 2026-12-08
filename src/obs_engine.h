#pragma once
#include <obs.h>
#include <string>
#include <functional>
#include <atomic>

class ObsEngine {
public:
  bool start();          // obs_startup, video/audio, modules, sources, buffer
  void stop();
  bool saveReplay();     // flush ring buffer to MP4 (no re-encode)
  void onSaved(std::function<void(const std::string&)> cb) { savedCb_ = std::move(cb); }

private:
  bool initCore();
  bool createSources();
  bool createEncoders();
  bool createReplayBuffer();
  static void savedSignal(void* data, calldata_t* cd);

  obs_source_t*  game_ = nullptr;
  obs_source_t*  desktop_ = nullptr;
  obs_source_t*  mic_ = nullptr;
  obs_encoder_t* venc_ = nullptr;
  obs_encoder_t* aenc_ = nullptr;
  obs_output_t*  replay_ = nullptr;
  std::function<void(const std::string&)> savedCb_;
  std::atomic<bool> running_{false};
};
