#pragma once
#include <functional>
#include <string>
#include <thread>

// Tiny localhost HTTP server: POST /clip {"reason":"kill"} -> callback.
class TriggerServer {
public:
  using Handler = std::function<void(const std::string& reason)>;
  void start(const char* host, int port, Handler h);
  void stop();
private:
  std::thread thread_;
  void* server_ = nullptr;   // httplib::Server*, kept opaque to avoid header bleed
};
