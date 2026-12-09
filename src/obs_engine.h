#pragma once
// libobs wrapper: one scene with a game_capture source, WASAPI desktop + mic,
// an AMD AMF or NVIDIA NVENC texture encoder (frames never leave the GPU) and a replay_buffer
// output that remuxes the buffered packets to MP4 on save.
#include "config.h"

#include <obs.h>

#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct EngineStatus {
  bool armed = false;         // user wants recording
  bool recording = false;     // replay buffer output is active
  bool hooked = false;
  std::string encoder;        // e.g. "av1_texture_amf"
  std::string codec;          // "av1" | "hevc" | "h264"
  bool encoderFellBack = false;
  uint32_t baseW = 0, baseH = 0, outW = 0, outH = 0, fps = 0;
  int bufferSeconds = 0;      // configured length
  int bufferedSeconds = 0;    // how much is in RAM right now
  std::string view;           // "game" | "desktop": what the clips show right now
  std::string hookedExe;
  std::string lastClip;
  std::string lastError;
};

// Callbacks fire on libobs threads. Keep them short (post to the UI thread).
struct EngineEvents {
  std::function<void()> stateChanged;  // hook, start, stop
  std::function<void(const std::string& encoderId, bool fellBack)> bufferStarted;
  std::function<void(const std::string& why)> bufferFailed;  // could not start, or stopped by itself
  std::function<void(const std::string& path)> saved;
  std::function<void(const std::string& why)> saveFailed;
};

class ObsEngine {
public:
  bool startup(const Config& cfg, EngineEvents ev, std::string& err);
  void shutdown();

  // Armed = the user wants the buffer running. tick() starts and stops the
  // output to match (and waits for the game when record_only_when_hooked).
  void setArmed(bool on);
  bool armed() const { return armed_; }

  // Applies a new config. Restarts the buffer or resets video only when needed.
  // Returns a short note for the UI ("" if nothing the user needs to know).
  std::string applyConfig(const Config& next);

  // Writes the last N seconds to disk. Non-blocking: the result arrives
  // through EngineEvents::saved / saveFailed.
  bool requestSave(const std::string& tag, std::string& err);

  // Call about once a second from the UI thread, and on stateChanged.
  void tick();

  EngineStatus status();
  Config config();

  // True if any recorded audio source (desktop, game or mic) carried real
  // sound during what the last clip covers: the buffer length, or less if the
  // buffer (re)started more recently. Used to warn about silent clips.
  bool clipHadSound();

private:
  bool startBuffer(std::string& err);
  void stopBuffer();
  bool bufferActive() const;
  bool resetVideo(uint32_t baseW, uint32_t baseH, std::string& err);
  bool loadModules(std::string& err);
  void createSources();
  void applyCaptureSettings();
  void applyAudioSources();
  void fitGameToCanvas();
  void applyScreenSettings();
  void applyCaptureSource();          // show game or desktop per capture_source
  bool tryEncoder(const char* id, std::string& err);
  void releaseOutputAndEncoders();
  void canvasForConfig(uint32_t& w, uint32_t& h) const;
  void setError(const std::string& e);
  void pumpSaves();                   // issue the next queued save if none is in flight
  void finishSave(const std::string& stagedPath);
  void recoverStaging();              // files left in .saving by a crash
  void waitForSave();

  static void onHooked(void* data, calldata_t* cd);
  static void onUnhooked(void* data, calldata_t* cd);
  static void onSaved(void* data, calldata_t* cd);
  static void onOutputStop(void* data, calldata_t* cd);

  Config cfg_;
  EngineEvents ev_;
  mutable std::recursive_mutex mu_;   // guards everything below except atomics and strMu_ fields
  std::mutex strMu_;                  // guards hookedExe_, lastClip_, lastError_

  obs_scene_t* scene_ = nullptr;
  obs_sceneitem_t* gameItem_ = nullptr;
  obs_source_t* game_ = nullptr;
  obs_source_t* screen_ = nullptr;    // monitor_capture
  obs_sceneitem_t* screenItem_ = nullptr;
  bool showingDesktop_ = false;
  obs_source_t* desktop_ = nullptr;
  obs_source_t* mic_ = nullptr;
  obs_encoder_t* venc_ = nullptr;
  std::vector<obs_encoder_t*> aenc_;  // one AAC encoder per clip audio track
  bool desktopIsProcess_ = false;     // desktop_ is wasapi_process_output_capture
  obs_output_t* replay_ = nullptr;

  uint32_t baseW_ = 0, baseH_ = 0, outW_ = 0, outH_ = 0;
  std::string encoderId_;
  bool fellBack_ = false;
  bool started_ = false;
  std::atomic<bool> armed_{true};
  std::atomic<bool> texFallbackSeen_{false};
  std::atomic<bool> stopping_{false};
  std::atomic<bool> hooked_{false};
  std::atomic<bool> savePending_{false};
  std::atomic<bool> stoppedUnexpectedly_{false};

  using clock = std::chrono::steady_clock;
  clock::time_point bufferStart_{};
  clock::time_point saveRequested_{};
  clock::time_point unhookedAt_{};
  clock::time_point retryAfter_{};
  int sizeMismatchTicks_ = 0;
  std::string lastStartError_;

  // Saves. One in flight at a time: obs-ffmpeg-mux reads the file name when it
  // starts muxing and reports it back only after, so overlapping saves could
  // swap or overwrite names. Each clip is written into <clip dir>/.saving,
  // checked, and only then moved into the clip folder.
  std::deque<std::string> saveQueue_;  // tags
  std::string saveDir_;               // strMu_: final folder of the save in flight

  std::string hookedExe_, lastClip_, lastError_;
  std::string hookClass_;             // strMu_: window class game_capture matches (for the exe name)
  std::atomic<long long> lastSoundTicks_{0};  // steady_clock ticks of the last non-silent audio block
  static void onAudio(void* param, obs_source_t* src, const struct audio_data* audio, bool muted);
};
