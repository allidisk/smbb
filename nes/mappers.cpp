// Cartridge mappers used by the collection (and by the accuracy test ROMs):
//   0 NROM (SMB1), 1 MMC1 (test ROMs), 4 MMC3 (SMB2 USA, SMB3).  FDS lives in fds.cpp.
#include <algorithm>
#include <cstring>

#include "nes/fds.hpp"
#include "nes/mapper.hpp"

namespace smbg::nes {
namespace {

class CartBase : public Mapper {
public:
    explicit CartBase(CartInfo info) : info_(std::move(info)) {
        mirroring = info_.mirroring;
        prg_rom_ = std::make_shared<std::vector<uint8_t>>(std::move(info_.prg));
        chr_rom_ = std::make_shared<std::vector<uint8_t>>(std::move(info_.chr));
        info_.prg.clear();
        info_.chr.clear();
        if (chr_rom_->empty()) {
            chr_ram_ = true;
            chr_rom_->assign(0x2000, 0);
        }
        prg_ram_.assign(std::max<size_t>(info_.prg_ram, 0x2000), 0);
    }
    // Copies (save states, rewind) share the ROM; CHR RAM is the machine's own.
    CartBase(const CartBase& o)
        : Mapper(o), info_(o.info_), prg_rom_(o.prg_rom_),
          chr_rom_(o.chr_ram_ ? std::make_shared<std::vector<uint8_t>>(*o.chr_rom_) : o.chr_rom_), chr_ram_(o.chr_ram_),
          prg_ram_(o.prg_ram_) {}
    CartBase& operator=(const CartBase&) = delete;
    const uint8_t* chr_rom(size_t* size) const override {
        *size = chr_ram_ ? 0 : chr_rom_->size();
        return chr_ram_ ? nullptr : chr_rom_->data();
    }
    size_t state_bytes() const override { return sizeof(*this) + prg_ram_.size() + (chr_ram_ ? chr_rom_->size() : 0); }
    uint8_t* work_ram() override { return prg_ram_.data(); }
    size_t work_ram_size() const override { return prg_ram_.size(); }
    uint8_t* prg_rom(size_t* size) override {
        *size = (*prg_rom_).size();
        return (*prg_rom_).data();
    }
    std::vector<uint8_t> save_data() const override { return info_.battery ? prg_ram_ : std::vector<uint8_t>{}; }
    bool load_save_data(const std::vector<uint8_t>& d) override {
        if (!info_.battery || d.size() != prg_ram_.size()) return false;
        prg_ram_ = d;
        return true;
    }

protected:
    uint8_t prg_at(size_t bank8k, uint16_t addr) const {
        const size_t banks = (*prg_rom_).size() / 0x2000;
        return (*prg_rom_)[(bank8k % banks) * 0x2000 + (addr & 0x1FFF)];
    }
    uint8_t& chr_at(size_t bank1k, uint16_t addr) {
        const size_t banks = (*chr_rom_).size() / 0x400;
        return (*chr_rom_)[(bank1k % banks) * 0x400 + (addr & 0x3FF)];
    }
    CartInfo info_;  // (its prg and chr moved into prg_rom_ and chr_rom_)
    std::shared_ptr<std::vector<uint8_t>> prg_rom_, chr_rom_;  // (chr_rom_: CHR RAM if chr_ram_)
    bool chr_ram_ = false;
    std::vector<uint8_t> prg_ram_;
};

// ---------------------------------------------------------------------------
class Nrom final : public CartBase {
public:
    using CartBase::CartBase;
    std::unique_ptr<Mapper> clone() const override { return std::make_unique<Nrom>(*this); }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x8000) return (*prg_rom_)[(addr - 0x8000) % (*prg_rom_).size()];
        if (addr >= 0x6000) return prg_ram_[addr - 0x6000];
        return open_bus;
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x6000 && addr < 0x8000) prg_ram_[addr - 0x6000] = v;
    }
    uint8_t chr_read(uint16_t addr) override { return (*chr_rom_)[addr & 0x1FFF]; }
    void chr_write(uint16_t addr, uint8_t v) override {
        if (chr_ram_) (*chr_rom_)[addr & 0x1FFF] = v;
    }
    int32_t prg_offset(uint16_t addr) const override {
        return addr >= 0x8000 ? int32_t((addr - 0x8000) % (*prg_rom_).size()) : -1;
    }
};

// ---------------------------------------------------------------------------
class Mmc1 final : public CartBase {
public:
    using CartBase::CartBase;
    std::unique_ptr<Mapper> clone() const override { return std::make_unique<Mmc1>(*this); }
    void power() override {
        shift_ = 0x10;
        control_ = 0x0C;
        chr0_ = chr1_ = prg_ = 0;
        last_write_cycle_ = ~0ull;
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x8000) return (*prg_rom_)[prg_index(addr)];
        if (addr >= 0x6000) return (prg_ & 0x10) ? open_bus : prg_ram_[addr - 0x6000];
        return open_bus;
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) {
            if (addr >= 0x6000 && !(prg_ & 0x10)) prg_ram_[addr - 0x6000] = v;
            return;
        }
        // Writes on consecutive CPU cycles (RMW instructions) are ignored after the first.
        const uint64_t now = cpu_cycles ? *cpu_cycles : 0;
        const bool consecutive = now == last_write_cycle_ + 1;
        last_write_cycle_ = now;
        if (consecutive) return;
        if (v & 0x80) {
            shift_ = 0x10;
            control_ |= 0x0C;
            return;
        }
        const bool full = shift_ & 1;
        shift_ = uint8_t((shift_ >> 1) | ((v & 1) << 4));
        if (!full) return;
        const uint8_t val = shift_;
        shift_ = 0x10;
        switch ((addr >> 13) & 3) {
            case 0:
                control_ = val;
                switch (val & 3) {
                    case 0: mirroring = Mirroring::SingleA; break;
                    case 1: mirroring = Mirroring::SingleB; break;
                    case 2: mirroring = Mirroring::Vertical; break;
                    case 3: mirroring = Mirroring::Horizontal; break;
                }
                break;
            case 1: chr0_ = val; break;
            case 2: chr1_ = val; break;
            case 3: prg_ = val; break;
        }
    }
    uint8_t chr_read(uint16_t addr) override { return (*chr_rom_)[chr_index(addr)]; }
    void chr_write(uint16_t addr, uint8_t v) override {
        if (chr_ram_) (*chr_rom_)[chr_index(addr)] = v;
    }
    uint64_t chr_key() const override { return uint64_t(control_ & 0x10) << 16 | uint64_t(chr0_) << 8 | chr1_; }
    int32_t prg_offset(uint16_t addr) const override { return addr >= 0x8000 ? int32_t(prg_index(addr)) : -1; }

private:
    size_t prg_index(uint16_t addr) const {
        const size_t banks16 = (*prg_rom_).size() / 0x4000;
        size_t bank;
        switch ((control_ >> 2) & 3) {
            case 0: case 1: bank = (prg_ & 0x0E) + ((addr >= 0xC000) ? 1 : 0); break;
            case 2: bank = addr >= 0xC000 ? (prg_ & 0x0F) : 0; break;
            default: bank = addr >= 0xC000 ? banks16 - 1 : (prg_ & 0x0F); break;
        }
        return (bank % banks16) * 0x4000 + (addr & 0x3FFF);
    }
    size_t chr_index(uint16_t addr) const {
        const size_t banks4 = (*chr_rom_).size() / 0x1000;
        size_t bank;
        if (control_ & 0x10) bank = (addr & 0x1000) ? chr1_ : chr0_;
        else bank = (chr0_ & 0x1E) + ((addr & 0x1000) ? 1 : 0);
        return (bank % banks4) * 0x1000 + (addr & 0x0FFF);
    }
    uint8_t shift_ = 0x10, control_ = 0x0C, chr0_ = 0, chr1_ = 0, prg_ = 0;
    uint64_t last_write_cycle_ = ~0ull;
};

// ---------------------------------------------------------------------------
class Mmc3 final : public CartBase {
public:
    using CartBase::CartBase;
    std::unique_ptr<Mapper> clone() const override { return std::make_unique<Mmc3>(*this); }
    void power() override {
        select_ = 0;
        std::fill(std::begin(regs_), std::end(regs_), 0);
        regs_[6] = 0;
        regs_[7] = 1;
        irq_latch_ = irq_counter_ = 0;
        irq_reload_ = irq_enabled_ = irq_ = false;
        ram_enabled_ = true;
        ram_protect_ = false;
        a12_ = false;
        a12_low_since_ = 0;
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x8000) return prg_at(prg_bank(addr), addr);
        if (addr >= 0x6000) return ram_enabled_ ? prg_ram_[addr - 0x6000] : open_bus;
        return open_bus;
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) {
            if (addr >= 0x6000 && ram_enabled_ && !ram_protect_) prg_ram_[addr - 0x6000] = v;
            return;
        }
        const bool odd = addr & 1;
        switch (addr & 0xE000) {
            case 0x8000:
                if (!odd) select_ = v;
                else regs_[select_ & 7] = v;
                break;
            case 0xA000:
                if (!odd) {
                    if (mirroring != Mirroring::FourScreen)
                        mirroring = (v & 1) ? Mirroring::Horizontal : Mirroring::Vertical;
                } else {
                    ram_enabled_ = v & 0x80;
                    ram_protect_ = v & 0x40;
                }
                break;
            case 0xC000:
                if (!odd) irq_latch_ = v;
                else { irq_counter_ = 0; irq_reload_ = true; }
                break;
            case 0xE000:
                if (!odd) { irq_enabled_ = false; irq_ = false; }
                else irq_enabled_ = true;
                break;
        }
    }
    uint8_t chr_read(uint16_t addr) override { return chr_at(chr_bank(addr), addr); }
    uint64_t chr_key() const override {
        uint64_t k = select_ & 0x80;
        for (int i = 0; i < 6; ++i) k = k << 8 | regs_[i];
        return k;
    }
    void chr_write(uint16_t addr, uint8_t v) override {
        if (chr_ram_) chr_at(chr_bank(addr), addr) = v;
    }
    void ppu_bus_notify(uint16_t addr) override {
        const bool a12 = addr & 0x1000;
        const uint64_t now = ppu_dots ? *ppu_dots : 0;
        if (a12 && !a12_) {
            // Rising edge counts only after A12 stayed low for a while (the M2 filter).
            if (now - a12_low_since_ >= 10) clock_irq();
        } else if (!a12 && a12_) {
            a12_low_since_ = now;
        }
        a12_ = a12;
    }
    bool irq() const override { return irq_; }
    int32_t prg_offset(uint16_t addr) const override {
        if (addr < 0x8000) return -1;
        const size_t banks = (*prg_rom_).size() / 0x2000;
        return int32_t((prg_bank(addr) % banks) * 0x2000 + (addr & 0x1FFF));
    }

private:
    size_t prg_bank(uint16_t addr) const {
        const size_t last = (*prg_rom_).size() / 0x2000 - 1;
        const bool mode = select_ & 0x40;
        switch ((addr >> 13) & 3) {
            case 0: return mode ? last - 1 : regs_[6] & 0x3F;
            case 1: return regs_[7] & 0x3F;
            case 2: return mode ? regs_[6] & 0x3F : last - 1;
            default: return last;
        }
    }
    size_t chr_bank(uint16_t addr) const {
        unsigned a = addr & 0x1FFF;
        if (select_ & 0x80) a ^= 0x1000;
        const unsigned slot = a >> 10;  // 1 KB slot 0-7
        switch (slot) {
            case 0: return regs_[0] & 0xFE;
            case 1: return regs_[0] | 1;
            case 2: return regs_[1] & 0xFE;
            case 3: return regs_[1] | 1;
            default: return regs_[slot - 2];
        }
    }
    void clock_irq() {
        if (irq_counter_ == 0 || irq_reload_) {
            irq_counter_ = irq_latch_;
            irq_reload_ = false;
        } else {
            --irq_counter_;
        }
        if (irq_counter_ == 0 && irq_enabled_) irq_ = true;
    }

    uint8_t select_ = 0;
    uint8_t regs_[8] = {};
    uint8_t irq_latch_ = 0, irq_counter_ = 0;
    bool irq_reload_ = false, irq_enabled_ = false, irq_ = false;
    bool ram_enabled_ = true, ram_protect_ = false;
    bool a12_ = false;
    uint64_t a12_low_since_ = 0;
};

}  // namespace

bool parse_ines(const std::vector<uint8_t>& f, CartInfo& out, std::string* error) {
    auto fail = [&](const char* m) {
        if (error) *error = m;
        return false;
    };
    if (f.size() < 16 || std::memcmp(f.data(), "NES\x1a", 4) != 0) return fail("not an iNES file");
    const bool nes2 = (f[7] & 0x0C) == 0x08;
    size_t prg = size_t(f[4]) * 0x4000, chr = size_t(f[5]) * 0x2000;
    if (nes2) {
        prg += size_t(f[9] & 0x0F) << 22;
        chr += size_t(f[9] >> 4) << 21;
    }
    size_t off = 16 + ((f[6] & 0x04) ? 512 : 0);
    if (f.size() < off + prg + chr) return fail("file is truncated");
    out = CartInfo{};
    out.mapper = (f[6] >> 4) | (f[7] & 0xF0) | (nes2 ? ((f[8] & 0x0F) << 8) : 0);
    out.mirroring = (f[6] & 0x08) ? Mirroring::FourScreen : (f[6] & 1) ? Mirroring::Vertical : Mirroring::Horizontal;
    out.battery = f[6] & 0x02;
    out.prg.assign(f.begin() + long(off), f.begin() + long(off + prg));
    out.chr.assign(f.begin() + long(off + prg), f.begin() + long(off + prg + chr));
    return true;
}

std::unique_ptr<Mapper> make_mapper(CartInfo info, std::string* error) {
    std::unique_ptr<Mapper> m;
    if (info.fds) {
        m = make_fds(std::move(info), error);
        return m;
    }
    if (info.prg.empty() || info.prg.size() % 0x2000) {
        if (error) *error = "bad PRG size";
        return nullptr;
    }
    switch (info.mapper) {
        case 0: m = std::make_unique<Nrom>(std::move(info)); break;
        case 1: m = std::make_unique<Mmc1>(std::move(info)); break;
        case 4: m = std::make_unique<Mmc3>(std::move(info)); break;
        default:
            if (error) *error = "unsupported mapper " + std::to_string(info.mapper);
            return nullptr;
    }
    return m;
}

}  // namespace smbg::nes
