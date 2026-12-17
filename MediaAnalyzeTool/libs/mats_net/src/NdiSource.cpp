#include "mats/net/NdiSource.h"

namespace mats {
namespace net {

NdiSource::NdiSource(const std::string& url, const SourceOptions& options) : InputSource(url, options) {}

bool NdiSource::available() {
#if defined(MATS_NET_HAVE_NDI)
  return false;  // MATS_WITH_NDI is accepted by the build but no SDK binding exists yet
#else
  return false;
#endif
}

Status NdiSource::open() {
  return fail("NDI input is not supported: the NDI SDK is not integrated in this build (stub)");
}

Status NdiSource::read(DataChunk* chunk, int) {
  if (chunk) chunk->data.clear();
  return Status::Error("NDI input is not supported in this build");
}

std::string NdiSource::description() const { return "NDI " + url() + " (not available)"; }

}  // namespace net
}  // namespace mats
