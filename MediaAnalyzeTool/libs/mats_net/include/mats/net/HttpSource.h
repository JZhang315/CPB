// Progressive HTTP(S) download of a media URL delivered as DataChunks (hint from Content-Type / extension).
#pragma once
#include <memory>
#include <string>

#include "mats/net/HttpClient.h"
#include "mats/net/InputSource.h"

namespace mats {
namespace net {

class HttpSource : public InputSource {
 public:
  // url: http(s)://host/path?conntimeout=&readtimeout=&verify=&chunk=&reconnect=
  explicit HttpSource(const std::string& url, const SourceOptions& options = SourceOptions());
  ~HttpSource() override;

  Status open() override;
  void close() override;
  void interrupt() override;
  Status read(DataChunk* chunk, int timeoutMs) override;
  std::string description() const override;
  bool isNetwork() const override { return true; }
  bool isLive() const override;          // true when delegated to a live HLS/DASH source
  QosStats qosSnapshot() const override;

  int64_t contentLength() const;        // -1 unknown
  std::string contentType() const;
  const HttpResponse& response() const; // reading thread only
  int httpStatus() const;
  // HLS/DASH source the URL was re-dispatched to by Content-Type / content sniffing (nullptr otherwise).
  // Reading thread only.
  InputSource* delegate() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace net
}  // namespace mats
