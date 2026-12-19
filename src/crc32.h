#pragma once

#include <cstddef>
#include <cstdint>

namespace copy_commando {
namespace crc32 {

// Slicing-by-16 CRC32 (zlib polynomial 0xEDB88320)
// Adapted from Stephan Brumme's implementation originally included in copy-commando.
uint32_t compute(const void* data, size_t length, uint32_t previous_crc32 = 0);

} // namespace crc32
} // namespace copy_commando
