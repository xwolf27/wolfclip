// WolfClip.exe at the top of the app folder. It only starts bin\64bit\wolfclip.exe,
// which has to stay next to the OBS files (libobs finds data\ and core\ from there).
// Built with the static CRT so it runs without any DLLs.
#include <windows.h>

#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  wchar_t buf[MAX_PATH];
  DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  std::wstring dir(buf, n);
  dir.resize(dir.find_last_of(L"\\/") + 1);
  const std::wstring bin = dir + L"bin\\64bit";
  const std::wstring exe = bin + L"\\wolfclip.exe";
  std::wstring cmd = L"\"" + exe + L"\"";

  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, bin.c_str(), &si, &pi)) {
    MessageBoxW(nullptr,
                (L"Could not start " + exe +
                 L"\n\nKeep the bin, core and data folders next to WolfClip.exe.")
                    .c_str(),
                L"WolfClip", MB_ICONERROR | MB_OK);
    return 1;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return 0;
}
