#pragma once
// Routes libobs (and our own) log output to %APPDATA%/WolfClip/logs/<timestamp>.txt.
#include <functional>
#include <string>

namespace wlog {

// Installs the libobs log handler. Call before obs_startup.
void init(const std::string& dir, int keepFiles = 10);
void shutdown();
std::string currentFile();

// Called for every libobs line at LOG_INFO or worse. The engine uses this to
// spot failures libobs only reports through the log (AMF or NVENC silently
// rerouting to a CPU-copy fallback, replay muxing errors).
void setWatcher(std::function<void(int level, const std::string& msg)> fn);

void info(const char* fmt, ...);
void warn(const char* fmt, ...);
void error(const char* fmt, ...);

} // namespace wlog
