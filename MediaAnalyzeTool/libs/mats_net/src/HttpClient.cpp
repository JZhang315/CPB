#include "mats/net/HttpClient.h"

#include <cstdlib>
#include <cstring>
#include <vector>

#include "NetUtil.h"
#include "mats/core/Platform.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/net/InputSource.h"
#include "mats/net/Url.h"

#if defined(MATS_NET_HAVE_OPENSSL)
#  if MATS_PLATFORM_WINDOWS
#    include <wincrypt.h>  // must precede the OpenSSL headers (they #undef the clashing macros)
#  endif
#  include <openssl/err.h>
#  include <openssl/ssl.h>
#  include <openssl/x509.h>
#  include <openssl/x509v3.h>
#endif

namespace mats {
namespace net {

namespace {

constexpr int kSliceMs = 200;              // maximum single wait so abort() reacts quickly
constexpr size_t kIoBuffer = 16 * 1024;
constexpr size_t kMaxHeaderBytes = 256 * 1024;

int64_t nowMs() { return nowMonotonicNs() / 1000000; }

int sliceFor(int64_t deadlineMs) {
  int64_t rem = deadlineMs - nowMs();
  if (rem <= 0) return 0;
  return int(rem < kSliceMs ? rem : kSliceMs);
}

int remainingMs(int64_t deadlineMs) {
  int64_t rem = deadlineMs - nowMs();
  return rem <= 0 ? 0 : int(rem > 0x7fffffff ? 0x7fffffff : rem);
}

// ---------------------------------------------------------------- transports

class Transport {
 public:
  virtual ~Transport() {}
  virtual Status connect(const std::string& host, int port, int timeoutMs, std::atomic<bool>* abort) = 0;
  // > 0 bytes, 0 closed by peer, -1 error (lastError()), -2 timeout
  virtual int recv(uint8_t* buffer, size_t size, int timeoutMs, std::atomic<bool>* abort) = 0;
  virtual Status send(const uint8_t* data, size_t size, int timeoutMs, std::atomic<bool>* abort) = 0;
  virtual void close() = 0;
  const std::string& lastError() const { return error_; }

 protected:
  std::string error_;
};

class TcpTransport : public Transport {
 public:
  ~TcpTransport() override { TcpTransport::close(); }

  Status connect(const std::string& host, int port, int timeoutMs, std::atomic<bool>* abort) override {
    platformNetworkInit();
    detail::SockAddr addr;
    std::string err;
    if (!detail::resolveAddress(host, port, AF_UNSPEC, false, &addr, &err)) return Status::Error(err);
    sock_ = ::socket(addr.family(), SOCK_STREAM, IPPROTO_TCP);
    if (sock_ == kInvalidSocket) return Status::Error("socket() failed: " + detail::errorString(detail::lastError()));
    setSocketNonBlocking(sock_, true);
    detail::setOptInt(sock_, IPPROTO_TCP, TCP_NODELAY, 1);
    int rc = ::connect(sock_, addr.sa(), socklen_t(addr.length));
    if (rc != 0) {
      int e = detail::lastError();
#if MATS_PLATFORM_WINDOWS
      bool inProgress = e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
#else
      bool inProgress = e == EINPROGRESS || e == EWOULDBLOCK || e == EINTR;
#endif
      if (!inProgress) {
        close();
        return Status::Error("connect to " + addr.toString() + " failed: " + detail::errorString(e));
      }
      int64_t deadline = nowMs() + timeoutMs;
      while (true) {
        if (abort && abort->load()) {
          close();
          return Status::Error("aborted");
        }
        int slice = sliceFor(deadline);
        if (slice <= 0) {
          close();
          return Status::Error("connect to " + addr.toString() + " timed out");
        }
        int w = detail::waitWritable(sock_, slice);
        if (w < 0) {
          close();
          return Status::Error("connect wait failed: " + detail::errorString(detail::lastError()));
        }
        if (w > 0) break;
      }
      int soErr = 0;
      if (!detail::getOptInt(sock_, SOL_SOCKET, SO_ERROR, &soErr)) {
        close();
        return Status::Error("getsockopt(SO_ERROR) failed");
      }
      if (soErr != 0) {
        close();
        return Status::Error("connect to " + addr.toString() + " failed: " + detail::errorString(soErr));
      }
    }
    return Status::Ok();
  }

  int recv(uint8_t* buffer, size_t size, int timeoutMs, std::atomic<bool>* abort) override {
    if (sock_ == kInvalidSocket) {
      error_ = "not connected";
      return -1;
    }
    int64_t deadline = nowMs() + timeoutMs;
    while (true) {
      int n = detail::recvBytes(sock_, buffer, size);
      if (n >= 0) return n;
      if (n == -1) {
        error_ = "recv failed: " + detail::errorString(detail::lastError());
        return -1;
      }
      if (abort && abort->load()) {
        error_ = "aborted";
        return -1;
      }
      int slice = sliceFor(deadline);
      if (slice <= 0) return -2;
      int w = detail::waitReadable(sock_, slice);
      if (w < 0) {
        error_ = "wait failed: " + detail::errorString(detail::lastError());
        return -1;
      }
    }
  }

  Status send(const uint8_t* data, size_t size, int timeoutMs, std::atomic<bool>* abort) override {
    if (sock_ == kInvalidSocket) return Status::Error("not connected");
    int64_t deadline = nowMs() + timeoutMs;
    size_t sent = 0;
    while (sent < size) {
      int n = detail::sendBytes(sock_, data + sent, size - sent);
      if (n > 0) {
        sent += size_t(n);
        continue;
      }
      if (n == -1) return Status::Error("send failed: " + detail::errorString(detail::lastError()));
      if (abort && abort->load()) return Status::Error("aborted");
      int slice = sliceFor(deadline);
      if (slice <= 0) return Status::Error("send timed out");
      int w = detail::waitWritable(sock_, slice);
      if (w < 0) return Status::Error("send wait failed: " + detail::errorString(detail::lastError()));
    }
    return Status::Ok();
  }

  void close() override {
    if (sock_ != kInvalidSocket) {
      closeSocket(sock_);
      sock_ = kInvalidSocket;
    }
  }

 protected:
  SocketHandle sock_ = kInvalidSocket;
};

#if defined(MATS_NET_HAVE_OPENSSL)

std::string opensslErrorText() {
  std::string out;
  unsigned long e;
  while ((e = ERR_get_error()) != 0) {
    char buf[256];
    ERR_error_string_n(e, buf, sizeof(buf));
    if (!out.empty()) out += "; ";
    out += buf;
  }
  return out.empty() ? "unknown TLS error" : out;
}

#  if MATS_PLATFORM_WINDOWS
void loadWindowsRootStore(SSL_CTX* ctx) {
  HCERTSTORE store = CertOpenSystemStoreW(0, L"ROOT");
  if (!store) return;
  X509_STORE* xs = SSL_CTX_get_cert_store(ctx);
  PCCERT_CONTEXT cert = nullptr;
  while ((cert = CertEnumCertificatesInStore(store, cert)) != nullptr) {
    const unsigned char* p = cert->pbCertEncoded;
    X509* x = d2i_X509(nullptr, &p, long(cert->cbCertEncoded));
    if (x) {
      X509_STORE_add_cert(xs, x);
      X509_free(x);
    }
  }
  CertCloseStore(store, 0);
  ERR_clear_error();  // duplicate-certificate errors are harmless
}
#  endif

class TlsTransport : public TcpTransport {
 public:
  explicit TlsTransport(bool verify) : verify_(verify) {}
  ~TlsTransport() override { TlsTransport::close(); }

  Status connect(const std::string& host, int port, int timeoutMs, std::atomic<bool>* abort) override {
    int64_t deadline = nowMs() + timeoutMs;
    Status s = TcpTransport::connect(host, port, timeoutMs, abort);
    if (!s.ok()) return s;
    ctx_ = SSL_CTX_new(TLS_client_method());
    if (!ctx_) {
      close();
      return Status::Error("SSL_CTX_new failed: " + opensslErrorText());
    }
    SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION);
    long opts = SSL_OP_NO_COMPRESSION;
#  if defined(SSL_OP_IGNORE_UNEXPECTED_EOF)
    opts |= SSL_OP_IGNORE_UNEXPECTED_EOF;
#  endif
    SSL_CTX_set_options(ctx_, static_cast<uint64_t>(opts));
    SSL_CTX_set_mode(ctx_, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    if (verify_) {
      SSL_CTX_set_verify(ctx_, SSL_VERIFY_PEER, nullptr);
      SSL_CTX_set_default_verify_paths(ctx_);  // system CA directory/file, SSL_CERT_FILE / SSL_CERT_DIR
#  if MATS_PLATFORM_WINDOWS
      loadWindowsRootStore(ctx_);
#  endif
    } else {
      SSL_CTX_set_verify(ctx_, SSL_VERIFY_NONE, nullptr);
    }
    ssl_ = SSL_new(ctx_);
    if (!ssl_) {
      close();
      return Status::Error("SSL_new failed: " + opensslErrorText());
    }
    SSL_set_fd(ssl_, static_cast<int>(sock_));
    bool ipLiteral = isIpv4Literal(host) || isIpv6Literal(host);
    if (!ipLiteral) SSL_set_tlsext_host_name(ssl_, host.c_str());  // SNI
    if (verify_) {
      if (ipLiteral) X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl_), host.c_str());
      else SSL_set1_host(ssl_, host.c_str());
    }
    SSL_set_connect_state(ssl_);
    while (true) {
      ERR_clear_error();
      int rc = SSL_connect(ssl_);
      if (rc == 1) break;
      int e = SSL_get_error(ssl_, rc);
      if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
        if (abort && abort->load()) {
          close();
          return Status::Error("aborted");
        }
        int slice = sliceFor(deadline);
        if (slice <= 0) {
          close();
          return Status::Error("TLS handshake with " + host + " timed out");
        }
        int w = e == SSL_ERROR_WANT_READ ? detail::waitReadable(sock_, slice) : detail::waitWritable(sock_, slice);
        if (w < 0) {
          close();
          return Status::Error("TLS handshake wait failed");
        }
        continue;
      }
      std::string msg = opensslErrorText();
      long vr = SSL_get_verify_result(ssl_);
      if (vr != X509_V_OK) msg += std::string(" (certificate: ") + X509_verify_cert_error_string(vr) + ")";
      close();
      return Status::Error("TLS handshake with " + host + " failed: " + msg);
    }
    return Status::Ok();
  }

  int recv(uint8_t* buffer, size_t size, int timeoutMs, std::atomic<bool>* abort) override {
    if (!ssl_) {
      error_ = "not connected";
      return -1;
    }
    int64_t deadline = nowMs() + timeoutMs;
    while (true) {
      ERR_clear_error();
      int rc = SSL_read(ssl_, buffer, int(size > 0x7fffffff ? 0x7fffffff : size));
      if (rc > 0) return rc;
      int e = SSL_get_error(ssl_, rc);
      if (e == SSL_ERROR_ZERO_RETURN) return 0;
      if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
        if (abort && abort->load()) {
          error_ = "aborted";
          return -1;
        }
        int slice = sliceFor(deadline);
        if (slice <= 0) return -2;
        int w = e == SSL_ERROR_WANT_READ ? detail::waitReadable(sock_, slice) : detail::waitWritable(sock_, slice);
        if (w < 0) {
          error_ = "wait failed";
          return -1;
        }
        continue;
      }
      if (e == SSL_ERROR_SYSCALL && rc == 0) return 0;  // peer closed without close_notify
      error_ = "TLS read failed: " + opensslErrorText();
      return -1;
    }
  }

  Status send(const uint8_t* data, size_t size, int timeoutMs, std::atomic<bool>* abort) override {
    if (!ssl_) return Status::Error("not connected");
    int64_t deadline = nowMs() + timeoutMs;
    size_t sent = 0;
    while (sent < size) {
      ERR_clear_error();
      size_t chunk = size - sent;
      int rc = SSL_write(ssl_, data + sent, int(chunk > 0x7fffffff ? 0x7fffffff : chunk));
      if (rc > 0) {
        sent += size_t(rc);
        continue;
      }
      int e = SSL_get_error(ssl_, rc);
      if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
        if (abort && abort->load()) return Status::Error("aborted");
        int slice = sliceFor(deadline);
        if (slice <= 0) return Status::Error("TLS send timed out");
        int w = e == SSL_ERROR_WANT_READ ? detail::waitReadable(sock_, slice) : detail::waitWritable(sock_, slice);
        if (w < 0) return Status::Error("TLS send wait failed");
        continue;
      }
      return Status::Error("TLS write failed: " + opensslErrorText());
    }
    return Status::Ok();
  }

  void close() override {
    if (ssl_) {
      SSL_shutdown(ssl_);  // best effort (non-blocking, single call)
      SSL_free(ssl_);
      ssl_ = nullptr;
    }
    if (ctx_) {
      SSL_CTX_free(ctx_);
      ctx_ = nullptr;
    }
    TcpTransport::close();
  }

 private:
  bool verify_;
  SSL_CTX* ctx_ = nullptr;
  SSL* ssl_ = nullptr;
};

#endif  // MATS_NET_HAVE_OPENSSL

bool isRedirectStatus(int s) { return s == 301 || s == 302 || s == 303 || s == 307 || s == 308; }

}  // namespace

// ---------------------------------------------------------------- HttpResponse

std::string HttpResponse::header(const std::string& lowerName, const std::string& def) const {
  auto it = headers.find(lowerName);
  return it == headers.end() ? def : it->second;
}

int64_t HttpResponse::contentLength() const {
  std::string v = header("content-length");
  if (v.empty()) return -1;
  char* end = nullptr;
  long long n = std::strtoll(v.c_str(), &end, 10);
  if (end == v.c_str() || n < 0) return -1;
  return int64_t(n);
}

std::string HttpResponse::contentType() const {
  std::string v = header("content-type");
  size_t semi = v.find(';');
  if (semi != std::string::npos) v = v.substr(0, semi);
  return toLower(trim(v));
}

// ---------------------------------------------------------------- HttpStream

struct HttpStream::Impl {
  enum class Mode { None, Length, Chunked, UntilClose };

  std::unique_ptr<Transport> transport;
  HttpResponse response;
  std::string error;
  std::atomic<bool> abort{false};
  bool open = false;
  bool eof = true;
  Mode mode = Mode::None;
  int64_t remaining = 0;       // Length mode
  int64_t chunkRemaining = 0;  // Chunked: bytes left in the current chunk
  bool chunkNeedCrlf = false;  // consume CRLF after chunk data
  std::vector<uint8_t> buf;    // bytes received but not yet consumed
  size_t bufPos = 0;
  int64_t bodyRead = 0;
  int readTimeoutMs = 10000;

  size_t buffered() const { return buf.size() - bufPos; }

  void compact() {
    if (bufPos > 0) {
      buf.erase(buf.begin(), buf.begin() + ptrdiff_t(bufPos));
      bufPos = 0;
    }
  }

  // Appends more bytes from the transport: > 0 appended, 0 closed, -1 error, -2 timeout
  int fill(int timeoutMs) {
    compact();
    size_t old = buf.size();
    buf.resize(old + kIoBuffer);
    int n = transport->recv(buf.data() + old, kIoBuffer, timeoutMs, &abort);
    if (n <= 0) {
      buf.resize(old);
      if (n == -1) error = transport->lastError();
      return n;
    }
    buf.resize(old + size_t(n));
    return n;
  }

  // 1 line ready, 0 closed, -1 error, -2 timeout
  int readLine(std::string* line, int64_t deadlineMs, size_t maxLen) {
    while (true) {
      for (size_t i = bufPos; i < buf.size(); ++i) {
        if (buf[i] == '\n') {
          line->assign(reinterpret_cast<const char*>(buf.data()) + bufPos, i - bufPos);
          if (!line->empty() && line->back() == '\r') line->pop_back();
          bufPos = i + 1;
          return 1;
        }
      }
      if (buffered() > maxLen) {
        error = "HTTP line too long";
        return -1;
      }
      int rem = remainingMs(deadlineMs);
      if (rem <= 0) return -2;
      int n = fill(rem);
      if (n <= 0) return n;
    }
  }

  // Takes up to `size` buffered or freshly received bytes: > 0, 0 closed, -1 error, -2 timeout
  int take(uint8_t* buffer, size_t size, int timeoutMs) {
    if (buffered() > 0) {
      size_t n = buffered() < size ? buffered() : size;
      std::memcpy(buffer, buf.data() + bufPos, n);
      bufPos += n;
      if (bufPos == buf.size()) {
        buf.clear();
        bufPos = 0;
      }
      return int(n);
    }
    int n = transport->recv(buffer, size, timeoutMs, &abort);
    if (n == -1) error = transport->lastError();
    return n;
  }

  void resetBody() {
    mode = Mode::None;
    remaining = 0;
    chunkRemaining = 0;
    chunkNeedCrlf = false;
    buf.clear();
    bufPos = 0;
    bodyRead = 0;
  }
};

HttpStream::HttpStream() : impl_(new Impl) {}

HttpStream::~HttpStream() { close(); }

const std::string& HttpStream::lastError() const { return impl_->error; }
const HttpResponse& HttpStream::response() const { return impl_->response; }
int64_t HttpStream::bodyBytesRead() const { return impl_->bodyRead; }
bool HttpStream::eof() const { return impl_->eof; }
void HttpStream::abort() { impl_->abort.store(true); }

void HttpStream::close() {
  if (impl_->transport) {
    impl_->transport->close();
    impl_->transport.reset();
  }
  impl_->open = false;
  impl_->eof = true;
  impl_->resetBody();
}

Status HttpStream::open(const HttpRequest& request, HttpResponse* response) {
  close();
  impl_->abort.store(false);
  impl_->error.clear();
  auto fail = [this](const std::string& msg) {
    impl_->error = msg;
    if (impl_->transport) {
      impl_->transport->close();
      impl_->transport.reset();
    }
    return Status::Error(msg);
  };

  std::string url = request.url;
  std::string method = request.method.empty() ? "GET" : toUpper(request.method);
  std::string body = request.body;
  int redirects = 0;
  impl_->readTimeoutMs = request.readTimeoutMs > 0 ? request.readTimeoutMs : 10000;
  int connectTimeoutMs = request.connectTimeoutMs > 0 ? request.connectTimeoutMs : 5000;

  while (true) {
    ParsedUrl p;
    std::string perr;
    if (!parseUrl(url, &p, &perr) || (p.scheme != "http" && p.scheme != "https"))
      return fail("unsupported HTTP URL '" + url + "'" + (perr.empty() ? "" : ": " + perr));
    if (p.host.empty()) return fail("URL without host: '" + url + "'");
    bool tls = p.scheme == "https";
    int defaultPort = tls ? 443 : 80;
    int port = p.port > 0 ? p.port : defaultPort;
    if (tls) {
#if defined(MATS_NET_HAVE_OPENSSL)
      impl_->transport.reset(new TlsTransport(request.tlsVerify));
#else
      return fail("HTTPS not available: mats_net built without OpenSSL");
#endif
    } else {
      impl_->transport.reset(new TcpTransport());
    }
    Status cs = impl_->transport->connect(p.host, port, connectTimeoutMs, &impl_->abort);
    if (!cs.ok()) return fail(cs.message());

    // ---- request
    std::string target = p.path.empty() ? "/" : p.path;
    if (!p.query.empty()) target += "?" + p.query;
    std::string hostHeader = p.isIpv6Host() ? "[" + p.host + "]" : p.host;
    if (p.port > 0 && p.port != defaultPort) hostHeader += ":" + std::to_string(p.port);
    auto has = [&request](const char* name) {
      for (const auto& kv : request.headers)
        if (iequals(kv.first, name)) return true;
      return false;
    };
    std::string r = method + " " + target + " HTTP/1.1\r\n";
    if (!has("Host")) r += "Host: " + hostHeader + "\r\n";
    if (!has("User-Agent")) r += "User-Agent: " + (request.userAgent.empty() ? std::string("MATS/0.1") : request.userAgent) + "\r\n";
    if (!has("Accept")) r += "Accept: */*\r\n";
    if (!has("Connection")) r += std::string("Connection: ") + (request.keepAlive ? "keep-alive" : "close") + "\r\n";
    if (request.rangeStart >= 0 && !has("Range")) {
      r += "Range: bytes=" + std::to_string(request.rangeStart) + "-";
      if (request.rangeEnd >= request.rangeStart) r += std::to_string(request.rangeEnd);
      r += "\r\n";
    }
    if (!body.empty() || method == "POST" || method == "PUT") {
      if (!has("Content-Length")) r += "Content-Length: " + std::to_string(body.size()) + "\r\n";
      if (!body.empty() && !has("Content-Type")) r += "Content-Type: application/octet-stream\r\n";
    }
    for (const auto& kv : request.headers) r += kv.first + ": " + kv.second + "\r\n";
    r += "\r\n";
    r += body;
    Status ss = impl_->transport->send(reinterpret_cast<const uint8_t*>(r.data()), r.size(), impl_->readTimeoutMs,
                                       &impl_->abort);
    if (!ss.ok()) return fail("sending request to " + hostHeader + " failed: " + ss.message());

    // ---- response head
    HttpResponse resp;
    std::string line;
    int64_t deadline = nowMs() + impl_->readTimeoutMs;
    while (true) {
      int rc = impl_->readLine(&line, deadline, kMaxHeaderBytes);
      if (rc == -2) return fail("timeout waiting for HTTP response from " + hostHeader);
      if (rc == 0) return fail("connection closed before HTTP response from " + hostHeader);
      if (rc < 0) return fail(impl_->error);
      if (line.empty()) continue;  // tolerate stray CRLF before the status line
      if (line.compare(0, 5, "HTTP/") != 0) return fail("malformed HTTP status line '" + line + "'");
      resp.statusLine = line;
      size_t sp = line.find(' ');
      resp.status = sp == std::string::npos ? 0 : std::atoi(line.c_str() + sp + 1);
      resp.headers.clear();
      while (true) {
        rc = impl_->readLine(&line, deadline, kMaxHeaderBytes);
        if (rc == -2) return fail("timeout reading HTTP headers");
        if (rc == 0) return fail("connection closed while reading HTTP headers");
        if (rc < 0) return fail(impl_->error);
        if (line.empty()) break;
        size_t c = line.find(':');
        if (c == std::string::npos) continue;
        std::string k = toLower(trim(line.substr(0, c)));
        std::string v = trim(line.substr(c + 1));
        auto it = resp.headers.find(k);
        if (it == resp.headers.end()) resp.headers[k] = v;
        else it->second += ", " + v;
      }
      if (resp.status >= 100 && resp.status < 200 && resp.status != 101) continue;  // informational, read on
      break;
    }
    resp.redirects = redirects;
    resp.finalUrl = url;

    std::string location = resp.header("location");
    if (isRedirectStatus(resp.status) && !location.empty()) {
      if (redirects >= request.maxRedirects) return fail("too many redirects (" + std::to_string(redirects) + ") for " + request.url);
      ++redirects;
      url = resolveUrl(url, location);
      if (resp.status == 303 || ((resp.status == 301 || resp.status == 302) && method != "GET" && method != "HEAD")) {
        method = "GET";
        body.clear();
      }
      impl_->transport->close();
      impl_->transport.reset();
      impl_->buf.clear();
      impl_->bufPos = 0;
      continue;
    }

    // ---- body framing
    impl_->response = resp;
    impl_->open = true;
    impl_->bodyRead = 0;
    std::string te = toLower(resp.header("transfer-encoding"));
    int64_t cl = resp.contentLength();
    if (method == "HEAD" || resp.status == 204 || resp.status == 304 || (resp.status >= 100 && resp.status < 200)) {
      impl_->mode = Impl::Mode::None;
      impl_->eof = true;
    } else if (te.find("chunked") != std::string::npos) {
      impl_->mode = Impl::Mode::Chunked;
      impl_->chunkRemaining = 0;
      impl_->chunkNeedCrlf = false;
      impl_->eof = false;
    } else if (cl >= 0) {
      impl_->mode = Impl::Mode::Length;
      impl_->remaining = cl;
      impl_->eof = cl == 0;
    } else {
      impl_->mode = Impl::Mode::UntilClose;
      impl_->eof = false;
    }
    if (response) *response = resp;
    return Status::Ok();
  }
}

int HttpStream::read(uint8_t* buffer, size_t size, int timeoutMs) {
  Impl& im = *impl_;
  if (!im.open) {
    im.error = "HTTP stream not open";
    return -1;
  }
  if (im.eof || size == 0) return 0;
  if (timeoutMs < 0) timeoutMs = 0;
  int64_t deadline = nowMs() + timeoutMs;

  switch (im.mode) {
    case Impl::Mode::None:
      im.eof = true;
      return 0;

    case Impl::Mode::Length: {
      size_t want = im.remaining < int64_t(size) ? size_t(im.remaining) : size;
      int n = im.take(buffer, want, timeoutMs);
      if (n == -2) return -2;
      if (n == -1) return -1;
      if (n == 0) {
        im.error = "connection closed before the HTTP body was complete";
        im.eof = true;
        return -1;
      }
      im.remaining -= n;
      im.bodyRead += n;
      if (im.remaining == 0) im.eof = true;
      return n;
    }

    case Impl::Mode::UntilClose: {
      int n = im.take(buffer, size, timeoutMs);
      if (n == -2) return -2;
      if (n == -1) return -1;
      if (n == 0) {
        im.eof = true;
        return 0;
      }
      im.bodyRead += n;
      return n;
    }

    case Impl::Mode::Chunked: {
      auto mapLine = [&im](int rc) {
        if (rc == -2) return -2;
        if (rc == 0) im.error = "connection closed inside chunked body";
        return -1;
      };
      while (true) {
        if (im.chunkRemaining == 0) {
          std::string line;
          if (im.chunkNeedCrlf) {
            int rc = im.readLine(&line, deadline, 16);
            if (rc != 1) return mapLine(rc);
            im.chunkNeedCrlf = false;
          }
          int rc = im.readLine(&line, deadline, 4096);
          if (rc != 1) return mapLine(rc);
          if (trim(line).empty()) continue;
          size_t semi = line.find(';');
          std::string hex = trim(semi == std::string::npos ? line : line.substr(0, semi));
          char* end = nullptr;
          long long sz = std::strtoll(hex.c_str(), &end, 16);
          if (end == hex.c_str() || sz < 0) {
            im.error = "malformed chunk size '" + hex + "'";
            return -1;
          }
          if (sz == 0) {
            // trailers until the empty line
            while (true) {
              rc = im.readLine(&line, deadline, kMaxHeaderBytes);
              if (rc != 1) return mapLine(rc);
              if (line.empty()) break;
            }
            im.eof = true;
            return 0;
          }
          im.chunkRemaining = sz;
          im.chunkNeedCrlf = true;
        }
        size_t want = im.chunkRemaining < int64_t(size) ? size_t(im.chunkRemaining) : size;
        int n = im.take(buffer, want, remainingMs(deadline));
        if (n == -2) return -2;
        if (n == -1) return -1;
        if (n == 0) {
          im.error = "connection closed inside chunked body";
          return -1;
        }
        im.chunkRemaining -= n;
        im.bodyRead += n;
        return n;
      }
    }
  }
  return -1;
}

// ---------------------------------------------------------------- HttpClient

HttpClient::HttpClient() : abort_(std::make_shared<std::atomic<bool>>(false)) {}

HttpClient::~HttpClient() { abort(); }

void HttpClient::abort() {
  std::shared_ptr<HttpStream> active;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    abort_->store(true);
    active = active_;
  }
  if (active) active->abort();
}

void HttpClient::setDefaultTimeouts(int connectTimeoutMs, int readTimeoutMs) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (connectTimeoutMs > 0) connectTimeoutMs_ = connectTimeoutMs;
  if (readTimeoutMs > 0) readTimeoutMs_ = readTimeoutMs;
}

void HttpClient::setDefaultTlsVerify(bool verify) {
  std::lock_guard<std::mutex> lock(mutex_);
  tlsVerify_ = verify;
}

void HttpClient::setDefaultUserAgent(const std::string& ua) {
  std::lock_guard<std::mutex> lock(mutex_);
  userAgent_ = ua;
}

void HttpClient::setDefaultHeaders(const std::map<std::string, std::string>& headers) {
  std::lock_guard<std::mutex> lock(mutex_);
  headers_ = headers;
}

HttpRequest HttpClient::makeRequest(const std::string& url) const {
  std::lock_guard<std::mutex> lock(mutex_);
  HttpRequest r;
  r.url = url;
  r.connectTimeoutMs = connectTimeoutMs_;
  r.readTimeoutMs = readTimeoutMs_;
  r.tlsVerify = tlsVerify_;
  r.userAgent = userAgent_;
  r.headers = headers_;
  return r;
}

namespace {
// Applies client defaults to fields the caller left empty / non-positive.
HttpRequest withDefaults(const HttpRequest& in, int connectMs, int readMs, const std::string& ua,
                         const std::map<std::string, std::string>& headers) {
  HttpRequest r = in;
  if (r.connectTimeoutMs <= 0) r.connectTimeoutMs = connectMs;
  if (r.readTimeoutMs <= 0) r.readTimeoutMs = readMs;
  if (r.userAgent.empty()) r.userAgent = ua;
  for (const auto& kv : headers)
    if (r.headers.find(kv.first) == r.headers.end()) r.headers[kv.first] = kv.second;
  return r;
}
}  // namespace

Status HttpClient::fetchStreaming(const HttpRequest& requestIn, HttpResponse* response, const HttpBodyCallback& onBody) {
  HttpRequest request;
  std::shared_ptr<HttpStream> stream = std::make_shared<HttpStream>();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    request = withDefaults(requestIn, connectTimeoutMs_, readTimeoutMs_, userAgent_, headers_);
    abort_->store(false);
    active_ = stream;
  }
  HttpResponse resp;
  Status s = stream->open(request, &resp);
  if (s.ok()) {
    std::vector<uint8_t> tmp(kIoBuffer * 4);
    while (!stream->eof()) {
      if (abort_->load()) {
        s = Status::Error("aborted");
        break;
      }
      int n = stream->read(tmp.data(), tmp.size(), request.readTimeoutMs);
      if (n > 0) {
        if (onBody && !onBody(tmp.data(), size_t(n))) break;  // consumer asked to stop: not an error
      } else if (n == 0) {
        break;
      } else if (n == -2) {
        s = Status::Error("timeout reading HTTP body of " + request.url);
        break;
      } else {
        s = Status::Error(stream->lastError().empty() ? "HTTP read error" : stream->lastError());
        break;
      }
    }
  }
  stream->close();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    active_.reset();
  }
  if (response) *response = resp;
  return s;
}

Status HttpClient::fetch(const HttpRequest& request, HttpResponse* response) {
  HttpResponse resp;
  std::vector<uint8_t> body;
  Status s = fetchStreaming(request, &resp, [&body](const uint8_t* d, size_t n) {
    body.insert(body.end(), d, d + n);
    return true;
  });
  resp.body = std::move(body);
  if (response) *response = std::move(resp);
  return s;
}

Status HttpClient::getText(const std::string& url, std::string* text, HttpResponse* response) {
  HttpRequest r = makeRequest(url);
  HttpResponse resp;
  Status s = fetch(r, &resp);
  if (response) *response = resp;
  if (!s.ok()) return s;
  if (!resp.isSuccess()) return Status::Error("HTTP " + std::to_string(resp.status) + " for " + url);
  if (text) text->assign(resp.body.begin(), resp.body.end());
  return Status::Ok();
}

bool HttpClient::tlsAvailable() {
#if defined(MATS_NET_HAVE_OPENSSL)
  return true;
#else
  return false;
#endif
}

std::string HttpClient::tlsLibraryVersion() {
#if defined(MATS_NET_HAVE_OPENSSL)
  return OpenSSL_version(OPENSSL_VERSION);
#else
  return "";
#endif
}

// ---------------------------------------------------------------- content hint

int contentHintFromMime(const std::string& contentType, const std::string& url) {
  std::string ct = toLower(trim(contentType));
  size_t semi = ct.find(';');
  if (semi != std::string::npos) ct = trim(ct.substr(0, semi));
  if (ct == "video/mp2t" || ct == "video/mpeg" || ct == "video/mp2p") return int(ContentHint::TS);
  if (ct == "video/mp4" || ct == "audio/mp4" || ct == "application/mp4" || ct == "video/iso.segment" ||
      ct == "application/octet-stream+mp4")
    return int(ContentHint::FMP4);
  std::string ext = urlPathExtension(url);
  if (ext == "ts" || ext == "m2ts" || ext == "mts" || ext == "tsv" || ext == "trp") return int(ContentHint::TS);
  if (ext == "mp4" || ext == "m4s" || ext == "m4v" || ext == "m4a" || ext == "cmfv" || ext == "cmfa" || ext == "mp4a" ||
      ext == "mp4v" || ext == "fmp4")
    return int(ContentHint::FMP4);
  return int(ContentHint::Unknown);
}

}  // namespace net
}  // namespace mats
