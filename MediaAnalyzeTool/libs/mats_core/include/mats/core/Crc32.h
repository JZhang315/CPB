#pragma once
#include <cstddef>
#include <cstdint>

namespace mats {

// MPEG-2 CRC32 (ISO/IEC 13818-1 Annex A): poly 0x04C11DB7, init 0xFFFFFFFF, no reflection, no final xor.
uint32_t crc32Mpeg2(const uint8_t* data, size_t size, uint32_t crc = 0xFFFFFFFFu);
// Standard zlib CRC32 (reflected, poly 0xEDB88320) used by some containers.
uint32_t crc32Ieee(const uint8_t* data, size_t size, uint32_t crc = 0);
// Returns true when the trailing 4 bytes of a PSI section match the CRC of the preceding bytes.
bool verifySectionCrc(const uint8_t* section, size_t size);

}  // namespace mats
