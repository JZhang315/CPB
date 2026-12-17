// Minimal HTTP/1.1 client (GET/HEAD, redirects, chunked transfer, ranges, keep-alive, timeouts) with
// optional HTTPS through OpenSSL (SNI, certificate verification against the system CA store, verify-off
// option). No external headers leak: TLS availability is reported by HttpClient::tlsAvailable().
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "mats/core/Status.h"

namespace mats {
namespace net {

struct HttpRequest {
  std::string url;
  std::string method = "GET";
  std::map<std::string, std::string> headers;  // extra headers (Host/User-Agent/Range are generated)
  int64_t rangeStart = -1;      // >= 0 -> "Range: bytes=start-end" (end -1 = open ended)
  int64_t rangeEnd = -1;
  int connectTimeoutMs = 5000;
  int readTimeoutMs = 10000;    // per recv() wait
  int maxRedirects = 5;
  bool tlsVerify = true;        // verify server certificate (system CA store / SSL_CERT_FILE / SSL_CERT_DIR)
  bool keepAlive = true;        // send "Connection: keep-alive" and allow connection reuse
  std::string userAgent = "MATS/0.1";
  std::string body;             // request body (POST); empty for GET
};

struct HttpResponse {
  int status = 0;
  std::string statusLine;       // "HTTP/1.1 200 OK"
  std::map<std::string, std::string> headers;  // lower-case keys; repeated headers joined with ", "
  std::vector<uint8_t> body;    // whole body (fetch) - empty for streaming
  std::string finalUrl;         // after redirects
  int redirects = 0;

  std::string header(const std::string& lowerName, const std::string& def = "") const;
  int64_t contentLength() const;  // -1 when absent
  std::string contentType() const;  // lower-case media type without parameters ("video/mp2t")
  bool isSuccess() const { return status >= 200 && status < 300; }
};

// Pull-style HTTP stream: open() performs the request (following redirects) and returns once the
// response headers are available; read() then delivers decoded body bytes (chunked transfer decoded).
class HttpStream {
 public:
  HttpStream();
  ~HttpStream();
  HttpStream(const HttpStream&) = delete;
  HttpStream& operator=(const HttpStream&) = delete;

  Status open(const HttpRequest& request, HttpResponse* response);
  // Returns bytes read (> 0), 0 at end of body, -1 on error (see lastError()), -2 on timeout.
  int read(uint8_t* buffer, size_t size, int timeoutMs);
  bool eof() const;
  void close();
  void abort();  // thread-safe: makes pending/future waits fail quickly
  const std::string& lastError() const;
  const HttpResponse& response() const;
  int64_t bodyBytesRead() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

using HttpBodyCallback = std::function<bool(const uint8_t* data, size_t size)>;  // return false to abort

class HttpClient {
 public:
  HttpClient();
  ~HttpClient();
  HttpClient(const HttpClient&) = delete;
  HttpClient& operator=(const HttpClient&) = delete;

  // Whole-body fetch.
  Status fetch(const HttpRequest& request, HttpResponse* response);
  // Convenience GET returning the body as text (non-2xx status -> error Status).
  Status getText(const std::string& url, std::string* text, HttpResponse* response = nullptr);
  // Streaming fetch: headers in *response (body left empty), body pieces to the callback.
  Status fetchStreaming(const HttpRequest& request, HttpResponse* response, const HttpBodyCallback& onBody);
  void abort();  // thread-safe

  // Default request settings applied when a request leaves them at defaults (-1 / empty).
  void setDefaultTimeouts(int connectTimeoutMs, int readTimeoutMs);
  void setDefaultTlsVerify(bool verify);
  void setDefaultUserAgent(const std::string& ua);
  void setDefaultHeaders(const std::map<std::string, std::string>& headers);
  HttpRequest makeRequest(const std::string& url) const;

  static bool tlsAvailable();
  static std::string tlsLibraryVersion();  // "" when not available

 private:
  int connectTimeoutMs_ = 5000;
  int readTimeoutMs_ = 10000;
  bool tlsVerify_ = true;
  std::string userAgent_ = "MATS/0.1";
  std::map<std::string, std::string> headers_;
  std::shared_ptr<std::atomic<bool>> abort_;
  std::shared_ptr<HttpStream> active_;
  mutable std::mutex mutex_;
};

// Content hint from MIME type / URL extension ("video/mp2t" -> TS, "video/mp4|application/mp4|.m4s|.cmfv" -> FMP4).
int contentHintFromMime(const std::string& contentType, const std::string& url);

}  // namespace net
}  // namespace mats
