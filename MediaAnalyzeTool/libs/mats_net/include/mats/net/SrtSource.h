// SRT input via libsrt (caller / listener / rendezvous) with reconnection and srt_bistats statistics.
// When mats_net is built without libsrt, open() returns "SRT support not compiled in".
#pragma once
#include <memory>
#include <string>

#include "mats/net/InputSource.h"

namespace mats {
namespace net {

class SrtSource : public InputSource {
 public:
  // url: srt://host:port?mode=caller|listener|rendezvous&latency=120&passphrase=..&pbkeylen=16|24|32
  //      &streamid=..&maxbw=..&inputbw=..&payloadsize=1316&conntimeout=3000&reconnect=1
  // listener mode: host may be empty / 0.0.0.0 (bind address), port 0 = ephemeral (see localPort()).
  explicit SrtSource(const std::string& url, const SourceOptions& options = SourceOptions());
  ~SrtSource() override;

  Status open() override;
  void close() override;
  Status read(DataChunk* chunk, int timeoutMs) override;
  std::string description() const override;
  const QosStats* qos() const override;
  QosStats qosSnapshot() const override;
  bool isNetwork() const override { return true; }

  bool connected() const;
  int localPort() const;  // bound port in listener/rendezvous mode (-1 when unknown)
  std::string mode() const;

  static bool available();
  static std::string libraryVersion();  // "" when not available

 private:
  struct Impl;
  Status failClose(const std::string& message);
  Status startListen();
  Status startConnect();
  void onConnected(int socket);
  void closeSockets();
  void handleDisconnect(const std::string& reason);
  Status pollConnect(int timeoutMs);
  void pollAccept(int timeoutMs);
  void updateStats(int64_t nowMono);
  void processMessage(const uint8_t* data, size_t size, int64_t mono, int64_t wall, DataChunk* chunk);
  std::unique_ptr<Impl> impl_;
};

}  // namespace net
}  // namespace mats
