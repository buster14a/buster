// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The x86-64 instructions of wf_equiv (#6249), which includes this file: how llvm-objdump writes them (eq_decode), and what
// each one does to the registers, the flags and memory (eq_step). With values that are constants eq_step computes, and
// tests/compiler/equiv_test.c compares that with the processor.
//
// Only what clang -O0 and our compilers make for general registers and scalar floating point is here, with the vector moves and
// logic they need for that. Any other instruction leaves the function undecided, with its name.
#pragma once

#define BUSTER_EQ_NO_REG 16u
#define BUSTER_EQ_RIP 17u

enum
{
    EQ_RAX,
    EQ_RCX,
    EQ_RDX,
    EQ_RBX,
    EQ_RSP,
    EQ_RBP,
    EQ_RSI,
    EQ_RDI,
};

typedef struct EqOperand EqOperand;
struct EqOperand
{
    int64_t value; // the immediate or the displacement
    uint32_t rel;  // 1 more than the relocation of its field, or 0
    char kind;     // 'r' general register, 'x' vector register, 'i' immediate, 'm' memory
    uint8_t reg;
    uint8_t width; // of a general register, in bits
    uint8_t base;
    uint8_t index;
    uint8_t scale; // as a shift
    bool high;     // ah, ch, dh or bh
    bool fs;       // from the thread pointer on
};

enum EqX86
{
    EQ_X_UNKNOWN,
    EQ_X_NOP,
    EQ_X_MOV,
    EQ_X_MOVZX,
    EQ_X_MOVSX,
    EQ_X_LEA,
    EQ_X_ADD,
    EQ_X_ADC,
    EQ_X_SUB,
    EQ_X_SBB,
    EQ_X_AND,
    EQ_X_OR,
    EQ_X_XOR,
    EQ_X_CMP,
    EQ_X_TEST,
    EQ_X_NEG,
    EQ_X_NOT,
    EQ_X_INC,
    EQ_X_DEC,
    EQ_X_SHL,
    EQ_X_SHR,
    EQ_X_SAR,
    EQ_X_ROL,
    EQ_X_ROR,
    EQ_X_SHLD,
    EQ_X_SHRD,
    EQ_X_IMUL,
    EQ_X_MUL,
    EQ_X_DIV,
    EQ_X_IDIV,
    EQ_X_EXTEND_A, // cbtw, cwtl, cltq
    EQ_X_EXTEND_D, // cwtd, cltd, cqto
    EQ_X_BSF,
    EQ_X_BSR,
    EQ_X_TZCNT,
    EQ_X_LZCNT,
    EQ_X_POPCNT, // the first of eq_step_bits
    EQ_X_ANDN,
    EQ_X_BEXTR,
    EQ_X_BLSI,
    EQ_X_BLSMSK,
    EQ_X_BLSR,
    EQ_X_BZHI,
    EQ_X_MULX,
    EQ_X_PDEP,
    EQ_X_PEXT,
    EQ_X_RORX,
    EQ_X_SARX,
    EQ_X_SHLX,
    EQ_X_SHRX, // the last
    EQ_X_BSWAP,
    EQ_X_BT,
    EQ_X_XCHG,
    EQ_X_PUSH,
    EQ_X_POP,
    EQ_X_LEAVE,
    EQ_X_SET,
    EQ_X_CMOV,
    EQ_X_J,
    EQ_X_JMP,
    EQ_X_CALL,
    EQ_X_RET,
    EQ_X_UD1,
    EQ_X_UD2,
    EQ_X_MOVS,
    EQ_X_STOS,
    EQ_X_FENCE,
    EQ_X_SYSCALL,
    EQ_X_HLT,
    EQ_X_XADD,
    EQ_X_CMPXCHG,
    EQ_X_MOVXMM,  // 16 bytes
    EQ_X_MOVLOW,  // movss, movsd: the low part alone between registers, zeros above from memory
    EQ_X_MOVD,    // movd, movq: zeros above
    EQ_X_FADD,
    EQ_X_FSUB,
    EQ_X_FMUL,
    EQ_X_FDIV,
    EQ_X_FSQRT,
    EQ_X_FCMP,
    EQ_X_STMXCSR,
    EQ_X_LDMXCSR,
    EQ_X_CVT_INT_F,
    EQ_X_CVT_F_INT,
    EQ_X_CVT_F_UINT,
    EQ_X_RINT_F_INT, // rounded as the processor is told
    EQ_X_CVT_F_F,
    EQ_X_PXOR,
    EQ_X_PAND,
    EQ_X_PANDN,
    EQ_X_POR,
    EQ_X_PCMPEQ,
    EQ_X_PADD,
    EQ_X_PSUB,
    EQ_X_PMOVMSKB,
    EQ_X_MOVMSK,
    EQ_X_UNPCKL,  // of lanes of 32 or 64 bits
    EQ_X_UNPCKH,
    EQ_X_MOVHL,
    EQ_X_PSHUFD,
    EQ_X_PSHUFLW,
    EQ_X_PSHUFHW,
    EQ_X_SHUFP,
    EQ_X_PCMPGT,
    EQ_X_PMULL,
    EQ_X_PMULUDQ,
    EQ_X_PSLL,
    EQ_X_PSRL,
    EQ_X_PSRA,
    EQ_X_PSLLDQ, // by bytes
    EQ_X_PSRLDQ,
    EQ_X_PEXTRW,
    EQ_X_PINSRW,
    EQ_X_MOVHALF, // of a vector register, the half in FROM, from or to memory
    EQ_X_FMASK,   // cmpltsd and the like
    EQ_X_BTS,
    EQ_X_BTR,
    EQ_X_BTC,
    EQ_X_CPUID,
    EQ_X_XGETBV,
    EQ_X_CMPXCHG16B,
    EQ_X_CVTTPS2DQ,
    EQ_X_WIDE, // one of tests/compiler/equiv_vector.c
};

typedef struct EqInsn EqInsn;
struct EqInsn
{
    EqOperand v[3]; // the last one is the result
    const char* name;
    const char* text; // its operands
    uint64_t addr;
    uint32_t size;
    uint32_t target; // of a jump: the place in its function, or UINT32_MAX
    uint32_t rel;    // of a call: 1 more than the relocation, or 0
    uint8_t op;
    uint8_t width;   // in bits
    uint8_t from;    // the width it extends or converts from
    uint8_t cc;
    uint8_t count;
    bool rep;
    bool lock;
    bool aligned; // its operand in memory must be a multiple of 16 bytes
};

// ---------------------------------------------------------------------------
// Reading
// ---------------------------------------------------------------------------

typedef struct EqName EqName;
struct EqName
{
    const char* text;
    uint8_t op;
    uint8_t width;
    uint8_t from;
};

// Names as they are.
static const EqName eq_names[] = {
    { "nop", EQ_X_NOP, 0u, 0u },
    { "nopw", EQ_X_NOP, 0u, 0u },
    { "nopl", EQ_X_NOP, 0u, 0u },
    { "endbr64", EQ_X_NOP, 0u, 0u },
    { "mfence", EQ_X_FENCE, 0u, 0u },
    { "pause", EQ_X_NOP, 0u, 0u },
    { "syscall", EQ_X_SYSCALL, 0u, 0u },
    { "hlt", EQ_X_HLT, 0u, 0u },
    { "movabsq", EQ_X_MOV, 64u, 0u },
    { "movslq", EQ_X_MOVSX, 64u, 32u },
    { "cbtw", EQ_X_EXTEND_A, 16u, 0u },
    { "cwtl", EQ_X_EXTEND_A, 32u, 0u },
    { "cltq", EQ_X_EXTEND_A, 64u, 0u },
    { "cwtd", EQ_X_EXTEND_D, 16u, 0u },
    { "cltd", EQ_X_EXTEND_D, 32u, 0u },
    { "cqto", EQ_X_EXTEND_D, 64u, 0u },
    { "pushq", EQ_X_PUSH, 64u, 0u },
    { "popq", EQ_X_POP, 64u, 0u },
    { "leave", EQ_X_LEAVE, 64u, 0u },
    { "jmp", EQ_X_JMP, 0u, 0u },
    { "jmpq", EQ_X_JMP, 0u, 0u },
    { "callq", EQ_X_CALL, 0u, 0u },
    { "retq", EQ_X_RET, 0u, 0u },
    { "ud1l", EQ_X_UD1, 0u, 0u },
    { "ud2", EQ_X_UD2, 0u, 0u },
    { "movaps", EQ_X_MOVXMM, 128u, 0u },
    { "movups", EQ_X_MOVXMM, 128u, 0u },
    { "movapd", EQ_X_MOVXMM, 128u, 0u },
    { "movupd", EQ_X_MOVXMM, 128u, 0u },
    { "movdqa", EQ_X_MOVXMM, 128u, 0u },
    { "movdqu", EQ_X_MOVXMM, 128u, 0u },
    { "movss", EQ_X_MOVLOW, 32u, 0u },
    { "movsd", EQ_X_MOVLOW, 64u, 0u },
    { "movd", EQ_X_MOVD, 32u, 0u },
    { "addss", EQ_X_FADD, 32u, 0u },
    { "addsd", EQ_X_FADD, 64u, 0u },
    { "subss", EQ_X_FSUB, 32u, 0u },
    { "subsd", EQ_X_FSUB, 64u, 0u },
    { "mulss", EQ_X_FMUL, 32u, 0u },
    { "mulsd", EQ_X_FMUL, 64u, 0u },
    { "divss", EQ_X_FDIV, 32u, 0u },
    { "divsd", EQ_X_FDIV, 64u, 0u },
    { "sqrtss", EQ_X_FSQRT, 32u, 0u },
    { "sqrtsd", EQ_X_FSQRT, 64u, 0u },
    { "vsqrtss", EQ_X_FSQRT, 32u, 0u },
    { "vsqrtsd", EQ_X_FSQRT, 64u, 0u },
    { "ucomiss", EQ_X_FCMP, 32u, 0u },
    { "ucomisd", EQ_X_FCMP, 64u, 0u },
    { "comiss", EQ_X_FCMP, 32u, 1u },
    { "comisd", EQ_X_FCMP, 64u, 1u },
    { "vucomiss", EQ_X_FCMP, 32u, 0u },
    { "vucomisd", EQ_X_FCMP, 64u, 0u },
    { "vcomiss", EQ_X_FCMP, 32u, 1u },
    { "vcomisd", EQ_X_FCMP, 64u, 1u },
    { "stmxcsr", EQ_X_STMXCSR, 32u, 0u },
    { "vstmxcsr", EQ_X_STMXCSR, 32u, 0u },
    { "ldmxcsr", EQ_X_LDMXCSR, 32u, 0u },
    { "vldmxcsr", EQ_X_LDMXCSR, 32u, 0u },
    { "cvtsi2ss", EQ_X_CVT_INT_F, 32u, 32u },
    { "cvtsi2sd", EQ_X_CVT_INT_F, 64u, 32u },
    { "cvtsi2ssl", EQ_X_CVT_INT_F, 32u, 32u },
    { "cvtsi2sdl", EQ_X_CVT_INT_F, 64u, 32u },
    { "cvtsi2ssq", EQ_X_CVT_INT_F, 32u, 64u },
    { "cvtsi2sdq", EQ_X_CVT_INT_F, 64u, 64u },
    { "vcvtsi2ss", EQ_X_CVT_INT_F, 32u, 32u },
    { "vcvtsi2sd", EQ_X_CVT_INT_F, 64u, 32u },
    { "vcvtsi2ssl", EQ_X_CVT_INT_F, 32u, 32u },
    { "vcvtsi2sdl", EQ_X_CVT_INT_F, 64u, 32u },
    { "vcvtsi2ssq", EQ_X_CVT_INT_F, 32u, 64u },
    { "vcvtsi2sdq", EQ_X_CVT_INT_F, 64u, 64u },
    { "cvttss2si", EQ_X_CVT_F_INT, 32u, 32u },
    { "cvttsd2si", EQ_X_CVT_F_INT, 32u, 64u },
    { "vcvttss2si", EQ_X_CVT_F_INT, 32u, 32u },
    { "vcvttsd2si", EQ_X_CVT_F_INT, 32u, 64u },
    { "vcvttss2usi", EQ_X_CVT_F_UINT, 32u, 32u },
    { "vcvttsd2usi", EQ_X_CVT_F_UINT, 32u, 64u },
    { "cvtss2si", EQ_X_RINT_F_INT, 32u, 32u },
    { "cvtsd2si", EQ_X_RINT_F_INT, 32u, 64u },
    { "vcvtss2si", EQ_X_RINT_F_INT, 32u, 32u },
    { "vcvtsd2si", EQ_X_RINT_F_INT, 32u, 64u },
    { "cvtss2sd", EQ_X_CVT_F_F, 64u, 32u },
    { "cvtsd2ss", EQ_X_CVT_F_F, 32u, 64u },
    { "vcvtss2sd", EQ_X_CVT_F_F, 64u, 32u },
    { "vcvtsd2ss", EQ_X_CVT_F_F, 32u, 64u },
    { "cvttps2dq", EQ_X_CVTTPS2DQ, 32u, 0u },
    { "cpuid", EQ_X_CPUID, 0u, 0u },
    { "xgetbv", EQ_X_XGETBV, 0u, 0u },
    { "cmpxchg16b", EQ_X_CMPXCHG16B, 128u, 0u },
    { "xorps", EQ_X_PXOR, 128u, 0u },
    { "xorpd", EQ_X_PXOR, 128u, 0u },
    { "pxor", EQ_X_PXOR, 128u, 0u },
    { "andps", EQ_X_PAND, 128u, 0u },
    { "andpd", EQ_X_PAND, 128u, 0u },
    { "pand", EQ_X_PAND, 128u, 0u },
    { "andnps", EQ_X_PANDN, 128u, 0u },
    { "andnpd", EQ_X_PANDN, 128u, 0u },
    { "pandn", EQ_X_PANDN, 128u, 0u },
    { "orps", EQ_X_POR, 128u, 0u },
    { "orpd", EQ_X_POR, 128u, 0u },
    { "por", EQ_X_POR, 128u, 0u },
    { "pcmpeqb", EQ_X_PCMPEQ, 8u, 0u },
    { "pcmpeqw", EQ_X_PCMPEQ, 16u, 0u },
    { "pcmpeqd", EQ_X_PCMPEQ, 32u, 0u },
    { "paddb", EQ_X_PADD, 8u, 0u },
    { "paddw", EQ_X_PADD, 16u, 0u },
    { "paddd", EQ_X_PADD, 32u, 0u },
    { "paddq", EQ_X_PADD, 64u, 0u },
    { "psubb", EQ_X_PSUB, 8u, 0u },
    { "psubw", EQ_X_PSUB, 16u, 0u },
    { "psubd", EQ_X_PSUB, 32u, 0u },
    { "psubq", EQ_X_PSUB, 64u, 0u },
    { "pmovmskb", EQ_X_PMOVMSKB, 32u, 0u },
    { "movmskps", EQ_X_MOVMSK, 32u, 32u },
    { "movmskpd", EQ_X_MOVMSK, 32u, 64u },
    { "unpcklps", EQ_X_UNPCKL, 32u, 0u },
    { "punpckldq", EQ_X_UNPCKL, 32u, 0u },
    { "unpcklpd", EQ_X_UNPCKL, 64u, 0u },
    { "punpcklqdq", EQ_X_UNPCKL, 64u, 0u },
    { "movlhps", EQ_X_UNPCKL, 64u, 0u },
    { "unpckhpd", EQ_X_UNPCKH, 64u, 0u },
    { "punpckhqdq", EQ_X_UNPCKH, 64u, 0u },
    { "movhlps", EQ_X_MOVHL, 64u, 0u },
    { "pshufd", EQ_X_PSHUFD, 32u, 0u },
    { "pshuflw", EQ_X_PSHUFLW, 16u, 0u },
    { "pshufhw", EQ_X_PSHUFHW, 16u, 0u },
    { "shufps", EQ_X_SHUFP, 32u, 0u },
    { "shufpd", EQ_X_SHUFP, 64u, 0u },
    { "unpckhps", EQ_X_UNPCKH, 32u, 0u },
    { "punpckhdq", EQ_X_UNPCKH, 32u, 0u },
    { "punpcklbw", EQ_X_UNPCKL, 8u, 0u },
    { "punpckhbw", EQ_X_UNPCKH, 8u, 0u },
    { "punpcklwd", EQ_X_UNPCKL, 16u, 0u },
    { "punpckhwd", EQ_X_UNPCKH, 16u, 0u },
    { "pcmpgtb", EQ_X_PCMPGT, 8u, 0u },
    { "pcmpgtw", EQ_X_PCMPGT, 16u, 0u },
    { "pcmpgtd", EQ_X_PCMPGT, 32u, 0u },
    { "pmullw", EQ_X_PMULL, 16u, 0u },
    { "pmulld", EQ_X_PMULL, 32u, 0u },
    { "pmuludq", EQ_X_PMULUDQ, 64u, 0u },
    { "psllw", EQ_X_PSLL, 16u, 0u },
    { "pslld", EQ_X_PSLL, 32u, 0u },
    { "psllq", EQ_X_PSLL, 64u, 0u },
    { "psrlw", EQ_X_PSRL, 16u, 0u },
    { "psrld", EQ_X_PSRL, 32u, 0u },
    { "psrlq", EQ_X_PSRL, 64u, 0u },
    { "psraw", EQ_X_PSRA, 16u, 0u },
    { "psrad", EQ_X_PSRA, 32u, 0u },
    { "pslldq", EQ_X_PSLLDQ, 128u, 0u },
    { "psrldq", EQ_X_PSRLDQ, 128u, 0u },
    { "pextrw", EQ_X_PEXTRW, 16u, 0u },
    { "pinsrw", EQ_X_PINSRW, 16u, 0u },
    { "movlps", EQ_X_MOVHALF, 64u, 0u },
    { "movlpd", EQ_X_MOVHALF, 64u, 0u },
    { "movhps", EQ_X_MOVHALF, 64u, 1u },
    { "movhpd", EQ_X_MOVHALF, 64u, 1u },
    { "addps", EQ_X_FADD, 32u, 128u },
    { "addpd", EQ_X_FADD, 64u, 128u },
    { "subps", EQ_X_FSUB, 32u, 128u },
    { "subpd", EQ_X_FSUB, 64u, 128u },
    { "mulps", EQ_X_FMUL, 32u, 128u },
    { "mulpd", EQ_X_FMUL, 64u, 128u },
    { "divps", EQ_X_FDIV, 32u, 128u },
    { "divpd", EQ_X_FDIV, 64u, 128u },
    { "prefetcht0", EQ_X_NOP, 0u, 0u },
    { "prefetcht1", EQ_X_NOP, 0u, 0u },
    { "prefetcht2", EQ_X_NOP, 0u, 0u },
    { "prefetchnta", EQ_X_NOP, 0u, 0u },
    { "prefetchw", EQ_X_NOP, 0u, 0u },
};

// Names that end with b, w, l or q for the width.
static const EqName eq_sized_names[] = {
    { "mov", EQ_X_MOV, 0u, 0u },
    { "movzb", EQ_X_MOVZX, 0u, 8u },
    { "movzw", EQ_X_MOVZX, 0u, 16u },
    { "movsb", EQ_X_MOVSX, 0u, 8u },
    { "movsw", EQ_X_MOVSX, 0u, 16u },
    { "lea", EQ_X_LEA, 0u, 0u },
    { "add", EQ_X_ADD, 0u, 0u },
    { "adc", EQ_X_ADC, 0u, 0u },
    { "sub", EQ_X_SUB, 0u, 0u },
    { "sbb", EQ_X_SBB, 0u, 0u },
    { "and", EQ_X_AND, 0u, 0u },
    { "or", EQ_X_OR, 0u, 0u },
    { "xor", EQ_X_XOR, 0u, 0u },
    { "cmp", EQ_X_CMP, 0u, 0u },
    { "test", EQ_X_TEST, 0u, 0u },
    { "neg", EQ_X_NEG, 0u, 0u },
    { "not", EQ_X_NOT, 0u, 0u },
    { "inc", EQ_X_INC, 0u, 0u },
    { "dec", EQ_X_DEC, 0u, 0u },
    { "shl", EQ_X_SHL, 0u, 0u },
    { "sal", EQ_X_SHL, 0u, 0u },
    { "shr", EQ_X_SHR, 0u, 0u },
    { "sar", EQ_X_SAR, 0u, 0u },
    { "rol", EQ_X_ROL, 0u, 0u },
    { "ror", EQ_X_ROR, 0u, 0u },
    { "shld", EQ_X_SHLD, 0u, 0u },
    { "shrd", EQ_X_SHRD, 0u, 0u },
    { "imul", EQ_X_IMUL, 0u, 0u },
    { "mul", EQ_X_MUL, 0u, 0u },
    { "div", EQ_X_DIV, 0u, 0u },
    { "idiv", EQ_X_IDIV, 0u, 0u },
    { "bsf", EQ_X_BSF, 0u, 0u },
    { "bsr", EQ_X_BSR, 0u, 0u },
    { "tzcnt", EQ_X_TZCNT, 0u, 0u },
    { "lzcnt", EQ_X_LZCNT, 0u, 0u },
    { "popcnt", EQ_X_POPCNT, 0u, 0u },
    { "andn", EQ_X_ANDN, 0u, 0u },
    { "bextr", EQ_X_BEXTR, 0u, 0u },
    { "blsi", EQ_X_BLSI, 0u, 0u },
    { "blsmsk", EQ_X_BLSMSK, 0u, 0u },
    { "blsr", EQ_X_BLSR, 0u, 0u },
    { "bzhi", EQ_X_BZHI, 0u, 0u },
    { "mulx", EQ_X_MULX, 0u, 0u },
    { "pdep", EQ_X_PDEP, 0u, 0u },
    { "pext", EQ_X_PEXT, 0u, 0u },
    { "rorx", EQ_X_RORX, 0u, 0u },
    { "sarx", EQ_X_SARX, 0u, 0u },
    { "shlx", EQ_X_SHLX, 0u, 0u },
    { "shrx", EQ_X_SHRX, 0u, 0u },
    { "bswap", EQ_X_BSWAP, 0u, 0u },
    { "bt", EQ_X_BT, 0u, 0u },
    { "bts", EQ_X_BTS, 0u, 0u },
    { "btr", EQ_X_BTR, 0u, 0u },
    { "btc", EQ_X_BTC, 0u, 0u },
    { "xchg", EQ_X_XCHG, 0u, 0u },
    { "xadd", EQ_X_XADD, 0u, 0u },
    { "cmpxchg", EQ_X_CMPXCHG, 0u, 0u },
    { "movs", EQ_X_MOVS, 0u, 0u },
    { "stos", EQ_X_STOS, 0u, 0u },
    { "cvttss2si", EQ_X_CVT_F_INT, 0u, 32u },
    { "cvttsd2si", EQ_X_CVT_F_INT, 0u, 64u },
    { "vcvttss2si", EQ_X_CVT_F_INT, 0u, 32u },
    { "vcvttsd2si", EQ_X_CVT_F_INT, 0u, 64u },
    { "vcvttss2usi", EQ_X_CVT_F_UINT, 0u, 32u },
    { "vcvttsd2usi", EQ_X_CVT_F_UINT, 0u, 64u },
    { "vcvtss2si", EQ_X_RINT_F_INT, 0u, 32u },
    { "vcvtsd2si", EQ_X_RINT_F_INT, 0u, 64u },
};

static const char* const eq_conditions[16] = { "o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g" };

static uint8_t eq_condition(const char* text, size_t length)
{
    uint8_t found = 16u;
    for (uint8_t i = 0u; i < 16u; i += 1u)
    {
        found = strlen(eq_conditions[i]) == length && memcmp(eq_conditions[i], text, length) == 0 ? i : found;
    }
    return found;
}

static uint8_t eq_width_letter(char c)
{
    return c == 'b' ? 8u : c == 'w' ? 16u : c == 'l' ? 32u : c == 'q' ? 64u : 0u;
}

static void eq_look_up_name(EqInsn* in, const char* name)
{
    const size_t length = strlen(name);
    const uint8_t width = length != 0u ? eq_width_letter(name[length - 1u]) : 0u;
    for (uint32_t i = 0u; i < sizeof(eq_names) / sizeof(eq_names[0]) && in->op == EQ_X_UNKNOWN; i += 1u)
    {
        if (strcmp(eq_names[i].text, name) == 0)
        {
            in->op = eq_names[i].op;
            in->width = eq_names[i].width;
            in->from = eq_names[i].from;
        }
    }
    for (uint32_t i = 0u; i < sizeof(eq_sized_names) / sizeof(eq_sized_names[0]) && in->op == EQ_X_UNKNOWN && width != 0u; i += 1u)
    {
        const EqName* const n = &eq_sized_names[i];
        if (strlen(n->text) == length - 1u && memcmp(n->text, name, length - 1u) == 0)
        {
            in->op = n->op;
            in->width = width;
            in->from = n->from;
        }
    }
    if (in->op == EQ_X_UNKNOWN && name[0] == 'j')
    {
        in->cc = eq_condition(name + 1, length - 1u);
        in->op = in->cc < 16u ? EQ_X_J : EQ_X_UNKNOWN;
    }
    else if (in->op == EQ_X_UNKNOWN && strncmp(name, "set", 3u) == 0)
    {
        in->cc = eq_condition(name + 3, length - 3u);
        in->op = in->cc < 16u ? EQ_X_SET : EQ_X_UNKNOWN;
        in->width = 8u;
    }
    else if (in->op == EQ_X_UNKNOWN && strncmp(name, "cmp", 3u) == 0 && length > 5u && name[length - 1u] != 'x' && (name[length - 2u] == 's' || name[length - 2u] == 'p') && (name[length - 1u] == 's' || name[length - 1u] == 'd'))
    {
        static const char* const tests[8] = { "eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord" };
        for (uint8_t i = 0u; i < 8u; i += 1u)
        {
            const bool same = strlen(tests[i]) == length - 5u && memcmp(tests[i], name + 3, length - 5u) == 0;
            in->op = same ? EQ_X_FMASK : in->op;
            in->cc = same ? i : in->cc;
        }
        in->width = name[length - 1u] == 's' ? 32u : 64u;
        in->from = name[length - 2u] == 'p' ? 128u : 0u;
    }
    else if (in->op == EQ_X_UNKNOWN && strncmp(name, "cmov", 4u) == 0 && width != 0u)
    {
        in->cc = eq_condition(name + 4, length - 5u);
        in->op = in->cc < 16u ? EQ_X_CMOV : EQ_X_UNKNOWN;
        in->width = width;
    }
}

// Finds out what NAME does. An object has a few hundred names and hundreds of thousands of instructions, so the last ones are
// remembered.
static void eq_read_name(EqInsn* in, const char* name)
{
    static struct
    {
        char name[16];
        uint8_t op;
        uint8_t width;
        uint8_t from;
        uint8_t cc;
    } last[1024];
    uint32_t hash = 0u;
    size_t length = 0u;
    for (; name[length] != '\0'; length += 1u)
    {
        hash = hash * 31u + (uint8_t)name[length];
    }
    const uint32_t at = hash % 1024u;
    if (length < sizeof(last[0].name) && strcmp(last[at].name, name) == 0)
    {
        in->op = last[at].op;
        in->width = last[at].width;
        in->from = last[at].from;
        in->cc = last[at].cc;
    }
    else
    {
        eq_look_up_name(in, name);
        if (length < sizeof(last[0].name))
        {
            memcpy(last[at].name, name, length + 1u);
            last[at].op = in->op;
            last[at].width = in->width;
            last[at].from = in->from;
            last[at].cc = in->cc;
        }
    }
}

// Reads the general register NAME, without its '%'. Returns whether it is one.
static bool eq_read_register(EqOperand* o, const char* name, size_t length)
{
    static const char* const old[8] = { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di" };
    static const char* const highs[4] = { "ah", "ch", "dh", "bh" };
    o->reg = BUSTER_EQ_NO_REG;
    for (uint8_t i = 0u; i < 8u; i += 1u)
    {
        const char* const two = old[i];
        const bool wide = length == 3u && (name[0] == 'r' || name[0] == 'e') && memcmp(name + 1, two, 2u) == 0;
        const bool word = length == 2u && memcmp(name, two, 2u) == 0;
        const bool byte = i < 4u ? length == 2u && name[0] == two[0] && name[1] == 'l' : length == 3u && memcmp(name, two, 2u) == 0 && name[2] == 'l';
        const bool high = i < 4u && length == 2u && memcmp(name, highs[i], 2u) == 0;
        if (wide || word || byte || high)
        {
            o->reg = i;
            o->width = wide ? (name[0] == 'r' ? 64u : 32u) : word ? 16u : 8u;
            o->high = high;
        }
    }
    if (o->reg == BUSTER_EQ_NO_REG && length >= 2u && name[0] == 'r' && name[1] >= '0' && name[1] <= '9')
    {
        const bool two = length >= 3u && name[2] >= '0' && name[2] <= '9';
        const uint32_t number = two ? (uint32_t)(name[1] - '0') * 10u + (uint32_t)(name[2] - '0') : (uint32_t)(name[1] - '0');
        const char last = name[length - 1u];
        o->reg = number >= 8u && number < 16u ? (uint8_t)number : BUSTER_EQ_NO_REG;
        o->width = last == 'd' ? 32u : last == 'w' ? 16u : last == 'b' ? 8u : 64u;
    }
    o->kind = 'r';
    return o->reg != BUSTER_EQ_NO_REG;
}

static int64_t eq_read_number(const char* text)
{
    const bool negative = text[0] == '-';
    const uint64_t v = strtoull(text + (negative ? 1 : 0), NULL, 16);
    return (int64_t)(negative ? 0u - v : v);
}

// One operand of AT&T syntax. Returns whether all of it was understood.
static bool eq_read_operand(EqOperand* o, const char* text, size_t length)
{
    bool ok = true;
    memset(o, 0, sizeof(*o));
    o->base = BUSTER_EQ_NO_REG;
    o->index = BUSTER_EQ_NO_REG;
    if (length > 4u && (memcmp(text, "%fs:", 4u) == 0 || memcmp(text, "%es:", 4u) == 0))
    {
        o->fs = text[1] == 'f'; // the other one starts at 0
        text += 4;
        length -= 4u;
    }
    const char* const open = (const char*)memchr(text, '(', length);
    if (length == 0u || memchr(text, '{', length) != NULL)
    {
        ok = false;
    }
    else if (text[0] == '%' && length >= 5u && memcmp(text, "%xmm", 4u) == 0)
    {
        o->kind = 'x';
        o->reg = (uint8_t)strtoul(text + 4, NULL, 10);
        ok = o->reg < 16u;
    }
    else if (text[0] == '%')
    {
        ok = memchr(text, ':', length) == NULL && eq_read_register(o, text + 1, length - 1u);
    }
    else if (text[0] == '$')
    {
        o->kind = 'i';
        o->value = eq_read_number(text + 1);
    }
    else
    {
        o->kind = 'm';
        o->value = text[0] == '(' ? 0 : eq_read_number(text);
        const char* at = open != NULL ? open + 1 : text + length;
        const char* const end = open != NULL ? (const char*)memchr(open, ')', (size_t)(text + length - open)) : at;
        for (uint32_t part = 0u; end != NULL && at < end && ok; part += 1u)
        {
            const char* const comma = (const char*)memchr(at, ',', (size_t)(end - at));
            const char* const stop = comma != NULL ? comma : end;
            EqOperand reg = { .reg = BUSTER_EQ_NO_REG };
            if (part == 2u)
            {
                o->scale = at[0] == '8' ? 3u : at[0] == '4' ? 2u : at[0] == '2' ? 1u : 0u;
            }
            else if (at < stop)
            {
                const bool rip = part == 0u && stop - at == 4 && memcmp(at, "%rip", 4u) == 0;
                ok = rip || (at[0] == '%' && eq_read_register(&reg, at + 1, (size_t)(stop - at) - 1u) && reg.width == 64u);
                o->base = rip ? BUSTER_EQ_RIP : part == 0u ? reg.reg : o->base;
                o->index = part == 1u ? reg.reg : o->index;
            }
            at = stop + 1;
        }
        ok = ok && end != NULL && (open == NULL || (open >= text && text[length - 1u] == ')'));
    }
    return ok;
}

static bool eq_is_wide_name(const char* name); // in tests/compiler/equiv_vector.c

// Reads one instruction of a listing. One that isn't understood gets EQ_X_UNKNOWN.
static void eq_decode(EqInsn* in, const char* name, const char* operands, uint64_t addr, uint32_t size, bool rep, bool lock)
{
    memset(in, 0, sizeof(*in));
    in->name = name;
    in->text = operands;
    in->addr = addr;
    in->size = size;
    in->target = UINT32_MAX;
    in->rep = rep;
    in->lock = lock;
    eq_read_name(in, name);
    const bool jump = in->op == EQ_X_J || in->op == EQ_X_JMP || in->op == EQ_X_CALL;
    const bool wide = in->op == EQ_X_UNKNOWN && eq_is_wide_name(name);
    if (in->op != EQ_X_NOP && in->op != EQ_X_UD1 && !(jump && operands[0] != '*') && operands[0] != '\0')
    {
        const char* at = operands[0] == '*' ? operands + 1 : operands;
        uint32_t depth = 0u;
        bool more = true;
        const char* start = at;
        for (; more; at += 1)
        {
            depth += *at == '(' ? 1u : 0u;
            depth -= *at == ')' && depth != 0u ? 1u : 0u;
            more = *at != '\0';
            if (!more || (*at == ',' && depth == 0u))
            {
                size_t length = (size_t)(at - start);
                while (length != 0u && start[length - 1u] == ' ')
                {
                    length -= 1u;
                }
                const bool ok = in->count < 3u && eq_read_operand(&in->v[in->count < 3u ? in->count : 2u], start, length);
                in->op = ok ? in->op : EQ_X_UNKNOWN;
                in->count += in->count < 3u ? 1u : 0u;
                start = at + 1 + strspn(at + (more ? 1 : 0), " ");
            }
        }
    }
    if (wide)
    {
        // Its operands are read again when it runs. The one in memory is here for its relocation.
        EqOperand memory = { 0 };
        for (uint32_t i = 0u; i < in->count; i += 1u)
        {
            memory = in->v[i].kind == 'm' ? in->v[i] : memory;
        }
        const char* const open = strchr(operands, '(');
        in->op = EQ_X_WIDE;
        in->count = open != NULL ? 1u : 0u;
        in->v[0] = memory;
        if (open != NULL && memory.kind != 'm')
        {
            // After three others, or with something in braces behind it.
            const char* start = open;
            while (start != operands && start[-1] != ' ')
            {
                start -= 1;
            }
            const char* const close = strchr(open, ')');
            (void)eq_read_operand(&in->v[0], start, close != NULL ? (size_t)(close - start) + 1u : strlen(start));
            in->v[0].kind = 'm';
        }
    }
    // The other way to write a fence.
    if (lock && in->op == EQ_X_OR && in->count == 2u && in->v[0].kind == 'i' && in->v[0].value == 0 && in->v[1].kind == 'm' && in->v[1].base == EQ_RSP)
    {
        in->op = EQ_X_FENCE;
        in->lock = false;
    }
    // A width that only a register gives, and names that vector and general registers share.
    const EqOperand* const last = &in->v[in->count != 0u ? in->count - 1u : 0u];
    if (in->op == EQ_X_MOV && in->count == 2u && (in->v[0].kind == 'x' || in->v[1].kind == 'x'))
    {
        in->op = EQ_X_MOVD;
    }
    if ((in->op == EQ_X_CVT_F_INT || in->op == EQ_X_CVT_F_UINT || in->op == EQ_X_RINT_F_INT || in->op == EQ_X_PMOVMSKB || in->op == EQ_X_MOVMSK) && last->kind == 'r')
    {
        in->width = last->width;
    }
    if (in->op == EQ_X_CVT_INT_F && in->v[0].kind == 'r')
    {
        in->from = in->v[0].width;
    }
    // All of 16 bytes but the moves that say otherwise. Those of less are other instructions here.
    const bool whole = in->op == EQ_X_MOVXMM || (in->op >= EQ_X_PXOR && in->op <= EQ_X_PSUB) || (in->op >= EQ_X_UNPCKL && in->op <= EQ_X_PSRLDQ) || in->from == 128u || in->op == EQ_X_CVTTPS2DQ || (in->op == EQ_X_WIDE && name[0] != 'v' && name[0] != 'k');
    in->aligned = whole && strcmp(name, "movups") != 0 && strcmp(name, "movupd") != 0 && strcmp(name, "movdqu") != 0;
}

// ---------------------------------------------------------------------------
// The state
// ---------------------------------------------------------------------------

enum
{
    EQ_F_CARRY = 1u,
    EQ_F_PARITY = 2u,
    EQ_F_ZERO = 4u,
    EQ_F_SIGN = 8u,
    EQ_F_OVERFLOW = 16u,
    EQ_F_ALL = 31u,
};

enum EqFlagsKind
{
    EQ_FL_BITS, // as BIT says, where KNOWN has them
    EQ_FL_SUB,  // of a - b, which is r
    EQ_FL_ADD,
    EQ_FL_LOGIC,
    EQ_FL_MUL, // whether the signed product of a and b fits
    EQ_FL_FCMP,
    EQ_FL_COUNT,  // of popcnt: whether a is zero, and nothing else
    EQ_FL_CHOSEN, // of BMI: zero and sign are r's. Carry is BIT[0], or whether a is zero, or with BIT[0] whether it isn't
};

typedef struct EqFlags EqFlags;
struct EqFlags
{
    EqTerm a;
    EqTerm b;
    EqTerm r;
    EqBit bit[5]; // carry, parity, zero, sign, overflow
    uint8_t kind;
    uint8_t known;
    bool keeps; // inc and dec: the carry is what it was
};

#define BUSTER_EQ_FRAME_BYTES 32768u // of the stack, from its lowest address that a function may use here to a few arguments
#define BUSTER_EQ_FRAME_ABOVE 1024u
#define BUSTER_EQ_LOCAL_CAP 48u
#define BUSTER_EQ_NEST 7u
#define BUSTER_EQ_FORKS 128u

// A local whose address the function gave away. It is no longer in the frame but in memory, at an address that both compilers'
// codes have for it.
typedef struct EqLocal EqLocal;
struct EqLocal
{
    uint64_t lo;
    uint64_t hi;
    uint64_t first; // the address that was given away
    uint32_t version; // the calls made before that
    uint32_t until;   // and those made when its function returned, if it is gone
    uint32_t align;   // of clang's, that what it consists of needs at least,
    uint32_t most;    // and at most, if that isn't known
    uint8_t number;   // the same as clang's for the same local
    uint8_t nest;     // the function that has it: 0 the one that is compared, 1 one that it called, and so on
    bool argument;    // of that function, on the stack
    bool gone;        // its function returned
};

typedef struct EqCall EqCall;
struct EqCall
{
    uint32_t function;
    uint32_t at;
    uint64_t rsp;
};

typedef struct EqFork EqFork;
struct EqFork
{
    uint32_t function;
    uint32_t at;
    uint32_t times;
};

// What one side's code has at a point of one path.
typedef struct EqState EqState;
struct EqState
{
    EqTerm r[16];
    EqTerm x[32][8]; // of the parts above the first two only what was written, or else 0
    EqTerm k[8];     // and of these
    EqTerm wrote_rax; // what was last written to it or a part of it, 0 if that was a call
    EqFlags flags;
    EqFlags before; // what a carry that inc and dec keep comes from
    EqBit fp_invalid; // MXCSR.IE (FE_INVALID), raised by signalling comis* on NaN (#6796)
    EqTerm memory;
    EqTerm touched; // the bytes read and written, a list of terms
    uint32_t version; // the calls made
    uint32_t events;  // the last of them, a number in the run's list
    uint32_t acts;    // the last thing that the path did, in the run's list, if that is kept
    uint32_t caller;  // and there the call of the function that it is in, or 0
    uint32_t span;    // of clang's: its last span in the run's list and 1 more, or 0,
    uint32_t called;  // and the one that its last call is in
    uint32_t moment;  // a number for each time that a full expression is evaluated
    uint32_t full;    // and where the one now starts in the text
    uint32_t function;
    uint32_t at;
    uint32_t steps;
    uint32_t low; // the frame's bytes below this one are not in use
    uint32_t local_count;
    uint32_t shared_count; // of our locals: those that clang's code gave away as well
    uint32_t nest;
    uint32_t fork_count;
    uint32_t decided; // the branches so far that could go one way only, whatever the input is
    uint32_t static_count;
    uint32_t exact_count;
    uint8_t side; // 0 clang's, 1 ours
    uint8_t end;
    bool moves; // of ours: clang's path calls memmove
    const char* undecided;
    EqLocal locals[BUSTER_EQ_LOCAL_CAP];
    EqCall calls[BUSTER_EQ_NEST];
    uint64_t slots_from[BUSTER_EQ_NEST + 1u]; // of clang's: where a function's report counts from if it aligned its frame, else 0
    EqFork forks[BUSTER_EQ_FORKS];
    EqPath path;
    EqTerm frame[BUSTER_EQ_FRAME_BYTES]; // each byte: the term that it is a byte of
    uint8_t part[BUSTER_EQ_FRAME_BYTES]; // and which one
};

// Clears S, whose bytes below LOW are clear.
static void eq_clear_state(EqState* s)
{
    memset(&s->frame[s->low], 0, (BUSTER_EQ_FRAME_BYTES - s->low) * sizeof(s->frame[0]));
    memset(s, 0, offsetof(EqState, path) + offsetof(EqPath, facts));
    s->low = BUSTER_EQ_FRAME_BYTES;
}

static void eq_copy_state(EqState* to, const EqState* from)
{
    const uint32_t old = to->low;
    const uint32_t low = from->low;
    memcpy(to, from, offsetof(EqState, path) + offsetof(EqPath, facts) + from->path.count * sizeof(EqFact));
    memset(&to->frame[old], 0, old < low ? (low - old) * sizeof(to->frame[0]) : 0u);
    memcpy(&to->frame[low], &from->frame[low], (BUSTER_EQ_FRAME_BYTES - low) * sizeof(to->frame[0]));
    memcpy(&to->part[low], &from->part[low], BUSTER_EQ_FRAME_BYTES - low);
}

typedef struct EqRun EqRun;

// In tests/compiler/equiv_run.c.
static EqTerm eq_read_memory(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes);
static void eq_write_memory(EqRun* run, EqState* s, EqTerm addr, EqTerm value);
static EqTerm eq_operand_address(EqRun* run, EqState* s, const EqInsn* in, const EqOperand* o);
static EqTerm eq_linked_value(EqRun* run, EqState* s, const EqInsn* in, const EqOperand* o);
static bool eq_is_linked_load(EqRun* run, EqState* s, const EqInsn* in, const EqOperand* o, uint32_t bytes, EqTerm* out);
static void eq_prepare_pointers(EqRun* run, EqState* s, const EqInsn* in);
static bool eq_is_exact(EqRun* run, EqState* s, const EqInsn* in, EqTerm x, uint64_t by);
static void eq_round_address(EqRun* run, EqState* s, uint64_t at, uint64_t mask, bool frame);
static void eq_copy(EqRun* run, EqState* s, EqTerm to, EqTerm from, EqTerm byte, uint32_t bytes);
static void eq_undecided(EqState* s, const char* why);
static void eq_step_wide(EqRun* run, EqState* s, const EqInsn* in); // in tests/compiler/equiv_vector.c
static EqBit eq_only_if(EqRun* run, EqBit when);
static EqTerm eq_peek_memory(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes);
static void eq_check_wide_alignment(EqRun* run, EqState* s, const EqOperand* o, EqTerm addr, uint32_t bytes);
static void eq_check_alignment(EqRun* run, EqState* s, const EqOperand* o, EqTerm addr);
static void eq_check_division(EqRun* run, EqState* s, EqTerm lo, EqTerm hi, EqTerm by, bool is_signed);
static Eq* eq_of(EqRun* run);

// ---------------------------------------------------------------------------
// Operands
// ---------------------------------------------------------------------------

static EqTerm eq_register(Eq* q, const EqState* s, const EqOperand* o, uint32_t width)
{
    return eq_ext(q, s->r[o->reg], o->high ? 8u : 0u, width);
}

static EqTerm eq_load_wide(EqRun* run, EqState* s, EqTerm addr, uint32_t width)
{
    return eq_read_memory(run, s, addr, width / 8u);
}

// The value of an operand of WIDTH bits, at most 64.
static EqTerm eq_value(EqRun* run, EqState* s, const EqInsn* in, const EqOperand* o, uint32_t width)
{
    Eq* const q = eq_of(run);
    EqTerm result = 0u;
    if (o->kind == 'r')
    {
        result = eq_register(q, s, o, width);
    }
    else if (o->kind == 'x')
    {
        result = eq_ext(q, s->x[o->reg][0], 0u, width);
    }
    else if (o->kind == 'i')
    {
        result = o->rel != 0u ? eq_ext(q, eq_linked_value(run, s, in, o), 0u, width) : eq_const(q, (uint64_t)o->value, width);
    }
    else if (!eq_is_linked_load(run, s, in, o, width / 8u, &result))
    {
        result = eq_load_wide(run, s, eq_operand_address(run, s, in, o), width);
    }
    return result;
}

static void eq_set_register(Eq* q, EqState* s, uint32_t reg, EqTerm v)
{
    const uint32_t width = eq_at(q, v)->width;
    s->r[reg] = width == 64u ? v : width == 32u ? eq_zext(q, v, 64u) : eq_cat(q, eq_ext(q, s->r[reg], width, 64u - width), v);
    s->wrote_rax = reg == EQ_RAX ? v : s->wrote_rax;
}

static void eq_put(EqRun* run, EqState* s, const EqInsn* in, const EqOperand* o, EqTerm v)
{
    Eq* const q = eq_of(run);
    if (o->kind == 'r' && o->high)
    {
        const EqTerm above = eq_ext(q, s->r[o->reg], 16u, 48u);
        s->r[o->reg] = eq_cat(q, above, eq_cat(q, v, eq_ext(q, s->r[o->reg], 0u, 8u)));
    }
    else if (o->kind == 'r')
    {
        eq_set_register(q, s, o->reg, v);
    }
    else
    {
        eq_write_memory(run, s, eq_operand_address(run, s, in, o), v);
    }
}

// Both halves of a vector operand.
static void eq_vector(EqRun* run, EqState* s, const EqInsn* in, const EqOperand* o, EqTerm out[2])
{
    if (o->kind == 'x')
    {
        out[0] = s->x[o->reg][0];
        out[1] = s->x[o->reg][1];
    }
    else if (o->kind == 'i')
    {
        out[0] = eq_const(eq_of(run), 0u, 64u); // a count, which the instruction reads itself
        out[1] = out[0];
    }
    else
    {
        if (in->aligned)
        {
            eq_check_alignment(run, s, o, eq_operand_address(run, s, in, o));
        }
        if (!eq_is_linked_load(run, s, in, o, 16u, out))
        {
            const EqTerm addr = eq_operand_address(run, s, in, o);
            out[0] = eq_read_memory(run, s, addr, 8u);
            out[1] = eq_read_memory(run, s, eq_offset(eq_of(run), addr, 8u), 8u);
        }
    }
}

// ---------------------------------------------------------------------------
// Flags
// ---------------------------------------------------------------------------

static EqBit eq_parity(Eq* q, EqTerm r)
{
    const EqBit* const bits = eq_bits(q, eq_ext(q, r, 0u, 8u));
    EqBit even = BUSTER_EQ_TRUE;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        even = eq_xor(q, even, bits[i]);
    }
    return even;
}

// Whether A and B, floating-point numbers, are unordered (0), A is below B (1), or they are equal (2).
static EqBit eq_float_test(Eq* q, EqTerm a, EqTerm b, uint32_t what)
{
    const uint32_t width = eq_at(q, a)->width;
    const uint32_t fraction = width == 32u ? 23u : 52u;
    (void)eq_bits(q, a);
    (void)eq_bits(q, b);
    const EqBit* const x[2] = { &q->bits[eq_at(q, a)->bits], &q->bits[eq_at(q, b)->bits] };
    EqBit nan[2];
    EqBit zero[2];
    for (uint32_t k = 0u; k < 2u; k += 1u)
    {
        EqBit ones = BUSTER_EQ_TRUE;
        EqBit rest = BUSTER_EQ_FALSE;
        for (uint32_t i = 0u; i + 1u < width; i += 1u)
        {
            ones = i >= fraction ? eq_and(q, ones, x[k][i]) : ones;
            rest = i < fraction ? eq_or(q, rest, x[k][i]) : rest;
        }
        EqBit any = rest;
        for (uint32_t i = fraction; i + 1u < width; i += 1u)
        {
            any = eq_or(q, any, x[k][i]);
        }
        nan[k] = eq_and(q, ones, rest);
        zero[k] = eq_not(any);
    }
    const EqBit unordered = eq_or(q, nan[0], nan[1]);
    const EqBit zeros = eq_and(q, zero[0], zero[1]);
    EqBit result = unordered;
    if (what == 1u)
    {
        const EqBit below = eq_bits_below(q, width - 1u, x[0], x[1], false);
        const EqBit above = eq_bits_below(q, width - 1u, x[1], x[0], false);
        const EqBit less = eq_ite(q, x[0][width - 1u], eq_ite(q, x[1][width - 1u], above, BUSTER_EQ_TRUE), eq_ite(q, x[1][width - 1u], BUSTER_EQ_FALSE, below));
        result = eq_and(q, less, eq_not(eq_or(q, unordered, zeros)));
    }
    else if (what == 2u)
    {
        result = eq_and(q, eq_or(q, eq_bits_equal(q, width, x[0], x[1]), zeros), eq_not(unordered));
    }
    return result;
}

static EqTerm eq_named(Eq* q, uint32_t width, uint32_t name, EqTerm a, EqTerm b);

// The names of the functions that nothing more is known about.
enum EqFuncName
{
    EQ_N_FADD = 1,
    EQ_N_FSUB,
    EQ_N_FMUL,
    EQ_N_FDIV,
    EQ_N_FSQRT,
    EQ_N_INT_F,
    EQ_N_F_INT,
    EQ_N_F_RINT,
    EQ_N_F_F,
    EQ_N_UDIV,
    EQ_N_UREM,
    EQ_N_SDIV,
    EQ_N_SREM,
    EQ_N_UDIV_WIDE,
    EQ_N_UREM_WIDE,
    EQ_N_SDIV_WIDE,
    EQ_N_SREM_WIDE,
    EQ_N_UMULH,
    EQ_N_SMULH,
    EQ_N_MUL_OVERFLOWS,
    EQ_N_CLZ,
    EQ_N_CTZ,
    EQ_N_PEXT, // the bits of the first number that the second one has, moved together
    EQ_N_PDEP, // and back
    EQ_N_EXACT_DIV,
    // What functions of libraries compute. Those of numbers of 128 bits and of complex ones have two results, the second one
    // with BUSTER_EQ_SECOND more, and their second operand is an EQ_N_PAIR.
    EQ_N_PAIR,
    EQ_N_TI_SDIV,
    EQ_N_TI_SREM,
    EQ_N_TI_UDIV,
    EQ_N_TI_UREM,
    EQ_N_TI_MUL,
    EQ_N_TI_D,
    EQ_N_UTI_D,
    EQ_N_TI_F,
    EQ_N_UTI_F,
    EQ_N_D_TI,
    EQ_N_D_UTI,
    EQ_N_F_TI,
    EQ_N_F_UTI,
    EQ_N_MULDC,
    EQ_N_DIVDC,
    EQ_N_MULSC,
    EQ_N_DIVSC,
    EQ_N_CEIL,
    EQ_N_FLOOR,
    EQ_N_TRUNC,
    EQ_N_ROUND,
    EQ_N_RINT,
    EQ_N_FMIN,
    EQ_N_FMAX,
    EQ_N_TF_ADD,
    EQ_N_TF_SUB,
    EQ_N_TF_MUL,
    EQ_N_TF_DIV,
    EQ_N_TF_NEG,
    EQ_N_TF_IS_EQ,
    EQ_N_TF_EQ,
    EQ_N_TF_NE,
    EQ_N_TF_LT,
    EQ_N_TF_LE,
    EQ_N_TF_GT,
    EQ_N_TF_GE,
    EQ_N_TF_UNORD,
    EQ_N_F_TF,
    EQ_N_D_TF,
    EQ_N_TF_F,
    EQ_N_TF_D,
    EQ_N_SI_TF,
    EQ_N_DI_TF,
    EQ_N_TI_TF,
    EQ_N_USI_TF,
    EQ_N_UDI_TF,
    EQ_N_UTI_TF,
    EQ_N_TF_SI,
    EQ_N_TF_DI,
    EQ_N_TF_TI,
    EQ_N_TF_USI,
    EQ_N_TF_UDI,
    EQ_N_TF_UTI,
};

#define BUSTER_EQ_SECOND 128u

// One flag, a bit of EQ_F_*.
static EqBit eq_flag(EqRun* run, EqState* s, uint32_t which)
{
    Eq* const q = eq_of(run);
    const EqFlags* const f = which == EQ_F_CARRY && s->flags.keeps ? &s->before : &s->flags;
    EqBit result = BUSTER_EQ_FALSE;
    if ((f->kind == EQ_FL_BITS || f->kind == EQ_FL_CHOSEN) && (f->known & which) == 0u)
    {
        eq_undecided(s, s->side == 0u ? "an undefined flag is read" : "our code reads an undefined flag");
    }
    else if (f->kind == EQ_FL_BITS)
    {
        result = f->bit[__builtin_ctz(which)];
    }
    else if (f->kind == EQ_FL_COUNT)
    {
        result = which == EQ_F_ZERO ? eq_is_zero(q, f->a) : BUSTER_EQ_FALSE;
    }
    else if (f->kind == EQ_FL_CHOSEN && which == EQ_F_CARRY)
    {
        result = f->a != 0u ? eq_is_zero(q, f->a) ^ f->bit[0] : f->bit[0];
    }
    else if (f->kind == EQ_FL_FCMP)
    {
        const EqBit unordered = which != EQ_F_SIGN && which != EQ_F_OVERFLOW ? eq_float_test(q, f->a, f->b, 0u) : BUSTER_EQ_FALSE;
        result = which == EQ_F_CARRY ? eq_or(q, unordered, eq_float_test(q, f->a, f->b, 1u)) : which == EQ_F_ZERO ? eq_or(q, unordered, eq_float_test(q, f->a, f->b, 2u)) : unordered;
    }
    else if (f->kind == EQ_FL_MUL)
    {
        const uint32_t width = eq_at(q, f->a)->width;
        if (which != EQ_F_CARRY && which != EQ_F_OVERFLOW)
        {
            eq_undecided(s, s->side == 0u ? "an undefined flag is read" : "our code reads an undefined flag");
        }
        else if (width <= 32u)
        {
            const EqTerm all = eq_mul(q, eq_sext(q, f->a, 64u), eq_sext(q, f->b, 64u));
            result = eq_not(eq_test(q, EQ_IS_EQUAL, all, eq_sext(q, eq_ext(q, all, 0u, width), 64u)));
        }
        else if (eq_is_const(q, f->a) && eq_is_const(q, f->b))
        {
            int64_t product = 0;
            result = __builtin_mul_overflow((int64_t)eq_at(q, f->a)->imm, (int64_t)eq_at(q, f->b)->imm, &product) ? BUSTER_EQ_TRUE : BUSTER_EQ_FALSE;
        }
        else
        {
            const bool swap = f->a > f->b;
            result = eq_bits(q, eq_named(q, 1u, EQ_N_MUL_OVERFLOWS, swap ? f->b : f->a, swap ? f->a : f->b))[0];
        }
    }
    else if (which == EQ_F_CARRY)
    {
        result = f->kind == EQ_FL_SUB ? eq_test(q, EQ_IS_BELOW, f->a, f->b) : f->kind == EQ_FL_ADD ? eq_test(q, EQ_ADD_CARRIES, f->a, f->b) : BUSTER_EQ_FALSE;
    }
    else if (which == EQ_F_ZERO)
    {
        result = f->kind == EQ_FL_SUB ? eq_test(q, EQ_IS_EQUAL, f->a, f->b) : eq_is_zero(q, f->r);
    }
    else if (which == EQ_F_SIGN)
    {
        result = eq_top_bit(q, f->r);
    }
    else if (which == EQ_F_OVERFLOW)
    {
        result = f->kind == EQ_FL_SUB ? eq_test(q, EQ_SUB_OVERFLOWS, f->a, f->b) : f->kind == EQ_FL_ADD ? eq_test(q, EQ_ADD_OVERFLOWS, f->a, f->b) : BUSTER_EQ_FALSE;
    }
    else
    {
        result = eq_parity(q, f->r);
    }
    return result;
}

static EqBit eq_condition_bit(EqRun* run, EqState* s, uint32_t cc)
{
    Eq* const q = eq_of(run);
    const EqFlags* const f = &s->flags;
    EqBit result;
    switch (cc >> 1)
    {
        case 0: result = eq_flag(run, s, EQ_F_OVERFLOW); break;
        case 1: result = eq_flag(run, s, EQ_F_CARRY); break;
        case 2: result = eq_flag(run, s, EQ_F_ZERO); break;
        case 3: result = f->kind == EQ_FL_SUB && !f->keeps ? eq_not(eq_test(q, EQ_IS_BELOW, f->b, f->a)) : eq_or(q, eq_flag(run, s, EQ_F_CARRY), eq_flag(run, s, EQ_F_ZERO)); break;
        case 4: result = eq_flag(run, s, EQ_F_SIGN); break;
        case 5: result = eq_flag(run, s, EQ_F_PARITY); break;
        case 6: result = f->kind == EQ_FL_SUB ? eq_test(q, EQ_IS_LESS, f->a, f->b) : eq_xor(q, eq_flag(run, s, EQ_F_SIGN), eq_flag(run, s, EQ_F_OVERFLOW)); break;
        default:
            result = f->kind == EQ_FL_SUB ? eq_not(eq_test(q, EQ_IS_LESS, f->b, f->a))
                                          : eq_or(q, eq_flag(run, s, EQ_F_ZERO), eq_xor(q, eq_flag(run, s, EQ_F_SIGN), eq_flag(run, s, EQ_F_OVERFLOW)));
            break;
    }
    return (cc & 1u) != 0u ? eq_not(result) : result;
}

static uint32_t eq_way_of(EqRun* run, EqState* s, const EqInsn* in);

// The flags of an operation. KEEPS is for one that leaves the carry alone.
static void eq_set_flags(EqState* s, uint8_t kind, EqTerm a, EqTerm b, EqTerm r, bool keeps)
{
    if (keeps && !s->flags.keeps)
    {
        s->before = s->flags;
    }
    s->flags = (EqFlags){ .a = a, .b = b, .r = r, .kind = kind, .known = EQ_F_ALL, .keeps = keeps };
}

// Flags that are BITS where KNOWN has them, and undefined elsewhere.
static void eq_set_bits(EqState* s, uint8_t known, const EqBit bit[5])
{
    s->flags = (EqFlags){ .kind = EQ_FL_BITS, .known = known };
    memcpy(s->flags.bit, bit, sizeof(s->flags.bit));
}

static void eq_clear_flags(EqState* s)
{
    const EqBit none[5] = { 0u };
    eq_set_bits(s, 0u, none);
}

// ---------------------------------------------------------------------------
// Arithmetic with names
// ---------------------------------------------------------------------------

static double eq_as_double(uint64_t v)
{
    double d;
    memcpy(&d, &v, sizeof(d));
    return d;
}

static float eq_as_float(uint64_t v)
{
    const uint32_t low = (uint32_t)v;
    float f;
    memcpy(&f, &low, sizeof(f));
    return f;
}

static uint64_t eq_from_double(double d)
{
    uint64_t v;
    memcpy(&v, &d, sizeof(v));
    return v;
}

static uint64_t eq_from_float(float f)
{
    uint32_t v;
    memcpy(&v, &f, sizeof(v));
    return v;
}

// The same function's name for another type of operand or result.
static EqTerm eq_named(Eq* q, uint32_t width, uint32_t name, EqTerm a, EqTerm b)
{
    return eq_func(q, width, name, a, b, 0u);
}

static EqTerm eq_float_op(Eq* q, uint32_t name, EqTerm a, EqTerm b)
{
    const uint32_t width = eq_at(q, a)->width;
    const uint64_t va = eq_at(q, a)->imm;
    const uint64_t vb = eq_at(q, b)->imm;
    const uint64_t two = width == 32u ? eq_from_float(2.0f) : eq_from_double(2.0);
    const uint64_t one = width == 32u ? eq_from_float(1.0f) : eq_from_double(1.0);
    const uint64_t minus_zero = UINT64_C(1) << (width - 1u);
    EqTerm result;
    if (eq_is_const(q, a) && eq_is_const(q, b))
    {
        uint64_t v;
        if (width == 32u)
        {
            const float x = eq_as_float(va);
            const float y = eq_as_float(vb);
            v = eq_from_float(name == EQ_N_FADD ? x + y : name == EQ_N_FSUB ? x - y : name == EQ_N_FMUL ? x * y : x / y);
        }
        else
        {
            const double x = eq_as_double(va);
            const double y = eq_as_double(vb);
            v = eq_from_double(name == EQ_N_FADD ? x + y : name == EQ_N_FSUB ? x - y : name == EQ_N_FMUL ? x * y : x / y);
        }
        result = eq_const(q, v, width);
    }
    else if (((name == EQ_N_FMUL || name == EQ_N_FDIV) && eq_is_value(q, b, one)) || (name == EQ_N_FSUB && eq_is_value(q, b, 0u)) || (name == EQ_N_FADD && eq_is_value(q, b, minus_zero)))
    {
        result = a; // what these leave alone
    }
    else if ((name == EQ_N_FMUL && eq_is_value(q, a, one)) || (name == EQ_N_FADD && eq_is_value(q, a, minus_zero)))
    {
        result = b;
    }
    else if (name == EQ_N_FMUL && (eq_is_value(q, a, two) || eq_is_value(q, b, two)))
    {
        const EqTerm x = eq_is_value(q, a, two) ? b : a;
        result = eq_named(q, width, EQ_N_FADD, x, x);
    }
    else
    {
        const bool swap = (name == EQ_N_FADD || name == EQ_N_FMUL) && a > b;
        result = eq_named(q, width, name, swap ? b : a, swap ? a : b);
    }
    return result;
}

// A floating-point number as an integer of WIDTH bits, toward zero. One that doesn't fit gives the lowest number, so that of 32
// bits is the low half of that of 64 for the numbers that fit alone.
static EqTerm eq_float_to_int(Eq* q, EqTerm x, uint32_t width)
{
    const uint32_t from = eq_at(q, x)->width;
    EqTerm result;
    if (eq_is_const(q, x))
    {
        const double d = from == 32u ? (double)eq_as_float(eq_at(q, x)->imm) : eq_as_double(eq_at(q, x)->imm);
        const double limit = width == 64u ? 9223372036854775808.0 : 2147483648.0;
        const bool fits = d < limit && (width == 64u ? d >= -limit : d > -limit - 1.0);
        result = eq_const(q, fits ? (uint64_t)(int64_t)d : UINT64_C(1) << (width - 1u), width);
    }
    else
    {
        result = eq_named(q, 64u, EQ_N_F_INT, x, 0u);
        if (width == 32u)
        {
            const EqTerm above = eq_const(q, from == 32u ? eq_from_float(2147483648.0f) : eq_from_double(2147483648.0), from);
            const EqTerm below = eq_const(q, from == 32u ? eq_from_float(-2147483904.0f) : eq_from_double(-2147483649.0), from);
            const EqBit fits = eq_and(q, eq_float_test(q, x, above, 1u), eq_float_test(q, below, x, 1u));
            result = eq_choose(q, fits, eq_ext(q, result, 0u, 32u), eq_const(q, UINT64_C(0x80000000), 32u));
        }
    }
    return result;
}

// A floating-point number as an unsigned integer of WIDTH bits, toward zero. Out-of-range or NaN gives all ones.
static EqTerm eq_float_to_uint(Eq* q, const EqPath* path, EqTerm x, uint32_t width)
{
    const uint32_t from = eq_at(q, x)->width;
    EqTerm result;
    if (eq_is_const(q, x))
    {
        const double d = from == 32u ? (double)eq_as_float(eq_at(q, x)->imm) : eq_as_double(eq_at(q, x)->imm);
        const double limit = width == 64u ? 18446744073709551616.0 : 4294967296.0;
        const bool fits = d > -1.0 && d < limit;
        result = eq_const(q, fits ? (uint64_t)d : eq_mask(width), width);
    }
    else
    {
        const EqTerm neg1 = eq_const(q, from == 32u ? eq_from_float(-1.0f) : eq_from_double(-1.0), from);
        const EqTerm limit = eq_const(q, from == 32u ? eq_from_float(width == 64u ? 18446744073709551616.0f : 4294967296.0f) : eq_from_double(width == 64u ? 18446744073709551616.0 : 4294967296.0), from);
        const EqTerm indef = eq_const(q, eq_mask(width), width);
        const EqBit above_neg1 = eq_float_test(q, neg1, x, 1u);
        const EqBit below_limit = eq_float_test(q, x, limit, 1u);
        const bool in_range = path != NULL && eq_known(path, above_neg1) == 1u && eq_known(path, below_limit) == 1u;
        if (width == 32u)
        {
            const EqTerm val = eq_ext(q, eq_float_to_int(q, x, 64u), 0u, 32u);
            result = in_range ? val : eq_choose(q, eq_and(q, above_neg1, below_limit), val, indef);
        }
        else
        {
            const EqTerm half = eq_const(q, from == 32u ? eq_from_float(9223372036854775808.0f) : eq_from_double(9223372036854775808.0), from);
            const EqBit below_half = eq_float_test(q, x, half, 1u);
            const EqTerm lo_val = eq_float_to_int(q, x, 64u);
            const EqTerm hi_val = eq_logic(q, EQ_OR, eq_float_to_int(q, eq_float_op(q, EQ_N_FSUB, x, half), 64u), eq_const(q, UINT64_C(1) << 63, 64u));
            const uint32_t half_k = path != NULL ? eq_known(path, below_half) : 2u;
            if (in_range)
            {
                result = half_k == 1u ? lo_val : half_k == 0u ? hi_val : eq_choose(q, below_half, lo_val, hi_val);
            }
            else
            {
                const EqBit low = eq_and(q, above_neg1, below_half);
                const EqBit high = eq_and(q, eq_not(below_half), below_limit);
                result = eq_choose(q, low, lo_val, eq_choose(q, high, hi_val, indef));
            }
        }
    }
    return result;
}

// The same, but rounded to the nearest integer. The two widths are not compared.
static EqTerm eq_float_round_int(Eq* q, EqTerm x, uint32_t width)
{
    const uint64_t v = eq_at(q, x)->imm;
    const double d = __builtin_rint(eq_at(q, x)->width == 32u ? (double)eq_as_float(v) : eq_as_double(v));
    const EqTerm whole = eq_is_const(q, x) ? eq_const(q, eq_from_double(d), 64u) : 0u;
    return whole != 0u ? eq_float_to_int(q, whole, width) : eq_named(q, width, EQ_N_F_RINT, x, 0u);
}

static EqTerm eq_int_to_float(Eq* q, EqTerm x, uint32_t width)
{
    const EqTerm wide = eq_sext(q, x, 64u);
    const int64_t v = (int64_t)eq_at(q, wide)->imm;
    const EqTerm named = eq_is_const(q, wide) ? 0u : eq_named(q, width, EQ_N_INT_F, wide, 0u);
    return named != 0u ? named : eq_const(q, width == 32u ? eq_from_float((float)v) : eq_from_double((double)v), width);
}

static EqTerm eq_float_to_float(Eq* q, EqTerm x, uint32_t width)
{
    const uint64_t v = eq_at(q, x)->imm;
    const EqTerm named = eq_is_const(q, x) ? 0u : eq_named(q, width, EQ_N_F_F, x, 0u);
    return named != 0u ? named : eq_const(q, width == 32u ? eq_from_float((float)eq_as_double(v)) : eq_from_double((double)eq_as_float(v)), width);
}

// X / BY where BY divides X. Of a constant, which the distance of two symbols is, that need not be so, and the product with BY's inverse is
// as right as anything.
static EqTerm eq_exact_quotient(Eq* q, EqTerm x, uint64_t by)
{
    const uint32_t width = eq_at(q, x)->width;
    const uint32_t zeros = (uint32_t)__builtin_ctzll(by);
    const EqTerm shifted = zeros != 0u ? eq_sext(q, eq_ext(q, x, zeros, width - zeros), width) : x;
    const uint64_t odd = by >> zeros;
    uint64_t inverse = odd;
    for (uint32_t i = 0; i < 6; i += 1)
    {
        inverse *= 2 - odd * inverse;
    }
    return odd == 1 ? shifted : eq_is_const(q, shifted) ? eq_const(q, eq_at(q, shifted)->imm * inverse, width) : eq_named(q, width, EQ_N_EXACT_DIV, shifted, eq_const(q, odd, width));
}

#include "equiv_divide.c"

typedef struct EqDivision EqDivision;
struct EqDivision
{
    EqTerm quotient;
    EqTerm rest;
};

// LO (above it HI) divided by BY.
static EqDivision eq_divide(EqRun* run, EqState* s, const EqInsn* in, EqTerm lo, EqTerm hi, EqTerm by, bool is_signed)
{
    Eq* const q = eq_of(run);
    const uint32_t width = eq_at(q, lo)->width;
    const bool plain = is_signed ? hi == eq_sext(q, eq_ext(q, lo, width - 1u, 1u), width) : eq_is_value(q, hi, 0u);
    const uint64_t v = eq_at(q, by)->imm;
    const bool known = eq_is_const(q, by) && v != 0u;
    const bool power = known && (v & (v - 1u)) == 0u && !(is_signed && (v >> (width - 1u)) != 0u);
    const bool exact = plain && known && is_signed && eq_is_exact(run, s, in, lo, v);
    const uint64_t size = (is_signed && known && eq_signed(v, width) < 0 ? 0 - v : v) & eq_mask(width);
    const bool minus_power = known && is_signed && eq_signed(v, width) < 0 && size != 1 && (size & (size - 1)) == 0;
    EqDivision d;
    if (plain && known && eq_is_const(q, lo) && !exact)
    {
        const int64_t x = eq_signed(eq_at(q, lo)->imm, width);
        const int64_t y = eq_signed(v, width);
        const bool minus = is_signed && y == -1;
        const uint64_t quotient = minus ? 0u - (uint64_t)x : is_signed ? (uint64_t)(x / y) : eq_at(q, lo)->imm / v;
        const uint64_t rest = minus ? 0u : is_signed ? (uint64_t)(x % y) : eq_at(q, lo)->imm % v;
        d = (EqDivision){ .quotient = eq_const(q, quotient, width), .rest = eq_const(q, rest, width) };
    }
    else if (exact)
    {
        d = (EqDivision){ .quotient = eq_exact_quotient(q, lo, v), .rest = eq_const(q, 0u, width) };
    }
    else if (plain && power)
    {
        const EqTerm by_bits = eq_const(q, (uint64_t)__builtin_ctzll(v), 8u);
        // A negative number is rounded toward zero, so it first gets V - 1.
        const EqTerm sign = eq_sext(q, eq_ext(q, lo, width - 1u, 1u), width);
        const EqTerm x = is_signed && v != 1u ? eq_add(q, lo, eq_logic(q, EQ_AND, sign, eq_const(q, v - 1u, width))) : lo;
        d.quotient = eq_shift(q, is_signed ? EQ_SAR : EQ_SHR, x, by_bits);
        d.rest = is_signed ? eq_sub(q, lo, eq_shift(q, EQ_SHL, d.quotient, by_bits)) : eq_logic(q, EQ_AND, lo, eq_const(q, v - 1u, width));
    }
    else if (plain && minus_power)
    {
        const EqTerm sign = eq_sext(q, eq_ext(q, lo, width - 1, 1), width);
        const EqTerm x = eq_add(q, lo, eq_logic(q, EQ_AND, sign, eq_const(q, size - 1, width)));
        const EqTerm quotient = eq_shift(q, EQ_SAR, x, eq_const(q, (uint64_t)__builtin_ctzll(size), 8));
        d.quotient = eq_sub(q, eq_const(q, 0, width), quotient);
        d.rest = eq_lin(q, lo, 1, quotient, 0 - size, 0);
    }
    else if (plain && known && width >= 32 && size != 1)
    {
        d.quotient = eq_constant_quotient(q, lo, v, is_signed);
        d.rest = eq_lin(q, lo, 1, d.quotient, 0 - v, 0);
    }
    else if (plain && !is_signed && eq_at(q, lo)->op == EQ_ZEXT && (eq_at(q, by)->op == EQ_ZEXT || known) && width == 64u && eq_at(q, eq_at(q, lo)->a)->width <= 32u &&
             (known ? v >> 32 == 0u : eq_at(q, eq_at(q, by)->a)->width <= 32u))
    {
        const EqTerm x = eq_ext(q, lo, 0u, 32u);
        const EqTerm y = eq_ext(q, by, 0u, 32u);
        d.quotient = eq_zext(q, eq_named(q, 32u, EQ_N_UDIV, x, y), 64u);
        d.rest = eq_zext(q, eq_named(q, 32u, EQ_N_UREM, x, y), 64u);
    }
    else if (plain)
    {
        d.quotient = eq_named(q, width, is_signed ? EQ_N_SDIV : EQ_N_UDIV, lo, by);
        d.rest = eq_named(q, width, is_signed ? EQ_N_SREM : EQ_N_UREM, lo, by);
    }
    else
    {
        d.quotient = eq_func(q, width, is_signed ? EQ_N_SDIV_WIDE : EQ_N_UDIV_WIDE, lo, hi, by);
        d.rest = eq_func(q, width, is_signed ? EQ_N_SREM_WIDE : EQ_N_UREM_WIDE, lo, hi, by);
    }
    return d;
}

// The upper half of the product of A and B.
static EqTerm eq_high_product_of(Eq* q, EqTerm a, EqTerm b, bool is_signed)
{
    const uint32_t width = eq_at(q, a)->width;
    const EqTerm k = eq_is_const(q, a) ? a : b;
    const EqTerm x = k == a ? b : a;
    const EqTermNode n = *eq_at(q, k);
    const EqTerm sign = eq_sext(q, eq_ext(q, x, width - 1u, 1u), width);
    EqTerm result;
    if (n.op == EQ_CONST && n.imm <= 1u)
    {
        result = n.imm == 1u && is_signed ? sign : eq_const(q, 0u, width);
    }
    else if (n.op == EQ_CONST && !eq_is_const(q, x) && (n.imm & (n.imm - 1u)) == 0u && n.imm >> (width - 1u) == 0u)
    {
        const EqTerm by = eq_const(q, width - (uint64_t)__builtin_ctzll(n.imm), 8u);
        result = eq_shift(q, is_signed ? EQ_SAR : EQ_SHR, x, by);
    }
    else if (eq_is_const(q, a) && eq_is_const(q, b))
    {
        const __int128 product = (__int128)eq_signed(eq_at(q, a)->imm, width) * eq_signed(eq_at(q, b)->imm, width);
        const unsigned __int128 plain = (unsigned __int128)eq_at(q, a)->imm * eq_at(q, b)->imm;
        result = eq_const(q, (uint64_t)((is_signed ? (unsigned __int128)product : plain) >> width), width);
    }
    else if (width < 64u)
    {
        const EqTerm wide_a = is_signed ? eq_sext(q, a, 64u) : eq_zext(q, a, 64u);
        const EqTerm wide_b = is_signed ? eq_sext(q, b, 64u) : eq_zext(q, b, 64u);
        result = eq_ext(q, eq_mul(q, wide_a, wide_b), width, width);
    }
    else
    {
        const EqTerm named = eq_named(q, width, is_signed ? EQ_N_SMULH : EQ_N_UMULH, a < b ? a : b, a < b ? b : a);
        const EqTerm quotient = n.op == EQ_CONST ? eq_shifted_quotient(q, named, 0, is_signed) : 0;
        result = quotient != 0 ? quotient : named;
    }
    return result;
}

// The same. If one of them is one of two constants, so is the choice of two products.
static EqTerm eq_high_product(Eq* q, EqTerm a, EqTerm b, bool is_signed)
{
    const EqTerm k = eq_is_const(q, a) || eq_const_arms(q, a) ? a : b;
    const EqTerm x = k == a ? b : a;
    const EqTermNode n = *eq_at(q, k);
    const bool arms = eq_const_arms(q, k);
    const EqTerm yes = arms ? eq_high_product_of(q, n.a, x, is_signed) : 0u;
    return arms ? eq_choose(q, n.c, yes, eq_high_product_of(q, n.b, x, is_signed)) : eq_high_product_of(q, a, b, is_signed);
}

// ---------------------------------------------------------------------------
// Execution
// ---------------------------------------------------------------------------

static EqTerm eq_lane(Eq* q, const EqTerm v[2], uint32_t lane, uint32_t width)
{
    const uint32_t per = 64u / width;
    return eq_ext(q, v[lane / per], lane % per * width, width);
}

static void eq_from_lanes(Eq* q, EqTerm out[2], const EqTerm* lanes, uint32_t width)
{
    const uint32_t per = 64u / width;
    for (uint32_t half = 0u; half < 2u; half += 1u)
    {
        EqTerm v[8];
        memcpy(v, lanes + half * per, per * sizeof(EqTerm));
        out[half] = eq_join_parts(q, v, per);
    }
}

static void eq_step_shift(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    const uint32_t width = in->width;
    const EqOperand* const to = &in->v[in->count - 1u];
    const EqTerm x = eq_value(run, s, in, to, width);
    const EqTerm count = in->count == 1u ? eq_const(q, 1u, 8u) : eq_logic(q, EQ_AND, eq_value(run, s, in, &in->v[0], 8u), eq_const(q, width == 64u ? 63u : 31u, 8u));
    const uint8_t op = in->op == EQ_X_SHL ? EQ_SHL : in->op == EQ_X_SHR ? EQ_SHR : EQ_SAR;
    const uint64_t by = eq_at(q, count)->imm;
    if (in->op == EQ_X_ROL || in->op == EQ_X_ROR || in->op == EQ_X_SHLD || in->op == EQ_X_SHRD)
    {
        const bool twice = in->op == EQ_X_SHLD || in->op == EQ_X_SHRD;
        const bool left = in->op == EQ_X_ROL || in->op == EQ_X_SHLD;
        if (eq_is_const(q, count))
        {
            const uint32_t n = twice ? (uint32_t)by : (uint32_t)by % width;
            if (twice && (in->count != 3u || n > width))
            {
                eq_undecided(s, "a rotation by a variable");
            }
            else if (n != 0u)
            {
                const EqTerm other = twice ? eq_value(run, s, in, &in->v[1], width) : x;
                const EqTerm r = left ? eq_cat(q, eq_ext(q, x, 0u, width - n), eq_ext(q, other, width - n, n)) : eq_cat(q, eq_ext(q, other, 0u, n), eq_ext(q, x, n, width - n));
                eq_put(run, s, in, to, r);
                eq_clear_flags(s);
            }
            else
            {
                eq_put(run, s, in, to, x);
                if (by != 0u)
                {
                    eq_clear_flags(s);
                }
            }
        }
        else if (twice && (in->count != 3u || (width < 32u && eq_known(&s->path, eq_test(q, EQ_IS_BELOW, count, eq_const(q, width, 8u))) != 1u)))
        {
            eq_undecided(s, "a rotation by a variable");
        }
        else
        {
            const EqTerm mask = eq_const(q, width - 1u, 8u);
            const EqTerm n = width < 32u ? eq_logic(q, EQ_AND, count, mask) : count;
            const EqTerm back = eq_logic(q, EQ_AND, eq_sub(q, eq_const(q, 0u, 8u), n), mask);
            const EqTerm other = twice ? eq_value(run, s, in, &in->v[1], width) : x;
            const EqTerm hi = eq_shift(q, left ? EQ_SHL : EQ_SHR, x, n);
            const EqTerm lo = eq_shift(q, left ? EQ_SHR : EQ_SHL, other, back);
            const EqTerm combined = eq_logic(q, EQ_OR, hi, lo);
            const EqTerm r = twice ? eq_choose(q, eq_test(q, EQ_IS_EQUAL, n, eq_const(q, 0u, 8u)), x, combined) : combined;
            eq_put(run, s, in, to, r);
            eq_clear_flags(s);
        }
    }
    else if (eq_is_const(q, count) && by == 0u)
    {
        eq_put(run, s, in, to, x); // the flags stay
    }
    else
    {
        const EqTerm r = eq_shift_or_divide(q, op, x, count);
        eq_put(run, s, in, to, r);
        if (eq_is_const(q, count))
        {
            const bool left = op == EQ_SHL;
            const uint32_t last = left ? width - (uint32_t)by : (uint32_t)by - 1u;
            const bool inside = by <= width;
            const EqBit out = inside ? eq_bits(q, eq_ext(q, x, last, 1u))[0] : op == EQ_SAR ? eq_top_bit(q, x) : BUSTER_EQ_FALSE;
            const EqBit top = eq_top_bit(q, x);
            const EqBit over = left ? eq_xor(q, eq_top_bit(q, r), out) : op == EQ_SHR ? top : BUSTER_EQ_FALSE;
            const EqBit bits[5] = { out, eq_parity(q, r), eq_is_zero(q, r), eq_top_bit(q, r), over };
            const bool carry = inside || op == EQ_SAR;
            eq_set_bits(s, (uint8_t)(EQ_F_PARITY | EQ_F_ZERO | EQ_F_SIGN | (carry ? EQ_F_CARRY : 0u) | (by == 1u ? EQ_F_OVERFLOW : 0u)), bits);
        }
        else
        {
            eq_clear_flags(s);
        }
    }
}

// In tests/compiler/equiv_vector.c.
static void eq_mark_control(Eq* q, EqBit f);
static EqTerm eq_from_bits(Eq* q, const EqBit* bits, uint32_t width);
static EqTerm eq_count_ones(Eq* q, EqTerm x);
static EqTerm eq_shift_lane_by_term(Eq* q, uint8_t op, EqTerm x, EqTerm count);

// The place of X's lowest bit that is 1, or how many zeros are above its highest one, bit by bit. 0 if X is 0.
static EqTerm eq_first_one(Eq* q, EqTerm x, bool leading, uint32_t digits)
{
    const uint32_t width = eq_at(q, x)->width;
    EqBit bits[64];
    EqBit out[8] = { BUSTER_EQ_FALSE };
    EqBit none = BUSTER_EQ_TRUE; // so far
    memcpy(bits, eq_bits(q, x), width * sizeof(EqBit));
    for (uint32_t i = 0u; i < width; i += 1u)
    {
        const EqBit one = bits[leading ? width - 1u - i : i];
        const EqBit here = eq_and(q, none, one);
        none = eq_and(q, none, eq_not(one));
        for (uint32_t k = 0u; k < digits; k += 1u)
        {
            out[k] = (i >> k & 1u) != 0u ? eq_or(q, out[k], here) : out[k];
        }
    }
    return eq_from_bits(q, out, digits);
}

static void eq_step_count(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    const uint32_t width = in->width;
    const EqTerm x = eq_value(run, s, in, &in->v[0], width);
    const bool leading = in->op == EQ_X_BSR || in->op == EQ_X_LZCNT;
    const bool scan = in->op == EQ_X_BSF || in->op == EQ_X_BSR;
    const uint32_t digits = width == 64u ? 6u : width == 32u ? 5u : 4u;
    const EqBit zero = eq_is_zero(q, x);
    const uint64_t v = eq_at(q, x)->imm;
    EqTerm n;
    if (eq_is_const(q, x))
    {
        const uint64_t zeros = v == 0u ? 0u : leading ? (uint64_t)__builtin_clzll(v) - (64u - width) : (uint64_t)__builtin_ctzll(v);
        n = eq_const(q, zeros, digits);
    }
    else
    {
        n = q->lanes ? eq_first_one(q, x, leading, digits) : eq_named(q, digits, leading ? EQ_N_CLZ : EQ_N_CTZ, x, 0u);
    }
    const EqTerm r = eq_zext(q, in->op == EQ_X_BSR ? eq_invert(q, n) : n, width);
    const EqTerm result = scan ? r : eq_choose(q, zero, eq_const(q, width, width), r);
    const EqTerm before = s->r[in->v[1].reg];
    eq_put(run, s, in, &in->v[1], result);
    // bsf and bsr of zero leave the register alone, its upper half too.
    s->r[in->v[1].reg] = scan ? eq_choose(q, zero, before, s->r[in->v[1].reg]) : s->r[in->v[1].reg];
    const EqBit bits[5] = { zero, BUSTER_EQ_FALSE, scan ? zero : eq_is_zero(q, result), BUSTER_EQ_FALSE, BUSTER_EQ_FALSE };
    eq_set_bits(s, scan ? EQ_F_ZERO : EQ_F_ZERO | EQ_F_CARRY, bits);
}

// The bits of X that MASK chooses, moved together, or X's low bits moved to where MASK has them.
static EqTerm eq_squeeze_bits(Eq* q, EqTerm x, EqTerm mask, bool together)
{
    const uint32_t width = eq_at(q, x)->width;
    EqBit from[64];
    EqBit chosen[64];
    EqBit out[64];
    EqBit counts[66] = { BUSTER_EQ_TRUE }; // whether so many bits before this one are chosen
    memcpy(from, eq_bits(q, x), width * sizeof(EqBit));
    memcpy(chosen, eq_bits(q, mask), width * sizeof(EqBit));
    for (uint32_t i = 0u; i < width; i += 1u)
    {
        out[i] = BUSTER_EQ_FALSE;
        eq_mark_control(q, chosen[i]);
    }
    for (uint32_t i = 0u; i < width; i += 1u)
    {
        for (uint32_t k = 0u; k <= i; k += 1u)
        {
            const EqBit here = eq_and(q, chosen[i], counts[k]);
            const uint32_t to = together ? k : i;
            out[to] = eq_or(q, out[to], eq_and(q, here, from[together ? i : k]));
        }
        for (uint32_t k = i + 2u; k-- != 0u;)
        {
            counts[k] = eq_ite(q, chosen[i], k != 0u ? counts[k - 1u] : BUSTER_EQ_FALSE, k <= i ? counts[k] : BUSTER_EQ_FALSE);
        }
    }
    return eq_from_bits(q, out, width);
}

// popcnt and the instructions of BMI1 and BMI2, which clang uses for x86-64-v3 and above. They write a register apart from what they
// take, and most leave some flags undefined or alone.
static void eq_step_bits(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    const uint32_t width = in->width;
    const bool three = in->count == 3u && in->op != EQ_X_MULX;
    const EqOperand* const to = &in->v[in->count - 1u];
    const EqTerm one = eq_const(q, 1u, width);
    const EqTerm y = eq_value(run, s, in, &in->v[0], in->v[0].kind == 'i' ? 8u : width);
    const EqTerm x = three ? eq_value(run, s, in, &in->v[1], width) : y;
    const EqTerm count = eq_logic(q, EQ_AND, eq_ext(q, y, 0u, 8u), eq_const(q, width - 1u, 8u));
    EqTerm tested = 0u; // the carry says whether it is zero, or with CARRY whether it isn't
    EqBit carry = BUSTER_EQ_FALSE;
    EqTerm r = x;
    uint8_t known = EQ_F_CARRY | EQ_F_ZERO | EQ_F_SIGN | EQ_F_OVERFLOW;
    switch (in->op)
    {
        case EQ_X_POPCNT:
            r = eq_count_ones(q, x);
            known = EQ_F_ALL;
            break;
        case EQ_X_ANDN: r = eq_logic(q, EQ_AND, eq_invert(q, x), y); break;
        case EQ_X_BLSI:
            r = eq_logic(q, EQ_AND, x, eq_sub(q, eq_const(q, 0u, width), x));
            tested = x;
            carry = BUSTER_EQ_TRUE;
            break;
        case EQ_X_BLSMSK:
            r = eq_logic(q, EQ_XOR, x, eq_sub(q, x, one));
            tested = x;
            break;
        case EQ_X_BLSR:
            r = eq_logic(q, EQ_AND, x, eq_sub(q, x, one));
            tested = x;
            break;
        case EQ_X_BZHI:
        {
            const EqTerm low = eq_sub(q, eq_shift(q, EQ_SHL, one, count), one);
            carry = eq_not(eq_test(q, EQ_IS_BELOW, eq_ext(q, y, 0u, 8u), eq_const(q, width, 8u)));
            r = eq_choose(q, carry, x, eq_logic(q, EQ_AND, x, low));
            break;
        }
        case EQ_X_BEXTR:
        {
            const EqTerm length = eq_ext(q, y, 8u, 8u);
            const EqTerm low = eq_sub(q, eq_shift(q, EQ_SHL, one, eq_logic(q, EQ_AND, length, eq_const(q, width - 1u, 8u))), one);
            const EqTerm from = eq_choose(q, eq_test(q, EQ_IS_BELOW, eq_ext(q, y, 0u, 8u), eq_const(q, width, 8u)), eq_shift(q, EQ_SHR, x, count), eq_const(q, 0u, width));
            r = eq_choose(q, eq_test(q, EQ_IS_BELOW, length, eq_const(q, width, 8u)), eq_logic(q, EQ_AND, from, low), from);
            known = EQ_F_CARRY | EQ_F_ZERO | EQ_F_OVERFLOW;
            break;
        }
        case EQ_X_MULX:
        {
            const EqTerm by = eq_ext(q, s->r[EQ_RDX], 0u, width);
            const EqTerm low = eq_mul(q, x, by);
            r = eq_high_product(q, x, by, false);
            eq_put(run, s, in, &in->v[1], low); // and if both are one register, it gets the high half
            known = 0u;
            break;
        }
        case EQ_X_PDEP:
        case EQ_X_PEXT:
        {
            // By a variable mask the bits are only of a useful size if the lowest ones come first, as in a kernel.
            const bool together = in->op == EQ_X_PEXT;
            const bool plain = q->lanes || eq_is_const(q, y);
            r = plain ? eq_squeeze_bits(q, x, y, together) : eq_named(q, width, together ? EQ_N_PEXT : EQ_N_PDEP, x, y);
            known = 0u;
            break;
        }
        case EQ_X_RORX:
        {
            const uint32_t n = (uint32_t)eq_at(q, count)->imm;
            r = n == 0u ? x : eq_cat(q, eq_ext(q, x, 0u, n), eq_ext(q, x, n, width - n));
            known = 0u;
            break;
        }
        case EQ_X_SARX:
            r = eq_shift(q, EQ_SAR, x, count);
            known = 0u;
            break;
        case EQ_X_SHLX:
            r = eq_shift(q, EQ_SHL, x, count);
            known = 0u;
            break;
        case EQ_X_SHRX:
            r = eq_shift(q, EQ_SHR, x, count);
            known = 0u;
            break;
        default: break;
    }
    eq_put(run, s, in, to, r);
    if (known != 0u)
    {
        // They are worked out when something reads them. Whether many comparisons are all false may be a large question.
        const bool counts = in->op == EQ_X_POPCNT;
        s->flags = (EqFlags){ .kind = counts ? EQ_FL_COUNT : EQ_FL_CHOSEN, .a = counts ? x : tested, .r = r, .bit = { carry }, .known = known };
    }
}

// Copies are taken to read everything before they write anything. The processor doesn't when a copy goes into its own source, but
// then C allows only memmove, and for that see MOVES.
static void eq_step_string(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    const uint32_t bytes = in->width / 8u;
    const uint64_t times = in->rep ? eq_at(q, s->r[EQ_RCX])->imm : 1u;
    if ((in->rep && !eq_is_const(q, s->r[EQ_RCX])) || times > 4096u || times * bytes > 4096u)
    {
        eq_undecided(s, "a string instruction of variable or large length");
    }
    else
    {
        const bool copies = in->op == EQ_X_MOVS;
        const EqTerm byte = eq_ext(q, s->r[EQ_RAX], 0u, 8u);
        const bool alike = copies || bytes == 1u || eq_is_const(q, s->r[EQ_RAX]);
        for (uint32_t i = 1u; i < bytes && !copies && alike; i += 1u)
        {
            eq_undecided(s, eq_ext(q, s->r[EQ_RAX], 8u * i, 8u) == byte ? NULL : "a string instruction with a pattern");
        }
        eq_undecided(s, alike ? NULL : "a string instruction with a pattern");
        eq_undecided(s, copies && s->moves ? "a copy that may overlap" : NULL);
        eq_copy(run, s, s->r[EQ_RDI], copies ? s->r[EQ_RSI] : 0u, byte, (uint32_t)times * bytes);
        s->r[EQ_RDI] = eq_offset(q, s->r[EQ_RDI], times * bytes);
        s->r[EQ_RSI] = copies ? eq_offset(q, s->r[EQ_RSI], times * bytes) : s->r[EQ_RSI];
        s->r[EQ_RCX] = in->rep ? eq_const(q, 0u, 64u) : s->r[EQ_RCX];
    }
}

static void eq_step_vector(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    const EqOperand* const to = &in->v[in->count - 1u];
    const EqOperand* const from = &in->v[in->count == 3u ? 1u : 0u];
    const uint32_t width = in->width;
    EqTerm a[2] = { 0u, 0u };
    EqTerm b[2] = { 0u, 0u };
    EqTerm out[2] = { 0u, 0u };
    if (in->op == EQ_X_MOVXMM && to->kind == 'm')
    {
        eq_vector(run, s, in, from, a);
        const EqTerm addr = eq_operand_address(run, s, in, to);
        if (in->aligned)
        {
            eq_check_alignment(run, s, to, addr);
        }
        eq_write_memory(run, s, addr, a[0]);
        eq_write_memory(run, s, eq_offset(q, addr, 8u), a[1]);
    }
    else if (in->op == EQ_X_MOVLOW || in->op == EQ_X_MOVD)
    {
        const EqTerm v = eq_value(run, s, in, from, width);
        if (to->kind != 'x')
        {
            eq_put(run, s, in, to, v);
        }
        else if (in->op == EQ_X_MOVLOW && from->kind == 'x')
        {
            s->x[to->reg][0] = width == 64u ? v : eq_cat(q, eq_ext(q, s->x[to->reg][0], 32u, 32u), v);
        }
        else
        {
            s->x[to->reg][0] = eq_zext(q, v, 64u);
            s->x[to->reg][1] = eq_const(q, 0u, 64u);
        }
    }
    else if (in->op == EQ_X_MOVHALF && to->kind == 'm')
    {
        eq_write_memory(run, s, eq_operand_address(run, s, in, to), s->x[from->reg][in->from]);
    }
    else if (in->op == EQ_X_MOVHALF)
    {
        s->x[to->reg][in->from] = eq_value(run, s, in, from, 64u);
    }
    else if (in->op == EQ_X_PEXTRW)
    {
        eq_vector(run, s, in, from, a);
        eq_put(run, s, in, to, eq_zext(q, eq_lane(q, a, (uint32_t)in->v[0].value & 7u, 16u), to->kind == 'm' ? 16u : 32u));
    }
    else if (in->op == EQ_X_PINSRW)
    {
        EqTerm lanes[8];
        eq_vector(run, s, in, to, a);
        for (uint32_t i = 0u; i < 8u; i += 1u)
        {
            lanes[i] = i == ((uint32_t)in->v[0].value & 7u) ? eq_value(run, s, in, from, 16u) : eq_lane(q, a, i, 16u);
        }
        eq_from_lanes(q, s->x[to->reg], lanes, 16u);
    }
    else if (in->op == EQ_X_PMOVMSKB || in->op == EQ_X_MOVMSK)
    {
        eq_vector(run, s, in, from, a);
        const uint32_t lane = in->op == EQ_X_PMOVMSKB ? 8u : in->from;
        EqTerm mask = eq_ext(q, a[0], lane - 1u, 1u);
        for (uint32_t i = 1u; i < 128u / lane; i += 1u)
        {
            mask = eq_cat(q, eq_ext(q, eq_lane(q, a, i, lane), lane - 1u, 1u), mask);
        }
        eq_put(run, s, in, to, eq_zext(q, mask, width));
    }
    else
    {
        EqTerm lanes[16];
        const uint32_t count = width <= 64u ? 128u / width : 0u;
        eq_vector(run, s, in, from, b);
        eq_vector(run, s, in, to, a);
        out[0] = b[0];
        out[1] = b[1];
        for (uint32_t h = 0u; h < 2u && (in->op == EQ_X_PXOR || in->op == EQ_X_PAND || in->op == EQ_X_PANDN || in->op == EQ_X_POR); h += 1u)
        {
            const uint8_t op = in->op == EQ_X_PXOR ? EQ_XOR : in->op == EQ_X_POR ? EQ_OR : EQ_AND;
            out[h] = eq_logic(q, op, in->op == EQ_X_PANDN ? eq_invert(q, a[h]) : a[h], b[h]);
        }
        const uint64_t imm = (uint64_t)in->v[0].value;
        const uint32_t per = width <= 64u ? 64u / width : 1u;
        const EqTerm zero = width <= 64u ? eq_const(q, 0u, width) : 0u;
        const EqTerm ones = width <= 64u ? eq_const(q, UINT64_MAX, width) : 0u;
        const bool shift = in->op == EQ_X_PSLL || in->op == EQ_X_PSRL || in->op == EQ_X_PSRA;
        const EqTerm shift_count = shift ? (in->v[0].kind == 'i' ? eq_const(q, imm & 0xFFu, 64u) : b[0]) : 0u;
        const EqBit shift_over = shift && width <= 64u ? eq_test(q, EQ_IS_BELOW, eq_const(q, width - 1u, 64u), shift_count) : BUSTER_EQ_FALSE;
        const EqTerm shift_low = shift && width <= 64u ? eq_logic(q, EQ_AND, eq_ext(q, shift_count, 0u, 8u), eq_const(q, width == 64u ? 63u : 31u, 8u)) : 0u;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const EqTerm x = eq_lane(q, a, i, width);
            const EqTerm y = eq_lane(q, b, i, width);
            const uint32_t pick = (uint32_t)(imm >> (2u * (i & 3u))) & 3u;
            EqTerm v = y;
            switch (in->op)
            {
                case EQ_X_PADD: v = eq_add(q, x, y); break;
                case EQ_X_PSUB: v = eq_sub(q, x, y); break;
                case EQ_X_PMULL: v = eq_mul(q, x, y); break;
                case EQ_X_PMULUDQ: v = eq_mul(q, eq_zext(q, eq_ext(q, x, 0u, 32u), 64u), eq_zext(q, eq_ext(q, y, 0u, 32u), 64u)); break;
                case EQ_X_PCMPEQ: v = eq_choose(q, eq_test(q, EQ_IS_EQUAL, x, y), ones, zero); break;
                case EQ_X_PCMPGT: v = eq_choose(q, eq_test(q, EQ_IS_LESS, y, x), ones, zero); break;
                case EQ_X_PSHUFD: v = eq_lane(q, b, pick, 32u); break;
                case EQ_X_PSHUFLW: v = i < 4u ? eq_lane(q, b, pick, 16u) : y; break;
                case EQ_X_PSHUFHW: v = i >= 4u ? eq_lane(q, b, 4u + pick, 16u) : y; break;
                case EQ_X_SHUFP: v = eq_lane(q, i < per ? a : b, width == 32u ? pick : (uint32_t)(imm >> i) & 1u, width); break;
                case EQ_X_UNPCKL: v = eq_lane(q, (i & 1u) == 0u ? a : b, i / 2u, width); break;
                case EQ_X_UNPCKH: v = eq_lane(q, (i & 1u) == 0u ? a : b, per + i / 2u, width); break;
                case EQ_X_PSLL: v = q->lanes ? eq_shift_lane_by_term(q, EQ_SHL, x, shift_count) : eq_choose(q, shift_over, zero, eq_shift(q, EQ_SHL, x, shift_low)); break;
                case EQ_X_PSRL: v = q->lanes ? eq_shift_lane_by_term(q, EQ_SHR, x, shift_count) : eq_choose(q, shift_over, zero, eq_shift(q, EQ_SHR, x, shift_low)); break;
                case EQ_X_PSRA: v = q->lanes ? eq_shift_lane_by_term(q, EQ_SAR, x, shift_count) : eq_choose(q, shift_over, eq_shift(q, EQ_SAR, x, eq_const(q, width - 1u, 8u)), eq_shift(q, EQ_SAR, x, shift_low)); break;
                default: break;
            }
            lanes[i] = v;
        }
        const bool by_lanes = in->op == EQ_X_PADD || in->op == EQ_X_PSUB || in->op == EQ_X_PMULL || in->op == EQ_X_PMULUDQ || in->op == EQ_X_PCMPEQ || in->op == EQ_X_PCMPGT || in->op == EQ_X_PSHUFD || in->op == EQ_X_PSHUFLW ||
                              in->op == EQ_X_PSHUFHW || in->op == EQ_X_SHUFP || in->op == EQ_X_UNPCKL || in->op == EQ_X_UNPCKH || in->op == EQ_X_PSLL || in->op == EQ_X_PSRL || in->op == EQ_X_PSRA;
        if (by_lanes)
        {
            eq_from_lanes(q, out, lanes, width);
        }
        else if (in->op == EQ_X_PSLLDQ || in->op == EQ_X_PSRLDQ)
        {
            EqTerm bytes[16];
            for (uint32_t i = 0u; i < 16u; i += 1u)
            {
                const uint64_t at = in->op == EQ_X_PSRLDQ ? i + imm : i - imm;
                bytes[i] = at < 16u ? eq_lane(q, a, (uint32_t)at, 8u) : eq_const(q, 0u, 8u);
            }
            eq_from_lanes(q, out, bytes, 8u);
        }
        else if (in->op == EQ_X_MOVHL)
        {
            out[0] = b[1];
            out[1] = a[1];
        }
        s->x[to->reg][0] = out[0];
        s->x[to->reg][1] = out[1];
    }
}

// The mask that cmpltsd and the like give for the lanes X and Y.
static EqTerm eq_float_mask(Eq* q, uint8_t test, EqTerm x, EqTerm y)
{
    const uint32_t width = eq_at(q, x)->width;
    const uint32_t what = test & 3u;
    const EqBit less = what == 1u || what == 2u ? eq_float_test(q, x, y, 1u) : BUSTER_EQ_FALSE;
    const EqBit equal = what == 0u || what == 2u ? eq_float_test(q, x, y, 2u) : BUSTER_EQ_FALSE;
    const EqBit yes = what == 3u ? eq_float_test(q, x, y, 0u) : eq_or(q, less, equal);
    return eq_choose(q, test >= 4u ? eq_not(yes) : yes, eq_const(q, UINT64_MAX, width), eq_const(q, 0u, width));
}

static uint32_t eq_float_name(uint8_t op)
{
    return op == EQ_X_FADD ? EQ_N_FADD : op == EQ_X_FSUB ? EQ_N_FSUB : op == EQ_X_FMUL ? EQ_N_FMUL : EQ_N_FDIV;
}

static void eq_step_packed_float(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    EqTerm a[2] = { 0u, 0u };
    EqTerm b[2] = { 0u, 0u };
    EqTerm lanes[4];
    eq_vector(run, s, in, &in->v[0], b);
    if (in->op != EQ_X_CVTTPS2DQ)
    {
        eq_vector(run, s, in, &in->v[1], a);
    }
    for (uint32_t i = 0u; i < 128u / in->width; i += 1u)
    {
        const EqTerm y = eq_lane(q, b, i, in->width);
        if (in->op == EQ_X_CVTTPS2DQ)
        {
            // clang builds powers of two for variable lane shifts as cvttps2dq((k << 23) + 1.0f).
            const EqTermNode ny = *eq_at(q, y);
            const bool pow2 = ny.op == EQ_LIN && ny.imm == 0x800000u && eq_is_const(q, ny.b) && eq_at(q, ny.b)->imm == 0x3F800000u;
            const EqTerm k = pow2 ? ny.a : 0u;
            const bool small = pow2 && ((eq_at(q, k)->op == EQ_ZEXT && eq_at(q, eq_at(q, k)->a)->width <= 5u) || eq_known(&s->path, eq_test(q, EQ_IS_BELOW, k, eq_const(q, 32u, 32u))) == 1u);
            lanes[i] = small ? eq_shift(q, EQ_SHL, eq_const(q, 1u, 32u), eq_ext(q, k, 0u, 8u)) : eq_float_to_int(q, y, 32u);
        }
        else
        {
            const EqTerm x = eq_lane(q, a, i, in->width);
            lanes[i] = in->op == EQ_X_FMASK ? eq_float_mask(q, in->cc, x, y) : eq_float_op(q, eq_float_name(in->op), x, y);
        }
    }
    eq_from_lanes(q, s->x[in->v[1].reg], lanes, in->width);
}

// Materializes a lazy FE_INVALID sentinel (UINT32_MAX - call_version) into a BDD bit only when observed or updated (#6796).
static EqBit eq_fenv_bit(Eq* q, EqBit b)
{
    return b >= UINT32_MAX - 1024u ? eq_bits(q, eq_word(q, 1u, EQ_W_FENV, UINT32_MAX - b, 0u, 0u))[0] : b;
}

static void eq_step_float(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    const bool vex = in->name[0] == 'v';
    const EqOperand* const to = &in->v[in->count - 1u];
    const EqOperand* const merge = in->count == 3u ? &in->v[1] : to;
    const uint32_t width = in->width;
    const uint32_t from = in->op == EQ_X_CVT_INT_F || in->op == EQ_X_CVT_F_INT || in->op == EQ_X_CVT_F_UINT || in->op == EQ_X_RINT_F_INT || in->op == EQ_X_CVT_F_F ? in->from : width;
    const EqTerm y = eq_value(run, s, in, &in->v[0], from);
    if (in->op == EQ_X_FCMP)
    {
        const EqTerm x = eq_value(run, s, in, to, width);
        eq_set_flags(s, EQ_FL_FCMP, x, y, 0u, false);
        if (in->from != 0u)
        {
            s->fp_invalid = eq_or(q, eq_fenv_bit(q, s->fp_invalid), eq_float_test(q, x, y, 0u));
        }
    }
    else if (in->op == EQ_X_CVT_F_INT)
    {
        eq_put(run, s, in, to, eq_float_to_int(q, y, width));
    }
    else if (in->op == EQ_X_CVT_F_UINT)
    {
        eq_put(run, s, in, to, eq_float_to_uint(q, &s->path, y, width));
    }
    else if (in->op == EQ_X_RINT_F_INT)
    {
        eq_put(run, s, in, to, eq_float_round_int(q, y, width));
    }
    else
    {
        EqTerm r;
        if (in->op == EQ_X_CVT_INT_F)
        {
            r = eq_int_to_float(q, y, width);
        }
        else if (in->op == EQ_X_CVT_F_F)
        {
            r = eq_float_to_float(q, y, width);
        }
        else if (in->op == EQ_X_FSQRT)
        {
            const uint64_t v = eq_at(q, y)->imm;
            const uint64_t root = width == 32u ? eq_from_float(__builtin_sqrtf(eq_as_float(v))) : eq_from_double(__builtin_sqrt(eq_as_double(v)));
            r = eq_is_const(q, y) ? eq_const(q, root, width) : eq_named(q, width, EQ_N_FSQRT, y, 0u);
        }
        else
        {
            const EqTerm x = eq_value(run, s, in, merge, width);
            r = in->op == EQ_X_FMASK ? eq_float_mask(q, in->cc, x, y) : eq_float_op(q, eq_float_name(in->op), x, y);
        }
        const EqTerm lo_src = s->x[merge->reg][0];
        const EqTerm hi_src = s->x[merge->reg][1];
        s->x[to->reg][0] = width == 64u ? r : eq_cat(q, eq_ext(q, lo_src, 32u, 32u), r);
        if (vex)
        {
            s->x[to->reg][1] = hi_src;
            for (uint32_t k = 2u; k < 8u; k += 1u)
            {
                s->x[to->reg][k] = eq_const(q, 0u, 64u);
            }
        }
    }
}

static void eq_step_multiply(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    const uint32_t width = in->width;
    const EqTerm x = eq_value(run, s, in, &in->v[0], width);
    if (in->count > 1u)
    {
        const EqTerm y = eq_value(run, s, in, &in->v[1], width);
        eq_put(run, s, in, &in->v[in->count - 1u], eq_mul(q, x, y));
        eq_set_flags(s, EQ_FL_MUL, x, y, 0u, false);
    }
    else
    {
        const bool is_signed = in->op == EQ_X_IMUL;
        const EqTerm y = eq_ext(q, s->r[EQ_RAX], 0u, width);
        const EqTerm low = eq_mul(q, x, y);
        const EqTerm high = eq_high_product(q, x, y, is_signed);
        const EqTerm fill = is_signed ? eq_sext(q, eq_ext(q, low, width - 1u, 1u), width) : eq_const(q, 0u, width);
        const EqBit over = eq_not(eq_test(q, EQ_IS_EQUAL, high, fill));
        const EqBit bits[5] = { over, BUSTER_EQ_FALSE, BUSTER_EQ_FALSE, BUSTER_EQ_FALSE, over };
        eq_set_register(q, s, EQ_RAX, width == 8u ? eq_cat(q, high, low) : low);
        if (width != 8u)
        {
            eq_set_register(q, s, EQ_RDX, high);
        }
        eq_set_bits(s, EQ_F_CARRY | EQ_F_OVERFLOW, bits);
    }
}

static void eq_step_divide(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    const uint32_t width = in->width;
    const bool is_signed = in->op == EQ_X_IDIV;
    const EqTerm by = eq_value(run, s, in, &in->v[0], width);
    const EqTerm lo = eq_ext(q, s->r[EQ_RAX], 0u, width);
    const EqTerm hi = width == 8u ? eq_ext(q, s->r[EQ_RAX], 8u, 8u) : eq_ext(q, s->r[EQ_RDX], 0u, width);
    eq_check_division(run, s, lo, hi, by, is_signed);
    const EqDivision d = eq_divide(run, s, in, lo, hi, by, is_signed);
    eq_set_register(q, s, EQ_RAX, width == 8u ? eq_cat(q, d.rest, d.quotient) : d.quotient);
    if (width != 8u)
    {
        eq_set_register(q, s, EQ_RDX, d.rest);
    }
    eq_clear_flags(s);
}

// add, adc, sub, sbb, and, or, xor, cmp, test, neg, inc and dec.
static void eq_step_arithmetic(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    const uint32_t width = in->width;
    const bool alone = in->op == EQ_X_NEG || in->op == EQ_X_INC || in->op == EQ_X_DEC;
    const EqOperand* const to = &in->v[in->count - 1u];
    const EqTerm x = in->op == EQ_X_NEG ? eq_const(q, 0u, width) : eq_value(run, s, in, to, width);
    const EqTerm y = in->op == EQ_X_NEG ? eq_value(run, s, in, to, width) : alone ? eq_const(q, 1u, width) : eq_value(run, s, in, &in->v[0], width);
    EqTerm r = x;
    if (in->op == EQ_X_ADC || in->op == EQ_X_SBB)
    {
        const bool minus = in->op == EQ_X_SBB;
        const EqBit carry = eq_flag(run, s, EQ_F_CARRY);
        const EqTerm one = eq_choose(q, carry, eq_const(q, 1u, width), eq_const(q, 0u, width));
        const EqTerm part = minus ? eq_sub(q, x, y) : eq_add(q, x, y);
        r = minus ? eq_sub(q, part, one) : eq_add(q, part, one);
        // Both steps may carry or overflow, but not both of them at once, or their effects undo each other.
        const EqBit c = minus ? eq_or(q, eq_test(q, EQ_IS_BELOW, x, y), eq_test(q, EQ_IS_BELOW, part, one)) : eq_or(q, eq_test(q, EQ_ADD_CARRIES, x, y), eq_test(q, EQ_ADD_CARRIES, part, one));
        const uint32_t overflows = minus ? EQ_SUB_OVERFLOWS : EQ_ADD_OVERFLOWS;
        const EqBit o = eq_xor(q, eq_test(q, overflows, x, y), eq_test(q, overflows, part, one));
        const EqBit bits[5] = { c, eq_parity(q, r), eq_is_zero(q, r), eq_top_bit(q, r), o };
        eq_set_bits(s, EQ_F_ALL, bits);
    }
    else if (in->op == EQ_X_ADD || in->op == EQ_X_INC)
    {
        r = eq_add(q, x, y);
        eq_set_flags(s, EQ_FL_ADD, x, y, r, in->op == EQ_X_INC);
    }
    else if (in->op == EQ_X_AND || in->op == EQ_X_TEST || in->op == EQ_X_OR || in->op == EQ_X_XOR)
    {
        r = eq_logic(q, in->op == EQ_X_OR ? EQ_OR : in->op == EQ_X_XOR ? EQ_XOR : EQ_AND, x, y);
        eq_set_flags(s, EQ_FL_LOGIC, 0u, 0u, r, false);
        if (width >= 32u && x != y && eq_is_const(q, x) && eq_is_const(q, y) && (in->op == EQ_X_AND || in->op == EQ_X_TEST))
        {
            const uint64_t mask = eq_at(q, y)->imm;
            eq_round_address(run, s, eq_at(q, x)->imm, width == 32u ? (uint64_t)(int32_t)mask : mask, in->op == EQ_X_AND && to->kind == 'r' && to->reg == EQ_RSP);
        }
    }
    else
    {
        r = eq_sub(q, x, y);
        eq_set_flags(s, EQ_FL_SUB, x, y, r, in->op == EQ_X_DEC);
    }
    if (in->op != EQ_X_CMP && in->op != EQ_X_TEST)
    {
        eq_put(run, s, in, to, r);
    }
}

// Executes one instruction that isn't a jump, a call or a return.
static void eq_step(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    const uint32_t width = in->width;
    eq_prepare_pointers(run, s, in);
    switch (in->op)
    {
        case EQ_X_NOP: break;
        case EQ_X_WIDE: eq_step_wide(run, s, in); break;
        case EQ_X_MOV: eq_put(run, s, in, &in->v[1], eq_value(run, s, in, &in->v[0], width)); break;
        case EQ_X_MOVZX: eq_put(run, s, in, &in->v[1], eq_zext(q, eq_value(run, s, in, &in->v[0], in->from), width)); break;
        case EQ_X_MOVSX: eq_put(run, s, in, &in->v[1], eq_sext(q, eq_value(run, s, in, &in->v[0], in->from), width)); break;
        case EQ_X_LEA: eq_put(run, s, in, &in->v[1], eq_ext(q, eq_operand_address(run, s, in, &in->v[0]), 0u, width)); break;
        case EQ_X_ADD:
        case EQ_X_ADC:
        case EQ_X_SUB:
        case EQ_X_SBB:
        case EQ_X_AND:
        case EQ_X_OR:
        case EQ_X_XOR:
        case EQ_X_CMP:
        case EQ_X_TEST:
        case EQ_X_NEG:
        case EQ_X_INC:
        case EQ_X_DEC: eq_step_arithmetic(run, s, in); break;
        case EQ_X_NOT: eq_put(run, s, in, &in->v[0], eq_invert(q, eq_value(run, s, in, &in->v[0], width))); break;
        case EQ_X_SHL:
        case EQ_X_SHR:
        case EQ_X_SAR:
        case EQ_X_ROL:
        case EQ_X_ROR:
        case EQ_X_SHLD:
        case EQ_X_SHRD: eq_step_shift(run, s, in); break;
        case EQ_X_IMUL:
        case EQ_X_MUL: eq_step_multiply(run, s, in); break;
        case EQ_X_DIV:
        case EQ_X_IDIV: eq_step_divide(run, s, in); break;
        case EQ_X_EXTEND_A: eq_set_register(q, s, EQ_RAX, eq_sext(q, eq_ext(q, s->r[EQ_RAX], 0u, width / 2u), width)); break;
        case EQ_X_EXTEND_D: eq_set_register(q, s, EQ_RDX, eq_sext(q, eq_ext(q, s->r[EQ_RAX], width - 1u, 1u), width)); break;
        case EQ_X_BSF:
        case EQ_X_BSR:
        case EQ_X_TZCNT:
        case EQ_X_LZCNT: eq_step_count(run, s, in); break;
        case EQ_X_POPCNT:
        case EQ_X_ANDN:
        case EQ_X_BEXTR:
        case EQ_X_BLSI:
        case EQ_X_BLSMSK:
        case EQ_X_BLSR:
        case EQ_X_BZHI:
        case EQ_X_MULX:
        case EQ_X_PDEP:
        case EQ_X_PEXT:
        case EQ_X_RORX:
        case EQ_X_SARX:
        case EQ_X_SHLX:
        case EQ_X_SHRX: eq_step_bits(run, s, in); break;
        case EQ_X_BSWAP:
        {
            const EqTerm x = eq_value(run, s, in, &in->v[0], width);
            EqTerm r = eq_ext(q, x, width - 8u, 8u);
            for (uint32_t i = 1u; i < width / 8u; i += 1u)
            {
                r = eq_cat(q, eq_ext(q, x, width - 8u - 8u * i, 8u), r);
            }
            eq_put(run, s, in, &in->v[0], r);
            break;
        }
        case EQ_X_BT:
        case EQ_X_BTS:
        case EQ_X_BTR:
        case EQ_X_BTC:
        {
            const EqTerm x = eq_value(run, s, in, &in->v[1], width);
            const EqTerm by = eq_logic(q, EQ_AND, eq_value(run, s, in, &in->v[0], in->v[0].kind == 'i' ? 8u : width), eq_const(q, width - 1u, in->v[0].kind == 'i' ? 8u : width));
            const EqBit bits[5] = { eq_bits(q, eq_ext(q, eq_shift(q, EQ_SHR, x, eq_ext(q, by, 0u, 8u)), 0u, 1u))[0], 0u, 0u, 0u, 0u };
            eq_undecided(s, in->v[1].kind == 'm' && in->v[0].kind != 'i' ? "a bit test beyond its operand" : NULL);
            if (in->op != EQ_X_BT)
            {
                const EqTerm one = eq_shift(q, EQ_SHL, eq_const(q, 1u, width), eq_ext(q, by, 0u, 8u));
                eq_put(run, s, in, &in->v[1], in->op == EQ_X_BTR ? eq_logic(q, EQ_AND, x, eq_invert(q, one)) : eq_logic(q, in->op == EQ_X_BTS ? EQ_OR : EQ_XOR, x, one));
            }
            eq_set_bits(s, EQ_F_CARRY, bits);
            break;
        }
        case EQ_X_XCHG:
        {
            const EqTerm x = eq_value(run, s, in, &in->v[0], width);
            eq_put(run, s, in, &in->v[0], eq_value(run, s, in, &in->v[1], width));
            eq_put(run, s, in, &in->v[1], x);
            break;
        }
        case EQ_X_PUSH:
        {
            const EqTerm x = eq_value(run, s, in, &in->v[0], 64u);
            s->r[EQ_RSP] = eq_offset(q, s->r[EQ_RSP], 0u - (uint64_t)8u);
            eq_write_memory(run, s, s->r[EQ_RSP], in->v[0].kind == 'i' ? eq_const(q, (uint64_t)in->v[0].value, 64u) : x);
            break;
        }
        case EQ_X_POP:
        {
            const EqTerm x = eq_read_memory(run, s, s->r[EQ_RSP], 8u);
            s->r[EQ_RSP] = eq_offset(q, s->r[EQ_RSP], 8u);
            eq_put(run, s, in, &in->v[0], x);
            break;
        }
        case EQ_X_LEAVE:
        {
            s->r[EQ_RSP] = s->r[EQ_RBP];
            s->r[EQ_RBP] = eq_read_memory(run, s, s->r[EQ_RSP], 8u);
            s->r[EQ_RSP] = eq_offset(q, s->r[EQ_RSP], 8u);
            break;
        }
        case EQ_X_SET:
        {
            const EqBit c = eq_condition_bit(run, s, in->cc);
            const uint32_t known = eq_known(&s->path, c);
            eq_put(run, s, in, &in->v[0], known != 2 ? eq_const(q, known, 8) : eq_choose(q, c, eq_const(q, 1u, 8u), eq_const(q, 0u, 8u)));
            break;
        }
        case EQ_X_CMOV:
        {
            const EqBit c = eq_condition_bit(run, s, in->cc);
            const uint32_t known = eq_way_of(run, s, in);
            const EqTerm yes = eq_value(run, s, in, &in->v[0], width);
            const EqTerm no = eq_value(run, s, in, &in->v[1], width);
            eq_put(run, s, in, &in->v[1], known == 1u ? yes : known == 0u ? no : eq_choose(q, c, yes, no));
            break;
        }
        case EQ_X_MOVS:
        case EQ_X_STOS: eq_step_string(run, s, in); break;
        case EQ_X_CVTTPS2DQ: eq_step_packed_float(run, s, in); break;
        case EQ_X_FADD:
        case EQ_X_FSUB:
        case EQ_X_FMUL:
        case EQ_X_FDIV:
        case EQ_X_FMASK:
            if (in->from == 128u)
            {
                eq_step_packed_float(run, s, in);
            }
            else
            {
                eq_step_float(run, s, in);
            }
            break;
        case EQ_X_FSQRT:
        case EQ_X_FCMP:
        case EQ_X_CVT_INT_F:
        case EQ_X_CVT_F_INT:
        case EQ_X_CVT_F_UINT:
        case EQ_X_RINT_F_INT:
        case EQ_X_CVT_F_F: eq_step_float(run, s, in); break;
        case EQ_X_STMXCSR:
        {
            Eq* const q = eq_of(run);
            const EqTerm rest = eq_word(q, 31u, EQ_W_FENV, s->version, 1u, 0u);
            const EqTerm inv = eq_choose(q, eq_fenv_bit(q, s->fp_invalid), eq_const(q, 1u, 1u), eq_const(q, 0u, 1u));
            eq_put(run, s, in, &in->v[0], eq_cat(q, rest, inv));
            break;
        }
        case EQ_X_LDMXCSR:
            s->fp_invalid = eq_bits(eq_of(run), eq_value(run, s, in, &in->v[0], 32u))[0];
            break;
        case EQ_X_MOVXMM:
        case EQ_X_MOVLOW:
        case EQ_X_MOVD:
        case EQ_X_PXOR:
        case EQ_X_PAND:
        case EQ_X_PANDN:
        case EQ_X_POR:
        case EQ_X_PCMPEQ:
        case EQ_X_PADD:
        case EQ_X_PSUB:
        case EQ_X_PMOVMSKB:
        case EQ_X_MOVMSK:
        case EQ_X_UNPCKL:
        case EQ_X_UNPCKH:
        case EQ_X_MOVHL:
        case EQ_X_PSHUFD:
        case EQ_X_PSHUFLW:
        case EQ_X_PSHUFHW:
        case EQ_X_SHUFP:
        case EQ_X_PCMPGT:
        case EQ_X_PMULL:
        case EQ_X_PMULUDQ:
        case EQ_X_PSLL:
        case EQ_X_PSRL:
        case EQ_X_PSRA:
        case EQ_X_PSLLDQ:
        case EQ_X_PSRLDQ:
        case EQ_X_PEXTRW:
        case EQ_X_PINSRW:
        case EQ_X_MOVHALF: eq_step_vector(run, s, in); break;
        default: eq_undecided(s, in->name); break;
    }
}
