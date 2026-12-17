#include "mats/net/SdiSource.h"

namespace mats {
namespace net {

SdiSource::SdiSource(const std::string& url, const SourceOptions& options) : InputSource(url, options) {}

bool SdiSource::available() { return false; }

Status SdiSource::open() {
  return fail("SDI input is not supported: the Blackmagic DeckLink SDK is not integrated in this build (stub)");
}

Status SdiSource::read(DataChunk* chunk, int) {
  if (chunk) chunk->data.clear();
  return Status::Error("SDI input is not supported in this build");
}

std::string SdiSource::description() const { return "SDI " + url() + " (not available)"; }

}  // namespace net
}  // namespace mats
