#include "nes/cpu.hpp"

#include "nes/nes.hpp"

namespace smbg::nes {
namespace {

enum Mode : uint8_t { IMP, ACC, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IZX, IZY, REL, IND };

enum Op : uint8_t {
    ADC, AND, ASL, BCC, BCS, BEQ, BIT, BMI, BNE, BPL, BRK, BVC, BVS, CLC, CLD, CLI, CLV, CMP, CPX,
    CPY, DEC, DEX, DEY, EOR, INC, INX, INY, JMP, JSR, LDA, LDX, LDY, LSR, NOP, ORA, PHA, PHP, PLA,
    PLP, ROL, ROR, RTI, RTS, SBC, SEC, SED, SEI, STA, STX, STY, TAX, TAY, TSX, TXA, TXS, TYA,
    // unofficial
    ALR, ANC, ARR, AXS, DCP, ISC, KIL, LAS, LAX, RLA, RRA, SAX, SHA, SHX, SHY, SLO, SRE, TAS, XAA,
};

// clang-format off
constexpr Op kOp[256] = {
/*0*/ BRK,ORA,KIL,SLO,NOP,ORA,ASL,SLO,PHP,ORA,ASL,ANC,NOP,ORA,ASL,SLO,
/*1*/ BPL,ORA,KIL,SLO,NOP,ORA,ASL,SLO,CLC,ORA,NOP,SLO,NOP,ORA,ASL,SLO,
/*2*/ JSR,AND,KIL,RLA,BIT,AND,ROL,RLA,PLP,AND,ROL,ANC,BIT,AND,ROL,RLA,
/*3*/ BMI,AND,KIL,RLA,NOP,AND,ROL,RLA,SEC,AND,NOP,RLA,NOP,AND,ROL,RLA,
/*4*/ RTI,EOR,KIL,SRE,NOP,EOR,LSR,SRE,PHA,EOR,LSR,ALR,JMP,EOR,LSR,SRE,
/*5*/ BVC,EOR,KIL,SRE,NOP,EOR,LSR,SRE,CLI,EOR,NOP,SRE,NOP,EOR,LSR,SRE,
/*6*/ RTS,ADC,KIL,RRA,NOP,ADC,ROR,RRA,PLA,ADC,ROR,ARR,JMP,ADC,ROR,RRA,
/*7*/ BVS,ADC,KIL,RRA,NOP,ADC,ROR,RRA,SEI,ADC,NOP,RRA,NOP,ADC,ROR,RRA,
/*8*/ NOP,STA,NOP,SAX,STY,STA,STX,SAX,DEY,NOP,TXA,XAA,STY,STA,STX,SAX,
/*9*/ BCC,STA,KIL,SHA,STY,STA,STX,SAX,TYA,STA,TXS,TAS,SHY,STA,SHX,SHA,
/*A*/ LDY,LDA,LDX,LAX,LDY,LDA,LDX,LAX,TAY,LDA,TAX,LAX,LDY,LDA,LDX,LAX,
/*B*/ BCS,LDA,KIL,LAX,LDY,LDA,LDX,LAX,CLV,LDA,TSX,LAS,LDY,LDA,LDX,LAX,
/*C*/ CPY,CMP,NOP,DCP,CPY,CMP,DEC,DCP,INY,CMP,DEX,AXS,CPY,CMP,DEC,DCP,
/*D*/ BNE,CMP,KIL,DCP,NOP,CMP,DEC,DCP,CLD,CMP,NOP,DCP,NOP,CMP,DEC,DCP,
/*E*/ CPX,SBC,NOP,ISC,CPX,SBC,INC,ISC,INX,SBC,NOP,SBC,CPX,SBC,INC,ISC,
/*F*/ BEQ,SBC,KIL,ISC,NOP,SBC,INC,ISC,SED,SBC,NOP,ISC,NOP,SBC,INC,ISC,
};

constexpr Mode kMode[256] = {
/*0*/ IMP,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,ABS,ABS,ABS,ABS,
/*1*/ REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
/*2*/ ABS,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,ABS,ABS,ABS,ABS,
/*3*/ REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
/*4*/ IMP,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,ABS,ABS,ABS,ABS,
/*5*/ REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
/*6*/ IMP,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,IND,ABS,ABS,ABS,
/*7*/ REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
/*8*/ IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS,
/*9*/ REL,IZY,IMP,IZY,ZPX,ZPX,ZPY,ZPY,IMP,ABY,IMP,ABY,ABX,ABX,ABY,ABY,
/*A*/ IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS,
/*B*/ REL,IZY,IMP,IZY,ZPX,ZPX,ZPY,ZPY,IMP,ABY,IMP,ABY,ABX,ABX,ABY,ABY,
/*C*/ IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS,
/*D*/ REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
/*E*/ IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS,
/*F*/ REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
};
// clang-format on

enum Kind : uint8_t { K_READ, K_WRITE, K_RMW, K_OTHER };

constexpr Kind kind_of(Op op) {
    switch (op) {
        case LDA: case LDX: case LDY: case LAX: case EOR: case AND: case ORA: case ADC: case SBC:
        case CMP: case CPX: case CPY: case BIT: case NOP: case LAS: case ANC: case ALR: case ARR:
        case AXS: case XAA:
            return K_READ;
        case STA: case STX: case STY: case SAX:
            return K_WRITE;
        case ASL: case LSR: case ROL: case ROR: case INC: case DEC: case SLO: case RLA: case SRE:
        case RRA: case DCP: case ISC:
            return K_RMW;
        default:
            return K_OTHER;
    }
}

}  // namespace

uint8_t Cpu::rd(uint16_t a) { return bus_->cpu_read(a); }
void Cpu::wr(uint16_t a, uint8_t v) { bus_->cpu_write(a, v); }

void Cpu::power() {
    a = x = y = 0;
    s = 0x00;
    p = 0x24;
    jammed_ = false;
    need_nmi_ = prev_need_nmi_ = nmi_prev_line_ = false;
    run_irq_ = prev_run_irq_ = false;
    reset();
}

void Cpu::reset() {
    // 7-cycle reset sequence: two dummy reads, three suppressed pushes, vector fetch.
    jammed_ = false;
    rd(pc);
    rd(pc);
    rd(0x100 | s--);
    rd(0x100 | s--);
    rd(0x100 | s--);
    p |= I;
    const uint8_t lo = rd(0xFFFC);
    const uint8_t hi = rd(0xFFFD);
    pc = uint16_t(lo | (hi << 8));
}

void Cpu::interrupt() {
    rd(pc);
    rd(pc);
    push(uint8_t(pc >> 8));
    push(uint8_t(pc));
    // Vector is chosen after the pushes, so an NMI can hijack an IRQ/BRK.
    const bool nmi = need_nmi_;
    push(uint8_t((p | U) & ~B));
    p |= I;
    uint16_t vec = 0xFFFE;
    if (nmi) {
        need_nmi_ = false;
        vec = 0xFFFA;
    }
    const uint8_t lo = rd(vec);
    const uint8_t hi = rd(uint16_t(vec + 1));
    pc = uint16_t(lo | (hi << 8));
    // The interrupt sequence itself must not immediately re-trigger.
    prev_need_nmi_ = false;
    prev_run_irq_ = false;
}

void Cpu::step() {
    if (jammed_) {
        rd(0xFFFF);  // keep the machine running so the frame still completes
        return;
    }
    if (on_exec) on_exec(on_exec_ctx, pc);
    execute(fetch());
    if (prev_need_nmi_ || prev_run_irq_) interrupt();
}

void Cpu::adc(uint8_t v) {
    const unsigned sum = unsigned(a) + v + (p & C);
    const uint8_t r = uint8_t(sum);
    p = uint8_t((p & ~(C | V)) | (sum > 0xFF ? C : 0) | ((~(a ^ v) & (a ^ r) & 0x80) ? V : 0));
    a = r;
    set_zn(a);
}

void Cpu::cmp(uint8_t r, uint8_t v) {
    const uint8_t d = uint8_t(r - v);
    p = uint8_t((p & ~C) | (r >= v ? C : 0));
    set_zn(d);
}

uint8_t Cpu::asl(uint8_t v) {
    p = uint8_t((p & ~C) | (v >> 7));
    v = uint8_t(v << 1);
    set_zn(v);
    return v;
}
uint8_t Cpu::lsr(uint8_t v) {
    p = uint8_t((p & ~C) | (v & 1));
    v >>= 1;
    set_zn(v);
    return v;
}
uint8_t Cpu::rol(uint8_t v) {
    const uint8_t c = p & C;
    p = uint8_t((p & ~C) | (v >> 7));
    v = uint8_t((v << 1) | c);
    set_zn(v);
    return v;
}
uint8_t Cpu::ror(uint8_t v) {
    const uint8_t c = uint8_t((p & C) << 7);
    p = uint8_t((p & ~C) | (v & 1));
    v = uint8_t((v >> 1) | c);
    set_zn(v);
    return v;
}

void Cpu::branch(bool cond) {
    const int8_t off = int8_t(fetch());
    if (!cond) return;
    const uint16_t target = uint16_t(pc + off);
    if ((target ^ pc) & 0xFF00) {
        rd(pc);
        rd(uint16_t((pc & 0xFF00) | (target & 0xFF)));
    } else {
        // A taken branch without a page cross ignores an IRQ that appears during its last cycle.
        if (run_irq_ && !prev_run_irq_) run_irq_ = false;
        rd(pc);
    }
    pc = target;
}

void Cpu::execute(uint8_t opcode) {
    const Op op = kOp[opcode];
    const Mode mode = kMode[opcode];
    const Kind kind = kind_of(op);

    // ---- Effective address (with the real dummy accesses) -----------------------------
    uint16_t addr = 0;
    uint16_t base = 0;  // pre-index address, for SHA/SHX/SHY/TAS
    const bool always_dummy = kind != K_READ;  // writes and RMW always take the fixup cycle
    switch (mode) {
        case IMP:
        case ACC:
            if (op != BRK && op != RTI && op != RTS && op != PHA && op != PHP && op != PLA &&
                op != PLP && op != KIL)
                rd(pc);  // dummy read of the next byte
            break;
        case IMM: addr = pc++; break;
        case ZP: addr = fetch(); break;
        case ZPX: { const uint8_t b = fetch(); rd(b); addr = uint8_t(b + x); break; }
        case ZPY: { const uint8_t b = fetch(); rd(b); addr = uint8_t(b + y); break; }
        case ABS:
            if (op == JSR || op == JMP) break;  // handled below
            addr = fetch();
            addr |= uint16_t(fetch() << 8);
            break;
        case ABX:
        case ABY: {
            base = fetch();
            base |= uint16_t(fetch() << 8);
            addr = uint16_t(base + (mode == ABX ? x : y));
            if (always_dummy || ((addr ^ base) & 0xFF00)) rd(uint16_t((base & 0xFF00) | (addr & 0xFF)));
            break;
        }
        case IZX: {
            uint8_t b = fetch();
            rd(b);
            b = uint8_t(b + x);
            addr = rd(b);
            addr |= uint16_t(rd(uint8_t(b + 1)) << 8);
            break;
        }
        case IZY: {
            const uint8_t b = fetch();
            base = rd(b);
            base |= uint16_t(rd(uint8_t(b + 1)) << 8);
            addr = uint16_t(base + y);
            if (always_dummy || ((addr ^ base) & 0xFF00)) rd(uint16_t((base & 0xFF00) | (addr & 0xFF)));
            break;
        }
        case REL:
        case IND:
            break;  // handled by the instruction
    }

    // ---- Read-modify-write ----------------------------------------------------------------
    if (kind == K_RMW) {
        uint8_t v;
        if (mode == ACC) {
            v = a;
        } else {
            v = rd(addr);
            wr(addr, v);  // dummy write of the unmodified value
        }
        switch (op) {
            case ASL: v = asl(v); break;
            case LSR: v = lsr(v); break;
            case ROL: v = rol(v); break;
            case ROR: v = ror(v); break;
            case INC: v = uint8_t(v + 1); set_zn(v); break;
            case DEC: v = uint8_t(v - 1); set_zn(v); break;
            case SLO: v = asl(v); a |= v; set_zn(a); break;
            case RLA: v = rol(v); a &= v; set_zn(a); break;
            case SRE: v = lsr(v); a ^= v; set_zn(a); break;
            case RRA: v = ror(v); adc(v); break;
            case DCP: v = uint8_t(v - 1); cmp(a, v); break;
            case ISC: v = uint8_t(v + 1); adc(uint8_t(~v)); break;
            default: break;
        }
        if (mode == ACC)
            a = v;
        else
            wr(addr, v);
        return;
    }

    // ---- Reads --------------------------------------------------------------------------
    if (kind == K_READ) {
        if (mode == IMP) return;  // implied NOPs: the dummy read above was the whole thing
        const uint8_t v = rd(addr);
        switch (op) {
            case LDA: a = v; set_zn(a); break;
            case LDX: x = v; set_zn(x); break;
            case LDY: y = v; set_zn(y); break;
            case LAX: a = x = v; set_zn(a); break;
            case EOR: a ^= v; set_zn(a); break;
            case AND: a &= v; set_zn(a); break;
            case ORA: a |= v; set_zn(a); break;
            case ADC: adc(v); break;
            case SBC: adc(uint8_t(~v)); break;
            case CMP: cmp(a, v); break;
            case CPX: cmp(x, v); break;
            case CPY: cmp(y, v); break;
            case BIT:
                p = uint8_t((p & ~(Z | V | N)) | ((a & v) ? 0 : Z) | (v & (V | N)));
                break;
            case NOP: break;
            case LAS: a = x = s = uint8_t(v & s); set_zn(a); break;
            case ANC: a &= v; set_zn(a); p = uint8_t((p & ~C) | ((a & 0x80) ? C : 0)); break;
            case ALR: a &= v; a = lsr(a); break;
            case ARR: {
                a &= v;
                a = uint8_t((a >> 1) | ((p & C) << 7));
                set_zn(a);
                p = uint8_t((p & ~(C | V)) | ((a & 0x40) ? C : 0) | (((a >> 6) ^ (a >> 5)) & 1 ? V : 0));
                break;
            }
            case AXS: {
                const uint8_t t = uint8_t(a & x);
                p = uint8_t((p & ~C) | (t >= v ? C : 0));
                x = uint8_t(t - v);
                set_zn(x);
                break;
            }
            case XAA: a = uint8_t((a | 0xEE) & x & v); set_zn(a); break;
            default: break;
        }
        return;
    }

    // ---- Writes -------------------------------------------------------------------------
    if (kind == K_WRITE) {
        uint8_t v = 0;
        switch (op) {
            case STA: v = a; break;
            case STX: v = x; break;
            case STY: v = y; break;
            case SAX: v = uint8_t(a & x); break;
            default: break;
        }
        wr(addr, v);
        return;
    }

    // ---- Everything else ------------------------------------------------------------------
    auto unstable_store = [&](uint8_t reg) {
        // SHA/SHX/SHY/TAS: value is ANDed with (high byte of base + 1); on a page cross
        // the written value also replaces the address high byte.
        const uint8_t v = uint8_t(reg & ((base >> 8) + 1));
        uint16_t target = addr;
        if ((base ^ addr) & 0xFF00) target = uint16_t((v << 8) | (addr & 0xFF));
        wr(target, v);
    };

    switch (op) {
        case BPL: branch(!(p & N)); break;
        case BMI: branch(p & N); break;
        case BVC: branch(!(p & V)); break;
        case BVS: branch(p & V); break;
        case BCC: branch(!(p & C)); break;
        case BCS: branch(p & C); break;
        case BNE: branch(!(p & Z)); break;
        case BEQ: branch(p & Z); break;

        case CLC: p &= ~C; break;
        case SEC: p |= C; break;
        case CLI: p &= ~I; break;
        case SEI: p |= I; break;
        case CLV: p &= ~V; break;
        case CLD: p &= ~D; break;
        case SED: p |= D; break;

        case TAX: x = a; set_zn(x); break;
        case TAY: y = a; set_zn(y); break;
        case TXA: a = x; set_zn(a); break;
        case TYA: a = y; set_zn(a); break;
        case TSX: x = s; set_zn(x); break;
        case TXS: s = x; break;
        case INX: x++; set_zn(x); break;
        case INY: y++; set_zn(y); break;
        case DEX: x--; set_zn(x); break;
        case DEY: y--; set_zn(y); break;

        case PHA: rd(pc); push(a); break;
        case PHP: rd(pc); push(p | B | U); break;
        case PLA: rd(pc); rd(0x100 | s); a = pull(); set_zn(a); break;
        case PLP: rd(pc); rd(0x100 | s); p = uint8_t((pull() & ~B) | U); break;

        case JSR: {
            const uint8_t lo = fetch();
            rd(0x100 | s);
            push(uint8_t(pc >> 8));
            push(uint8_t(pc));
            const uint8_t hi = fetch();
            pc = uint16_t(lo | (hi << 8));
            break;
        }
        case RTS: {
            rd(pc);
            rd(0x100 | s);
            const uint8_t lo = pull();
            const uint8_t hi = pull();
            pc = uint16_t(lo | (hi << 8));
            rd(pc++);
            break;
        }
        case RTI: {
            rd(pc);
            rd(0x100 | s);
            p = uint8_t((pull() & ~B) | U);
            const uint8_t lo = pull();
            const uint8_t hi = pull();
            pc = uint16_t(lo | (hi << 8));
            break;
        }
        case JMP:
            if (mode == ABS) {
                const uint8_t lo = fetch();
                const uint8_t hi = fetch();
                pc = uint16_t(lo | (hi << 8));
            } else {
                uint16_t ptr = fetch();
                ptr |= uint16_t(fetch() << 8);
                const uint8_t lo = rd(ptr);
                const uint8_t hi = rd(uint16_t((ptr & 0xFF00) | ((ptr + 1) & 0xFF)));  // page wrap bug
                pc = uint16_t(lo | (hi << 8));
            }
            break;
        case BRK: {
            fetch();  // padding byte
            push(uint8_t(pc >> 8));
            push(uint8_t(pc));
            const bool nmi = need_nmi_;
            push(p | B | U);
            p |= I;
            uint16_t vec = 0xFFFE;
            if (nmi) {
                need_nmi_ = false;
                vec = 0xFFFA;
            }
            const uint8_t lo = rd(vec);
            const uint8_t hi = rd(uint16_t(vec + 1));
            pc = uint16_t(lo | (hi << 8));
            prev_need_nmi_ = false;
            prev_run_irq_ = false;
            break;
        }

        case SHA: unstable_store(uint8_t(a & x)); break;
        case SHX: unstable_store(x); break;
        case SHY: unstable_store(y); break;
        case TAS: s = uint8_t(a & x); unstable_store(s); break;

        case KIL: jammed_ = true; break;
        default: break;
    }
}

}  // namespace smbg::nes
