#pragma once
// Post-roll and burst merging. An event trigger schedules a save post_roll_ms
// later. Triggers that arrive while a save is pending push the deadline out
// (so a multi-kill becomes one clip) but never past merge_max_ms after the
// first trigger, so the first event is still inside the buffer.
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class ClipScheduler {
public:
  // fire(tag) is called on the scheduler thread with the merged reasons.
  void start(std::function<void(const std::string& tag)> fire);
  void stop();
  void setTiming(int postRollMs, int mergeMaxMs);

  // postRollMs < 0 means "use the configured post-roll" (event triggers).
  // Hotkey passes 0: the moment already happened.
  void trigger(const std::string& reason, int postRollMs = -1);

  bool pending() const;

private:
  void run();
  using clock = std::chrono::steady_clock;

  std::function<void(const std::string&)> fire_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::thread thread_;
  bool quit_ = false;
  bool pending_ = false;
  clock::time_point first_{}, deadline_{};
  std::vector<std::string> reasons_;
  int postRollMs_ = 4000;
  int mergeMaxMs_ = 20000;
};
