#include "app.h"

#include <objbase.h>
#include <windows.h>

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
  // One instance only: two copies would fight over the hotkeys and the port.
  HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\WolfClipSingleInstance");
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    // Already running: launching it again opens the preview window there.
    if (HWND other = FindWindowW(L"WolfClipTray", nullptr)) {
      DWORD pid = 0;
      GetWindowThreadProcessId(other, &pid);
      AllowSetForegroundWindow(pid);
      PostMessageW(other, WM_APP + 6, 0, 0);
    } else {
      MessageBoxW(nullptr, L"WolfClip is already running (see the tray).", L"WolfClip",
                  MB_ICONINFORMATION | MB_OK);
    }
    return 0;
  }

  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

  // libobs resolves data/libobs and the core plugins relative to the exe
  // (bin/64bit), so make that the working directory too.
  wchar_t exe[MAX_PATH];
  DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (n && n < MAX_PATH) {
    if (wchar_t* slash = wcsrchr(exe, L'\\')) *slash = 0;
    SetCurrentDirectoryW(exe);
  }

  App app;
  int rc = app.run(inst);

  CoUninitialize();
  if (mutex) {
    ReleaseMutex(mutex);
    CloseHandle(mutex);
  }
  return rc;
}
