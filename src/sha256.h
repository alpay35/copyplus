#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace copy_commando {

class Sha256 {
public:
    Sha256();
    void update(const void* data, size_t length);
    std::array<uint8_t, 32> final_bytes();
    std::string final_hex();

private:
    void transform(const uint8_t block[64]);

    uint32_t state_[8];
    uint64_t bit_count_;
    uint8_t buffer_[64];
    size_t buffer_len_;
};

} // namespace copy_commando
