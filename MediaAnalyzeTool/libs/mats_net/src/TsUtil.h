// Internal MPEG-TS helpers shared by FileSource / UdpSource / MdiMeter (kept independent of mats_ts).
#pragma once
#include <cstddef>
#include <cstdint>

#include "mats/net/InputSource.h"

namespace mats {
namespace net {
namespace detail {

constexpr uint8_t kTsSyncByte = 0x47;

// Detects 188/192/204 byte packets by sync byte periodicity; returns 0 when not TS.
int detectTsPacketSize(const uint8_t* data, size_t size, size_t* syncOffset);
// PCR (27 MHz) from a TS packet's adaptation field. Returns false if the packet carries no PCR.
bool extractPcr(const uint8_t* packet, int packetSize, int* pid, int64_t* pcr27MHz);
// 188 when size % 188 == 0, else 204, 192 (0 when none fits). Empty -> 0.
int tsPacketSizeForLength(size_t size);
// Hint for a datagram/chunk: TS when the size is a multiple of a TS packet size and starts with sync bytes.
ContentHint hintForPayload(const uint8_t* data, size_t size);

}  // namespace detail
}  // namespace net
}  // namespace mats
