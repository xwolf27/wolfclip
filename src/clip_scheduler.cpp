#include "clip_scheduler.h"

#include <algorithm>

void ClipScheduler::start(std::function<void(const std::string&)> fire) {
  fire_ = std::move(fire);
  quit_ = false;
  thread_ = std::thread([this] { run(); });
}

void ClipScheduler::stop() {
  {
    std::lock_guard<std::mutex> lk(mu_);
    quit_ = true;
  }
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void ClipScheduler::setTiming(int postRollMs, int mergeMaxMs) {
  std::lock_guard<std::mutex> lk(mu_);
  postRollMs_ = std::max(0, postRollMs);
  mergeMaxMs_ = std::max(0, mergeMaxMs);
}

bool ClipScheduler::pending() const {
  std::lock_guard<std::mutex> lk(mu_);
  return pending_;
}

void ClipScheduler::trigger(const std::string& reason, int postRollMs) {
  {
    std::lock_guard<std::mutex> lk(mu_);
    auto now = clock::now();
    auto roll = std::chrono::milliseconds(postRollMs < 0 ? postRollMs_ : postRollMs);
    if (!pending_) {
      pending_ = true;
      first_ = now;
      deadline_ = now + roll;
      reasons_.clear();
    } else {
      auto cap = first_ + std::chrono::milliseconds(mergeMaxMs_);
      deadline_ = std::max(deadline_, std::min(now + roll, cap));
    }
    if (std::find(reasons_.begin(), reasons_.end(), reason) == reasons_.end())
      reasons_.push_back(reason);
  }
  cv_.notify_all();
}

void ClipScheduler::run() {
  std::unique_lock<std::mutex> lk(mu_);
  for (;;) {
    cv_.wait(lk, [this] { return quit_ || pending_; });
    if (quit_) return;
    // Wait until the (possibly moving) deadline passes.
    while (!quit_ && clock::now() < deadline_) cv_.wait_until(lk, deadline_);
    if (quit_) return;

    std::string tag;
    for (size_t i = 0; i < reasons_.size() && i < 3; ++i) tag += (i ? "+" : "") + reasons_[i];
    pending_ = false;
    reasons_.clear();
    lk.unlock();
    if (fire_) fire_(tag);
    lk.lock();
  }
}
