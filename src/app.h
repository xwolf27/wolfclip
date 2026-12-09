#pragma once
// Tray application: owns the engine, the trigger API, the clip scheduler,
// global hotkeys, config hot reload and the settings dialog.
#include "clip_scheduler.h"
#include "config.h"
#include "obs_engine.h"
#include "trigger_server.h"

#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <string>

// What the tray popover and the Settings status pill show.
struct TrayState {
  std::wstring status;      // "Waiting for game · Auto (FiveM)"
  std::wstring shortState;  // "Ready · FiveM"
  COLORREF dot = 0;
  std::wstring clipBadge, shotKey, toggleKey;  // "30s · F12", "F11", "Ctrl+F10"
  std::wstring source;      // "Auto (FiveM)"
  bool canSave = false, canCopy = false, armed = false;
};

// Actions of the tray popover.
enum TrayCommand : UINT {
  ID_SAVE = 100, ID_SHOT, ID_PREVIEW, ID_CYCLE_SOURCE, ID_TOGGLE, ID_OPEN_CLIPS, ID_SETTINGS, ID_EXIT,
  ID_COPY_LAST
};

class App {
public:
  int run(HINSTANCE inst);

  // Used by the settings dialog.
  const Config& config() const { return cfg_; }
  void saveAndApply(const Config& next);
  HWND hwnd() const { return hwnd_; }
  HINSTANCE instance() const { return inst_; }
  TrayState trayState();
  void trayCommand(UINT cmd);
  EngineStatus engineStatus() { return engine_.status(); }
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
  void toast(const std::string& title, const std::string& text, bool error = false,
             const std::string& copyPath = {});
  void copyLastClip();
  void postToast(const std::string& title, const std::string& text, bool error = false);

  void openClipsFolder(bool selectLast);
  std::string statusJson();

  HINSTANCE inst_ = nullptr;
  HWND hwnd_ = nullptr;
  UINT taskbarCreatedMsg_ = 0;
  // Order matches the tray icon resource ids (res/resource.h).
  enum TrayIcon { kIconPaused, kIconIdle, kIconReady, kIconError, kIconSaved };
  HICON icon_ = nullptr;
  int iconState_ = -1;
  ULONGLONG savedIconUntil_ = 0;  // show the "clip saved" icon until this tick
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

// Tray popover (popover.cpp). A click on the tray icon opens it, the next
// click closes it.
void toggleTrayPopover(App& app, const NOTIFYICONIDENTIFIER& icon, bool keyboard);
void refreshTrayPopover();
void closeTrayPopover();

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
