#include "log.h"
#include "config.h"

#include <obs.h>
#include <util/base.h>

#include <windows.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <vector>

namespace wlog {
namespace {
std::mutex g_mu;
FILE* g_file = nullptr;
std::string g_path;
std::function<void(int, const std::string&)> g_watcher;

const char* levelName(int lvl) {
  switch (lvl) {
    case LOG_ERROR: return "error";
    case LOG_WARNING: return "warn";
    case LOG_INFO: return "info";
    default: return "debug";
  }
}

void write(int lvl, const char* msg) {
  SYSTEMTIME t;
  GetLocalTime(&t);
  std::function<void(int, const std::string&)> watcher;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_file) {
      std::fprintf(g_file, "%02d:%02d:%02d.%03d [%s] %s\n", t.wHour, t.wMinute, t.wSecond,
                   t.wMilliseconds, levelName(lvl), msg);
      std::fflush(g_file);
    }
#ifndef NDEBUG
    OutputDebugStringA(msg);
    OutputDebugStringA("\n");
#endif
    if (lvl <= LOG_WARNING) watcher = g_watcher;
  }
  if (watcher) watcher(lvl, msg);
}

void obsHandler(int lvl, const char* fmt, va_list args, void*) {
  if (lvl > LOG_INFO) return;  // skip LOG_DEBUG to keep the file small
  char buf[4096];
  va_list copy;
  va_copy(copy, args);
  std::vsnprintf(buf, sizeof(buf), fmt, copy);
  va_end(copy);
  write(lvl, buf);
}

void vlog(int lvl, const char* fmt, va_list args) {
  char buf[4096];
  std::vsnprintf(buf, sizeof(buf), fmt, args);
  write(lvl, buf);
}

void pruneOld(const std::string& dir, int keep) {
  namespace fs = std::filesystem;
  std::vector<fs::path> files;
  std::error_code ec;
  for (auto& e : fs::directory_iterator(widen(dir), ec))
    if (e.is_regular_file() && e.path().extension() == L".txt") files.push_back(e.path());
  std::sort(files.begin(), files.end());  // names are timestamps, so lexical = chronological
  while ((int)files.size() > keep) {
    fs::remove(files.front(), ec);
    files.erase(files.begin());
  }
}
} // namespace

void init(const std::string& dir, int keepFiles) {
  pruneOld(dir, keepFiles - 1);
  SYSTEMTIME t;
  GetLocalTime(&t);
  char name[64];
  std::snprintf(name, sizeof(name), "/%04d-%02d-%02d %02d-%02d-%02d.txt", t.wYear, t.wMonth,
                t.wDay, t.wHour, t.wMinute, t.wSecond);
  g_path = dir + name;
  g_file = _wfopen(widen(g_path).c_str(), L"w");
  base_set_log_handler(obsHandler, nullptr);
}

void shutdown() {
  base_set_log_handler(nullptr, nullptr);
  std::lock_guard<std::mutex> lk(g_mu);
  if (g_file) std::fclose(g_file);
  g_file = nullptr;
}

std::string currentFile() { return g_path; }

void setWatcher(std::function<void(int, const std::string&)> fn) {
  std::lock_guard<std::mutex> lk(g_mu);
  g_watcher = std::move(fn);
}

void info(const char* fmt, ...) { va_list a; va_start(a, fmt); vlog(LOG_INFO, fmt, a); va_end(a); }
void warn(const char* fmt, ...) { va_list a; va_start(a, fmt); vlog(LOG_WARNING, fmt, a); va_end(a); }
void error(const char* fmt, ...) { va_list a; va_start(a, fmt); vlog(LOG_ERROR, fmt, a); va_end(a); }

} // namespace wlog
