#include "trigger_server.h"
#include "log.h"

#include <httplib.h>
#include <obs-data.h>

#include <cctype>

namespace {

// FiveM NUI pages run in CEF with origin https://cfx-nui-<resource> (older
// builds used nui://<resource>). Requests without an Origin header come from
// local tools (curl, scripts) and are allowed. Any other web origin is
// refused, so a random website open in a browser cannot trigger clips.
bool originAllowed(const std::string& o) {
  if (o.empty()) return true;
  return o.rfind("https://cfx-nui-", 0) == 0 || o.rfind("http://cfx-nui-", 0) == 0 ||
         o.rfind("nui://", 0) == 0;
}

// Blocks DNS rebinding: the Host header must name the loopback address.
bool hostAllowed(const std::string& h, int port) {
  std::string p = ":" + std::to_string(port);
  return h == "127.0.0.1" + p || h == "localhost" + p || h == "127.0.0.1" || h == "localhost";
}

void cors(const httplib::Request& req, httplib::Response& res) {
  std::string origin = req.get_header_value("Origin");
  if (!origin.empty()) {
    res.set_header("Access-Control-Allow-Origin", origin);
    res.set_header("Vary", "Origin");
  }
  res.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  res.set_header("Access-Control-Allow-Headers", "Content-Type");
  // Chromium Private Network Access preflight (public origin -> loopback).
  res.set_header("Access-Control-Allow-Private-Network", "true");
  res.set_header("Access-Control-Max-Age", "600");
}

} // namespace

std::string sanitizeReason(const std::string& in) {
  std::string out;
  for (char c : in) {
    char l = (char)std::tolower((unsigned char)c);
    if (std::isalnum((unsigned char)l) || l == '_' || l == '-') out += l;
    if (out.size() >= 32) break;
  }
  return out.empty() ? "manual" : out;
}

TriggerServer::TriggerServer() = default;
TriggerServer::~TriggerServer() { stop(); }

bool TriggerServer::start(int port, ClipHandler onClip, StatusHandler onStatus,
                          ShotHandler onShot, std::string& err) {
  stop();
  svr_ = std::make_unique<httplib::Server>();
  port_ = port;
  auto* svr = svr_.get();

  svr->set_payload_max_length(4096);
  svr->set_read_timeout(2, 0);
  svr->set_keep_alive_max_count(4);
  // Small pool: requests are tiny and rare.
  svr->new_task_queue = [] { return new httplib::ThreadPool(2); };

  svr->set_pre_routing_handler([port](const httplib::Request& req, httplib::Response& res) {
    if (!hostAllowed(req.get_header_value("Host"), port) ||
        !originAllowed(req.get_header_value("Origin"))) {
      res.status = 403;
      res.set_content("{\"ok\":false,\"error\":\"forbidden\"}", "application/json");
      return httplib::Server::HandlerResponse::Handled;
    }
    cors(req, res);
    return httplib::Server::HandlerResponse::Unhandled;
  });

  svr->Options(R"(/.*)", [](const httplib::Request&, httplib::Response& res) { res.status = 204; });

  svr->Post("/clip", [onClip](const httplib::Request& req, httplib::Response& res) {
    std::string reason = "manual";
    if (!req.body.empty()) {
      if (obs_data_t* d = obs_data_create_from_json(req.body.c_str())) {
        if (obs_data_has_user_value(d, "reason")) reason = obs_data_get_string(d, "reason");
        obs_data_release(d);
      }
    }
    reason = sanitizeReason(reason);
    onClip(reason);
    res.set_content("{\"ok\":true,\"queued\":true,\"reason\":\"" + reason + "\"}",
                    "application/json");
  });

  svr->Post("/screenshot", [onShot](const httplib::Request&, httplib::Response& res) {
    onShot();  // runs on the UI thread; the result shows as a notification
    res.set_content("{\"ok\":true,\"queued\":true}", "application/json");
  });

  svr->Get("/status", [onStatus](const httplib::Request&, httplib::Response& res) {
    res.set_content(onStatus(), "application/json");
  });

  // 127.0.0.1 only. Never 0.0.0.0.
  if (!svr->bind_to_port("127.0.0.1", port)) {
    err = "port " + std::to_string(port) + " on 127.0.0.1 is in use";
    svr_.reset();
    return false;
  }
  thread_ = std::thread([svr] { svr->listen_after_bind(); });
  wlog::info("WolfClip: API listening on http://127.0.0.1:%d", port);
  return true;
}

void TriggerServer::stop() {
  if (svr_) {
    svr_->stop();
    if (thread_.joinable()) thread_.join();
    svr_.reset();
  }
}
