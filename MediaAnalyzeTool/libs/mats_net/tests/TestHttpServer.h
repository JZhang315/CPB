// Minimal in-process HTTP/1.1 server on 127.0.0.1 for mats_net tests (no external network access).
#pragma once
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../src/NetUtil.h"
#include "mats/core/Platform.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace net {
namespace test {


class TestHttpServer {
 public:
  struct Route {
    int status = 200;
    std::string contentType = "application/octet-stream";
    std::string body;
    bool chunked = false;
    bool supportsRange = false;
    std::string location;  // redirect target
    int delayMs = 0;       // delay before answering
    bool noResponse = false;  // accept, wait delayMs, close without answering
    std::function<std::string(int requestIndex)> dynamicBody;  // body per request (1-based)
    std::function<std::string(const std::string& path)> pathBody;  // body per request path (prefix routes)
    std::map<std::string, std::string> extraHeaders;
  };

  ~TestHttpServer() { stop(); }

  bool start() {
    mats::platformNetworkInit();
    listen_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_ == mats::kInvalidSocket) return false;
    detail::setReuseAddr(listen_);
    sockaddr_in a;
    std::memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    if (::bind(listen_, reinterpret_cast<const sockaddr*>(&a), sizeof(a)) != 0) return false;
    if (::listen(listen_, 16) != 0) return false;
    port_ = detail::boundPort(listen_);
    mats::setSocketNonBlocking(listen_, true);
    running_.store(true);
    thread_ = std::thread([this] { acceptLoop(); });
    return port_ > 0;
  }

  void stop() {
    running_.store(false);
    if (thread_.joinable()) thread_.join();
    std::vector<std::thread> workers;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      workers.swap(workers_);
    }
    for (std::thread& t : workers)
      if (t.joinable()) t.join();
    if (listen_ != mats::kInvalidSocket) {
      mats::closeSocket(listen_);
      listen_ = mats::kInvalidSocket;
    }
  }

  int port() const { return port_; }
  std::string baseUrl() const { return "http://127.0.0.1:" + std::to_string(port_); }
  std::string url(const std::string& path) const { return baseUrl() + path; }

  void addRoute(const std::string& path, const Route& r) {
    std::lock_guard<std::mutex> lock(mutex_);
    routes_[path] = r;
  }
  // Route used for every path starting with prefix (exact routes win; longest prefix first).
  void addPrefixRoute(const std::string& prefix, const Route& r) {
    std::lock_guard<std::mutex> lock(mutex_);
    prefixRoutes_[prefix] = r;
  }
  std::vector<std::string> requestedPaths() {
    std::lock_guard<std::mutex> lock(mutex_);
    return paths_;
  }
  int requests(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    return counts_[path];
  }

 private:
  void acceptLoop() {
    while (running_.load()) {
      int r = detail::waitReadable(listen_, 50);
      if (r <= 0) continue;
      sockaddr_storage ss;
      socklen_t len = socklen_t(sizeof(ss));
      mats::SocketHandle c = ::accept(listen_, reinterpret_cast<sockaddr*>(&ss), &len);
      if (c == mats::kInvalidSocket) continue;
      std::lock_guard<std::mutex> lock(mutex_);
      workers_.emplace_back([this, c] { handle(c); });
    }
  }

  void sleepWhileRunning(int ms) {
    int64_t end = mats::nowMonotonicNs() + int64_t(ms) * 1000000;
    while (running_.load() && mats::nowMonotonicNs() < end) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }

  void handle(mats::SocketHandle c) {
    mats::setSocketNonBlocking(c, true);
    std::string req;
    int64_t deadline = mats::nowMonotonicNs() + 3000LL * 1000000;
    while (req.find("\r\n\r\n") == std::string::npos && running_.load() && mats::nowMonotonicNs() < deadline) {
      int w = detail::waitReadable(c, 50);
      if (w < 0) break;
      if (w == 0) continue;
      uint8_t buf[4096];
      int n = detail::recvBytes(c, buf, sizeof(buf));
      if (n > 0) req.append(reinterpret_cast<const char*>(buf), size_t(n));
      else if (n == 0 || n == -1) break;
    }
    if (req.find("\r\n\r\n") == std::string::npos) {
      mats::closeSocket(c);
      return;
    }
    std::vector<std::string> lines = mats::split(req, '\n');
    std::vector<std::string> first = mats::split(mats::trim(lines[0]), ' ');
    std::string method = first.size() > 0 ? first[0] : "GET";
    std::string path = first.size() > 1 ? first[1] : "/";
    size_t q = path.find('?');
    if (q != std::string::npos) path = path.substr(0, q);
    int64_t rangeStart = -1, rangeEnd = -1;
    for (size_t i = 1; i < lines.size(); ++i) {
      std::string l = mats::trim(lines[i]);
      if (mats::startsWith(mats::toLower(l), "range:")) {
        std::string v = mats::trim(l.substr(6));
        if (mats::startsWith(v, "bytes=")) {
          v = v.substr(6);
          size_t dash = v.find('-');
          rangeStart = std::atoll(v.substr(0, dash).c_str());
          if (dash != std::string::npos && dash + 1 < v.size()) rangeEnd = std::atoll(v.substr(dash + 1).c_str());
        }
      }
    }
    Route route;
    bool found = false;
    int idx = 0;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      auto it = routes_.find(path);
      if (it != routes_.end()) {
        route = it->second;
        found = true;
      } else {
        size_t best = 0;
        for (const auto& kv : prefixRoutes_) {
          if (path.compare(0, kv.first.size(), kv.first) == 0 && kv.first.size() >= best) {
            route = kv.second;
            best = kv.first.size();
            found = true;
          }
        }
      }
      idx = ++counts_[path];
      paths_.push_back(path);
    }
    if (!found) {
      route = Route();
      route.status = 404;
      route.contentType = "text/plain";
      route.body = "not found";
    }
    if (route.noResponse) {
      sleepWhileRunning(route.delayMs);
      mats::closeSocket(c);
      return;
    }
    if (route.delayMs > 0) sleepWhileRunning(route.delayMs);
    std::string body = route.pathBody ? route.pathBody(path) : route.dynamicBody ? route.dynamicBody(idx) : route.body;
    int status = route.status;
    std::string headers;
    if (!route.location.empty()) headers += "Location: " + route.location + "\r\n";
    for (const auto& kv : route.extraHeaders) headers += kv.first + ": " + kv.second + "\r\n";
    if (route.supportsRange && rangeStart >= 0 && status == 200) {
      int64_t total = int64_t(body.size());
      int64_t end = (rangeEnd < 0 || rangeEnd >= total) ? total - 1 : rangeEnd;
      if (rangeStart > end) {
        status = 416;
        body.clear();
      } else {
        body = body.substr(size_t(rangeStart), size_t(end - rangeStart + 1));
        status = 206;
        headers += "Content-Range: bytes " + std::to_string(rangeStart) + "-" + std::to_string(end) + "/" +
                   std::to_string(total) + "\r\n";
      }
    }
    if (route.supportsRange) headers += "Accept-Ranges: bytes\r\n";
    const char* reason = status == 200 ? "OK" : status == 206 ? "Partial Content" : status == 302 ? "Found"
                       : status == 404 ? "Not Found" : status == 416 ? "Range Not Satisfiable" : "Status";
    std::string resp = "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\n";
    resp += "Content-Type: " + route.contentType + "\r\n";
    resp += "Server: mats-test\r\n";
    resp += "Connection: close\r\n";
    resp += headers;
    if (route.chunked) {
      resp += "Transfer-Encoding: chunked\r\n\r\n";
      if (method != "HEAD") {
        size_t pos = 0;
        while (pos < body.size()) {
          size_t n = body.size() - pos < 1000 ? body.size() - pos : 1000;
          resp += mats::strf("%llx\r\n", static_cast<unsigned long long>(n));
          resp.append(body, pos, n);
          resp += "\r\n";
          pos += n;
        }
        resp += "0\r\nX-Trailer: done\r\n\r\n";
      }
    } else {
      resp += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
      if (method != "HEAD") resp += body;
    }
    detail::sendAll(c, reinterpret_cast<const uint8_t*>(resp.data()), resp.size(), 3000);
    mats::closeSocket(c);
  }

  mats::SocketHandle listen_ = mats::kInvalidSocket;
  int port_ = 0;
  std::atomic<bool> running_{false};
  std::thread thread_;
  std::mutex mutex_;
  std::vector<std::thread> workers_;
  std::map<std::string, Route> routes_;
  std::map<std::string, Route> prefixRoutes_;
  std::map<std::string, int> counts_;
  std::vector<std::string> paths_;
};

}  // namespace test
}  // namespace net
}  // namespace mats
