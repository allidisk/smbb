#include "nes/fds.hpp"

#include <algorithm>
#include <cstring>

namespace smbg::nes {
namespace {

constexpr size_t kSideSize = 65500;
constexpr size_t kLeadingGapBytes = 28300 / 8;  // gap before the first block
constexpr size_t kBlockGapBytes = 976 / 8;      // gap after each block
constexpr size_t kRawSideSize = 80000;          // room for gaps + CRCs
constexpr int kByteCycles = 149;                // ~96.4 kbit/s drive -> one byte per ~149 CPU cycles

// Size of the block starting at side[pos], or 0 if there is no valid block there.
size_t block_size(const uint8_t* side, size_t len, size_t pos, size_t pending_file_size) {
    if (pos >= len) return 0;
    switch (side[pos]) {
        case 1: return 56;
        case 2: return 2;
        case 3: return 16;
        case 4: return 1 + pending_file_size;
        default: return 0;
    }
}

// ---------------------------------------------------------------------------
// FDS sound channel (wavetable + frequency modulation), clocked every CPU cycle.
class FdsAudio {
public:
    void power() {
        std::memset(wave_, 0, sizeof(wave_));
        std::memset(mod_table_, 0, sizeof(mod_table_));
        vol_ = Env{};
        mod_env_ = Env{};
        wave_freq_ = mod_freq_ = 0;
        wave_acc_ = mod_acc_ = 0;
        wave_pos_ = mod_pos_ = 0;
        mod_counter_ = 0;
        wave_halt_ = true;
        env_halt_ = false;
        mod_halt_ = true;
        wave_write_ = false;
        master_vol_ = 0;
        master_env_speed_ = 0xE8;
        output_ = 0;
        mod_output_ = 0;
    }

    uint8_t read(uint16_t addr, uint8_t open_bus) const {
        if (addr >= 0x4040 && addr <= 0x407F)
            return uint8_t((open_bus & 0xC0) | wave_[wave_write_ ? (addr & 0x3F) : wave_pos_]);
        if (addr == 0x4090) return uint8_t((open_bus & 0xC0) | vol_.gain);
        if (addr == 0x4092) return uint8_t((open_bus & 0xC0) | mod_env_.gain);
        return open_bus;
    }

    void write(uint16_t addr, uint8_t v) {
        if (addr >= 0x4040 && addr <= 0x407F) {
            if (wave_write_) wave_[addr & 0x3F] = v & 0x3F;
            return;
        }
        switch (addr) {
            case 0x4080: vol_.write(v, master_env_speed_); break;
            case 0x4082: wave_freq_ = uint16_t((wave_freq_ & 0xF00) | v); break;
            case 0x4083:
                wave_freq_ = uint16_t((wave_freq_ & 0x0FF) | ((v & 0x0F) << 8));
                wave_halt_ = v & 0x80;
                env_halt_ = v & 0x40;
                if (wave_halt_) {
                    wave_pos_ = 0;
                    wave_acc_ = 0;
                }
                if (env_halt_) {
                    vol_.reset_timer(master_env_speed_);
                    mod_env_.reset_timer(master_env_speed_);
                }
                break;
            case 0x4084: mod_env_.write(v, master_env_speed_); break;
            case 0x4085:
                mod_counter_ = int8_t((v & 0x7F) << 1) >> 1;  // 7-bit signed
                break;
            case 0x4086: mod_freq_ = uint16_t((mod_freq_ & 0xF00) | v); break;
            case 0x4087:
                mod_freq_ = uint16_t((mod_freq_ & 0x0FF) | ((v & 0x0F) << 8));
                mod_halt_ = v & 0x80;
                if (mod_halt_) mod_acc_ = 0;
                break;
            case 0x4088:
                if (mod_halt_) {
                    mod_table_[mod_pos_ & 0x3F] = v & 7;
                    mod_table_[(mod_pos_ + 1) & 0x3F] = v & 7;
                    mod_pos_ = uint8_t((mod_pos_ + 2) & 0x3F);
                }
                break;
            case 0x4089:
                wave_write_ = v & 0x80;
                master_vol_ = v & 3;
                break;
            case 0x408A: master_env_speed_ = v; break;
            default: break;
        }
    }

    void clock() {
        if (!wave_halt_ && !env_halt_ && master_env_speed_) {
            vol_.tick(master_env_speed_);
            mod_env_.tick(master_env_speed_);
        }
        // Modulator
        if (!mod_halt_ && mod_freq_) {
            mod_acc_ += mod_freq_;
            if (mod_acc_ >= 0x10000) {
                mod_acc_ -= 0x10000;
                static constexpr int kStep[8] = {0, 1, 2, 4, 0, -4, -2, -1};
                const uint8_t m = mod_table_[mod_pos_];
                if (m == 4) mod_counter_ = 0;
                else mod_counter_ += kStep[m];
                if (mod_counter_ >= 64) mod_counter_ -= 128;
                else if (mod_counter_ < -64) mod_counter_ += 128;
                mod_pos_ = uint8_t((mod_pos_ + 1) & 0x3F);
            }
        }
        update_mod_output();

        // Wave
        if (wave_halt_) {
            wave_pos_ = 0;
        } else if (!wave_write_) {
            const int pitch = int(wave_freq_) + mod_output_;
            if (pitch > 0) {
                wave_acc_ += uint32_t(pitch);
                if (wave_acc_ >= 0x10000) {
                    wave_acc_ -= 0x10000;
                    wave_pos_ = uint8_t((wave_pos_ + 1) & 0x3F);
                }
            }
        }
        if (!wave_write_) {
            static constexpr int kMaster[4] = {36, 24, 17, 14};
            const int level = std::min<int>(vol_.gain, 32) * wave_[wave_pos_];
            output_ = (level * kMaster[master_vol_]) / 1152;  // 0..63
        }
    }

    float output() const { return float(output_) / 63.0f; }

private:
    struct Env {
        uint8_t speed = 0, gain = 0;
        bool increase = false, off = true;
        uint32_t timer = 0;
        void reset_timer(uint8_t master) { timer = 8u * (speed + 1u) * master; }
        void write(uint8_t v, uint8_t master) {
            speed = v & 0x3F;
            increase = v & 0x40;
            off = v & 0x80;
            reset_timer(master);
            if (off) gain = speed;
        }
        void tick(uint8_t master) {
            if (off) return;
            if (timer == 0) reset_timer(master);
            if (--timer == 0) {
                reset_timer(master);
                if (increase && gain < 32) ++gain;
                else if (!increase && gain > 0) --gain;
            }
        }
    };

    void update_mod_output() {
        // Pitch offset from the modulator (nesdev FDS audio reference algorithm).
        int temp = mod_counter_ * mod_env_.gain;
        int remainder = temp & 0x0F;
        temp >>= 4;
        if (remainder > 0 && (temp & 0x80) == 0) temp += (mod_counter_ < 0) ? -1 : 2;
        if (temp >= 192) temp -= 256;
        else if (temp < -64) temp += 256;
        temp = int(wave_freq_) * temp;
        remainder = temp & 0x3F;
        temp >>= 6;
        if (remainder >= 32) temp += 1;
        mod_output_ = mod_halt_ ? 0 : temp;
    }

    uint8_t wave_[64] = {};
    uint8_t mod_table_[64] = {};
    Env vol_, mod_env_;
    uint16_t wave_freq_ = 0, mod_freq_ = 0;
    uint32_t wave_acc_ = 0, mod_acc_ = 0;
    uint8_t wave_pos_ = 0, mod_pos_ = 0;
    int mod_counter_ = 0, mod_output_ = 0;
    bool wave_halt_ = true, env_halt_ = false, mod_halt_ = true, wave_write_ = false;
    uint8_t master_vol_ = 0, master_env_speed_ = 0xE8;
    int output_ = 0;
};

// ---------------------------------------------------------------------------
class Fds final : public Mapper {
public:
    std::unique_ptr<Mapper> clone() const override { return std::make_unique<Fds>(*this); }
    size_t state_bytes() const override { return sizeof(*this); }  // (disk and BIOS shared until written)
    explicit Fds(CartInfo info) : bios_(std::make_shared<const std::vector<uint8_t>>(std::move(info.fds_bios))) {
        const size_t sides = info.fds_disk.size() / kSideSize;
        for (size_t s = 0; s < sides; ++s)
            disks_->push_back(fds_side_to_raw(info.fds_disk.data() + s * kSideSize, kSideSize));
        mirroring = Mirroring::Horizontal;
    }

    void power() override {
        std::fill(std::begin(ram_), std::end(ram_), 0);
        std::fill(std::begin(chr_), std::end(chr_), 0);
        irq_reload_ = irq_counter_ = 0;
        irq_enabled_ = irq_repeat_ = timer_irq_ = disk_irq_ = false;
        disk_reg_enabled_ = sound_reg_enabled_ = true;
        motor_on_ = reset_transfer_ = false;
        read_mode_ = true;
        crc_control_ = disk_ready_ = disk_irq_enabled_ = false;
        transfer_complete_ = false;
        end_of_head_ = true;
        scanning_ = false;
        gap_ended_ = false;
        position_ = 0;
        delay_ = 0;
        read_data_ = write_data_ = 0;
        ext_ = 0;
        side_ = 0;
        audio_.power();
    }

    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0xE000) return (*bios_)[addr - 0xE000];
        if (addr >= 0x6000) return ram_[addr - 0x6000];
        if (addr >= 0x4040 && addr <= 0x4097) return sound_reg_enabled_ ? audio_.read(addr, open_bus) : open_bus;
        if (!disk_reg_enabled_) return open_bus;
        switch (addr) {
            case 0x4030: {
                uint8_t r = uint8_t(open_bus & 0x2C);
                if (timer_irq_) r |= 0x01;
                if (transfer_complete_) r |= 0x02;
                if (end_of_head_) r |= 0x40;
                timer_irq_ = false;
                disk_irq_ = false;
                transfer_complete_ = false;
                return r;
            }
            case 0x4031:
                transfer_complete_ = false;
                disk_irq_ = false;
                return read_data_;
            case 0x4032: {
                uint8_t r = uint8_t(open_bus & 0xF8);
                const bool inserted = side_ >= 0 && size_t(side_) < disks_->size();
                if (!inserted) r |= 0x05;      // not inserted, write protected
                if (!inserted || !scanning_) r |= 0x02;  // not ready
                return r;
            }
            case 0x4033: return uint8_t(0x80 | (ext_ & 0x7F));  // battery OK
            default: return open_bus;
        }
    }

    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x6000 && addr < 0xE000) {
            ram_[addr - 0x6000] = v;
            return;
        }
        if (addr == 0x4023) {
            disk_reg_enabled_ = v & 1;
            sound_reg_enabled_ = v & 2;
            if (!disk_reg_enabled_) {
                irq_enabled_ = false;
                timer_irq_ = disk_irq_ = false;
            }
            return;
        }
        if (addr >= 0x4040 && addr <= 0x4097) {
            if (sound_reg_enabled_) audio_.write(addr, v);
            return;
        }
        if (!disk_reg_enabled_) return;
        switch (addr) {
            case 0x4020: irq_reload_ = uint16_t((irq_reload_ & 0xFF00) | v); break;
            case 0x4021: irq_reload_ = uint16_t((irq_reload_ & 0x00FF) | (v << 8)); break;
            case 0x4022:
                irq_repeat_ = v & 1;
                irq_enabled_ = (v & 2) && disk_reg_enabled_;
                if (irq_enabled_) irq_counter_ = irq_reload_;
                else timer_irq_ = false;
                break;
            case 0x4024:
                write_data_ = v;
                transfer_complete_ = false;
                disk_irq_ = false;
                break;
            case 0x4025:
                motor_on_ = v & 0x01;
                reset_transfer_ = v & 0x02;
                read_mode_ = v & 0x04;
                mirroring = (v & 0x08) ? Mirroring::Horizontal : Mirroring::Vertical;
                crc_control_ = v & 0x10;
                disk_ready_ = v & 0x40;
                disk_irq_enabled_ = v & 0x80;
                disk_irq_ = false;
                break;
            case 0x4026: ext_ = v; break;
            default: break;
        }
    }

    uint8_t chr_read(uint16_t addr) override { return chr_[addr & 0x1FFF]; }
    void chr_write(uint16_t addr, uint8_t v) override { chr_[addr & 0x1FFF] = v; }

    void cpu_cycle() override {
        // Timer IRQ
        if (irq_enabled_) {
            if (irq_counter_ == 0) {
                timer_irq_ = true;
                irq_counter_ = irq_reload_;
                if (!irq_repeat_) irq_enabled_ = false;
            } else {
                --irq_counter_;
            }
        }
        audio_.clock();
        clock_disk();
    }

    bool irq() const override { return timer_irq_ || disk_irq_; }
    float expansion_audio() override { return audio_.output() * 0.6f; }

    uint8_t* work_ram() override { return ram_; }
    size_t work_ram_size() const override { return sizeof(ram_); }

    // The BIOS is the only ROM; disk code runs from RAM.
    int32_t prg_offset(uint16_t addr) const override { return addr >= 0xE000 ? int32_t(addr - 0xE000) : -1; }

    std::vector<uint8_t> save_data() const override {
        if (!dirty_) return {};
        std::vector<uint8_t> out;
        for (const auto& raw : *disks_) {
            std::vector<uint8_t> side;
            if (!fds_raw_to_side(raw, side)) return {};
            out.insert(out.end(), side.begin(), side.end());
        }
        return out;
    }
    bool load_save_data(const std::vector<uint8_t>& d) override {
        if (d.empty() || d.size() % kSideSize) return false;
        disks_ = std::make_shared<std::vector<std::vector<uint8_t>>>();
        for (size_t s = 0; s < d.size() / kSideSize; ++s) disks_->push_back(fds_side_to_raw(d.data() + s * kSideSize, kSideSize));
        return true;
    }
    bool save_dirty() const override { return dirty_ && !motor_on_; }
    void clear_save_dirty() override { dirty_ = false; }

private:
    void clock_disk() {
        const bool inserted = side_ >= 0 && size_t(side_) < disks_->size();
        if (!inserted || !motor_on_) {
            end_of_head_ = true;
            scanning_ = false;
            return;
        }
        if (reset_transfer_ && !scanning_) return;
        if (end_of_head_) {
            delay_ = 50000;  // head returns to the start of the disk
            end_of_head_ = false;
            position_ = 0;
            gap_ended_ = false;
            return;
        }
        if (delay_ > 0) {
            --delay_;
            return;
        }

        scanning_ = true;
        const std::vector<uint8_t>& disk = (*disks_)[size_t(side_)];
        bool need_irq = disk_irq_enabled_;
        if (read_mode_) {
            const uint8_t data = disk[position_];
            if (!disk_ready_) {
                gap_ended_ = false;
            } else if (data && !gap_ended_) {
                gap_ended_ = true;  // the 0x80 start mark ends the gap; it is not delivered
                need_irq = false;
            }
            if (gap_ended_) {
                transfer_complete_ = true;
                read_data_ = data;
                if (need_irq) disk_irq_ = true;
            }
        } else {
            uint8_t data = 0;
            if (!crc_control_) {
                transfer_complete_ = true;
                data = write_data_;
                if (need_irq) disk_irq_ = true;
            }
            if (!disk_ready_) data = 0;
            if (crc_control_) data = 0x4D;  // CRC bytes aren't checked by our reader
            if (disk[position_] != data) {
                dirty_ = true;
                // Copies (save states, rewind) share the disk until one writes to it.
                if (disks_.use_count() > 1) disks_ = std::make_shared<std::vector<std::vector<uint8_t>>>(*disks_);
                (*disks_)[size_t(side_)][position_] = data;
            }
            gap_ended_ = false;
        }

        ++position_;
        if (position_ >= (*disks_)[size_t(side_)].size()) {
            motor_on_ = false;
            end_of_head_ = true;
        } else {
            delay_ = kByteCycles;
        }
    }

    std::shared_ptr<const std::vector<uint8_t>> bios_;
    std::shared_ptr<std::vector<std::vector<uint8_t>>> disks_ = std::make_shared<std::vector<std::vector<uint8_t>>>();  // raw (gapped) sides
    int side_ = 0;
    bool dirty_ = false;

    uint8_t ram_[0x8000] = {};
    uint8_t chr_[0x2000] = {};

    uint16_t irq_reload_ = 0, irq_counter_ = 0;
    bool irq_enabled_ = false, irq_repeat_ = false, timer_irq_ = false, disk_irq_ = false;
    bool disk_reg_enabled_ = true, sound_reg_enabled_ = true;
    bool motor_on_ = false, reset_transfer_ = false, read_mode_ = true, crc_control_ = false;
    bool disk_ready_ = false, disk_irq_enabled_ = false;
    bool transfer_complete_ = false, end_of_head_ = true, scanning_ = false, gap_ended_ = false;
    size_t position_ = 0;
    int delay_ = 0;
    uint8_t read_data_ = 0, write_data_ = 0, ext_ = 0;
    FdsAudio audio_;
};

}  // namespace

std::vector<uint8_t> fds_side_to_raw(const uint8_t* side, size_t len) {
    std::vector<uint8_t> raw;
    raw.reserve(kRawSideSize);
    raw.insert(raw.end(), kLeadingGapBytes, 0);
    size_t pos = 0, next_file_size = 0;
    while (pos < len) {
        const size_t n = block_size(side, len, pos, next_file_size);
        if (n == 0 || pos + n > len) break;
        if (side[pos] == 3) next_file_size = size_t(side[pos + 13] | (side[pos + 14] << 8));
        raw.push_back(0x80);
        raw.insert(raw.end(), side + pos, side + pos + n);
        raw.push_back(0x4D);  // CRC placeholder
        raw.push_back(0x62);
        raw.insert(raw.end(), kBlockGapBytes, 0);
        pos += n;
    }
    if (raw.size() < kRawSideSize) raw.resize(kRawSideSize, 0);
    return raw;
}

bool fds_raw_to_side(const std::vector<uint8_t>& raw, std::vector<uint8_t>& side) {
    side.assign(kSideSize, 0);
    size_t rp = 0, sp = 0, next_file_size = 0;
    while (rp < raw.size()) {
        while (rp < raw.size() && raw[rp] == 0) ++rp;  // gap
        if (rp >= raw.size()) break;
        if (raw[rp] != 0x80) break;                   // not a block start: stop
        ++rp;
        if (rp >= raw.size()) break;
        const uint8_t type = raw[rp];
        size_t n;
        switch (type) {
            case 1: n = 56; break;
            case 2: n = 2; break;
            case 3: n = 16; break;
            case 4: n = 1 + next_file_size; break;
            default: return sp > 0;
        }
        if (rp + n > raw.size() || sp + n > kSideSize) return false;
        if (type == 3) next_file_size = size_t(raw[rp + 13] | (raw[rp + 14] << 8));
        std::memcpy(side.data() + sp, raw.data() + rp, n);
        sp += n;
        rp += n + 2;  // skip CRC
    }
    return sp > 0;
}

std::unique_ptr<Mapper> make_fds(CartInfo info, std::string* error) {
    if (info.fds_bios.size() != 0x2000) {
        if (error) *error = "FDS BIOS (disksys.rom) is required";
        return nullptr;
    }
    if (info.fds_disk.empty() || info.fds_disk.size() % kSideSize) {
        if (error) *error = "bad FDS disk image";
        return nullptr;
    }
    return std::make_unique<Fds>(std::move(info));
}

}  // namespace smbg::nes
