// SDI (Blackmagic DeckLink) input placeholder. The DeckLink SDK is not integrated: open() returns a clear
// "not available" Status so the GUI can show the reason.
#pragma once
#include <string>

#include "mats/net/InputSource.h"

namespace mats {
namespace net {

class SdiSource : public InputSource {
 public:
  // url: sdi://<device index or name>?mode=1080i50
  explicit SdiSource(const std::string& url, const SourceOptions& options = SourceOptions());
  Status open() override;
  Status read(DataChunk* chunk, int timeoutMs) override;
  std::string description() const override;
  bool isLive() const override { return true; }
  static bool available();  // always false in this build
};

}  // namespace net
}  // namespace mats
