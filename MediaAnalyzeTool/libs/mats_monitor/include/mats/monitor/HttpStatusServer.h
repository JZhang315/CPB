#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mats/core/Platform.h"
#include "mats/core/Status.h"

namespace mats {
namespace monitor {

// Minimal HTTP/1.1 server (GET/HEAD, optionally POST with Content-Length body; Connection: close) for status
// pages and JSON endpoints. One accept thread hands connections to a small worker pool (short socket
// timeouts, bounded queue); intended for a handful of monitoring clients, not for public exposure.
class HttpStatusServer {
 public:
  struct Options {
    std::string bindAddress = "0.0.0.0";
    uint16_t port = 8080;  // 0 = ephemeral (tests)
    int recvTimeoutMs = 2000;
    size_t maxRequestBytes = 16384;  // headers + body
    int workerThreads = 4;           // concurrent connections being served
    bool allowPost = false;          // POST requests reach the handler (body in Request::body)
  };
  struct Request {
    std::string method;
    std::string path;   // without query string, URL-decoded
    std::string query;  // raw query string
    std::map<std::string, std::string> params;   // decoded query parameters
    std::map<std::string, std::string> headers;  // lower-case names
    std::string body;                            // POST body (when allowed)
  };
  struct Response {
    int status = 200;
    std::string contentType = "text/plain; charset=utf-8";
    std::string body;
    std::map<std::string, std::string> headers;
  };
  // Return false for "not found" (a 404 is generated).
  using Handler = std::function<bool(const Request&, Response*)>;
  struct Stats {
    int64_t requests = 0;
    int64_t errors = 0;
  };

  HttpStatusServer();
  ~HttpStatusServer();
  HttpStatusServer(const HttpStatusServer&) = delete;
  HttpStatusServer& operator=(const HttpStatusServer&) = delete;

  void setHandler(Handler h);
  Status start(const Options& opt);
  void stop();
  bool running() const { return running_.load(); }
  uint16_t port() const { return port_; }
  Stats stats() const;

  static std::string urlDecode(const std::string& s);
  static std::map<std::string, std::string> parseQuery(const std::string& q);
  static const char* statusText(int code);
  static bool parseRequest(const std::string& raw, Request* out);  // exposed for tests

 private:
  void threadMain();
  void workerMain();
  void serve(SocketHandle client);
  Options opt_;
  Handler handler_;
  SocketHandle listen_ = kInvalidSocket;
  uint16_t port_ = 0;
  std::thread thread_;
  std::vector<std::thread> workers_;
  std::mutex queueMutex_;
  std::condition_variable queueCv_;
  std::deque<SocketHandle> queue_;
  std::atomic<bool> running_{false};
  mutable std::mutex mutex_;
  Stats stats_;
};

}  // namespace monitor
}  // namespace mats
