#pragma once
#include <cstdint>

namespace cfg {

// Video. Pick one preset. Run the game at the same resolution so there is
// no scaling pass (cheapest and sharpest).
struct Res { uint32_t w, h; };
inline constexpr Res kRes1440p{2560, 1440};
inline constexpr Res kRes1080p{1920, 1080};
inline constexpr Res kRes = kRes1440p;      // switch to kRes1080p if needed

// Clip output size. Same as kRes = no scaling. Set to 1080p while the game
// runs at 1440p to get smaller files (GPU does the bicubic downscale).
inline constexpr Res kOut = kRes;

inline constexpr uint32_t kFps = 60;        // 120 works, doubles buffer RAM

// Encoder: "av1_texture_amf", "h265_texture_amf" or "h264_texture_amf".
// Texture variants take the GPU frame directly (no CPU copy).
inline constexpr const char* kVideoEncoder = "av1_texture_amf";
inline constexpr const char* kRateControl  = "CQP";   // or "VBR"/"CBR"
inline constexpr int         kCqp          = 20;      // lower = better, 18 to 23 sensible
inline constexpr int         kBitrateKbps  = 40000;   // used when not CQP (1440p60 AV1; 25000 for 1080p)
inline constexpr int         kKeyintSec    = 1;       // short GOP = tighter clip start

// Replay buffer.
inline constexpr int kBufferSeconds = 60;
inline constexpr int kBufferMaxMB   = 2048;
inline constexpr const char* kClipDir = "C:/Clips/FiveM";

// Event clips: keep recording this long after a trigger before saving.
inline constexpr int kPostRollMs = 4000;

// Trigger API.
inline constexpr const char* kHost = "127.0.0.1";
inline constexpr int         kPort = 47800;

// Capture target. FiveM's game process name includes the build number,
// e.g. FiveM_b3258_GTAProcess.exe, so we use "any fullscreen" by default.
inline constexpr const char* kCaptureMode = "any_fullscreen";

} // namespace cfg
