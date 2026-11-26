#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace smbg {

using Sha1Digest = std::array<uint8_t, 20>;

Sha1Digest sha1(const uint8_t* data, size_t len);
std::string to_hex(const Sha1Digest& digest);

}  // namespace smbg
