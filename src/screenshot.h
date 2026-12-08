#pragma once
// One-shot screenshot of the composed canvas at full canvas resolution.
//
// Follows the OBS frontend (frontend/utility/ScreenshotObj.cpp): on three
// consecutive graphics ticks it renders the main texture into a texrender,
// stages it, then maps it. That is a single GPU to RAM copy per screenshot;
// the recording pipeline is untouched and stays on the GPU. Encoding (PNG or
// JPEG through Windows Imaging Component) runs on a worker thread, into a
// temporary name that is renamed only when the file is complete.
#include <atomic>
#include <functional>
#include <string>

namespace screenshot {

struct Request {
  std::string dir;        // target folder (created if missing)
  std::string fileStem;   // name without extension, already unique
  std::string format;     // "png" | "jpg"
  std::function<void(const std::string& path)> done;
  std::function<void(const std::string& why)> failed;
};

// Returns false (and sets err) if one is already in progress or the canvas is empty.
bool take(Request req, std::string& err);

// Waits up to timeoutMs for an in-flight screenshot to finish (call before obs_shutdown).
void drain(int timeoutMs);

} // namespace screenshot
