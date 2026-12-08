#pragma once
// Localhost HTTP API, bound to 127.0.0.1 only.
//   POST /clip    body {"reason":"player_kill"} (JSON, sent as text/plain or application/json)
//   POST /screenshot  saves a full-resolution image of the canvas
//   GET  /status  JSON: recording, encoder, resolution, buffer seconds, ...
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace httplib { class Server; }

class TriggerServer {
public:
  using ClipHandler = std::function<void(const std::string& reason)>;
  using StatusHandler = std::function<std::string()>;  // returns a JSON document
  using ShotHandler = std::function<void()>;

  TriggerServer();
  ~TriggerServer();

  // Binds synchronously so a busy port is reported right away.
  bool start(int port, ClipHandler onClip, StatusHandler onStatus, ShotHandler onShot,
             std::string& err);
  void stop();
  int port() const { return port_; }

private:
  std::unique_ptr<httplib::Server> svr_;
  std::thread thread_;
  int port_ = 0;
};

// Sanitises a client-supplied reason into [a-z0-9_-], max 32 chars.
std::string sanitizeReason(const std::string& in);
