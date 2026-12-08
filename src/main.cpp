#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include "config.h"
#include "obs_engine.h"
#include "trigger_server.h"

static ObsEngine g_obs;
static std::atomic<bool> g_pending{false};

// Wait kPostRollMs so the clip includes what happens right after the event,
// and collapse bursts of triggers (multi-kills) into one clip.
static void requestClip(const std::string& reason) {
  if (g_pending.exchange(true)) return;
  std::printf("trigger: %s\n", reason.c_str());
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::milliseconds(cfg::kPostRollMs));
    g_obs.saveReplay();
    g_pending = false;
  }).detach();
}

int main() {
  // libobs resolves plugins relative to the exe; run from bin/64bit.
  wchar_t exe[MAX_PATH];
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  *wcsrchr(exe, L'\\') = 0;
  SetCurrentDirectoryW(exe);

  if (!g_obs.start()) { std::fprintf(stderr, "failed to start libobs\n"); return 1; }
  g_obs.onSaved([](const std::string& p) { std::printf("saved: %s\n", p.c_str()); });

  TriggerServer trig;
  trig.start(cfg::kHost, cfg::kPort, requestClip);

  RegisterHotKey(nullptr, 1, MOD_NOREPEAT, VK_F9);    // F9 = clip now
  RegisterHotKey(nullptr, 2, MOD_CONTROL | MOD_NOREPEAT, VK_F12); // Ctrl+F12 = quit
  std::printf("WolfClip running: %ux%u@%u, %s. F9 clip, Ctrl+F12 quit.\n",
              cfg::kOut.w, cfg::kOut.h, cfg::kFps, cfg::kVideoEncoder);

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)) {
    if (msg.message == WM_HOTKEY) {
      if (msg.wParam == 1) g_obs.saveReplay();
      if (msg.wParam == 2) break;
    }
  }

  trig.stop();
  g_obs.stop();
  return 0;
}
