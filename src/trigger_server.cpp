#include "trigger_server.h"
#include <httplib.h>

void TriggerServer::start(const char* host, int port, Handler h) {
  auto* svr = new httplib::Server();
  server_ = svr;

  // FiveM NUI runs in CEF on a nui:// origin, so allow CORS.
  svr->set_default_headers({{"Access-Control-Allow-Origin", "*"},
                            {"Access-Control-Allow-Headers", "Content-Type"}});
  svr->Options("/clip", [](const httplib::Request&, httplib::Response& res) { res.status = 204; });

  svr->Post("/clip", [h](const httplib::Request& req, httplib::Response& res) {
    std::string reason = "manual";
    auto p = req.body.find("\"reason\"");
    if (p != std::string::npos) {               // minimal parse; swap for a JSON lib later
      auto a = req.body.find('"', req.body.find(':', p) + 1);
      auto b = req.body.find('"', a + 1);
      if (a != std::string::npos && b != std::string::npos) reason = req.body.substr(a + 1, b - a - 1);
    }
    h(reason);
    res.set_content("{\"ok\":true}", "application/json");
  });

  std::string hostStr = host;
  thread_ = std::thread([svr, hostStr, port] { svr->listen(hostStr, port); });
}

void TriggerServer::stop() {
  if (auto* svr = static_cast<httplib::Server*>(server_)) {
    svr->stop();
    if (thread_.joinable()) thread_.join();
    delete svr;
    server_ = nullptr;
  }
}
