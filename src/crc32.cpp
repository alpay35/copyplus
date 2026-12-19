#include "crc32.h"

#include <array>

namespace copy_commando {
namespace crc32 {

namespace {

constexpr uint32_t kPolynomial = 0xEDB88320u;
constexpr size_t kMaxSlice = 16;

struct LookupTables {
    uint32_t table[kMaxSlice][256];

    LookupTables() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t crc = i;
            for (int j = 0; j < 8; ++j) {
                crc = (crc >> 1) ^ (-(int32_t)(crc & 1u) & kPolynomial);
            }
            table[0][i] = crc;
        }
        for (size_t slice = 1; slice < kMaxSlice; ++slice) {
            for (size_t i = 0; i < 256; ++i) {
                table[slice][i] = (table[slice - 1][i] >> 8) ^
                                  table[0][table[slice - 1][i] & 0xFFu];
            }
        }
    }
};

const LookupTables& get_tables() {
    static const LookupTables tables;
    return tables;
}

inline uint32_t read_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace

uint32_t compute(const void* data, size_t length, uint32_t previous_crc32) {
    const auto& T = get_tables().table;
    uint32_t crc = ~previous_crc32;
    const auto* current = static_cast<const uint8_t*>(data);

    while (length >= 16) {
        uint32_t one = read_u32_le(current) ^ crc;
        uint32_t two = read_u32_le(current + 4);
        uint32_t three = read_u32_le(current + 8);
        uint32_t four = read_u32_le(current + 12);

        crc = T[0][(four >> 24) & 0xFFu] ^
              T[1][(four >> 16) & 0xFFu] ^
              T[2][(four >> 8) & 0xFFu] ^
              T[3][four & 0xFFu] ^
              T[4][(three >> 24) & 0xFFu] ^
              T[5][(three >> 16) & 0xFFu] ^
              T[6][(three >> 8) & 0xFFu] ^
              T[7][three & 0xFFu] ^
              T[8][(two >> 24) & 0xFFu] ^
              T[9][(two >> 16) & 0xFFu] ^
              T[10][(two >> 8) & 0xFFu] ^
              T[11][two & 0xFFu] ^
              T[12][(one >> 24) & 0xFFu] ^
              T[13][(one >> 16) & 0xFFu] ^
              T[14][(one >> 8) & 0xFFu] ^
              T[15][one & 0xFFu];

        current += 16;
        length -= 16;
    }

    while (length-- > 0) {
        crc = (crc >> 8) ^ T[0][(crc & 0xFFu) ^ *current++];
    }

    return ~crc;
}

} // namespace crc32
} // namespace copy_commando
