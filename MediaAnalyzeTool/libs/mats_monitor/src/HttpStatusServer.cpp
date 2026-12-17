#include "mats/monitor/HttpStatusServer.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace monitor {

HttpStatusServer::HttpStatusServer() { platformNetworkInit(); }

HttpStatusServer::~HttpStatusServer() { stop(); }

void HttpStatusServer::setHandler(Handler h) {
  std::lock_guard<std::mutex> lock(mutex_);
  handler_ = std::move(h);
}

HttpStatusServer::Stats HttpStatusServer::stats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return stats_;
}

const char* HttpStatusServer::statusText(int code) {
  switch (code) {
    case 200: return "OK";
    case 204: return "No Content";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    default: return "Unknown";
  }
}

std::string HttpStatusServer::urlDecode(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '+') o += ' ';
    else if (s[i] == '%' && i + 2 < s.size()) {
      auto hex = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
      };
      const int h = hex(s[i + 1]), l = hex(s[i + 2]);
      if (h >= 0 && l >= 0) {
        o += char(h * 16 + l);
        i += 2;
      } else o += s[i];
    } else o += s[i];
  }
  return o;
}

std::map<std::string, std::string> HttpStatusServer::parseQuery(const std::string& q) {
  std::map<std::string, std::string> m;
  for (const auto& part : split(q, '&')) {
    const size_t eq = part.find('=');
    if (eq == std::string::npos) m[urlDecode(part)] = "";
    else m[urlDecode(part.substr(0, eq))] = urlDecode(part.substr(eq + 1));
  }
  return m;
}

bool HttpStatusServer::parseRequest(const std::string& raw, Request* out) {
  const size_t eol = raw.find("\r\n");
  if (eol == std::string::npos) return false;
  const std::vector<std::string> parts = split(raw.substr(0, eol), ' ');
  if (parts.size() < 2) return false;
  Request r;
  r.method = toUpper(parts[0]);
  std::string target = parts[1];
  const size_t qm = target.find('?');
  if (qm != std::string::npos) {
    r.query = target.substr(qm + 1);
    target = target.substr(0, qm);
  }
  r.path = urlDecode(target);
  r.params = parseQuery(r.query);
  size_t pos = eol + 2;
  while (pos < raw.size()) {
    const size_t e = raw.find("\r\n", pos);
    if (e == std::string::npos || e == pos) break;
    const std::string line = raw.substr(pos, e - pos);
    const size_t colon = line.find(':');
    if (colon != std::string::npos) r.headers[toLower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    pos = e + 2;
  }
  *out = std::move(r);
  return true;
}

Status HttpStatusServer::start(const Options& opt) {
  if (running_.load()) return Status::Error("server already running");
  opt_ = opt;
  SocketHandle s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == kInvalidSocket) return Status::Error("socket: " + socketErrorString());
#if MATS_PLATFORM_WINDOWS
  // On Windows SO_REUSEADDR lets a second socket bind (and steal) a port that is already listening.
  // SO_EXCLUSIVEADDRUSE gives the POSIX behaviour: a port conflict makes bind() fail.
  const BOOL one = TRUE;
  setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&one), sizeof(one));
#else
  const int one = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif
  sockaddr_in addr;
  std::memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(opt.port);
  if (opt.bindAddress.empty() || opt.bindAddress == "0.0.0.0") addr.sin_addr.s_addr = htonl(INADDR_ANY);
  else if (inet_pton(AF_INET, opt.bindAddress.c_str(), &addr.sin_addr) != 1) {
    closeSocket(s);
    return Status::Error("invalid bind address " + opt.bindAddress);
  }
  if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    const std::string err = socketErrorString();
    closeSocket(s);
    return Status::Error("bind " + opt.bindAddress + ":" + std::to_string(opt.port) + ": " + err);
  }
  if (listen(s, 16) != 0) {
    const std::string err = socketErrorString();
    closeSocket(s);
    return Status::Error("listen: " + err);
  }
  sockaddr_in bound;
  std::memset(&bound, 0, sizeof(bound));
  socklen_t blen = sizeof(bound);
  port_ = (getsockname(s, reinterpret_cast<sockaddr*>(&bound), &blen) == 0) ? ntohs(bound.sin_port) : opt.port;
  listen_ = s;
  running_.store(true);
  const int nWorkers = std::max(1, std::min(opt_.workerThreads, 64));
  for (int i = 0; i < nWorkers; ++i) workers_.emplace_back([this] { workerMain(); });
  thread_ = std::thread([this] { threadMain(); });
  return Status::Ok();
}

void HttpStatusServer::stop() {
  running_.store(false);
  if (thread_.joinable()) thread_.join();
  {
    std::lock_guard<std::mutex> lock(queueMutex_);
    queueCv_.notify_all();
  }
  for (auto& w : workers_)
    if (w.joinable()) w.join();
  workers_.clear();
  for (SocketHandle c : queue_) closeSocket(c);
  queue_.clear();
  if (listen_ != kInvalidSocket) {
    closeSocket(listen_);
    listen_ = kInvalidSocket;
  }
}

void HttpStatusServer::workerMain() {
  for (;;) {
    SocketHandle c = kInvalidSocket;
    {
      std::unique_lock<std::mutex> lock(queueMutex_);
      queueCv_.wait(lock, [this] { return !queue_.empty() || !running_.load(); });
      if (queue_.empty()) return;  // stopping
      c = queue_.front();
      queue_.pop_front();
    }
    serve(c);
    closeSocket(c);
  }
}

void HttpStatusServer::threadMain() {
  while (running_.load()) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(listen_, &rfds);
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 200000;
    const int r = select(int(listen_ + 1), &rfds, nullptr, nullptr, &tv);
    if (r <= 0) continue;
    sockaddr_storage from;
    socklen_t fromLen = sizeof(from);
    SocketHandle c = accept(listen_, reinterpret_cast<sockaddr*>(&from), &fromLen);
    if (c == kInvalidSocket) continue;
    std::lock_guard<std::mutex> lock(queueMutex_);
    if (queue_.size() >= 64) {  // overloaded: refuse instead of queueing without bound
      closeSocket(c);
      continue;
    }
    queue_.push_back(c);
    queueCv_.notify_one();
  }
}

void HttpStatusServer::serve(SocketHandle c) {
  // receive timeout
#if MATS_PLATFORM_WINDOWS
  DWORD tmo = DWORD(opt_.recvTimeoutMs);
  setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof(tmo));
  setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tmo), sizeof(tmo));
#else
  struct timeval tv;
  tv.tv_sec = opt_.recvTimeoutMs / 1000;
  tv.tv_usec = (opt_.recvTimeoutMs % 1000) * 1000;
  setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
  std::string raw;
  char buf[4096];
  bool tooLarge = false;
  auto receiveMore = [&]() {
#if MATS_PLATFORM_WINDOWS
    const int n = recv(c, buf, int(sizeof(buf)), 0);
#else
    const ssize_t n = recv(c, buf, sizeof(buf), 0);
#endif
    if (n <= 0) return false;
    raw.append(buf, size_t(n));
    if (raw.size() > opt_.maxRequestBytes) {
      tooLarge = true;
      return false;
    }
    return running_.load();
  };
  while (raw.find("\r\n\r\n") == std::string::npos)
    if (!receiveMore()) break;
  if (!running_.load()) return;
  Response resp;
  Request req;
  bool head = false;
  const bool parsed = !tooLarge && parseRequest(raw, &req);
  if (parsed && req.method == "POST" && opt_.allowPost) {
    // read the body announced by Content-Length
    const size_t hdrEnd = raw.find("\r\n\r\n");
    auto it = req.headers.find("content-length");
    const long long want = it == req.headers.end() ? 0 : std::atoll(it->second.c_str());
    if (want < 0 || hdrEnd == std::string::npos || size_t(want) > opt_.maxRequestBytes) {
      tooLarge = true;
    } else {
      while (!tooLarge && raw.size() - (hdrEnd + 4) < size_t(want))
        if (!receiveMore()) break;
      if (!tooLarge) req.body = raw.substr(hdrEnd + 4, size_t(want));
    }
  }
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ++stats_.requests;
  }
  if (tooLarge) {
    resp.status = 413;
    resp.body = "request too large";
  } else if (!parsed) {
    resp.status = 400;
    resp.body = "bad request";
    std::lock_guard<std::mutex> lock(mutex_);
    ++stats_.errors;
  } else if (req.method != "GET" && req.method != "HEAD" && !(req.method == "POST" && opt_.allowPost)) {
    resp.status = 405;
    resp.body = "method not allowed";
  } else {
    head = req.method == "HEAD";
    Handler h;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      h = handler_;
    }
    bool handled = false;
    if (h) {
      try {
        handled = h(req, &resp);
      } catch (...) {
        resp = Response();
        resp.status = 500;
        resp.body = "internal error";
        handled = true;
      }
    }
    if (!handled) {
      resp = Response();
      resp.status = 404;
      resp.body = "not found: " + req.path;
    }
  }
  std::string out = strf("HTTP/1.1 %d %s\r\n", resp.status, statusText(resp.status));
  out += "Content-Type: " + resp.contentType + "\r\n";
  out += "Content-Length: " + std::to_string(resp.body.size()) + "\r\n";
  out += "Cache-Control: no-store\r\n";
  out += "Access-Control-Allow-Origin: *\r\n";
  out += "Connection: close\r\n";
  for (const auto& kv : resp.headers) out += kv.first + ": " + kv.second + "\r\n";
  out += "\r\n";
  if (!head) out += resp.body;
  size_t sent = 0;
  while (sent < out.size()) {
#if MATS_PLATFORM_WINDOWS
    const int n = send(c, out.data() + sent, int(out.size() - sent), 0);
#else
#  ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;  // client may have gone away: no SIGPIPE
#  else
    const int flags = 0;
#  endif
    const ssize_t n = send(c, out.data() + sent, out.size() - sent, flags);
#endif
    if (n <= 0) break;
    sent += size_t(n);
  }
}

}  // namespace monitor
}  // namespace mats
