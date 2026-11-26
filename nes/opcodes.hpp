#pragma once
// 6502 opcode tables shared by the interpreter (cpu.cpp), the runtime for recompiled
// code (runtime/nes) and the recompiler (tools/recomp6502), so all three decode alike.
#include <cstdint>

namespace smbg::nes::op6502 {

enum Mode : uint8_t { IMP, ACC, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IZX, IZY, REL, IND };

enum Op : uint8_t {
    ADC, AND, ASL, BCC, BCS, BEQ, BIT, BMI, BNE, BPL, BRK, BVC, BVS, CLC, CLD, CLI, CLV, CMP, CPX,
    CPY, DEC, DEX, DEY, EOR, INC, INX, INY, JMP, JSR, LDA, LDX, LDY, LSR, NOP, ORA, PHA, PHP, PLA,
    PLP, ROL, ROR, RTI, RTS, SBC, SEC, SED, SEI, STA, STX, STY, TAX, TAY, TSX, TXA, TXS, TYA,
    // unofficial
    ALR, ANC, ARR, AXS, DCP, ISC, KIL, LAS, LAX, RLA, RRA, SAX, SHA, SHX, SHY, SLO, SRE, TAS, XAA,
};

// clang-format off
inline constexpr Op kOp[256] = {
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

inline constexpr Mode kMode[256] = {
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

inline constexpr Kind kind_of(Op op) {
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


// Instruction length in bytes for an addressing mode.
constexpr int length_of(Mode m) {
    switch (m) {
        case IMP: case ACC: return 1;
        case IMM: case ZP: case ZPX: case ZPY: case IZX: case IZY: case REL: return 2;
        default: return 3;  // ABS, ABX, ABY, IND
    }
}

}  // namespace smbg::nes::op6502
