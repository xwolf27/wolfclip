#pragma once
// Tray application: owns the engine, the trigger API, the clip scheduler,
// global hotkeys, config hot reload and the settings dialog.
#include "clip_scheduler.h"
#include "config.h"
#include "obs_engine.h"
#include "trigger_server.h"

#include <windows.h>

#include <atomic>
#include <string>

class App {
public:
  int run(HINSTANCE inst);

  // Used by the settings dialog.
  const Config& config() const { return cfg_; }
  void saveAndApply(const Config& next);
  HWND hwnd() const { return hwnd_; }
  HINSTANCE instance() const { return inst_; }
  std::string statusLine();           // one line for the preview window
  bool showingDesktop();              // what the clips show right now
  void setCaptureSource(const std::string& src);  // "game" | "desktop" | "auto", saved

private:
  static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
  LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);

  bool init(std::string& err);
  void shutdown();

  void applyConfig(const Config& next, bool fromFile);
  void registerHotkeys(bool quiet = false);
  void syncFallbackHook();
  void manualClip(const char* source);
  void takeScreenshot(const char* source);
  static LRESULT CALLBACK llKeyboard(int code, WPARAM wp, LPARAM lp);
  void restartServer();
  void checkConfigFile();

  void addTrayIcon();
  bool promoteTrayIcon();
  void updateTray();
  void showMenu();
  void toast(const std::string& title, const std::string& text, bool error = false,
             const std::string& copyPath = {});
  void copyLastClip();
  void postToast(const std::string& title, const std::string& text, bool error = false);

  void openClipsFolder(bool selectLast);
  std::string statusJson();

  HINSTANCE inst_ = nullptr;
  HWND hwnd_ = nullptr;
  UINT taskbarCreatedMsg_ = 0;
  HICON icon_ = nullptr;
  int iconState_ = -1;
  int promoteTries_ = 0;  // ticks left to look for our NotifyIconSettings entry

  Config cfg_;
  std::atomic<bool> soundOn_{true};  // read from libobs threads
  FILETIME cfgMtime_{};
  ObsEngine engine_;
  ClipScheduler scheduler_;
  TriggerServer server_;
  std::string serverError_;
  std::string lastToastedClip_;

  // Hotkeys: index 0 = save clip, 1 = start/stop, 2 = screenshot, 3 = switch source.
  static constexpr int kHotkeys = 4;
  bool hkOk_[kHotkeys] = {};
  std::string hkWarned_[kHotkeys];    // last key string we toasted about
  HHOOK llHook_ = nullptr;
  bool llDown_[kHotkeys] = {};
  bool allHotkeysOk() const { return hkOk_[0] && hkOk_[1] && hkOk_[2] && hkOk_[3]; }
  int ticks_ = 0;
  std::atomic<long long> lastManualMs_{0};
};

// Settings dialog (settings_dialog.cpp). Opens or focuses the single instance.
void showSettingsDialog(App& app);

// Preview window (preview.cpp). Opens or focuses the single instance.
void showPreviewWindow(App& app);
void closePreviewWindow();

// Notification popup (popup.cpp). Replaces Windows notifications, which are
// often off or hidden while a game runs. A non-empty copyPath makes a click
// copy that file to the clipboard.
void showPopup(HINSTANCE inst, const std::string& title, const std::string& text, bool error,
               const std::string& copyPath = {});
void destroyPopup();
bool copyFileToClipboard(HWND owner, std::wstring path);
