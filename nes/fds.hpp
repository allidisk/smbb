#pragma once
#include <memory>
#include <string>
#include <vector>

#include "nes/mapper.hpp"

namespace smbg::nes {

// Famicom Disk System RAM adapter: 32 KB PRG RAM, 8 KB CHR RAM, BIOS, disk drive
// (byte-timed like the real drive), timer IRQ, and the FDS wavetable sound channel.
std::unique_ptr<Mapper> make_fds(CartInfo info, std::string* error);

// .fds <-> raw disk helpers (exposed for tests).
std::vector<uint8_t> fds_side_to_raw(const uint8_t* side, size_t len);
bool fds_raw_to_side(const std::vector<uint8_t>& raw, std::vector<uint8_t>& side_out);

}  // namespace smbg::nes
