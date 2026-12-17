// NDI input placeholder. The NDI SDK is not integrated (MATS_WITH_NDI is OFF by default and no SDK binding
// exists yet): open() always returns a clear "not available" Status.
#pragma once
#include <string>

#include "mats/net/InputSource.h"

namespace mats {
namespace net {

class NdiSource : public InputSource {
 public:
  // url: ndi://<source name>  (e.g. ndi://MACHINE%20(Camera%201))
  explicit NdiSource(const std::string& url, const SourceOptions& options = SourceOptions());
  Status open() override;
  Status read(DataChunk* chunk, int timeoutMs) override;
  std::string description() const override;
  bool isNetwork() const override { return true; }
  static bool available();  // always false in this build
};

}  // namespace net
}  // namespace mats
