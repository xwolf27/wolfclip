#pragma once
// Tray application: owns the engine, the trigger API, the clip scheduler,
// global hotkeys, config hot reload and the settings dialog.
#include "clip_scheduler.h"
#include "config.h"
#include "obs_engine.h"
#include "trigger_server.h"

#include <windows.h>

#include <string>

class App {
public:
  int run(HINSTANCE inst);

  // Used by the settings dialog.
  const Config& config() const { return cfg_; }
  void saveAndApply(const Config& next);
  HWND hwnd() const { return hwnd_; }
  HINSTANCE instance() const { return inst_; }

private:
  static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
  LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);

  bool init(std::string& err);
  void shutdown();

  void applyConfig(const Config& next, bool fromFile);
  void registerHotkeys();
  void restartServer();
  void checkConfigFile();

  void addTrayIcon();
  void updateTray();
  void showMenu();
  void toast(const std::string& title, const std::string& text, bool error = false);
  void postToast(const std::string& title, const std::string& text, bool error = false);

  void openClipsFolder(bool selectLast);
  std::string statusJson();

  HINSTANCE inst_ = nullptr;
  HWND hwnd_ = nullptr;
  UINT taskbarCreatedMsg_ = 0;
  HICON icon_ = nullptr;
  int iconState_ = -1;

  Config cfg_;
  FILETIME cfgMtime_{};
  ObsEngine engine_;
  ClipScheduler scheduler_;
  TriggerServer server_;
  std::string serverError_;
  std::string lastToastedClip_;
};

// Settings dialog (settings_dialog.cpp). Opens or focuses the single instance.
void showSettingsDialog(App& app);
