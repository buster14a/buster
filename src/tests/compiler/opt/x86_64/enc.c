// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path K-Enc test: the encoder of compiler/opt/x86_64/enc.c against LLVM (#5829).
//
// The oracle is LLVM MC. enc_print writes each machine op as AT&T assembly from the operand rules in
// compiler/opt/x86_64/enc.h, without the encoder's tables, and clang assembles that. tests/compiler/opt/objsem.c, which
// judges the arms of bake-off B4, compares the two objects: the instructions, and where every branch and PC-relative
// operand leads, so neither object has to have the other's lengths. No instruction may be longer than LLVM's.
//
// A vector instruction (#6125, tests/compiler/opt/x86_64/enc_vec_cases.c) may also not be longer than LLVM's in its EVEX form,
// and which features it needs is GNU as's to say: LLVM's assembler takes all of them.
//
//   wf_opt_enc_test --self-test            every op over its operands' edges, random ops, branch chains around
//                                          rel8's limits, refusals, guard pages and a control the check must reject
//   wf_opt_enc_test --dump F.wfir [--iters N] [--check]
//                                          the encodable ops of B2's stream for a dump of the binary IR: time them, or check
//                                          them against LLVM
//   wf_opt_enc_test --vectors [--iters N] [--check]
//                                          the same for a stream of vector instructions alone
#define _GNU_SOURCE

#include <limits.h>
#include <stddef.h>
#include <time.h>

#include <buster/compiler/opt/x86_64/enc.c>
#include <buster/compiler/opt/b2_soa.c>
#include <tests/compiler/opt/objsem.c>

#define BUSTER_WF_ENC_TEST_PLAIN_SYMS 4u // the others are thread-local
#define BUSTER_WF_ENC_TEST_SYMS 6u
#define BUSTER_WF_ENC_TEST_NONE BUSTER_WF_B2_REG_NONE
#define BUSTER_WF_ENC_INSN_BYTES 16u // no instruction is longer than 15

// Every feature that a scalar or vector instruction may need.
#define BUSTER_WF_ENC_ISA_ALL \
    (BUSTER_WF_ISA_BMI | BUSTER_WF_ISA_BMI2 | BUSTER_WF_ISA_LZCNT | BUSTER_WF_ISA_POPCNT | BUSTER_WF_ISA_PCLMUL | BUSTER_WF_ISA_VPCLMULQDQ | \
     BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_AVX2 | BUSTER_WF_ISA_FMA | BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512BW | BUSTER_WF_ISA_AVX512DQ | \
     BUSTER_WF_ISA_AVX512VL | BUSTER_WF_ISA_AVX512VBMI | BUSTER_WF_ISA_AVX512VBMI2)

static const char* const enc_sym_names[BUSTER_WF_ENC_TEST_SYMS] = {
    "sym_a",
    "sym_b",
    "sym_c",
    "sym_d",
    "thread_a",
    "thread_b",
};

// ---------------------------------------------------------------------------
// Op streams: chunks of ops, one job each, with their labels
// ---------------------------------------------------------------------------

typedef struct EncChunk EncChunk;
struct EncChunk
{
    uint32_t op_first;
    uint32_t op_count;
    uint32_t label_first;
    uint32_t label_count;
};

typedef struct EncStream EncStream;
struct EncStream
{
    WfOptPhysMop* ops;
    uint32_t op_count;
    uint32_t op_cap;
    uint32_t* labels; // op index in its chunk
    uint32_t label_count;
    uint32_t label_cap;
    EncChunk* chunks;
    uint32_t chunk_count;
    uint32_t chunk_cap;
};

static void* enc_grow(void* old, uint32_t* cap, uint32_t need, size_t size)
{
    void* p = old;
    if (need > *cap)
    {
        uint32_t c = *cap == 0u ? 1024u : *cap;
        while (c < need)
        {
            c *= 2u;
        }
        p = realloc(old, (size_t)c * size);
        if (p == NULL)
        {
            fprintf(stderr, "wf_opt_enc_test: out of memory\n");
            exit(1);
        }
        *cap = c;
    }
    return p;
}

static void enc_push(EncStream* s, WfOptPhysMop m)
{
    s->ops = (WfOptPhysMop*)enc_grow(s->ops, &s->op_cap, s->op_count + 1u, sizeof(WfOptPhysMop));
    s->ops[s->op_count] = m;
    s->op_count += 1u;
}

static void enc_begin(EncStream* s)
{
    s->chunks = (EncChunk*)enc_grow(s->chunks, &s->chunk_cap, s->chunk_count + 1u, sizeof(EncChunk));
    s->chunks[s->chunk_count] = (EncChunk){
        .op_first = s->op_count,
        .label_first = s->label_count,
    };
}

static void enc_label(EncStream* s, uint32_t op_in_chunk)
{
    s->labels = (uint32_t*)enc_grow(s->labels, &s->label_cap, s->label_count + 1u, sizeof(uint32_t));
    s->labels[s->label_count] = op_in_chunk;
    s->label_count += 1u;
}

static void enc_end(EncStream* s)
{
    EncChunk* const f = &s->chunks[s->chunk_count];
    f->op_count = s->op_count - f->op_first;
    f->label_count = s->label_count - f->label_first;
    s->chunk_count += 1u;
}

static void enc_free(EncStream* s)
{
    free(s->ops);
    free(s->labels);
    free(s->chunks);
    memset(s, 0, sizeof(*s));
}

// ---------------------------------------------------------------------------
// The independent reading of an op: AT&T text
// ---------------------------------------------------------------------------

static const char* const enc_gpr8[16] = {
    "al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil", "r8b", "r9b", "r10b", "r11b", "r12b", "r13b", "r14b", "r15b",
};
static const char* const enc_gpr16[16] = {
    "ax", "cx", "dx", "bx", "sp", "bp", "si", "di", "r8w", "r9w", "r10w", "r11w", "r12w", "r13w", "r14w", "r15w",
};
static const char* const enc_gpr32[16] = {
    "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d",
};
static const char* const enc_gpr64[16] = {
    "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
};
static const char* const enc_cc[16] = {
    "o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g",
};

typedef struct EncText EncText;
struct EncText
{
    char s[160];
};

static EncText enc_fmt(const char* f, ...)
{
    EncText t;
    va_list ap;
    va_start(ap, f);
    vsnprintf(t.s, sizeof(t.s), f, ap);
    va_end(ap);
    return t;
}

// A register at a width in bytes: 1, 2, 4 or 8, or an xmm register.
static EncText enc_reg(uint8_t r, uint32_t width)
{
    EncText t;
    if (r >= 16u && r < 32u)
    {
        t = enc_fmt("%%xmm%u", (unsigned)(r - 16u));
    }
    else if (r < 16u)
    {
        t = enc_fmt("%%%s", width == 1u ? enc_gpr8[r] : (width == 2u ? enc_gpr16[r] : (width == 8u ? enc_gpr64[r] : enc_gpr32[r])));
    }
    else
    {
        t = enc_fmt("%%bad%u", (unsigned)r);
    }
    return t;
}

static EncText enc_mem(const WfOptPhysMop* m, uint8_t base, uint8_t index)
{
    EncText t;
    if ((m->flags & BUSTER_WF_ENC_F_MEM_TPOFF) == BUSTER_WF_ENC_F_MEM_TPOFF)
    {
        const EncText first = base != BUSTER_WF_ENC_TEST_NONE ? enc_reg(base, 8u) : enc_fmt("%s", "");
        const EncText second = index != BUSTER_WF_ENC_TEST_NONE
                                   ? enc_fmt(",%s,%u", enc_reg(index, 8u).s, 1u << wf_b2_unpack_scale(m->cc_scale))
                                   : enc_fmt("%s", "");
        const bool regs = base != BUSTER_WF_ENC_TEST_NONE || index != BUSTER_WF_ENC_TEST_NONE;
        t = enc_fmt("%s@TPOFF%+d%s%s%s%s", enc_sym_names[(uint32_t)m->imm32 % BUSTER_WF_ENC_TEST_SYMS], m->disp, regs ? "(" : "",
                    first.s, second.s, regs ? ")" : "");
    }
    else if ((m->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u)
    {
        t = enc_fmt("%s%+d(%%rip)", enc_sym_names[(uint32_t)m->imm32 % BUSTER_WF_ENC_TEST_SYMS], m->disp);
    }
    else
    {
        const uint8_t b = (m->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u ? BUSTER_WF_B2_GPR_RBP : base;
        if (index != BUSTER_WF_ENC_TEST_NONE)
        {
            t = enc_fmt("%d(%s,%s,%u)", m->disp, enc_reg(b, 8u).s, enc_reg(index, 8u).s, 1u << wf_b2_unpack_scale(m->cc_scale));
        }
        else
        {
            t = enc_fmt("%d(%s)", m->disp, enc_reg(b, 8u).s);
        }
    }
    return t;
}

// The second operand of an op that reads one from a register or from memory.
static EncText enc_rm(const WfOptPhysMop* m, uint8_t reg, uint8_t index, uint32_t width)
{
    return (m->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u ? enc_mem(m, reg, index) : enc_reg(reg, width);
}

static int32_t enc_imm(const WfOptPhysMop* m)
{
    return (m->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u ? m->imm32 : m->disp;
}

static char enc_suffix(uint32_t width)
{
    return width == 1u ? 'b' : (width == 2u ? 'w' : (width == 8u ? 'q' : 'l'));
}

static bool enc_is_xmm(uint8_t r)
{
    return r >= 16u && r < 32u;
}

static EncText enc_print_move(const WfOptPhysMop* m)
{
    const bool q = m->width == 8u;
    const bool dx = enc_is_xmm(m->dst_reg);
    const bool sx = enc_is_xmm(m->src0_reg);
    EncText t = enc_fmt("%s", "");
    if (dx && sx)
    {
        if (m->dst_reg != m->src0_reg)
        {
            t = enc_fmt("movaps %s, %s", enc_reg(m->src0_reg, 16u).s, enc_reg(m->dst_reg, 16u).s);
        }
    }
    else if (dx || sx)
    {
        t = enc_fmt("%s %s, %s", q ? "movq" : "movd", enc_reg(m->src0_reg, q ? 8u : 4u).s, enc_reg(m->dst_reg, q ? 8u : 4u).s);
    }
    else if (m->dst_reg != m->src0_reg)
    {
        t = enc_fmt("%s %s, %s", q ? "movq" : "movl", enc_reg(m->src0_reg, q ? 8u : 4u).s, enc_reg(m->dst_reg, q ? 8u : 4u).s);
    }
    return t;
}

static EncText enc_print_load(const WfOptPhysMop* m)
{
    const EncText at = enc_mem(m, m->src0_reg, m->src1_reg);
    EncText t;
    if (enc_is_xmm(m->dst_reg))
    {
        t = enc_fmt("%s %s, %s", m->width == 4u ? "movss" : (m->width == 8u ? "movsd" : "movups"), at.s, enc_reg(m->dst_reg, 16u).s);
    }
    else if (m->width < 4u)
    {
        t = enc_fmt("movz%cl %s, %s", enc_suffix(m->width), at.s, enc_reg(m->dst_reg, 4u).s);
    }
    else
    {
        t = enc_fmt("mov%c %s, %s", enc_suffix(m->width), at.s, enc_reg(m->dst_reg, m->width).s);
    }
    return t;
}

static EncText enc_print_store(const WfOptPhysMop* m, uint8_t value, uint8_t base, uint8_t index)
{
    const EncText at = enc_mem(m, base, index);
    EncText t;
    if (enc_is_xmm(value))
    {
        t = enc_fmt("%s %s, %s", m->width == 4u ? "movss" : (m->width == 8u ? "movsd" : "movups"), enc_reg(value, 16u).s, at.s);
    }
    else
    {
        t = enc_fmt("mov%c %s, %s", enc_suffix(m->width), enc_reg(value, m->width).s, at.s);
    }
    return t;
}

// dst op= src1 or memory, in 32 or 64 bits.
static EncText enc_print_alu(const WfOptPhysMop* m, const char* name)
{
    const uint32_t w = m->width == 8u ? 8u : 4u;
    return enc_fmt("%s%c %s, %s", name, enc_suffix(w), enc_rm(m, m->src1_reg, m->idx_reg, w).s, enc_reg(m->dst_reg, w).s);
}

static EncText enc_print_alu_imm(const WfOptPhysMop* m, const char* name)
{
    const uint32_t w = m->width == 8u ? 8u : 4u;
    return enc_fmt("%s%c $%d, %s", name, enc_suffix(w), enc_imm(m), enc_reg(m->dst_reg, w).s);
}

static EncText enc_print_shift_imm(const WfOptPhysMop* m, const char* name, uint32_t least)
{
    const uint32_t w = m->width < least ? least : m->width;
    return enc_fmt("%s%c $%d, %s", name, enc_suffix(w), m->disp, enc_reg(m->dst_reg, w).s);
}

static EncText enc_print_rmw(const WfOptPhysMop* m, const char* name)
{
    const EncText at = enc_mem(m, m->src0_reg, m->src1_reg);
    const char s = enc_suffix(m->width);
    return (m->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u ? enc_fmt("%s%c $%d, %s", name, s, m->imm32, at.s)
                                                       : enc_fmt("%s%c %s, %s", name, s, enc_reg(m->idx_reg, m->width).s, at.s);
}

static EncText enc_print_bmi(const WfOptPhysMop* m, const char* name, uint8_t first, uint8_t second)
{
    const uint32_t w = m->width == 8u ? 8u : 4u;
    EncText t;
    if (first != BUSTER_WF_ENC_TEST_NONE)
    {
        t = enc_fmt("%s%c %s, %s, %s", name, enc_suffix(w), enc_reg(first, w).s, enc_reg(second, w).s, enc_reg(m->dst_reg, w).s);
    }
    else
    {
        t = enc_fmt("%s%c %s, %s", name, enc_suffix(w), enc_reg(second, w).s, enc_reg(m->dst_reg, w).s);
    }
    return t;
}

static EncText enc_print_fp(const WfOptPhysMop* m, const char* name)
{
    return enc_fmt("%s%s %s, %s", name, m->width == 4u ? "ss" : "sd", enc_rm(m, m->src1_reg, m->idx_reg, 16u).s, enc_reg(m->dst_reg, 16u).s);
}

static EncText enc_print_raw(const WfOptPhysMop* m)
{
    const uint64_t bytes = (uint64_t)(uint32_t)m->disp | ((uint64_t)(uint32_t)m->imm32 << 32);
    EncText t = enc_fmt("%s", ".byte ");
    size_t at = strlen(t.s);
    for (uint32_t i = 0u; i < m->width; i += 1u)
    {
        at += (size_t)snprintf(t.s + at, sizeof(t.s) - at, "%s%u", i == 0u ? "" : ", ", (unsigned)((bytes >> (8u * i)) & 255u));
    }
    return t;
}

static EncText enc_vec_print(const WfOptPhysMop* m, bool evex);

// One op as one instruction, or an empty text for an op without code. Labels are printed as .L<chunk>_<label>. A vector
// instruction is in its EVEX form if EVEX says so, else in the VEX one if there is one for its operands.
static EncText enc_print(const WfOptPhysMop* m, uint32_t chunk, bool evex)
{
    const uint32_t sw = m->cc_scale & 15u;
    const uint32_t w48 = m->width == 8u ? 8u : 4u;
    EncText t = m->op >= BUSTER_WF_VI_OP ? enc_vec_print(m, evex) : enc_fmt("%s", "");
    switch ((uint32_t)m->op)
    {
        case WF_MOP2_MOV_RR:
        case WF_MOP2_TRUNC:
        case WF_MOP2_BITCAST:
        case WF_MOP2_I128_LO:
            t = enc_print_move(m);
            break;
        case WF_MOP2_MOV_RI32:
            t = m->width == 8u ? enc_fmt("movq $%d, %s", m->disp, enc_reg(m->dst_reg, 8u).s)
                               : enc_fmt("movl $%d, %s", m->disp, enc_reg(m->dst_reg, 4u).s);
            break;
        case WF_MOP2_MOV_RI64:
            t = enc_fmt("movabsq $0x%x%08x, %s", (unsigned)m->imm32, (unsigned)m->disp, enc_reg(m->dst_reg, 8u).s);
            break;
        case WF_MOP2_LEA_RIP:
        case WF_MOP2_LEA_FRAME:
        case WF_MOP2_LEA_SIB:
            t = enc_fmt("lea%c %s, %s", enc_suffix(w48), enc_mem(m, m->src0_reg, m->src1_reg).s, enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MACH_LEA_LABEL:
            t = enc_fmt("leaq .L%u_%d(%%rip), %s", chunk, m->disp, enc_reg(m->dst_reg, 8u).s);
            break;
        case WF_MOP2_XCHG_RR:
            t = enc_fmt("xchgq %s, %s", enc_reg(m->src0_reg, 8u).s, enc_reg(m->dst_reg, 8u).s);
            break;
        case WF_MOP2_SPILL_STORE:
            t = enc_print_store(m, m->src0_reg, BUSTER_WF_ENC_TEST_NONE, BUSTER_WF_ENC_TEST_NONE);
            break;
        case WF_MOP2_STORE:
            t = enc_print_store(m, m->idx_reg, m->src0_reg, m->src1_reg);
            break;
        case WF_MOP2_RELOAD_LOAD:
        case WF_MOP2_LOAD:
            t = enc_print_load(m);
            break;
        case WF_MOP2_STORE_MI:
            t = enc_fmt("mov%c $%d, %s", enc_suffix(m->width), m->imm32, enc_mem(m, m->src0_reg, m->src1_reg).s);
            break;
        case WF_MOP2_ADD_RR:
        case WF_MOP2_ADD_RM:
            t = enc_print_alu(m, "add");
            break;
        case WF_MOP2_SUB_RR:
        case WF_MOP2_SUB_RM:
            t = enc_print_alu(m, "sub");
            break;
        case WF_MOP2_AND_RR:
        case WF_MOP2_AND_RM:
            t = enc_print_alu(m, "and");
            break;
        case WF_MOP2_OR_RR:
        case WF_MOP2_OR_RM:
            t = enc_print_alu(m, "or");
            break;
        case WF_MOP2_XOR_RR:
        case WF_MOP2_XOR_RM:
            t = enc_print_alu(m, "xor");
            break;
        case WF_MACH_ADC_RR:
            t = enc_print_alu(m, "adc");
            break;
        case WF_MACH_SBB_RR:
            t = enc_print_alu(m, "sbb");
            break;
        case WF_MOP2_MUL_RR:
        case WF_MOP2_MUL_RM:
            t = enc_print_alu(m, "imul");
            break;
        case WF_MOP2_ADD_RI:
            t = enc_print_alu_imm(m, "add");
            break;
        case WF_MOP2_SUB_RI:
            t = enc_print_alu_imm(m, "sub");
            break;
        case WF_MOP2_AND_RI:
            t = enc_print_alu_imm(m, "and");
            break;
        case WF_MOP2_OR_RI:
            t = enc_print_alu_imm(m, "or");
            break;
        case WF_MOP2_XOR_RI:
            t = enc_print_alu_imm(m, "xor");
            break;
        case WF_MACH_ADC_RI:
            t = enc_print_alu_imm(m, "adc");
            break;
        case WF_MACH_SBB_RI:
            t = enc_print_alu_imm(m, "sbb");
            break;
        case WF_MOP2_MUL_RI:
            t = enc_fmt("imul%c $%d, %s, %s", enc_suffix(w48), m->disp, enc_reg(m->src0_reg, w48).s, enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MOP2_SHLX:
            t = enc_print_bmi(m, "shlx", m->src1_reg, m->src0_reg);
            break;
        case WF_MOP2_SHRX:
            t = enc_print_bmi(m, "shrx", m->src1_reg, m->src0_reg);
            break;
        case WF_MOP2_SARX:
            t = enc_print_bmi(m, "sarx", m->src1_reg, m->src0_reg);
            break;
        case WF_MOP2_ANDN:
            t = enc_print_bmi(m, "andn", m->src1_reg, m->src0_reg);
            break;
        case WF_MOP2_BLSR:
            t = enc_print_bmi(m, "blsr", BUSTER_WF_ENC_TEST_NONE, m->src0_reg);
            break;
        case WF_MOP2_BLSI:
            t = enc_print_bmi(m, "blsi", BUSTER_WF_ENC_TEST_NONE, m->src0_reg);
            break;
        case WF_MOP2_SHL_RI:
            t = enc_print_shift_imm(m, "shl", 4u);
            break;
        case WF_MOP2_SHR_RI:
            t = enc_print_shift_imm(m, "shr", 1u);
            break;
        case WF_MOP2_SAR_RI:
            t = enc_print_shift_imm(m, "sar", 1u);
            break;
        case WF_MACH_SHL_CL:
            t = enc_fmt("shl%c %%cl, %s", enc_suffix(w48), enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MACH_SHR_CL:
            t = enc_fmt("shr%c %%cl, %s", enc_suffix(w48), enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MACH_SAR_CL:
            t = enc_fmt("sar%c %%cl, %s", enc_suffix(w48), enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MOP2_NEG:
            t = enc_fmt("neg%c %s", enc_suffix(w48), enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MOP2_NOT:
            t = enc_fmt("not%c %s", enc_suffix(w48), enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MACH_CQO:
            t = enc_fmt("%s", m->width == 8u ? "cqto" : "cltd");
            break;
        case WF_MACH_MUL:
            t = enc_fmt("mul%c %s", enc_suffix(w48), enc_rm(m, m->src1_reg, m->idx_reg, w48).s);
            break;
        case WF_MACH_IMUL1:
            t = enc_fmt("imul%c %s", enc_suffix(w48), enc_rm(m, m->src1_reg, m->idx_reg, w48).s);
            break;
        case WF_MACH_DIV:
            t = enc_fmt("div%c %s", enc_suffix(w48), enc_rm(m, m->src1_reg, m->idx_reg, w48).s);
            break;
        case WF_MACH_IDIV:
            t = enc_fmt("idiv%c %s", enc_suffix(w48), enc_rm(m, m->src1_reg, m->idx_reg, w48).s);
            break;
        case WF_MOP2_RMW_ADD:
            t = enc_print_rmw(m, "add");
            break;
        case WF_MOP2_RMW_SUB:
            t = enc_print_rmw(m, "sub");
            break;
        case WF_MOP2_RMW_AND:
            t = enc_print_rmw(m, "and");
            break;
        case WF_MOP2_RMW_OR:
            t = enc_print_rmw(m, "or");
            break;
        case WF_MOP2_RMW_XOR:
            t = enc_print_rmw(m, "xor");
            break;
        case WF_MOP2_CMP_RR:
        case WF_MOP2_CMP_RM:
            t = enc_fmt("cmp%c %s, %s", enc_suffix(m->width), enc_rm(m, m->src1_reg, m->idx_reg, m->width).s, enc_reg(m->src0_reg, m->width).s);
            break;
        case WF_MOP2_CMP_RI:
            t = enc_fmt("cmp%c $%d, %s", enc_suffix(m->width), enc_imm(m), enc_rm(m, m->src0_reg, m->src1_reg, m->width).s);
            break;
        case WF_MOP2_TEST_RR:
            t = enc_fmt("test%c %s, %s", enc_suffix(m->width), enc_reg(m->src0_reg, m->width).s, enc_rm(m, m->src1_reg, m->idx_reg, m->width).s);
            break;
        case WF_MOP2_TEST_RI:
            t = enc_fmt("test%c $%d, %s", enc_suffix(m->width), enc_imm(m), enc_rm(m, m->src0_reg, m->src1_reg, m->width).s);
            break;
        case WF_MOP2_UCOMIS_RR:
        case WF_MOP2_UCOMIS_RM:
            t = enc_fmt("%scomis%c %s, %s", (m->cc_scale & 0x0Fu) != 0u ? "" : "u", m->width == 4u ? 's' : 'd',
                        enc_rm(m, m->src1_reg, m->idx_reg, 16u).s, enc_reg(m->src0_reg, 16u).s);
            break;
        case WF_MOP2_SETCC:
            t = enc_fmt("set%s %s", enc_cc[sw], enc_reg(m->dst_reg, 1u).s);
            break;
        case WF_MOP2_CMOVCC:
            t = enc_fmt("cmov%s%c %s, %s", enc_cc[sw], enc_suffix(w48), enc_rm(m, m->src1_reg, m->idx_reg, w48).s, enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MOP2_ZEXT_RR:
        case WF_MOP2_ZEXT_RM:
            t = sw == 4u ? enc_fmt("movl %s, %s", enc_rm(m, m->src0_reg, m->src1_reg, 4u).s, enc_reg(m->dst_reg, 4u).s)
                         : enc_fmt("movz%cl %s, %s", enc_suffix(sw), enc_rm(m, m->src0_reg, m->src1_reg, sw).s, enc_reg(m->dst_reg, 4u).s);
            break;
        case WF_MOP2_SEXT_RR:
        case WF_MOP2_SEXT_RM:
            t = enc_fmt("movs%c%c %s, %s", enc_suffix(sw), enc_suffix(w48), enc_rm(m, m->src0_reg, m->src1_reg, sw).s, enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MOP2_FPTRUNC:
        case WF_MOP2_FPEXT_RR:
        case WF_MOP2_FPEXT_RM:
            t = enc_fmt("%s %s, %s", sw == 4u ? "cvtss2sd" : "cvtsd2ss", enc_rm(m, m->src0_reg, m->src1_reg, 16u).s, enc_reg(m->dst_reg, 16u).s);
            break;
        case WF_MOP2_SITOFP_RR:
        case WF_MOP2_SITOFP_RM:
            t = enc_fmt("cvtsi2s%c%c %s, %s", m->width == 4u ? 's' : 'd', enc_suffix(sw), enc_rm(m, m->src0_reg, m->src1_reg, sw).s, enc_reg(m->dst_reg, 16u).s);
            break;
        case WF_MOP2_FPTOSI:
            t = enc_fmt("cvtts%c2si %s, %s", sw == 4u ? 's' : 'd', enc_reg(m->src0_reg, 16u).s, enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MOP2_FADD_RR:
        case WF_MOP2_FADD_RM:
            t = enc_print_fp(m, "add");
            break;
        case WF_MOP2_FSUB_RR:
        case WF_MOP2_FSUB_RM:
            t = enc_print_fp(m, "sub");
            break;
        case WF_MOP2_FMUL_RR:
        case WF_MOP2_FMUL_RM:
            t = enc_print_fp(m, "mul");
            break;
        case WF_MOP2_FDIV_RR:
        case WF_MOP2_FDIV_RM:
            t = enc_print_fp(m, "div");
            break;
        case WF_MACH_XORPS:
            t = enc_fmt("xorps %s, %s", enc_rm(m, m->src1_reg, m->idx_reg, 16u).s, enc_reg(m->dst_reg, 16u).s);
            break;
        case WF_MACH_XORPS_ZERO:
            t = enc_fmt("xorps %s, %s", enc_reg(m->dst_reg, 16u).s, enc_reg(m->dst_reg, 16u).s);
            break;
        case WF_MACH_XOR_ZERO:
            t = enc_fmt("xorl %s, %s", enc_reg(m->dst_reg, 4u).s, enc_reg(m->dst_reg, 4u).s);
            break;
        case WF_MACH_PUNPCKLQDQ:
            t = enc_fmt("punpcklqdq %s, %s", enc_reg(m->src1_reg, 16u).s, enc_reg(m->dst_reg, 16u).s);
            break;
        case WF_MACH_PSHUFD:
            t = enc_fmt("pshufd $%d, %s, %s", m->disp, enc_reg(m->src0_reg, 16u).s, enc_reg(m->dst_reg, 16u).s);
            break;
        case WF_MACH_PCLMULQDQ:
            t = enc_fmt("pclmulqdq $%d, %s, %s", enc_imm(m), enc_rm(m, m->src1_reg, m->idx_reg, 16u).s, enc_reg(m->dst_reg, 16u).s);
            break;
        case WF_MACH_TZCNT:
            t = enc_fmt("tzcnt%c %s, %s", enc_suffix(w48), enc_rm(m, m->src0_reg, m->src1_reg, w48).s, enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MACH_LZCNT:
            t = enc_fmt("lzcnt%c %s, %s", enc_suffix(w48), enc_rm(m, m->src0_reg, m->src1_reg, w48).s, enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MACH_POPCNT:
            t = enc_fmt("popcnt%c %s, %s", enc_suffix(w48), enc_rm(m, m->src0_reg, m->src1_reg, w48).s, enc_reg(m->dst_reg, w48).s);
            break;
        case WF_MACH_PUSH:
            t = enc_fmt("pushq %s", enc_reg(m->src0_reg, 8u).s);
            break;
        case WF_MACH_POP:
            t = enc_fmt("popq %s", enc_reg(m->dst_reg, 8u).s);
            break;
        case WF_MACH_LEAVE:
            t = enc_fmt("%s", "leave");
            break;
        case WF_MACH_RAW:
            t = enc_print_raw(m);
            break;
        case WF_MOP2_CALL_REL:
            t = enc_fmt("callq %s@PLT", enc_sym_names[(uint32_t)m->imm32 % BUSTER_WF_ENC_TEST_SYMS]);
            break;
        case WF_MOP2_CALL_IND:
            t = enc_fmt("callq *%s", enc_rm(m, m->src0_reg, m->src1_reg, 8u).s);
            break;
        case WF_MOP2_JMP_IND:
            t = enc_fmt("jmpq *%s", enc_rm(m, m->src0_reg, m->src1_reg, 8u).s);
            break;
        case WF_MOP2_JMP:
            t = enc_fmt("jmp .L%u_%d", chunk, m->disp);
            break;
        case WF_MOP2_JCC:
            t = enc_fmt("j%s .L%u_%d", enc_cc[sw], chunk, m->disp);
            break;
        case WF_MOP2_RET:
            t = enc_fmt("%s", "retq");
            break;
        case WF_MOP2_UD2:
            t = enc_fmt("%s", "ud2");
            break;
        default:
            break;
    }
    return t;
}

static bool enc_write_asm(const char* path, const EncStream* s, bool evex)
{
    FILE* const f = fopen(path, "w");
    // The labels before each op of a chunk, as lists: the first by op, the next by label.
    uint32_t* const first = (uint32_t*)malloc(((size_t)s->op_count + 1u) * sizeof(uint32_t));
    uint32_t* const next = (uint32_t*)malloc(((size_t)s->label_count + 1u) * sizeof(uint32_t));
    bool ok = f != NULL && first != NULL && next != NULL;
    if (ok)
    {
        fprintf(f, "\t.text\n");
        for (uint32_t c = 0u; c < s->chunk_count; c += 1u)
        {
            const EncChunk* const ch = &s->chunks[c];
            fprintf(f, "\t.globl j%u\n\t.type j%u, @function\nj%u:\n", c, c, c);
            memset(first, 0xFF, ((size_t)ch->op_count + 1u) * sizeof(uint32_t));
            for (uint32_t l = 0u; l < ch->label_count; l += 1u)
            {
                const uint32_t at = s->labels[ch->label_first + l];
                next[l] = first[at];
                first[at] = l;
            }
            for (uint32_t i = 0u; i <= ch->op_count; i += 1u)
            {
                for (uint32_t l = first[i]; l != UINT32_MAX; l = next[l])
                {
                    fprintf(f, ".L%u_%u:\n", c, l);
                }
                if (i < ch->op_count)
                {
                    const EncText t = enc_print(&s->ops[ch->op_first + i], c, evex);
                    if (t.s[0] != '\0')
                    {
                        fprintf(f, "\t%s\n", t.s);
                    }
                }
            }
            fprintf(f, "\t.size j%u, .-j%u\n", c, c);
        }
        fprintf(f, "\t.section .note.GNU-stack,\"\",@progbits\n");
        ok = ferror(f) == 0;
    }
    if (f != NULL)
    {
        ok = fclose(f) == 0 && ok;
    }
    free(first);
    free(next);
    return ok;
}

// ---------------------------------------------------------------------------
// Encoding a stream
// ---------------------------------------------------------------------------

typedef struct EncOutput EncOutput;
struct EncOutput
{
    uint8_t* text;
    uint32_t text_used;
    uint32_t text_cap;
    WfOptEncReloc* relocs;
    uint32_t reloc_count;
    uint32_t reloc_cap;
    uint32_t* label_off;
    uint32_t* chunk_off; // each job's start, then the end
    uint32_t branches;
    uint32_t long_branches;
    uint32_t max_rounds;
};

static bool enc_encode_stream(const EncStream* s, WfOptEncWork* work, EncOutput* o, bool quiet)
{
    bool ok = true;
    o->text_used = 0u;
    o->reloc_count = 0u;
    o->branches = 0u;
    o->long_branches = 0u;
    o->max_rounds = 0u;
    for (uint32_t c = 0u; c < s->chunk_count && ok; c += 1u)
    {
        const EncChunk* const ch = &s->chunks[c];
        const WfOptEncJob job = {
            .ops = s->ops + ch->op_first,
            .op_count = ch->op_count,
            .label_count = ch->label_count,
            .label_op = s->labels + ch->label_first,
            .label_off = o->label_off + ch->label_first,
            .out = o->text + o->text_used,
            .out_cap = o->text_cap - o->text_used,
            .text_base = o->text_used,
            .relocs = o->relocs + o->reloc_count,
            .reloc_cap = o->reloc_cap - o->reloc_count,
            .isa = BUSTER_WF_ENC_ISA_ALL,
        };
        const WfOptEncResult r = wf_opt_enc_job(&job, work);
        ok = r.status == WF_ENC_OK;
        if (ok)
        {
            o->chunk_off[c] = o->text_used;
            o->text_used += r.bytes;
            o->reloc_count += r.reloc_count;
            o->branches += r.branch_count;
            o->long_branches += r.long_branches;
            o->max_rounds = r.relax_rounds > o->max_rounds ? r.relax_rounds : o->max_rounds;
        }
        else if (!quiet)
        {
            const WfOptPhysMop* const m = &job.ops[r.fail_op];
            fprintf(stderr, "encode: chunk %u op %u: status %u: op=%u w=%u cs=%u fl=%u regs=%u,%u,%u,%u disp=%d imm=%d (%s)\n",
                    c, r.fail_op, r.status, m->op, m->width, m->cc_scale, m->flags, m->dst_reg, m->src0_reg, m->src1_reg,
                    m->idx_reg, m->disp, m->imm32, enc_print(m, c, false).s);
        }
    }
    o->chunk_off[s->chunk_count] = o->text_used;
    return ok;
}

static bool enc_output_init(EncOutput* o, const EncStream* s)
{
    memset(o, 0, sizeof(*o));
    o->text_cap = s->op_count * 15u + 4096u;
    o->reloc_cap = s->op_count + 1u;
    o->text = (uint8_t*)malloc(o->text_cap);
    o->relocs = (WfOptEncReloc*)malloc((size_t)o->reloc_cap * sizeof(WfOptEncReloc));
    o->label_off = (uint32_t*)malloc((size_t)(s->label_count + 1u) * sizeof(uint32_t));
    o->chunk_off = (uint32_t*)malloc((size_t)(s->chunk_count + 1u) * sizeof(uint32_t));
    return o->text != NULL && o->relocs != NULL && o->label_off != NULL && o->chunk_off != NULL;
}

static void enc_output_free(EncOutput* o)
{
    free(o->text);
    free(o->relocs);
    free(o->label_off);
    free(o->chunk_off);
    memset(o, 0, sizeof(*o));
}

// ---------------------------------------------------------------------------
// The comparison: both objects read by tests/compiler/opt/objsem.c
// ---------------------------------------------------------------------------

typedef struct EncTools EncTools;
struct EncTools
{
    const char* clang;
    const char* as;
    const char* objdump;
    const char* readobj;
    char dir[64];
};

typedef struct EncElfSym EncElfSym;
struct EncElfSym
{
    const char* name;
    uint32_t text_off;
    uint32_t size;
    bool is_defined;
};

// Standalone ELF64 ET_REL writer (text, rela.text, symtab, strtab, shstrtab, .note.GNU-stack).
static bool enc_write_elf(
    const char* path, const uint8_t* text, uint32_t text_len, const WfOptEncReloc* relocs, uint32_t reloc_count,
    const EncElfSym* syms, uint32_t sym_count)
{
    bool ok = false;
    if (path != NULL && (text_len == 0u || text != NULL) && (reloc_count == 0u || relocs != NULL) &&
        (sym_count == 0u || syms != NULL))
    {
        static const char shstrtab[] = "\0.text\0.rela.text\0.symtab\0.strtab\0.shstrtab\0.note.GNU-stack\0";
        const uint32_t shstr_len = (uint32_t)(sizeof(shstrtab) - 1u);
        uint32_t strtab_len = 1u;
        bool names_ok = true;
        for (uint32_t i = 0u; i < sym_count && names_ok; i += 1u)
        {
            if (syms[i].name == NULL)
            {
                names_ok = false;
            }
            else
            {
                strtab_len += (uint32_t)strlen(syms[i].name) + 1u;
            }
        }
        if (names_ok)
        {
            const uint32_t total_syms = 2u + sym_count;
            const uint32_t text_off = 64u;
            const uint32_t rela_off = (text_off + text_len + 7u) & ~7u;
            const uint32_t rela_size = reloc_count * (uint32_t)sizeof(Elf64_Rela);
            const uint32_t symtab_off = (rela_off + rela_size + 7u) & ~7u;
            const uint32_t symtab_size = total_syms * (uint32_t)sizeof(Elf64_Sym);
            const uint32_t strtab_off = symtab_off + symtab_size;
            const uint32_t shstr_off = strtab_off + strtab_len;
            const uint32_t shdr_off = (shstr_off + shstr_len + 7u) & ~7u;
            const uint32_t sh_count = 7u;
            const uint32_t total_size = shdr_off + sh_count * (uint32_t)sizeof(Elf64_Shdr);
            uint8_t* const buf = (uint8_t*)calloc(1u, (size_t)total_size);
            if (buf != NULL)
            {
                Elf64_Ehdr* const eh = (Elf64_Ehdr*)buf;
                eh->e_ident[EI_MAG0] = ELFMAG0;
                eh->e_ident[EI_MAG1] = ELFMAG1;
                eh->e_ident[EI_MAG2] = ELFMAG2;
                eh->e_ident[EI_MAG3] = ELFMAG3;
                eh->e_ident[EI_CLASS] = ELFCLASS64;
                eh->e_ident[EI_DATA] = ELFDATA2LSB;
                eh->e_ident[EI_VERSION] = EV_CURRENT;
                eh->e_ident[EI_OSABI] = ELFOSABI_NONE;
                eh->e_type = ET_REL;
                eh->e_machine = EM_X86_64;
                eh->e_version = EV_CURRENT;
                eh->e_shoff = shdr_off;
                eh->e_ehsize = sizeof(Elf64_Ehdr);
                eh->e_shentsize = sizeof(Elf64_Shdr);
                eh->e_shnum = (uint16_t)sh_count;
                eh->e_shstrndx = 5u;

                if (text_len != 0u)
                {
                    memcpy(buf + text_off, text, text_len);
                }

                Elf64_Rela* const erela = (Elf64_Rela*)(buf + rela_off);
                bool relocs_ok = true;
                for (uint32_t i = 0u; i < reloc_count && relocs_ok; i += 1u)
                {
                    if (relocs[i].sym_idx >= sym_count)
                    {
                        relocs_ok = false;
                    }
                    else
                    {
                        erela[i].r_offset = (Elf64_Addr)relocs[i].offset;
                        erela[i].r_info = ELF64_R_INFO((Elf64_Xword)(relocs[i].sym_idx + 2u), (Elf64_Xword)relocs[i].type);
                        erela[i].r_addend = (Elf64_Sxword)relocs[i].addend;
                    }
                }

                Elf64_Sym* const esym = (Elf64_Sym*)(buf + symtab_off);
                esym[1].st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION);
                esym[1].st_shndx = 1u;

                uint32_t spos = 1u;
                for (uint32_t i = 0u; i < sym_count; i += 1u)
                {
                    const size_t nlen = strlen(syms[i].name);
                    memcpy(buf + strtab_off + spos, syms[i].name, nlen + 1u);
                    esym[2u + i].st_name = spos;
                    esym[2u + i].st_info = ELF64_ST_INFO(STB_GLOBAL, syms[i].is_defined ? STT_FUNC : STT_NOTYPE);
                    esym[2u + i].st_other = STV_DEFAULT;
                    esym[2u + i].st_shndx = syms[i].is_defined ? 1u : SHN_UNDEF;
                    esym[2u + i].st_value = syms[i].is_defined ? (Elf64_Addr)syms[i].text_off : 0u;
                    esym[2u + i].st_size = syms[i].is_defined ? (Elf64_Xword)syms[i].size : 0u;
                    spos += (uint32_t)(nlen + 1u);
                }

                memcpy(buf + shstr_off, shstrtab, shstr_len);

                Elf64_Shdr* const sh = (Elf64_Shdr*)(buf + shdr_off);
                sh[1].sh_name = 1u;
                sh[1].sh_type = SHT_PROGBITS;
                sh[1].sh_flags = SHF_ALLOC | SHF_EXECINSTR;
                sh[1].sh_offset = text_off;
                sh[1].sh_size = text_len;
                sh[1].sh_addralign = 64u;
                sh[2].sh_name = 7u;
                sh[2].sh_type = SHT_RELA;
                sh[2].sh_flags = SHF_INFO_LINK;
                sh[2].sh_offset = rela_off;
                sh[2].sh_size = rela_size;
                sh[2].sh_link = 3u;
                sh[2].sh_info = 1u;
                sh[2].sh_addralign = 8u;
                sh[2].sh_entsize = sizeof(Elf64_Rela);
                sh[3].sh_name = 18u;
                sh[3].sh_type = SHT_SYMTAB;
                sh[3].sh_offset = symtab_off;
                sh[3].sh_size = symtab_size;
                sh[3].sh_link = 4u;
                sh[3].sh_info = 2u;
                sh[3].sh_addralign = 8u;
                sh[3].sh_entsize = sizeof(Elf64_Sym);
                sh[4].sh_name = 26u;
                sh[4].sh_type = SHT_STRTAB;
                sh[4].sh_offset = strtab_off;
                sh[4].sh_size = strtab_len;
                sh[4].sh_addralign = 1u;
                sh[5].sh_name = 34u;
                sh[5].sh_type = SHT_STRTAB;
                sh[5].sh_offset = shstr_off;
                sh[5].sh_size = shstr_len;
                sh[5].sh_addralign = 1u;
                sh[6].sh_name = 44u;
                sh[6].sh_type = SHT_PROGBITS;
                sh[6].sh_offset = total_size;
                sh[6].sh_size = 0u;
                sh[6].sh_addralign = 1u;

                if (relocs_ok)
                {
                    FILE* const fp = fopen(path, "wb");
                    if (fp != NULL)
                    {
                        const size_t nw = fwrite(buf, 1u, (size_t)total_size, fp);
                        const bool ferr = ferror(fp) != 0;
                        const int crc = fclose(fp);
                        ok = nw == (size_t)total_size && !ferr && crc == 0;
                    }
                }
                free(buf);
            }
        }
    }
    return ok;
}

// Writes the stream's object: a function for each job, "j" and the job's number, and the symbols that ops refer to.
static bool enc_write_object(const char* path, const EncStream* s, const EncOutput* o)
{
    const uint32_t count = BUSTER_WF_ENC_TEST_SYMS + s->chunk_count;
    EncElfSym* const syms = (EncElfSym*)calloc(count, sizeof(EncElfSym));
    char(*const names)[16] = (char(*)[16])calloc(count, 16u);
    WfOptEncReloc* const rel = (WfOptEncReloc*)calloc((size_t)o->reloc_count + 1u, sizeof(WfOptEncReloc));
    bool ok = syms != NULL && names != NULL && rel != NULL;
    if (ok)
    {
        for (uint32_t i = 0u; i < BUSTER_WF_ENC_TEST_SYMS; i += 1u)
        {
            syms[i] = (EncElfSym){ .name = enc_sym_names[i] };
        }
        for (uint32_t c = 0u; c < s->chunk_count; c += 1u)
        {
            snprintf(names[c], sizeof(names[c]), "j%u", c);
            syms[BUSTER_WF_ENC_TEST_SYMS + c] = (EncElfSym){
                .name = names[c],
                .text_off = o->chunk_off[c],
                .size = o->chunk_off[c + 1u] - o->chunk_off[c],
                .is_defined = true,
            };
        }
        for (uint32_t i = 0u; i < o->reloc_count; i += 1u)
        {
            rel[i] = (WfOptEncReloc){
                .offset = o->relocs[i].offset,
                .sym_idx = o->relocs[i].sym_idx % BUSTER_WF_ENC_TEST_SYMS,
                .type = o->relocs[i].type,
                .addend = o->relocs[i].addend,
            };
        }
        ok = enc_write_elf(path, o->text, o->text_used, rel, o->reloc_count, syms, count);
    }
    free(syms);
    free(names);
    free(rel);
    return ok;
}

// Whether A is a branch with rel32 that has to be, where LLVM's has rel8: rel8 doesn't reach A's target in this object.
// A forward target moves with the branch's end when the branch gets shorter, and a backward one doesn't. An indirect
// jump has no address to read and no short form.
static bool enc_out_of_reach(const WfObjInsn* a, const WfObjInsn* b)
{
    char* end = NULL;
    const int64_t target = (int64_t)strtoull(a->operands, &end, 16);
    const bool direct = end != a->operands && (*end == ' ' || *end == 0) && a->rel_count == 0u;
    const bool jump = strcmp(a->mnemonic, "jmp") == 0;
    const bool rel32 = a->mnemonic[0] == 'j' && a->size == (jump ? 5u : 6u) && b->size == 2u;
    const int64_t from = (int64_t)a->addr + (target > (int64_t)a->addr ? (int64_t)a->size : 2);
    return direct && rel32 && (target - from < -128 || target - from > 127);
}

// The judge accepts any encoding of an instruction, so this checks the lengths: no instruction is longer than LLVM's,
// but for two forms that the encoder leaves out, each a byte shorter: xchg with %rax (B2 swaps registers 65 times in
// sqlite3.c) and a shift by one, and the branches that these put out of rel8's reach.
static bool enc_insn_no_longer(const WfObjInsn* a, const WfObjInsn* b)
{
    const char* const m = a->mnemonic;
    const bool leaves = strncmp(m, "xchg", 4u) == 0 || strncmp(m, "sh", 2u) == 0 || strncmp(m, "sar", 3u) == 0;
    return a->size <= b->size + (leaves ? 1u : 0u) || enc_out_of_reach(a, b);
}

static bool enc_no_longer(const WfObj* ours, const WfObj* llvm)
{
    const WfObjInsn* const a = (const WfObjInsn*)ours->insns.data;
    const WfObjInsn* const b = (const WfObjInsn*)llvm->insns.data;
    bool ok = ours->insns.count == llvm->insns.count;
    for (uint32_t i = 0u; i < ours->insns.count && ok; i += 1u)
    {
        ok = enc_insn_no_longer(&a[i], &b[i]);
        if (!ok)
        {
            fprintf(stderr, "'%s %s' at %#lx takes %u bytes, and LLVM's at %#lx %u\n", a[i].mnemonic, a[i].operands,
                    (unsigned long)a[i].addr, a[i].size, (unsigned long)b[i].addr, b[i].size);
        }
    }
    return ok;
}

static bool enc_has_vectors(const EncStream* s)
{
    bool found = false;
    for (uint32_t i = 0u; i < s->op_count && !found; i += 1u)
    {
        found = s->ops[i].op >= BUSTER_WF_VI_OP;
    }
    return found;
}

// Whether no instruction of OURS is longer than LLVM's when every vector instruction with two forms is in the EVEX one, whose
// displacement may be the shorter by more than its prefix is longer.
static bool enc_no_longer_than_evex(const EncTools* tools, const EncStream* s, const WfObj* ours, const char* name)
{
    char asm_path[128];
    char evex_path[128];
    snprintf(asm_path, sizeof(asm_path), "%s/%s.evex.s", tools->dir, name);
    snprintf(evex_path, sizeof(evex_path), "%s/%s.evex.o", tools->dir, name);
    char* argv[] = { (char*)tools->clang, "-c", "-x", "assembler", asm_path, "-o", evex_path, NULL };
    char* const said = enc_write_asm(asm_path, s, true) ? wf_obj_run(argv, NULL, 0u) : NULL;
    WfObj evex;
    memset(&evex, 0, sizeof(evex));
    const bool read = said != NULL && wf_obj_load(&evex, evex_path, tools->objdump, tools->readobj);
    if (!read)
    {
        fprintf(stderr, "%s: the EVEX forms: %s\n", name, said != NULL ? evex.error : "clang did not assemble them");
    }
    const bool ok = read && enc_no_longer(ours, &evex);
    free(said);
    wf_obj_free(&evex);
    (void)unlink(asm_path);
    (void)unlink(evex_path);
    return ok;
}

// Whether a relocation fills in a 32-bit displacement, as every one of an instruction with a mask register does.
static bool enc_is_disp32(const char* type)
{
    return strcmp(type, "R_X86_64_PC32") == 0 || strcmp(type, "R_X86_64_TPOFF32") == 0;
}

// Puts the bytes of IN, which TEXT holds, at the front of OUT, with the displacements that relocations fill in blank. Returns
// false for a longer instruction, another kind of relocation, or one whose field isn't all in the instruction.
static bool enc_insn_bytes(const WfObj* o, const WfObjInsn* in, const uint8_t* text, uint8_t out[BUSTER_WF_ENC_INSN_BYTES])
{
    const WfObjRel* const rels = (const WfObjRel*)o->rels.data + in->rel_first;
    bool ok = in->size <= BUSTER_WF_ENC_INSN_BYTES;
    memset(out, 0, BUSTER_WF_ENC_INSN_BYTES);
    memcpy(out, text + in->addr, ok ? in->size : 0u);
    for (uint32_t r = 0u; r < in->rel_count && ok; r += 1u)
    {
        const uint64_t at = rels[r].offset - in->addr;
        ok = enc_is_disp32(rels[r].type) && at < in->size && in->size - at >= 4u;
        if (ok)
        {
            memset(out + at, 0, 4u);
        }
    }
    return ok;
}

static bool enc_same_bytes(const WfObj* ours, const WfObjInsn* a, const uint8_t* text, const WfObj* llvm, const WfObjInsn* b)
{
    uint8_t mine[BUSTER_WF_ENC_INSN_BYTES];
    uint8_t theirs[BUSTER_WF_ENC_INSN_BYTES];
    const bool read = enc_insn_bytes(ours, a, text, mine) && enc_insn_bytes(llvm, b, llvm->file + llvm->sections[llvm->text_section].sh_offset, theirs);
    return read && a->size == b->size && memcmp(mine, theirs, sizeof(mine)) == 0;
}

// The bits of a VEX or EVEX prefix that add to a register's number, as byte * 8 + bit. Returns how many.
static uint32_t enc_extension_bits(const uint8_t* prefix, uint32_t bits[6])
{
    static const uint8_t evex[6] = { 8u + 7u, 8u + 6u, 8u + 5u, 8u + 4u, 16u + 6u, 24u + 3u }; // R, X, B, R', vvvv's last and V'
    static const uint8_t vex3[4] = { 8u + 7u, 8u + 6u, 8u + 5u, 16u + 6u };
    static const uint8_t vex2[2] = { 8u + 7u, 8u + 6u };
    const uint8_t* const from = prefix[0] == 0x62u ? evex : prefix[0] == 0xC4u ? vex3 : vex2;
    const uint32_t count = prefix[0] == 0x62u ? 6u : prefix[0] == 0xC4u ? 4u : prefix[0] == 0xC5u ? 2u : 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        bits[i] = from[i];
    }
    return count;
}

// Whether every instruction that names a mask register has LLVM's very bytes. x86 may have several encodings of one, but the
// encoder means to choose LLVM's. The judge reads LLVM's listing, which shows register 17 as %k1 where a comparison's result
// goes, and Intel's processors refuse that instruction.
// As a control, each instruction with one bent bit of its prefix must be refused, a different bit for each one after another.
// TEXT is our machine code, which is as it was afterwards.
static bool enc_masks_same(const WfObj* ours, uint8_t* text, const WfObj* llvm, const char* name, bool quiet)
{
    const WfObjInsn* const a = (const WfObjInsn*)ours->insns.data;
    const WfObjInsn* const b = (const WfObjInsn*)llvm->insns.data;
    bool ok = ours->insns.count == llvm->insns.count;
    uint32_t masks = 0u;
    uint32_t bent = 0u;
    for (uint32_t i = 0u; i < ours->insns.count && ok; i += 1u)
    {
        if (strstr(a[i].operands, "%k") != NULL)
        {
            uint8_t* const at = text + a[i].addr;
            uint32_t bits[6];
            const uint32_t count = enc_extension_bits(at, bits);
            ok = count != 0u && enc_same_bytes(ours, &a[i], text, llvm, &b[i]);
            if (!ok)
            {
                fprintf(stderr, "%s: '%s %s' at %#lx doesn't have LLVM's bytes\n", name, a[i].mnemonic, a[i].operands, (unsigned long)a[i].addr);
            }
            else
            {
                const uint32_t bit = bits[masks % count];
                at[bit / 8u] ^= (uint8_t)(1u << (bit % 8u));
                ok = !enc_same_bytes(ours, &a[i], text, llvm, &b[i]);
                at[bit / 8u] ^= (uint8_t)(1u << (bit % 8u));
                bent += 1u;
                if (!ok)
                {
                    fprintf(stderr, "%s: the check takes '%s %s' with bit %u of its prefix bent\n", name, a[i].mnemonic, a[i].operands, bit);
                }
            }
            masks += 1u;
        }
    }
    if (ok && masks != 0u && !quiet)
    {
        printf("  %-10s %7u instructions with a mask register have LLVM's bytes, and none of %u with a bent prefix does\n", name, masks, bent);
    }
    return ok;
}

// Encodes the stream, has clang assemble its text and compares the two objects. As a control, one byte of ours is then
// changed, and the comparison must fail.
static bool enc_check_stream(const EncTools* tools, const EncStream* s, WfOptEncWork* work, const char* name, bool quiet)
{
    char asm_path[128];
    char ours_path[128];
    char llvm_path[128];
    snprintf(asm_path, sizeof(asm_path), "%s/%s.s", tools->dir, name);
    snprintf(ours_path, sizeof(ours_path), "%s/%s.ours.o", tools->dir, name);
    snprintf(llvm_path, sizeof(llvm_path), "%s/%s.llvm.o", tools->dir, name);
    EncOutput o;
    bool ok = enc_output_init(&o, s) && enc_encode_stream(s, work, &o, false);
    if (ok)
    {
        char* argv[] = { (char*)tools->clang, "-c", "-x", "assembler", asm_path, "-o", llvm_path, NULL };
        char* const said = enc_write_object(ours_path, s, &o) && enc_write_asm(asm_path, s, false) ? wf_obj_run(argv, NULL, 0u) : NULL;
        WfObj ours;
        WfObj llvm;
        char why[1024] = "clang did not assemble it";
        memset(&ours, 0, sizeof(ours));
        memset(&llvm, 0, sizeof(llvm));
        ok = said != NULL;
        if (ok)
        {
            const bool read_ours = wf_obj_load(&ours, ours_path, tools->objdump, tools->readobj);
            const bool read_llvm = wf_obj_load(&llvm, llvm_path, tools->objdump, tools->readobj);
            snprintf(why, sizeof(why), "ours: %s; LLVM's: %s", ours.error, llvm.error);
            ok = read_ours && read_llvm && wf_obj_same(&ours, &llvm, why, sizeof(why));
        }
        if (!ok)
        {
            fprintf(stderr, "%s: %s\n", name, why);
        }
        ok = ok && enc_no_longer(&ours, &llvm) && (!enc_has_vectors(s) || enc_no_longer_than_evex(tools, s, &ours, name));
        ok = ok && enc_masks_same(&ours, o.text, &llvm, name, quiet);
        if (ok && !quiet)
        {
            printf("  %-10s %7u ops, %7u instructions, %8u bytes (LLVM %lu), %u relocations, %u branches, %u long, %u rounds\n",
                   name, s->op_count, ours.insns.count, o.text_used, (unsigned long)llvm.sections[llvm.text_section].sh_size,
                   o.reloc_count, o.branches, o.long_branches, o.max_rounds);
        }
        // The control: the last byte of an instruction in the middle, a register or a constant. The linker writes over a
        // relocated field, so what one holds here doesn't count.
        const WfObjInsn* const all = (const WfObjInsn*)ours.insns.data;
        uint32_t middle = ours.insns.count / 2u;
        while (ok && middle + 1u < ours.insns.count && all[middle].rel_count != 0u)
        {
            middle += 1u;
        }
        if (ok && ours.insns.count > 8u)
        {
            const WfObjInsn* const in = &all[middle];
            const uint32_t at = (uint32_t)in->addr + in->size - 1u;
            o.text[at] ^= 0x01u;
            WfObj bent;
            memset(&bent, 0, sizeof(bent));
            ok = enc_write_object(ours_path, s, &o) &&
                 (!wf_obj_load(&bent, ours_path, tools->objdump, tools->readobj) || !wf_obj_same(&bent, &llvm, why, sizeof(why)));
            if (!ok)
            {
                fprintf(stderr, "%s: the comparison accepts an object with a changed byte at %#x\n", name, at);
            }
            wf_obj_free(&bent);
        }
        free(said);
        wf_obj_free(&ours);
        wf_obj_free(&llvm);
    }
    (void)unlink(asm_path);
    (void)unlink(ours_path);
    (void)unlink(llvm_path);
    enc_output_free(&o);
    return ok;
}

// ---------------------------------------------------------------------------
// Streams: every op over its operands' edges
// ---------------------------------------------------------------------------

// What an op's operands look like, for the generator.
enum EncShape
{
    WF_SHAPE_D,        // dst
    WF_SHAPE_D_S0,     // dst, src0
    WF_SHAPE_T_S1,     // dst tied to src0, src1
    WF_SHAPE_T,        // dst tied to src0
    WF_SHAPE_D_S0_S1,  // dst, src0, src1
    WF_SHAPE_S0,       // src0
    WF_SHAPE_S1,       // src1
    WF_SHAPE_S0_S1,    // src0, src1
    WF_SHAPE_D_M0,     // dst, memory at src0/src1
    WF_SHAPE_X_M0,     // value in idx, memory at src0/src1
    WF_SHAPE_M0,       // memory at src0/src1
    WF_SHAPE_T_M1,     // dst tied to src0, memory at src1/idx
    WF_SHAPE_S0_M1,    // src0, memory at src1/idx
    WF_SHAPE_M1,       // memory at src1/idx
    WF_SHAPE_D_FRAME,  // dst, [rbp + disp]
    WF_SHAPE_S0_FRAME, // src0 to [rbp + disp]
    WF_SHAPE_NONE,
};

// Classes of the registers of a shape: general, xmm.
enum EncClass
{
    WF_EK_G = 0,
    WF_EK_X = 1, // dst, src0 and src1 or the value are xmm
    WF_EK_XG = 2, // dst xmm, src0 general
    WF_EK_GX = 3, // dst general, src0 xmm
};

// Immediates: none, any int32, a byte the instruction holds, a shift count.
enum EncImm
{
    WF_EM_NONE = 0,
    WF_EM_ANY = 1,
    WF_EM_WIDTH = 2, // as wide as the op
    WF_EM_SHIFT = 3,
    WF_EM_BYTE = 4,
    WF_EM_64 = 5,
};

#define BUSTER_WF_EW1 1u
#define BUSTER_WF_EW2 2u
#define BUSTER_WF_EW4 4u
#define BUSTER_WF_EW8 8u
#define BUSTER_WF_EW16 16u
#define BUSTER_WF_EW_INT (BUSTER_WF_EW1 | BUSTER_WF_EW2 | BUSTER_WF_EW4 | BUSTER_WF_EW8)
#define BUSTER_WF_EW48 (BUSTER_WF_EW4 | BUSTER_WF_EW8)

typedef struct EncRule EncRule;
struct EncRule
{
    uint8_t op;
    uint8_t shape;
    uint8_t cls;
    uint8_t widths;  // of the op, one bit each
    uint8_t sources; // source widths (cc_scale's nibble), one bit each; 0 when the nibble is not a width
    uint8_t imm;
    bool cc;
};

static const EncRule enc_rules[] = {
    { WF_MOP2_MOV_RR, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_MOV_RR, WF_SHAPE_D_S0, WF_EK_X, BUSTER_WF_EW48 | BUSTER_WF_EW16, 0u, WF_EM_NONE, false },
    { WF_MOP2_TRUNC, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_TRUNC, WF_SHAPE_D_S0, WF_EK_GX, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_BITCAST, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_BITCAST, WF_SHAPE_D_S0, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_BITCAST, WF_SHAPE_D_S0, WF_EK_XG, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_BITCAST, WF_SHAPE_D_S0, WF_EK_GX, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_I128_LO, WF_SHAPE_D_S0, WF_EK_GX, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MOP2_MOV_RI32, WF_SHAPE_D, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_ANY, false },
    { WF_MOP2_MOV_RI64, WF_SHAPE_D, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_64, false },
    { WF_MOP2_LEA_FRAME, WF_SHAPE_D_FRAME, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MOP2_LEA_SIB, WF_SHAPE_D_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_XCHG_RR, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MOP2_SPILL_STORE, WF_SHAPE_S0_FRAME, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_SPILL_STORE, WF_SHAPE_S0_FRAME, WF_EK_X, BUSTER_WF_EW48 | BUSTER_WF_EW16, 0u, WF_EM_NONE, false },
    { WF_MOP2_RELOAD_LOAD, WF_SHAPE_D_FRAME, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_RELOAD_LOAD, WF_SHAPE_D_FRAME, WF_EK_X, BUSTER_WF_EW48 | BUSTER_WF_EW16, 0u, WF_EM_NONE, false },
    { WF_MOP2_LOAD, WF_SHAPE_D_M0, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_LOAD, WF_SHAPE_D_M0, WF_EK_XG, BUSTER_WF_EW48 | BUSTER_WF_EW16, 0u, WF_EM_NONE, false },
    { WF_MOP2_STORE, WF_SHAPE_X_M0, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_STORE, WF_SHAPE_X_M0, WF_EK_X, BUSTER_WF_EW48 | BUSTER_WF_EW16, 0u, WF_EM_NONE, false },
    { WF_MOP2_STORE_MI, WF_SHAPE_M0, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_WIDTH, false },
    { WF_MOP2_ADD_RR, WF_SHAPE_T_S1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_SUB_RR, WF_SHAPE_T_S1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_AND_RR, WF_SHAPE_T_S1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_OR_RR, WF_SHAPE_T_S1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_XOR_RR, WF_SHAPE_T_S1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_MUL_RR, WF_SHAPE_T_S1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MACH_ADC_RR, WF_SHAPE_T_S1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_SBB_RR, WF_SHAPE_T_S1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_ADD_RM, WF_SHAPE_T_M1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_SUB_RM, WF_SHAPE_T_M1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_AND_RM, WF_SHAPE_T_M1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_OR_RM, WF_SHAPE_T_M1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_XOR_RM, WF_SHAPE_T_M1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_MUL_RM, WF_SHAPE_T_M1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_ADD_RI, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_ANY, false },
    { WF_MOP2_SUB_RI, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_ANY, false },
    { WF_MOP2_AND_RI, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_ANY, false },
    { WF_MOP2_OR_RI, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_ANY, false },
    { WF_MOP2_XOR_RI, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_ANY, false },
    { WF_MACH_ADC_RI, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_ANY, false },
    { WF_MACH_SBB_RI, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_ANY, false },
    { WF_MOP2_MUL_RI, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_ANY, false },
    { WF_MOP2_SHLX, WF_SHAPE_D_S0_S1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_SHRX, WF_SHAPE_D_S0_S1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_SARX, WF_SHAPE_D_S0_S1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_ANDN, WF_SHAPE_D_S0_S1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_BLSR, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_BLSI, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_SHL_RI, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_SHIFT, false },
    { WF_MOP2_SHR_RI, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_SHIFT, false },
    { WF_MOP2_SAR_RI, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_SHIFT, false },
    { WF_MACH_SHL_CL, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MACH_SHR_CL, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_SAR_CL, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_NEG, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_NOT, WF_SHAPE_T, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MACH_CQO, WF_SHAPE_NONE, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_MUL, WF_SHAPE_S1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_DIV, WF_SHAPE_S1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_IDIV, WF_SHAPE_S1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_IMUL1, WF_SHAPE_S1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_IMUL1, WF_SHAPE_M1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_MUL, WF_SHAPE_M1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_DIV, WF_SHAPE_M1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_IDIV, WF_SHAPE_M1, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_RMW_ADD, WF_SHAPE_X_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_RMW_SUB, WF_SHAPE_X_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_RMW_AND, WF_SHAPE_X_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_RMW_OR, WF_SHAPE_X_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_RMW_XOR, WF_SHAPE_X_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_RMW_ADD, WF_SHAPE_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_ANY, false },
    { WF_MOP2_RMW_SUB, WF_SHAPE_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_ANY, false },
    { WF_MOP2_RMW_AND, WF_SHAPE_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_ANY, false },
    { WF_MOP2_RMW_OR, WF_SHAPE_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_ANY, false },
    { WF_MOP2_RMW_XOR, WF_SHAPE_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_ANY, false },
    { WF_MOP2_CMP_RR, WF_SHAPE_S0_S1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_CMP_RM, WF_SHAPE_S0_M1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_CMP_RI, WF_SHAPE_S0, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_WIDTH, false },
    { WF_MOP2_CMP_RI, WF_SHAPE_M0, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_WIDTH, false },
    { WF_MOP2_TEST_RR, WF_SHAPE_S0_S1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, false },
    { WF_MOP2_TEST_RI, WF_SHAPE_S0, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_WIDTH, false },
    { WF_MOP2_TEST_RI, WF_SHAPE_M0, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_WIDTH, false },
    { WF_MOP2_UCOMIS_RR, WF_SHAPE_S0_S1, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_UCOMIS_RM, WF_SHAPE_S0_M1, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_SETCC, WF_SHAPE_D, WF_EK_G, BUSTER_WF_EW1, 0u, WF_EM_NONE, true },
    { WF_MOP2_CMOVCC, WF_SHAPE_T_S1, WF_EK_G, BUSTER_WF_EW_INT, 0u, WF_EM_NONE, true },
    { WF_MOP2_ZEXT_RR, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW2 | BUSTER_WF_EW48, BUSTER_WF_EW1 | BUSTER_WF_EW2 | BUSTER_WF_EW4, WF_EM_NONE, false },
    { WF_MOP2_ZEXT_RM, WF_SHAPE_D_M0, WF_EK_G, BUSTER_WF_EW2 | BUSTER_WF_EW48, BUSTER_WF_EW1 | BUSTER_WF_EW2 | BUSTER_WF_EW4, WF_EM_NONE, false },
    { WF_MOP2_SEXT_RR, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW48, BUSTER_WF_EW1 | BUSTER_WF_EW2, WF_EM_NONE, false },
    { WF_MOP2_SEXT_RM, WF_SHAPE_D_M0, WF_EK_G, BUSTER_WF_EW48, BUSTER_WF_EW1 | BUSTER_WF_EW2, WF_EM_NONE, false },
    { WF_MOP2_SEXT_RR, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW8, BUSTER_WF_EW4, WF_EM_NONE, false },
    { WF_MOP2_SEXT_RM, WF_SHAPE_D_M0, WF_EK_G, BUSTER_WF_EW8, BUSTER_WF_EW4, WF_EM_NONE, false },
    { WF_MOP2_FPTRUNC, WF_SHAPE_D_S0, WF_EK_X, BUSTER_WF_EW4, BUSTER_WF_EW8, WF_EM_NONE, false },
    { WF_MOP2_FPEXT_RR, WF_SHAPE_D_S0, WF_EK_X, BUSTER_WF_EW8, BUSTER_WF_EW4, WF_EM_NONE, false },
    { WF_MOP2_FPEXT_RM, WF_SHAPE_D_M0, WF_EK_XG, BUSTER_WF_EW8, BUSTER_WF_EW4, WF_EM_NONE, false },
    { WF_MOP2_SITOFP_RR, WF_SHAPE_D_S0, WF_EK_XG, BUSTER_WF_EW48, BUSTER_WF_EW48, WF_EM_NONE, false },
    { WF_MOP2_SITOFP_RM, WF_SHAPE_D_M0, WF_EK_XG, BUSTER_WF_EW48, BUSTER_WF_EW48, WF_EM_NONE, false },
    { WF_MOP2_FPTOSI, WF_SHAPE_D_S0, WF_EK_GX, BUSTER_WF_EW48, BUSTER_WF_EW48, WF_EM_NONE, false },
    { WF_MOP2_FADD_RR, WF_SHAPE_T_S1, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_FSUB_RR, WF_SHAPE_T_S1, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_FMUL_RR, WF_SHAPE_T_S1, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_FDIV_RR, WF_SHAPE_T_S1, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_FADD_RM, WF_SHAPE_T_M1, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_FSUB_RM, WF_SHAPE_T_M1, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_FMUL_RM, WF_SHAPE_T_M1, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MOP2_FDIV_RM, WF_SHAPE_T_M1, WF_EK_X, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_XORPS, WF_SHAPE_T_S1, WF_EK_X, BUSTER_WF_EW16, 0u, WF_EM_NONE, false },
    { WF_MACH_XORPS, WF_SHAPE_T_M1, WF_EK_X, BUSTER_WF_EW16, 0u, WF_EM_NONE, false },
    { WF_MACH_XORPS_ZERO, WF_SHAPE_D, WF_EK_X, BUSTER_WF_EW16, 0u, WF_EM_NONE, false },
    { WF_MACH_XOR_ZERO, WF_SHAPE_D, WF_EK_G, BUSTER_WF_EW4, 0u, WF_EM_NONE, false },
    { WF_MACH_PUNPCKLQDQ, WF_SHAPE_T_S1, WF_EK_X, BUSTER_WF_EW16, 0u, WF_EM_NONE, false },
    { WF_MACH_PSHUFD, WF_SHAPE_D_S0, WF_EK_X, BUSTER_WF_EW16, 0u, WF_EM_BYTE, false },
    { WF_MACH_PCLMULQDQ, WF_SHAPE_T_S1, WF_EK_X, BUSTER_WF_EW16, 0u, WF_EM_BYTE, false },
    { WF_MACH_PCLMULQDQ, WF_SHAPE_T_M1, WF_EK_X, BUSTER_WF_EW16, 0u, WF_EM_BYTE, false },
    { WF_MACH_TZCNT, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_TZCNT, WF_SHAPE_D_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_LZCNT, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_LZCNT, WF_SHAPE_D_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_POPCNT, WF_SHAPE_D_S0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_POPCNT, WF_SHAPE_D_M0, WF_EK_G, BUSTER_WF_EW48, 0u, WF_EM_NONE, false },
    { WF_MACH_PUSH, WF_SHAPE_S0, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MACH_POP, WF_SHAPE_D, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MACH_LEAVE, WF_SHAPE_NONE, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MOP2_CALL_IND, WF_SHAPE_S0, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MOP2_CALL_IND, WF_SHAPE_M0, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MOP2_JMP_IND, WF_SHAPE_S0, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MOP2_JMP_IND, WF_SHAPE_M0, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MOP2_RET, WF_SHAPE_NONE, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
    { WF_MOP2_UD2, WF_SHAPE_NONE, WF_EK_G, BUSTER_WF_EW8, 0u, WF_EM_NONE, false },
};
#define BUSTER_WF_ENC_RULE_COUNT ((uint32_t)(sizeof(enc_rules) / sizeof(enc_rules[0])))

typedef struct EncRandom EncRandom;
struct EncRandom
{
    uint64_t state;
};

static uint32_t enc_random(EncRandom* r, uint32_t below)
{
    r->state = r->state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return (uint32_t)(((r->state >> 32) * (uint64_t)below) >> 32);
}

static const int32_t enc_edges[] = {
    0, 1, -1, 2, 8, 126, 127, 128, 129, -127, -128, -129, 255, 256, -256, 32767, 32768, -32768, 65535, 0x12345678, INT32_MAX, INT32_MIN, INT32_MIN + 1,
};
#define BUSTER_WF_ENC_EDGE_COUNT ((uint32_t)(sizeof(enc_edges) / sizeof(enc_edges[0])))

static int32_t enc_edge(EncRandom* r)
{
    const uint32_t pick = enc_random(r, BUSTER_WF_ENC_EDGE_COUNT + 4u);
    return pick < BUSTER_WF_ENC_EDGE_COUNT ? enc_edges[pick] : (int32_t)(enc_random(r, UINT32_MAX) >> enc_random(r, 32u));
}

static uint32_t enc_pick_width(EncRandom* r, uint32_t widths)
{
    uint32_t left = enc_random(r, (uint32_t)__builtin_popcount(widths));
    uint32_t bits = widths;
    while (left > 0u)
    {
        bits &= bits - 1u;
        left -= 1u;
    }
    return bits & (0u - bits);
}

static uint8_t enc_pick_reg(EncRandom* r, bool xmm)
{
    return (uint8_t)(enc_random(r, 16u) + (xmm ? BUSTER_WF_B2_XMM_BASE : 0u));
}

static uint8_t enc_pick_index(EncRandom* r, WfOptPhysMop* m)
{
    const uint8_t x = enc_pick_reg(r, false);
    m->cc_scale |= wf_b2_pack_cc_scale(0u, (uint8_t)enc_random(r, 4u), false);
    return x == BUSTER_WF_B2_GPR_RSP ? (uint8_t)BUSTER_WF_B2_GPR_R12 : x;
}

// A memory operand: base and maybe an index at the two registers, the frame, a symbol, or a thread-local symbol's offset
// with or without each of the registers.
static void enc_pick_mem(EncRandom* r, WfOptPhysMop* m, uint8_t* base, uint8_t* index, bool has_imm)
{
    const uint32_t kind = enc_random(r, has_imm ? 9u : 14u);
    m->flags |= BUSTER_WF_PMOP_F_HAS_MEM;
    m->disp = enc_edge(r);
    if (kind < 8u)
    {
        *base = enc_pick_reg(r, false);
        if (kind < 4u)
        {
            *index = enc_pick_index(r, m);
        }
    }
    else if (kind == 8u)
    {
        m->flags |= BUSTER_WF_PMOP_F_MEM_FRAME;
    }
    else if (kind == 9u)
    {
        m->flags |= BUSTER_WF_PMOP_F_MEM_RIP;
        m->imm32 = (int32_t)enc_random(r, BUSTER_WF_ENC_TEST_PLAIN_SYMS);
        m->disp = (int32_t)enc_random(r, 1u << 20) - (1 << 19);
    }
    else
    {
        const uint32_t regs = kind - 10u;
        m->flags |= BUSTER_WF_ENC_F_MEM_TPOFF;
        m->imm32 = (int32_t)(BUSTER_WF_ENC_TEST_PLAIN_SYMS + enc_random(r, BUSTER_WF_ENC_TEST_SYMS - BUSTER_WF_ENC_TEST_PLAIN_SYMS));
        *base = (regs & 1u) != 0u ? enc_pick_reg(r, false) : *base;
        *index = (regs & 2u) != 0u ? enc_pick_index(r, m) : *index;
    }
}

static int32_t enc_pick_imm(EncRandom* r, uint32_t kind, uint32_t width)
{
    int32_t v = enc_edge(r);
    if (kind == WF_EM_SHIFT)
    {
        v = (int32_t)enc_random(r, width == 8u ? 64u : (width < 4u ? 8u * width : 32u));
    }
    else if (kind == WF_EM_BYTE)
    {
        v = (int32_t)enc_random(r, 256u);
    }
    else if (kind == WF_EM_WIDTH && width < 4u)
    {
        v = width == 1u ? (int8_t)v : (int16_t)v;
    }
    return v;
}

static WfOptPhysMop enc_make(EncRandom* r, const EncRule* rule)
{
    WfOptPhysMop m;
    memset(&m, 0, sizeof(m));
    m.op = rule->op;
    m.width = (uint8_t)enc_pick_width(r, rule->widths);
    m.cc_scale = rule->cc ? (uint8_t)enc_random(r, 16u) : (rule->sources != 0u ? (uint8_t)enc_pick_width(r, rule->sources) : 0u);
    if (rule->op == WF_MOP2_UCOMIS_RR || rule->op == WF_MOP2_UCOMIS_RM)
    {
        m.cc_scale = (uint8_t)enc_random(r, 2u);
    }
    m.dst_reg = BUSTER_WF_ENC_TEST_NONE;
    m.src0_reg = BUSTER_WF_ENC_TEST_NONE;
    m.src1_reg = BUSTER_WF_ENC_TEST_NONE;
    m.idx_reg = BUSTER_WF_ENC_TEST_NONE;
    const bool dx = rule->cls == WF_EK_X || rule->cls == WF_EK_XG;
    const bool sx = rule->cls == WF_EK_X || rule->cls == WF_EK_GX;
    const bool imm = rule->imm != WF_EM_NONE;
    switch (rule->shape)
    {
        case WF_SHAPE_D:
            m.dst_reg = enc_pick_reg(r, dx);
            break;
        case WF_SHAPE_D_S0:
            m.dst_reg = enc_pick_reg(r, dx);
            m.src0_reg = enc_pick_reg(r, sx);
            if (rule->op == WF_MOP2_XCHG_RR && m.src0_reg == m.dst_reg)
            {
                m.src0_reg ^= 1u; // LLVM assembles xchg of rax with itself as a nop
            }
            break;
        case WF_SHAPE_T_S1:
            m.dst_reg = enc_pick_reg(r, dx);
            m.src0_reg = m.dst_reg;
            m.src1_reg = enc_pick_reg(r, sx);
            break;
        case WF_SHAPE_T:
            m.dst_reg = enc_pick_reg(r, dx);
            m.src0_reg = m.dst_reg;
            break;
        case WF_SHAPE_D_S0_S1:
            m.dst_reg = enc_pick_reg(r, dx);
            m.src0_reg = enc_pick_reg(r, sx);
            m.src1_reg = enc_pick_reg(r, sx);
            break;
        case WF_SHAPE_S0:
            m.src0_reg = enc_pick_reg(r, sx);
            break;
        case WF_SHAPE_S1:
            m.src1_reg = enc_pick_reg(r, sx);
            break;
        case WF_SHAPE_S0_S1:
            m.src0_reg = enc_pick_reg(r, sx);
            m.src1_reg = enc_pick_reg(r, sx);
            break;
        case WF_SHAPE_D_M0:
            m.dst_reg = enc_pick_reg(r, dx);
            enc_pick_mem(r, &m, &m.src0_reg, &m.src1_reg, imm);
            break;
        case WF_SHAPE_X_M0:
            enc_pick_mem(r, &m, &m.src0_reg, &m.src1_reg, imm);
            m.idx_reg = enc_pick_reg(r, sx);
            break;
        case WF_SHAPE_M0:
            enc_pick_mem(r, &m, &m.src0_reg, &m.src1_reg, imm);
            break;
        case WF_SHAPE_T_M1:
            m.dst_reg = enc_pick_reg(r, dx);
            m.src0_reg = m.dst_reg;
            enc_pick_mem(r, &m, &m.src1_reg, &m.idx_reg, imm);
            break;
        case WF_SHAPE_S0_M1:
            m.src0_reg = enc_pick_reg(r, sx);
            enc_pick_mem(r, &m, &m.src1_reg, &m.idx_reg, imm);
            break;
        case WF_SHAPE_M1:
            enc_pick_mem(r, &m, &m.src1_reg, &m.idx_reg, imm);
            break;
        case WF_SHAPE_D_FRAME:
            m.dst_reg = enc_pick_reg(r, dx);
            m.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
            m.disp = enc_edge(r);
            break;
        case WF_SHAPE_S0_FRAME:
            m.src0_reg = enc_pick_reg(r, sx);
            m.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
            m.disp = enc_edge(r);
            break;
        default:
            break;
    }
    if (rule->op == WF_MOP2_LEA_SIB && (m.flags & (BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_MEM_RIP)) == 0u)
    {
        m.flags = 0u; // as B2 writes it
    }
    if (imm)
    {
        m.flags |= BUSTER_WF_PMOP_F_HAS_IMM;
        if ((m.flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u)
        {
            m.imm32 = enc_pick_imm(r, rule->imm, m.width);
        }
        else
        {
            m.disp = enc_pick_imm(r, rule->imm, m.width);
            m.imm32 = rule->imm == WF_EM_64 ? enc_edge(r) : 0;
            // The producer picks a constant's op: width 4 zero-extends, width 8 sign-extends.
            if (rule->op == WF_MOP2_MOV_RI32 && m.width == 8u)
            {
                m.disp |= INT32_MIN;
            }
            else if (rule->op == WF_MOP2_MOV_RI64 && m.imm32 == 0)
            {
                m.imm32 = 1;
            }
        }
    }
    return m;
}

#include "enc_vec_cases.c"

// Every rule, with enough draws to meet each register, width, scale and displacement class many times.
static void enc_build_ops(EncStream* s, uint32_t draws)
{
    EncRandom r = {
        .state = UINT64_C(5829),
    };
    enc_begin(s);
    for (uint32_t i = 0u; i < BUSTER_WF_ENC_RULE_COUNT; i += 1u)
    {
        for (uint32_t k = 0u; k < draws; k += 1u)
        {
            enc_push(s, enc_make(&r, &enc_rules[i]));
        }
    }
    for (uint32_t k = 0u; k < 64u; k += 1u)
    {
        WfOptPhysMop call;
        memset(&call, 0, sizeof(call));
        call.op = WF_MOP2_CALL_REL;
        call.dst_reg = 0u;
        call.src0_reg = BUSTER_WF_ENC_TEST_NONE;
        call.src1_reg = BUSTER_WF_ENC_TEST_NONE;
        call.idx_reg = BUSTER_WF_ENC_TEST_NONE;
        call.imm32 = (int32_t)(k % BUSTER_WF_ENC_TEST_PLAIN_SYMS);
        enc_push(s, call);
        // endbr64, pause, mfence, lock addl: whole instructions of 4, 2, 3 and 4 bytes.
        static const uint32_t raw[4] = { 0xFA1E0FF3u, 0x000090F3u, 0x00F0AE0Fu, 0x070183F0u };
        static const uint8_t raw_len[4] = { 4u, 2u, 3u, 4u };
        WfOptPhysMop b = call;
        b.op = WF_MACH_RAW;
        b.width = raw_len[k % 4u];
        b.disp = (int32_t)raw[k % 4u];
        b.imm32 = 0;
        enc_push(s, b);
        if (k % 4u == 3u)
        {
            // movabsq in one RAW op of 8 bytes and one of 2.
            b.width = 8u;
            b.disp = (int32_t)0x5678B848u;
            b.imm32 = 0x44332211;
            enc_push(s, b);
            b.width = 2u;
            b.disp = 0x6655;
            b.imm32 = 0;
            enc_push(s, b);
        }
        b.op = (k & 1u) != 0u ? WF_MOP2_NOP : WF_MOP2_MOV_UNDEF;
        enc_push(s, b);
    }
    enc_end(s);
}

// Chunks of branches with fillers of 1 to 11 bytes between them, their targets mostly near rel8's limits, so that
// widening one branch pushes others out of reach. With VECTORS, one filler in so many is a vector instruction.
static void enc_build_branches(EncStream* s, uint32_t chunks, uint32_t vectors)
{
    EncRandom r = {
        .state = UINT64_C(5525) + vectors,
    };
    static const uint32_t sizes[] = { 0u, 1u, 2u, 15u, 63u, 64u, 65u, 127u, 128u, 129u, 200u, 400u, 1000u };
    for (uint32_t c = 0u; c < chunks; c += 1u)
    {
        const uint32_t n = sizes[c % (uint32_t)(sizeof(sizes) / sizeof(sizes[0]))];
        const uint32_t density = 2u + enc_random(&r, 6u);
        const uint32_t reach = 10u + enc_random(&r, 60u);
        enc_begin(s);
        const uint32_t labels = n / 2u + 1u;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            WfOptPhysMop m;
            memset(&m, 0, sizeof(m));
            if (enc_random(&r, density) == 0u)
            {
                // Labels stand on every second op; aim one within reach.
                const int64_t aim = (int64_t)i + (int64_t)enc_random(&r, 2u * reach) - (int64_t)reach;
                const int64_t clamped = aim < 0 ? 0 : (aim > (int64_t)n ? (int64_t)n : aim);
                const uint32_t kind = enc_random(&r, 8u);
                m.op = kind < 5u ? WF_MOP2_JCC : (kind < 7u ? WF_MOP2_JMP : WF_MACH_LEA_LABEL);
                m.cc_scale = kind < 5u ? (uint8_t)enc_random(&r, 16u) : 0u;
                m.dst_reg = kind == 7u ? enc_pick_reg(&r, false) : BUSTER_WF_ENC_TEST_NONE;
                m.width = kind == 7u ? 8u : 0u;
                m.flags = kind == 7u ? (BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP) : 0u;
                m.src0_reg = BUSTER_WF_ENC_TEST_NONE;
                m.src1_reg = BUSTER_WF_ENC_TEST_NONE;
                m.idx_reg = BUSTER_WF_ENC_TEST_NONE;
                m.disp = (int32_t)((uint32_t)clamped / 2u);
            }
            else if (vectors != 0u && enc_random(&r, vectors) == 0u)
            {
                m = enc_vec_make(&r, enc_random(&r, WF_VI_COUNT), 0u);
            }
            else
            {
                const EncRule* const rule = &enc_rules[enc_random(&r, BUSTER_WF_ENC_RULE_COUNT)];
                m = enc_make(&r, rule);
            }
            enc_push(s, m);
        }
        for (uint32_t l = 0u; l < labels; l += 1u)
        {
            enc_label(s, 2u * l < n ? 2u * l : n);
        }
        enc_end(s);
    }
}

// ---------------------------------------------------------------------------
// Refusals, capacities and page ends
// ---------------------------------------------------------------------------

typedef struct EncRefusal EncRefusal;
struct EncRefusal
{
    const char* what;
    WfOptPhysMop m;
    uint32_t status;
};

static bool enc_test_refusals(WfOptEncWork* work, bool quiet)
{
    const uint8_t x = BUSTER_WF_B2_XMM_BASE;
    const uint8_t none = BUSTER_WF_ENC_TEST_NONE;
    const uint8_t mem = BUSTER_WF_PMOP_F_HAS_MEM;
    const uint8_t frame = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
    const uint8_t rip = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
    const uint8_t tpoff = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_ENC_F_MEM_TPOFF;
    const uint8_t imm = BUSTER_WF_PMOP_F_HAS_IMM;
    const EncRefusal cases[] = {
        { "a pseudo-op", { WF_MOP2_ARG_MOV, 8u, 0u, 0u, none, 1u, none, none, 0, 7 }, WF_ENC_ERR_OP },
        { "an unknown op", { 127u, 8u, 0u, 0u, 1u, 1u, 1u, none, 0, 0 }, WF_ENC_ERR_OP },
        { "an op past the last one", { WF_MACH_OP_LIMIT, 8u, 0u, 0u, 1u, 1u, 1u, none, 0, 0 }, WF_ENC_ERR_OP },
        { "an xmm register in an integer add", { WF_MOP2_ADD_RR, 8u, 0u, 0u, x, x, x, none, 0, 0 }, WF_ENC_ERR_OP },
        { "an xmm source of an integer add", { WF_MOP2_ADD_RR, 8u, 0u, 0u, 1u, 1u, x, none, 0, 0 }, WF_ENC_ERR_OP },
        { "a general register in an addsd", { WF_MOP2_FADD_RR, 8u, 0u, 0u, x, x, 1u, none, 0, 0 }, WF_ENC_ERR_OP },
        { "an opmask register", { WF_MOP2_MOV_RR, 8u, 0u, 0u, 33u, 1u, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "no destination", { WF_MOP2_MOV_RR, 8u, 0u, 0u, none, 1u, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "no second source", { WF_MOP2_ADD_RR, 8u, 0u, 0u, 1u, 1u, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "no base", { WF_MOP2_LOAD, 8u, 0u, mem, 1u, none, none, none, 8, 0 }, WF_ENC_ERR_OP },
        { "an xmm base", { WF_MOP2_LOAD, 8u, 0u, mem, 1u, x, none, none, 8, 0 }, WF_ENC_ERR_OP },
        { "an xmm index", { WF_MOP2_LOAD, 8u, 0u, mem, 1u, 2u, x, none, 8, 0 }, WF_ENC_ERR_OP },
        { "rsp as index", { WF_MOP2_LOAD, 8u, 0u, mem, 1u, 2u, BUSTER_WF_B2_GPR_RSP, none, 8, 0 }, WF_ENC_ERR_OP },
        { "an index beside rip", { WF_MOP2_LOAD, 8u, 0u, rip, 1u, none, 2u, none, 8, 0 }, WF_ENC_ERR_OP },
        { "an immediate beside rip", { WF_MOP2_STORE_MI, 4u, 0u, (uint8_t)(rip | imm), none, none, none, none, 0, 5 }, WF_ENC_ERR_OP },
        { "an immediate beside a thread-local symbol", { WF_MOP2_STORE_MI, 4u, 0u, (uint8_t)(tpoff | imm), none, 1u, none, none, 0, 5 }, WF_ENC_ERR_OP },
        { "an xmm base beside a thread-local symbol", { WF_MOP2_LOAD, 8u, 0u, tpoff, 1u, x, none, none, 8, 0 }, WF_ENC_ERR_OP },
        { "rsp as index beside a thread-local symbol", { WF_MOP2_LOAD, 8u, 0u, tpoff, 1u, none, BUSTER_WF_B2_GPR_RSP, none, 8, 0 }, WF_ENC_ERR_OP },
        { "a label with a thread-local symbol's flags", { WF_MACH_LEA_LABEL, 8u, 0u, tpoff, 1u, none, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "an untied add", { WF_MOP2_ADD_RR, 8u, 0u, 0u, 1u, 2u, 3u, none, 0, 0 }, WF_ENC_ERR_OP },
        { "an untied addsd", { WF_MOP2_FADD_RR, 8u, 0u, 0u, x, x + 1u, x + 2u, none, 0, 0 }, WF_ENC_ERR_OP },
        { "a load without memory", { WF_MOP2_LOAD, 8u, 0u, 0u, 1u, 2u, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "memory where there is no form", { WF_MOP2_XCHG_RR, 8u, 0u, frame, 1u, 2u, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "a width of 3", { WF_MOP2_LOAD, 3u, 0u, frame, 1u, none, none, none, 8, 0 }, WF_ENC_ERR_OP },
        { "a width of 20", { WF_MOP2_LOAD, 20u, 0u, frame, 1u, none, none, none, 8, 0 }, WF_ENC_ERR_OP },
        { "16 bytes in a general register", { WF_MOP2_LOAD, 16u, 0u, frame, 1u, none, none, none, 8, 0 }, WF_ENC_ERR_OP },
        { "a shrx of 1 byte", { WF_MOP2_SHRX, 1u, 0u, 0u, 1u, 2u, 3u, none, 0, 0 }, WF_ENC_ERR_OP },
        { "an add from 1 byte of memory", { WF_MOP2_ADD_RM, 1u, 0u, mem, 1u, 1u, 3u, none, 0, 0 }, WF_ENC_ERR_OP },
        { "an 8-byte zero extension", { WF_MOP2_ZEXT_RR, 8u, 8u, 0u, 1u, 2u, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "a 1-byte integer to double", { WF_MOP2_SITOFP_RR, 8u, 1u, 0u, x, 2u, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "a conversion from x87's width", { WF_MOP2_FPTRUNC, 8u, 0u, 0u, x, x, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "a conversion to x87's width", { WF_MOP2_FPEXT_RR, 16u, 8u, 0u, x, x, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "a 16-byte addsd", { WF_MOP2_FADD_RR, 16u, 0u, 0u, x, x, x, none, 0, 0 }, WF_ENC_ERR_OP },
        { "an empty raw op", { WF_MACH_RAW, 0u, 0u, 0u, none, none, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "a raw op of 9 bytes", { WF_MACH_RAW, 9u, 0u, 0u, none, none, none, none, 0, 0 }, WF_ENC_ERR_OP },
        { "a branch to no label", { WF_MOP2_JMP, 0u, 0u, 0u, none, none, none, none, -1, 0 }, WF_ENC_ERR_LABEL },
        { "a branch past the labels", { WF_MOP2_JCC, 0u, 4u, 0u, none, none, none, none, 2, 0 }, WF_ENC_ERR_LABEL },
    };
    const uint32_t count = (uint32_t)(sizeof(cases) / sizeof(cases[0]));
    const uint32_t labels[2] = { 0u, 130u };
    uint32_t label_off[2];
    uint8_t out[2048];
    WfOptEncReloc relocs[64];
    WfOptPhysMop ops[130];
    const WfOptPhysMop good = { WF_MOP2_ADD_RR, 8u, 0u, 0u, 1u, 1u, 2u, none, 0, 0 };
    static const uint32_t places[] = { 0u, 1u, 15u, 16u, 63u, 64u, 127u, 129u };
    bool ok = true;
    for (uint32_t c = 0u; c < count && ok; c += 1u)
    {
        for (uint32_t p = 0u; p < sizeof(places) / sizeof(places[0]) && ok; p += 1u)
        {
            for (uint32_t i = 0u; i < 130u; i += 1u)
            {
                ops[i] = good;
            }
            ops[places[p]] = cases[c].m;
            const WfOptEncJob job = {
                .ops = ops,
                .op_count = 130u,
                .label_count = 2u,
                .label_op = labels,
                .label_off = label_off,
                .out = out,
                .out_cap = sizeof(out),
                .relocs = relocs,
                .reloc_cap = 64u,
                .isa = BUSTER_WF_ENC_ISA_ALL,
            };
            const WfOptEncResult r = wf_opt_enc_job(&job, work);
            ok = r.status == cases[c].status && r.fail_op == places[p];
            if (!ok)
            {
                fprintf(stderr, "refusal: %s at op %u: status %u at op %u\n", cases[c].what, places[p], r.status, r.fail_op);
            }
        }
    }
    if (ok && !quiet)
    {
        printf("  refusals   %u kinds of op, each at %zu places\n", count, sizeof(places) / sizeof(places[0]));
    }
    return ok;
}

// Jobs of 0 to 140 ops whose input ends at an unmapped page and whose output has exactly the slack it asks for. With VECTORS,
// every other op is a vector instruction.
static bool enc_test_pages(WfOptEncWork* work, bool vectors, bool quiet)
{
    const size_t page = 4096u;
    uint8_t* const in = (uint8_t*)mmap(NULL, 3u * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint8_t* const out = (uint8_t*)mmap(NULL, 3u * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool ok = in != MAP_FAILED && out != MAP_FAILED && mprotect(in + 2u * page, page, PROT_NONE) == 0 && mprotect(out + 2u * page, page, PROT_NONE) == 0;
    EncStream s;
    memset(&s, 0, sizeof(s));
    EncRandom r = {
        .state = UINT64_C(140),
    };
    for (uint32_t i = 0u; i < 140u; i += 1u)
    {
        enc_push(&s, vectors && i % 2u == 0u ? enc_vec_make(&r, enc_random(&r, WF_VI_COUNT), 0u)
                                             : enc_make(&r, &enc_rules[enc_random(&r, BUSTER_WF_ENC_RULE_COUNT)]));
    }
    WfOptEncReloc relocs[70];
    WfOptEncReloc wide_relocs[70];
    uint8_t wide[140u * 16u + BUSTER_WF_ENC_OUT_SLACK];
    for (uint32_t n = 0u; n <= 140u && ok; n += 1u)
    {
        WfOptPhysMop* const ops = (WfOptPhysMop*)(void*)(in + 2u * page - (size_t)n * sizeof(WfOptPhysMop));
        memcpy(ops, s.ops, (size_t)n * sizeof(WfOptPhysMop));
        WfOptEncJob job = {
            .ops = s.ops,
            .op_count = n,
            .out = wide,
            .out_cap = sizeof(wide),
            .relocs = wide_relocs,
            .reloc_cap = 140u,
            .isa = BUSTER_WF_ENC_ISA_ALL,
        };
        const WfOptEncResult want = wf_opt_enc_job(&job, work);
        const uint32_t need = want.bytes + BUSTER_WF_ENC_OUT_SLACK;
        job.ops = ops;
        job.out = out + 2u * page - need;
        job.out_cap = need;
        job.relocs = relocs;
        job.reloc_cap = want.reloc_count;
        const WfOptEncResult got = wf_opt_enc_job(&job, work);
        ok = want.status == WF_ENC_OK && got.status == WF_ENC_OK && got.bytes == want.bytes && got.reloc_count == want.reloc_count &&
             memcmp(job.out, wide, want.bytes) == 0 && memcmp(relocs, wide_relocs, (size_t)want.reloc_count * sizeof(relocs[0])) == 0;
        job.out_cap = need - 1u;
        const WfOptEncResult small = wf_opt_enc_job(&job, work);
        ok = ok && small.status == WF_ENC_ERR_OUT_CAP && small.bytes == want.bytes;
        if (ok && want.reloc_count != 0u)
        {
            job.out_cap = need;
            job.reloc_cap = want.reloc_count - 1u;
            const WfOptEncResult few = wf_opt_enc_job(&job, work);
            ok = few.status == WF_ENC_ERR_RELOC_CAP && few.reloc_count == want.reloc_count;
        }
        if (!ok)
        {
            fprintf(stderr, "pages: %u ops: status %u, %u, %u; %u bytes, %u at the page's end\n", n, want.status, got.status, small.status, want.bytes, got.bytes);
        }
    }
    if (ok && !quiet)
    {
        printf("  pages      0 to 140 ops%s at a page's end, output with exactly its slack\n", vectors ? ", half of them vector instructions," : "");
    }
    enc_free(&s);
    (void)munmap(in, 3u * page);
    (void)munmap(out, 3u * page);
    return ok;
}

// ---------------------------------------------------------------------------
// B2's stream for a dump of the binary IR
// ---------------------------------------------------------------------------

#define BUSTER_WF_ENC_TEST_CHUNK 2048u

// The op a constant's producer picks: 32 bits when they zero-extend to it.
static WfOptPhysMop* enc_constant(WfOptPhysMop* m)
{
    const bool wide = m->width == 8u;
    if ((m->op == WF_MOP2_MOV_RI64 && (!wide || m->imm32 == 0)) || (m->op == WF_MOP2_MOV_RI32 && wide && m->disp >= 0))
    {
        m->op = WF_MOP2_MOV_RI32;
        m->width = 4u;
        m->imm32 = 0;
    }
    return m;
}

// Whether an op of B2's stream is one instruction as it stands. What isn't is left out here: the expansion of the
// pseudo-ops is a stage of its own.
static bool enc_takes(const WfOptPhysMop* m, WfOptEncWork* work)
{
    uint8_t out[16u + BUSTER_WF_ENC_OUT_SLACK];
    WfOptEncReloc rel;
    const WfOptEncJob job = {
        .ops = m,
        .op_count = 1u,
        .out = out,
        .out_cap = sizeof(out),
        .relocs = &rel,
        .reloc_cap = 1u,
        .isa = BUSTER_WF_ENC_ISA_ALL,
    };
    return wf_opt_enc_job(&job, work).status == WF_ENC_OK;
}

static bool enc_load_b2(const char* path, EncStream* s, WfOptEncWork* work, uint32_t* out_dropped)
{
    bool ok = false;
    WfOptModule mod;
    WfOptSoAModule smod;
    WfOptB2Work b2;
    memset(&mod, 0, sizeof(mod));
    memset(&smod, 0, sizeof(smod));
    memset(&b2, 0, sizeof(b2));
    *out_dropped = 0u;
    size_t len = 0u;
    uint8_t* bin = NULL;
    char why[160] = "";
    FILE* const f = fopen(path, "rb");
    if (f != NULL)
    {
        fseek(f, 0, SEEK_END);
        len = (size_t)ftell(f);
        rewind(f);
        bin = (uint8_t*)malloc(len + 1u);
        ok = bin != NULL && fread(bin, 1u, len, f) == len;
        fclose(f);
    }
    ok = ok && wf_opt_mod_init_ex(&mod, 512u * 1024u * 1024u, 65536u, 16384u, 131072u, 4u * 1024u * 1024u, 32u * 1024u * 1024u, 131072u) &&
         wf_opt_load_bin(bin, len, &mod, why, sizeof(why)) && wf_b2_soa_build_from_mod(&mod, &smod, 512u * 1024u * 1024u) &&
         wf_b2_work_init(&b2, 512u * 1024u * 1024u);
    for (uint32_t fi = 0u; fi < mod.func_count && ok; fi += 1u)
    {
        const WfOptFunc* const fn = &mod.funcs[fi];
        WfOptB2FuncOut out;
        memset(&out, 0, sizeof(out));
        ok = wf_b2_soa_run_func(&b2, &smod.funcs[fi], fi, WF_B2_K_ALL, false, &out);
        if (ok)
        {
            // Blocks in reverse postorder with a label each; a JCC's other successor becomes a JMP after it. Functions
            // share a chunk until it holds BUSTER_WF_ENC_TEST_CHUNK ops.
            if (fi == 0u || s->op_count - s->chunks[s->chunk_count].op_first >= BUSTER_WF_ENC_TEST_CHUNK)
            {
                if (fi != 0u)
                {
                    enc_end(s);
                }
                enc_begin(s);
            }
            const uint32_t label0 = s->label_count - s->chunks[s->chunk_count].label_first;
            for (uint32_t b = 0u; b < fn->block_count; b += 1u)
            {
                enc_label(s, 0u);
            }
            const EncChunk* const ef = &s->chunks[s->chunk_count];
            for (uint32_t ri = 0u; ri < out.rpo_count; ri += 1u)
            {
                const uint32_t b = out.rpo_order[ri];
                s->labels[ef->label_first + label0 + b] = s->op_count - ef->op_first;
                for (uint32_t i = 0u; i < out.bb_pmop_cnt[b]; i += 1u)
                {
                    WfOptPhysMop m = out.pmops[out.bb_pmop_off[b] + i];
                    if (m.op == WF_MOP2_JMP || m.op == WF_MOP2_JCC)
                    {
                        const uint32_t other = (uint32_t)m.imm32;
                        const uint32_t next = ri + 1u < out.rpo_count ? out.rpo_order[ri + 1u] : UINT32_MAX;
                        m.imm32 = 0;
                        const bool jcc = m.op == WF_MOP2_JCC;
                        const bool falls = !jcc && (uint32_t)m.disp == next;
                        m.disp += (int32_t)label0;
                        if (!falls)
                        {
                            enc_push(s, m);
                        }
                        if (jcc && other != next)
                        {
                            m.op = WF_MOP2_JMP;
                            m.cc_scale = 0u;
                            m.disp = (int32_t)(label0 + other);
                            enc_push(s, m);
                        }
                    }
                    else if (enc_takes(enc_constant(&m), work))
                    {
                        enc_push(s, m);
                    }
                    else
                    {
                        *out_dropped += 1u;
                    }
                }
            }
        }
    }
    if (ok && mod.func_count != 0u)
    {
        enc_end(s);
    }
    wf_b2_work_destroy(&b2);
    wf_b2_soa_destroy(&smod);
    wf_opt_mod_destroy(&mod);
    free(bin);
    if (!ok)
    {
        fprintf(stderr, "wf_opt_enc_test: can't load and compile '%s'%s%s\n", path, why[0] != '\0' ? ": " : "", why);
    }
    return ok;
}

static uint64_t enc_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

static bool enc_bench(const EncStream* s, WfOptEncWork* work, uint32_t iters)
{
    EncOutput o;
    bool ok = enc_output_init(&o, s) && enc_encode_stream(s, work, &o, false);
    uint64_t best = UINT64_MAX;
    const uint64_t start = enc_now();
    for (uint32_t i = 0u; i < iters && ok; i += 1u)
    {
        const uint64_t t0 = enc_now();
        ok = enc_encode_stream(s, work, &o, true);
        const uint64_t t = enc_now() - t0;
        best = t < best ? t : best;
    }
    if (ok)
    {
        const double mean = (double)(enc_now() - start) / (double)iters;
        printf("[bench] %u jobs, %u ops, %u bytes, %u relocations, %u branches (%u long, at most %u rounds): mean %.1f us, best %.1f us, %.2f ns/op\n",
               s->chunk_count, s->op_count, o.text_used, o.reloc_count, o.branches, o.long_branches, o.max_rounds, mean / 1e3,
               (double)best / 1e3, mean / (double)s->op_count);
    }
    enc_output_free(&o);
    return ok;
}

// ---------------------------------------------------------------------------

static bool enc_work(WfOptIrArena* arena, WfOptEncWork* work, uint32_t cap)
{
    memset(arena, 0, sizeof(*arena));
    return wf_opt_ir_arena_init(arena, (size_t)cap * 72u + (size_t)(1u << 20)) && wf_opt_enc_work_init(work, arena, cap);
}

// The length check's own cases: each instruction is at 0x1000 in our object, with its size there and LLVM's.
static bool enc_test_lengths(void)
{
    static const struct
    {
        const char* mnemonic;
        const char* operands;
        uint8_t ours;
        uint8_t llvm;
        bool ok;
    } cases[] = {
        { "addq", "%rax, %rcx", 3u, 3u, true },
        { "addq", "$0x1, %rcx", 7u, 4u, false },
        { "shlq", "%rcx", 4u, 3u, true },
        { "shlq", "%rcx", 5u, 3u, false },
        { "jmp", "0x1085 <j0+0x85>", 5u, 2u, true },
        { "jmp", "0x1084 <j0+0x84>", 5u, 2u, false },
        { "jne", "0x1086 <j0+0x86>", 6u, 2u, true },
        { "jne", "0x1085 <j0+0x85>", 6u, 2u, false },
        { "jmp", "0xf81 <j0+0x1>", 5u, 2u, true },
        { "jmp", "0xf82 <j0+0x2>", 5u, 2u, false },
        { "jmp", "0x2000 <j0+0x1000>", 6u, 5u, false },
        { "jmpq", "*%rax", 3u, 2u, false },
        { "jmpq", "*%rax", 5u, 2u, false },
        { "jmpq", "*(%rax,%rcx,8)", 7u, 3u, false },
        { "jmpq", "*0x2000(%rip)", 6u, 2u, false },
    };
    bool ok = true;
    for (uint32_t i = 0u; i < sizeof(cases) / sizeof(cases[0]) && ok; i += 1u)
    {
        const WfObjInsn a = { .addr = 0x1000u, .mnemonic = cases[i].mnemonic, .operands = cases[i].operands, .size = cases[i].ours };
        const WfObjInsn b = { .addr = 0x1000u, .mnemonic = cases[i].mnemonic, .operands = cases[i].operands, .size = cases[i].llvm };
        ok = enc_insn_no_longer(&a, &b) == cases[i].ok;
        if (!ok)
        {
            fprintf(stderr, "the length check %s '%s %s' in %u bytes for LLVM's %u\n", cases[i].ok ? "refuses" : "takes",
                    cases[i].mnemonic, cases[i].operands, cases[i].ours, cases[i].llvm);
        }
    }
    return ok;
}

// Target ISA gating across x86-64, x86-64-v2, x86-64-v3, x86-64-v4, and znver5 for BMI1/BMI2/LZCNT/POPCNT/PCLMUL/EVEX ops.
static bool enc_test_scalar_isa(WfOptEncWork* work, bool quiet)
{
    const uint8_t x = BUSTER_WF_B2_XMM_BASE;
    const uint8_t none = BUSTER_WF_ENC_TEST_NONE;
    static const uint64_t arch_masks[5] = {
        BUSTER_WF_ISA_MASK_X86_64,
        BUSTER_WF_ISA_MASK_V2,
        BUSTER_WF_ISA_MASK_V3,
        BUSTER_WF_ISA_MASK_V4,
        BUSTER_WF_ISA_MASK_ZNVER5,
    };
    const struct
    {
        const char* name;
        WfOptPhysMop m;
        uint64_t req;
        uint8_t min_arch; // index in arch_masks
    } cases[] = {
        { "popcnt", { WF_MACH_POPCNT, 8u, 0u, 0u, 1u, 2u, none, none, 0, 0 }, BUSTER_WF_ISA_POPCNT, 1u },
        { "tzcnt", { WF_MACH_TZCNT, 8u, 0u, 0u, 1u, 2u, none, none, 0, 0 }, BUSTER_WF_ISA_BMI, 2u },
        { "lzcnt", { WF_MACH_LZCNT, 8u, 0u, 0u, 1u, 2u, none, none, 0, 0 }, BUSTER_WF_ISA_LZCNT, 2u },
        { "andn", { WF_MOP2_ANDN, 8u, 0u, 0u, 1u, 2u, 3u, none, 0, 0 }, BUSTER_WF_ISA_BMI, 2u },
        { "blsr", { WF_MOP2_BLSR, 8u, 0u, 0u, 1u, 2u, none, none, 0, 0 }, BUSTER_WF_ISA_BMI, 2u },
        { "blsi", { WF_MOP2_BLSI, 8u, 0u, 0u, 1u, 2u, none, none, 0, 0 }, BUSTER_WF_ISA_BMI, 2u },
        { "shlx", { WF_MOP2_SHLX, 8u, 0u, 0u, 1u, 2u, 3u, none, 0, 0 }, BUSTER_WF_ISA_BMI2, 2u },
        { "shrx", { WF_MOP2_SHRX, 8u, 0u, 0u, 1u, 2u, 3u, none, 0, 0 }, BUSTER_WF_ISA_BMI2, 2u },
        { "sarx", { WF_MOP2_SARX, 8u, 0u, 0u, 1u, 2u, 3u, none, 0, 0 }, BUSTER_WF_ISA_BMI2, 2u },
        { "pclmulqdq", { WF_MACH_PCLMULQDQ, 16u, 0u, BUSTER_WF_PMOP_F_HAS_IMM, x, x, (uint8_t)(x + 1u), none, 0x11, 0 }, BUSTER_WF_ISA_PCLMUL, 4u },
        { "vpcmpeqb", { wf_vi_op(WF_VI_EQ_B), 64u, wf_vi_cs(WF_VI_EQ_B), 0u, 33u, x, (uint8_t)(x + 1u), none, 0, 0 }, BUSTER_WF_ISA_AVX512BW, 3u },
        { "vpcmpeqd", { wf_vi_op(WF_VI_EQ_D), 64u, wf_vi_cs(WF_VI_EQ_D), 0u, 33u, x, (uint8_t)(x + 1u), none, 0, 0 }, BUSTER_WF_ISA_AVX512F, 3u },
        { "vpcmpeqq", { wf_vi_op(WF_VI_EQ_Q), 64u, wf_vi_cs(WF_VI_EQ_Q), 0u, 33u, x, (uint8_t)(x + 1u), none, 0, 0 }, BUSTER_WF_ISA_AVX512F, 3u },
        { "vpclmulqdq512", { wf_vi_op(WF_VI_CLMUL_Q), 64u, wf_vi_cs(WF_VI_CLMUL_Q), 0u, x, (uint8_t)(x + 1u), (uint8_t)(x + 2u), none, 0x10, 0 }, BUSTER_WF_ISA_VPCLMULQDQ, 4u },
    };
    const uint32_t count = (uint32_t)(sizeof(cases) / sizeof(cases[0]));
    uint8_t out[16u + BUSTER_WF_ENC_OUT_SLACK];
    WfOptEncReloc rel;
    bool ok = true;
    for (uint32_t c = 0u; c < count && ok; c += 1u)
    {
        for (uint32_t a = 0u; a < 5u && ok; a += 1u)
        {
            const WfOptEncJob job = {
                .ops = &cases[c].m,
                .op_count = 1u,
                .out = out,
                .out_cap = sizeof(out),
                .relocs = &rel,
                .reloc_cap = 1u,
                .isa = arch_masks[a],
            };
            const WfOptEncResult r = wf_opt_enc_job(&job, work);
            const bool want_ok = a >= cases[c].min_arch;
            ok = want_ok ? r.status == WF_ENC_OK : (r.status == WF_ENC_ERR_OP && r.fail_op == 0u);
            if (!ok)
            {
                fprintf(stderr, "isa: %s on arch %u: got status %u (want %s)\n", cases[c].name, a, r.status, want_ok ? "OK" : "ERR_OP");
            }
        }
        if (ok)
        {
            const WfOptEncJob drop = {
                .ops = &cases[c].m,
                .op_count = 1u,
                .out = out,
                .out_cap = sizeof(out),
                .relocs = &rel,
                .reloc_cap = 1u,
                .isa = BUSTER_WF_ENC_ISA_ALL & ~cases[c].req,
            };
            const WfOptEncResult r = wf_opt_enc_job(&drop, work);
            ok = r.status == WF_ENC_ERR_OP && r.fail_op == 0u;
            if (!ok)
            {
                fprintf(stderr, "isa: %s accepted without required feature bit\n", cases[c].name);
            }
        }
    }
    if (ok && !quiet)
    {
        printf("  isa-gates  %u scalar/vector ops across x86-64..znver5 and exact single-bit drops\n", count);
    }
    return ok;
}

// Canonical Zen 5 loop/dispatch alignment (#3909, #6228): 1..63B canonical NOPs, unconditional & conditional
// anti-64B-line-split padding, coupled branch relaxation, relocation end_offset, and LLVM MC semantic parity.
static bool enc_test_alignment(const EncTools* tools, WfOptEncWork* work, bool quiet)
{
    const uint8_t none = BUSTER_WF_ENC_TEST_NONE;
    const WfOptPhysMop ret_op = { WF_MOP2_RET, 8u, 0u, 0u, none, none, none, none, 0, 0 };
    const WfOptPhysMop add_op = { WF_MOP2_ADD_RR, 8u, 0u, 0u, 1u, 1u, 2u, none, 0, 0 }; // 3 B: 48 03 CA
    uint8_t out[4096];
    WfOptEncReloc relocs[64];
    uint32_t label_off[16];
    bool ok = true;

    // 1. Canonical Zen 5 NOP lengths 1..63 bytes (max 9B chunking) and unconditional 32B/64B alignment + max_pad.
    for (uint32_t pad = 1u; pad <= 63u && ok; pad += 1u)
    {
        const WfOptEncAlign al = { .op_idx = 0u, .align_log2 = 6u, .max_pad = 63u };
        const uint32_t lbl = 0u;
        const WfOptEncJob job = {
            .ops = &ret_op,
            .op_count = 1u,
            .label_count = 1u,
            .label_op = &lbl,
            .label_off = label_off,
            .out = out,
            .out_cap = sizeof(out),
            .text_base = 64u - pad,
            .relocs = relocs,
            .reloc_cap = 64u,
            .isa = BUSTER_WF_ENC_ISA_ALL,
            .aligns = &al,
            .align_count = 1u,
        };
        const WfOptEncResult r = wf_opt_enc_job(&job, work);
        ok = r.status == WF_ENC_OK && r.align_pad_bytes == pad && r.bytes == pad + 1u && label_off[0] == pad && out[pad] == 0xC3u;
        uint32_t pos = 0u;
        while (ok && pos < pad)
        {
            const uint32_t chunk = pad - pos > 9u ? 9u : pad - pos;
            ok = memcmp(out + pos, wf_enc_nop_bytes[chunk - 1u], chunk) == 0;
            pos += chunk;
        }
        if (!ok)
        {
            fprintf(stderr, "align: canonical NOP mismatch for pad=%u\n", pad);
        }
    }

    // 2. Unconditional 32B alignment with max_pad=15 suppression.
    for (uint32_t base = 0u; base < 32u && ok; base += 1u)
    {
        const WfOptEncAlign al = { .op_idx = 0u, .align_log2 = 5u, .max_pad = 15u };
        const uint32_t lbl = 0u;
        const WfOptEncJob job = {
            .ops = &ret_op,
            .op_count = 1u,
            .label_count = 1u,
            .label_op = &lbl,
            .label_off = label_off,
            .out = out,
            .out_cap = sizeof(out),
            .text_base = base,
            .relocs = relocs,
            .reloc_cap = 64u,
            .isa = BUSTER_WF_ENC_ISA_ALL,
            .aligns = &al,
            .align_count = 1u,
        };
        const uint32_t need = (32u - base) & 31u;
        const uint32_t want = need <= 15u ? need : 0u;
        const WfOptEncResult r = wf_opt_enc_job(&job, work);
        ok = r.status == WF_ENC_OK && r.align_pad_bytes == want && label_off[0] == want;
        if (!ok)
        {
            fprintf(stderr, "align: max_pad=15 at base=%u gave %u (want %u)\n", base, r.align_pad_bytes, want);
        }
    }

    // 3. Conditional anti-64B-line-split (span_op > op_idx): 7 * 3B = 21B loop body vs 22 * 3B = 66B (> 64B) body.
    if (ok)
    {
        WfOptPhysMop loop_ops[22];
        for (uint32_t i = 0u; i < 22u; i += 1u)
        {
            loop_ops[i] = add_op;
        }
        static const struct
        {
            uint32_t count;
            uint32_t base;
            uint8_t max_pad;
            uint32_t want_pad;
        } spans[] = {
            { 7u, 0u, 47u, 0u },   // 0 + 21 <= 64: fits
            { 7u, 43u, 47u, 0u },  // 43 + 21 == 64: fits exactly
            { 7u, 44u, 47u, 20u }, // 44 + 21 == 65 > 64: aligns to 64 (+20B)
            { 7u, 17u, 47u, 0u },  // 17 + 21 <= 64: fits
            { 20u, 10u, 47u, 0u }, // 10 + 60 == 70 > 64, need=54 > max_pad=47 -> 0
            { 22u, 44u, 63u, 0u }, // 66B > 64B: never fits in one line -> 0
        };
        for (uint32_t i = 0u; i < sizeof(spans) / sizeof(spans[0]) && ok; i += 1u)
        {
            const WfOptEncAlign al = {
                .op_idx = 0u,
                .span_op = spans[i].count,
                .align_log2 = 6u,
                .max_pad = spans[i].max_pad,
            };
            const WfOptEncJob job = {
                .ops = loop_ops,
                .op_count = spans[i].count,
                .out = out,
                .out_cap = sizeof(out),
                .text_base = spans[i].base,
                .relocs = relocs,
                .reloc_cap = 64u,
                .isa = BUSTER_WF_ENC_ISA_ALL,
                .aligns = &al,
                .align_count = 1u,
            };
            const WfOptEncResult r = wf_opt_enc_job(&job, work);
            ok = r.status == WF_ENC_OK && r.align_pad_bytes == spans[i].want_pad;
            if (!ok)
            {
                fprintf(stderr, "align: span case %u gave pad=%u (want %u)\n", i, r.align_pad_bytes, spans[i].want_pad);
            }
        }
    }

    // 4. Coupled rel8->rel32 relaxation + alignment + CALL_REL immediately before aligned op + LEA_LABEL + LLVM MC check.
    if (ok)
    {
        EncStream s;
        memset(&s, 0, sizeof(s));
        enc_begin(&s);
        // op 0: jcc to L1 (initially ~122 B away; 32B align at L1 pushes it past 127 B -> rel32 -> 2+ rounds)
        const WfOptPhysMop jcc1 = { WF_MOP2_JCC, 0u, 4u, 0u, none, none, none, none, 1, 0 };
        const WfOptPhysMop jcc2 = { WF_MOP2_JCC, 0u, 5u, 0u, none, none, none, none, 2, 0 };
        const WfOptPhysMop call0 = { WF_MOP2_CALL_REL, 0u, 0u, 0u, 0u, none, none, none, 0, 0 };
        const WfOptPhysMop lea1 = { WF_MACH_LEA_LABEL, 8u, 0u, BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP, 0u, none, none, none, 1, 0 };
        const WfOptPhysMop jmp0 = { WF_MOP2_JMP, 0u, 0u, 0u, none, none, none, none, 0, 0 };
        enc_push(&s, jcc1);
        enc_push(&s, jcc2);
        enc_push(&s, lea1);
        for (uint32_t i = 0u; i < 36u; i += 1u)
        {
            enc_push(&s, add_op); // 36 * 3B = 108 B
        }
        const uint32_t call_op_idx = s.op_count;
        enc_push(&s, call0); // 5 B immediately before aligned op L1
        const uint32_t l1_op = s.op_count;
        for (uint32_t i = 0u; i < 6u; i += 1u)
        {
            enc_push(&s, add_op); // 18 B loop body
        }
        const WfOptPhysMop jcc_back = { WF_MOP2_JCC, 0u, 5u, 0u, none, none, none, none, 1, 0 };
        enc_push(&s, jcc_back); // back-edge to aligned L1
        const uint32_t l2_op = s.op_count;
        enc_push(&s, jmp0); // backward jump to L0 across aligned L1 (also crosses rel8 limit)
        enc_push(&s, ret_op);
        enc_label(&s, 0u);
        enc_label(&s, l1_op);
        enc_label(&s, l2_op);
        enc_end(&s);

        const WfOptEncAlign aligns[2] = {
            { .op_idx = l1_op, .span_op = 0u, .align_log2 = 5u, .max_pad = 31u },
            { .op_idx = l2_op, .span_op = 0u, .align_log2 = 6u, .max_pad = 63u },
        };
        EncOutput o;
        ok = enc_output_init(&o, &s);
        if (ok)
        {
            const WfOptEncJob job = {
                .ops = s.ops,
                .op_count = s.op_count,
                .label_count = s.label_count,
                .label_op = s.labels,
                .label_off = o.label_off,
                .out = o.text,
                .out_cap = o.text_cap,
                .text_base = 0u,
                .relocs = o.relocs,
                .reloc_cap = o.reloc_cap,
                .isa = BUSTER_WF_ENC_ISA_ALL,
                .aligns = aligns,
                .align_count = 2u,
            };
            const WfOptEncResult r = wf_opt_enc_job(&job, work);
            o.chunk_off[0] = 0u;
            o.chunk_off[1] = r.bytes;
            o.text_used = r.bytes;
            o.reloc_count = r.reloc_count;
            const uint32_t rel_off = r.reloc_count == 1u ? o.relocs[0].offset : UINT32_MAX;
            const bool aligned_ok = (o.label_off[1] & 31u) == 0u && (o.label_off[2] & 63u) == 0u;
            // CALL_REL immediately before aligned L1 must place its 4-byte disp before the NOP padding (opcode 0xE8 at rel_off - 1).
            const bool rel_ok = r.reloc_count == 1u && rel_off > 0u && rel_off + 4u <= o.label_off[1] && o.text[rel_off - 1u] == 0xE8u;
            ok = r.status == WF_ENC_OK && aligned_ok && rel_ok && r.align_pad_bytes > 0u && r.long_branches >= 2u;
            if (!ok)
            {
                fprintf(stderr, "align: coupled relax failed: status=%u l1=%u l2=%u rel=%u call_idx=%u pad=%u long=%u\n",
                        r.status, o.label_off[1], o.label_off[2], rel_off, call_op_idx, r.align_pad_bytes, r.long_branches);
            }
            if (ok)
            {
                char asm_path[128];
                char ours_path[128];
                char llvm_path[128];
                snprintf(asm_path, sizeof(asm_path), "%s/align.s", tools->dir);
                snprintf(ours_path, sizeof(ours_path), "%s/align.ours.o", tools->dir);
                snprintf(llvm_path, sizeof(llvm_path), "%s/align.llvm.o", tools->dir);
                char* argv[] = { (char*)tools->clang, "-c", "-x", "assembler", asm_path, "-o", llvm_path, NULL };
                char* const said = enc_write_object(ours_path, &s, &o) && enc_write_asm(asm_path, &s, false) ? wf_obj_run(argv, NULL, 0u) : NULL;
                WfObj ours;
                WfObj llvm;
                char why[1024] = "clang did not assemble align.s";
                memset(&ours, 0, sizeof(ours));
                memset(&llvm, 0, sizeof(llvm));
                ok = said != NULL && wf_obj_load(&ours, ours_path, tools->objdump, tools->readobj) &&
                     wf_obj_load(&llvm, llvm_path, tools->objdump, tools->readobj) && wf_obj_same(&ours, &llvm, why, sizeof(why));
                if (!ok)
                {
                    fprintf(stderr, "align: LLVM MC parity failed: %s\n", why);
                }
                free(said);
                wf_obj_free(&ours);
                wf_obj_free(&llvm);
                (void)unlink(asm_path);
                (void)unlink(ours_path);
                (void)unlink(llvm_path);
            }
            enc_output_free(&o);
        }
        enc_free(&s);
    }

    // 5. Invalid alignment directives must be refused cleanly.
    if (ok)
    {
        const WfOptPhysMop two[2] = { add_op, ret_op };
        const WfOptEncAlign bad_unsorted[2] = {
            { .op_idx = 1u, .span_op = 0u, .align_log2 = 5u, .max_pad = 31u },
            { .op_idx = 1u, .span_op = 0u, .align_log2 = 5u, .max_pad = 31u },
        };
        const WfOptEncAlign bad_log0 = { .op_idx = 0u, .span_op = 0u, .align_log2 = 0u, .max_pad = 31u };
        const WfOptEncAlign bad_log8 = { .op_idx = 0u, .span_op = 0u, .align_log2 = 8u, .max_pad = 31u };
        const WfOptEncAlign bad_op = { .op_idx = 3u, .span_op = 0u, .align_log2 = 5u, .max_pad = 31u };
        const WfOptEncAlign bad_span_le = { .op_idx = 1u, .span_op = 1u, .align_log2 = 6u, .max_pad = 47u };
        const WfOptEncAlign bad_span_hi = { .op_idx = 0u, .span_op = 3u, .align_log2 = 6u, .max_pad = 47u };
        const struct
        {
            const WfOptEncAlign* aligns;
            uint32_t count;
        } bads[] = {
            { NULL, 1u },
            { bad_unsorted, 2u },
            { &bad_log0, 1u },
            { &bad_log8, 1u },
            { &bad_op, 1u },
            { &bad_span_le, 1u },
            { &bad_span_hi, 1u },
        };
        for (uint32_t i = 0u; i < sizeof(bads) / sizeof(bads[0]) && ok; i += 1u)
        {
            const WfOptEncJob job = {
                .ops = two,
                .op_count = 2u,
                .out = out,
                .out_cap = sizeof(out),
                .relocs = relocs,
                .reloc_cap = 64u,
                .isa = BUSTER_WF_ENC_ISA_ALL,
                .aligns = bads[i].aligns,
                .align_count = bads[i].count,
            };
            const WfOptEncResult r = wf_opt_enc_job(&job, work);
            ok = r.status == WF_ENC_ERR_OP;
            if (!ok)
            {
                fprintf(stderr, "align: invalid case %u not refused (status=%u)\n", i, r.status);
            }
        }
    }

    if (ok && !quiet)
    {
        printf("  alignment  1..63B canonical Zen 5 NOPs, 32B/64B conditional spans, coupled relax + LLVM MC parity, 7 refusals\n");
    }
    return ok;
}

// Indirect calls into freshly mmap'd JIT code pages bypass Clang UBSan's -fsanitize=function preamble check at [fn - 8].
static __attribute__((no_sanitize("function"))) uint64_t enc_call_u64_u64(const void* code, uint64_t x)
{
    typedef uint64_t (*Fn)(uint64_t);
    const Fn fn = (Fn)(uintptr_t)code;
    return fn(x);
}

static __attribute__((no_sanitize("function"))) void enc_call_void_p2(const void* code, uint8_t* dst, const uint8_t* src)
{
    typedef void (*Fn)(uint8_t*, const uint8_t*);
    const Fn fn = (Fn)(uintptr_t)code;
    fn(dst, src);
}

// Nested-loop / alignment controls (#5525): verifies final padded spans under nested directives (both dropping
// wasted outer padding when inner padding overflows 64B and aligning both inside one 64B line with live execution
// + LLVM MC parity), plus branch growth shrinking a later alignment pad.
static bool enc_test_alignment_nested(const EncTools* tools, WfOptEncWork* work, bool quiet)
{
    const uint8_t none = BUSTER_WF_ENC_TEST_NONE;
    const WfOptPhysMop add_op = { WF_MOP2_ADD_RR, 8u, 0u, 0u, 1u, 1u, 2u, none, 0, 0 }; // 3 B
    const WfOptPhysMop ret_op = { WF_MOP2_RET, 8u, 0u, 0u, none, none, none, none, 0, 0 };
    uint8_t out[4096];
    WfOptEncReloc relocs[64];
    uint32_t label_off[16];
    bool ok = true;

    // Control A: nested unconditional 32B align inside a conditional 64B span pushes the aligned outer span to
    // 39 + 29 = 68B (> 64B), so K-Enc must drop the outer directive's wasted padding while keeping inner 32B aligned.
    {
        WfOptPhysMop ops[13];
        for (uint32_t i = 0u; i < 13u; i += 1u)
        {
            ops[i] = add_op;
        }
        const uint32_t lbls[3] = { 0u, 1u, 13u };
        const WfOptEncAlign aligns[2] = {
            { .op_idx = 0u, .span_op = 13u, .align_log2 = 6u, .max_pad = 47u },
            { .op_idx = 1u, .span_op = 0u, .align_log2 = 5u, .max_pad = 31u },
        };
        const WfOptEncJob job = {
            .ops = ops,
            .op_count = 13u,
            .label_count = 3u,
            .label_op = lbls,
            .label_off = label_off,
            .out = out,
            .out_cap = sizeof(out),
            .text_base = 24u,
            .relocs = relocs,
            .reloc_cap = 64u,
            .isa = BUSTER_WF_ENC_ISA_ALL,
            .aligns = aligns,
            .align_count = 2u,
        };
        const WfOptEncResult r = wf_opt_enc_job(&job, work);
        ok = r.status == WF_ENC_OK && r.align_pad_bytes == 5u && label_off[0] == 0u && ((24u + label_off[1]) & 31u) == 0u &&
             label_off[1] == 8u && label_off[2] == 44u;
        if (!ok)
        {
            fprintf(stderr, "align-nested A: status=%u pad=%u l0=%u l1=%u l2=%u\n", r.status, r.align_pad_bytes, label_off[0],
                    label_off[1], label_off[2]);
        }
    }

    // Control B: executable nested loop where inner 32B pad pushes an initially uncrossing 20B outer loop across
    // 64B (42 + 20 = 62 <= 64 unpadded, 42 + 20 + 17 = 79 > 64), and aligning outer to 64B fits both inside one
    // 64B line ([64, 111)). Checks exact final offsets, live silicon result parity, and LLVM MC parity.
    if (ok)
    {
        EncStream s;
        memset(&s, 0, sizeof(s));
        enc_begin(&s);
        const WfOptPhysMop xor_eax = { WF_MACH_XOR_ZERO, 4u, 0u, 0u, BUSTER_WF_B2_GPR_RAX, none, none, none, 0, 0 }; // 2 B
        const WfOptPhysMop nop_add = { WF_MOP2_ADD_RR, 8u, 0u, 0u, BUSTER_WF_B2_GPR_R8, BUSTER_WF_B2_GPR_R8, BUSTER_WF_B2_GPR_R9, none, 0, 0 }; // 3 B
        const WfOptPhysMop pad_rax = { WF_MOP2_ADD_RR, 8u, 0u, 0u, BUSTER_WF_B2_GPR_RAX, BUSTER_WF_B2_GPR_RAX, BUSTER_WF_B2_GPR_RAX, none, 0, 0 }; // 3 B
        const WfOptPhysMop mov_rcx3 = { WF_MOP2_MOV_RI32, 4u, 0u, BUSTER_WF_PMOP_F_HAS_IMM, BUSTER_WF_B2_GPR_RCX, none, none, none, 3, 0 }; // 5 B
        const WfOptPhysMop add_rax_rdi = { WF_MOP2_ADD_RR, 8u, 0u, 0u, BUSTER_WF_B2_GPR_RAX, BUSTER_WF_B2_GPR_RAX, BUSTER_WF_B2_GPR_RDI, none, 0, 0 }; // 3 B
        const WfOptPhysMop sub_rcx1 = { WF_MOP2_SUB_RI, 8u, 0u, BUSTER_WF_PMOP_F_HAS_IMM, BUSTER_WF_B2_GPR_RCX, BUSTER_WF_B2_GPR_RCX, none, none, 1, 0 }; // 4 B
        const WfOptPhysMop jne_inner = { WF_MOP2_JCC, 0u, 5u, 0u, none, none, none, none, 1, 0 }; // 2 B -> L1
        const WfOptPhysMop sub_rdi1 = { WF_MOP2_SUB_RI, 8u, 0u, BUSTER_WF_PMOP_F_HAS_IMM, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RDI, none, none, 1, 0 }; // 4 B
        const WfOptPhysMop jne_outer = { WF_MOP2_JCC, 0u, 5u, 0u, none, none, none, none, 0, 0 }; // 2 B -> L0
        // Prefix total = 2 + 1 + 13 * 3 = 42 B before L0 (leaves 22 B to 64B line end).
        const WfOptPhysMop raw_nop = { WF_MACH_RAW, 1u, 0u, 0u, none, none, none, none, 0x90, 0 }; // 1 B
        enc_push(&s, xor_eax);
        enc_push(&s, raw_nop);
        for (uint32_t i = 0u; i < 13u; i += 1u)
        {
            enc_push(&s, i == 0u ? pad_rax : nop_add);
        }
        // Prefix total = 2 + 1 + 13 * 3 = 42 B.
        const uint32_t l_outer = s.op_count;
        enc_push(&s, mov_rcx3);
        const uint32_t l_inner = s.op_count;
        enc_push(&s, add_rax_rdi);
        enc_push(&s, sub_rcx1);
        enc_push(&s, jne_inner);
        enc_push(&s, sub_rdi1);
        enc_push(&s, jne_outer);
        const uint32_t l_end = s.op_count;
        enc_push(&s, ret_op);
        enc_label(&s, l_outer);
        enc_label(&s, l_inner);
        enc_label(&s, l_end);
        enc_end(&s);

        const WfOptEncAlign aligns[2] = {
            { .op_idx = l_outer, .span_op = l_end, .align_log2 = 6u, .max_pad = 47u },
            { .op_idx = l_inner, .span_op = 0u, .align_log2 = 5u, .max_pad = 31u },
        };
        EncOutput o;
        ok = enc_output_init(&o, &s);
        if (ok)
        {
            const WfOptEncJob job = {
                .ops = s.ops,
                .op_count = s.op_count,
                .label_count = s.label_count,
                .label_op = s.labels,
                .label_off = o.label_off,
                .out = o.text,
                .out_cap = o.text_cap,
                .text_base = 0u,
                .relocs = o.relocs,
                .reloc_cap = o.reloc_cap,
                .isa = BUSTER_WF_ENC_ISA_ALL,
                .aligns = aligns,
                .align_count = 2u,
            };
            const WfOptEncResult r = wf_opt_enc_job(&job, work);
            o.chunk_off[0] = 0u;
            o.chunk_off[1] = r.bytes;
            o.text_used = r.bytes;
            o.reloc_count = r.reloc_count;
            const uint32_t outer_s = o.label_off[0];
            const uint32_t inner_s = o.label_off[1];
            const uint32_t outer_e = o.label_off[2];
            const bool offsets_ok = r.status == WF_ENC_OK && outer_s == 64u && inner_s == 96u && (outer_s & 63u) == 0u &&
                                    (inner_s & 31u) == 0u && outer_e > outer_s && (outer_s >> 6) == ((outer_e - 1u) >> 6);
            ok = offsets_ok;
            if (!ok)
            {
                fprintf(stderr, "align-nested B: status=%u outer=[%u,%u) inner=%u pad=%u\n", r.status, outer_s, outer_e, inner_s, r.align_pad_bytes);
            }
            if (ok)
            {
                uint8_t* const exec_pg = (uint8_t*)mmap(NULL, 4096u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                if (exec_pg != MAP_FAILED)
                {
                    memcpy(exec_pg, o.text, r.bytes);
                    if (mprotect(exec_pg, 4096u, PROT_READ | PROT_EXEC) == 0)
                    {
                        const uint64_t r10 = enc_call_u64_u64(exec_pg, 10u);
                        const uint64_t r100 = enc_call_u64_u64(exec_pg, 100u);
                        ok = r10 == 165u && r100 == 15150u;
                        if (!ok)
                        {
                            fprintf(stderr, "align-nested B exec: fn(10)=%llu fn(100)=%llu\n", (unsigned long long)r10, (unsigned long long)r100);
                        }
                    }
                    (void)munmap(exec_pg, 4096u);
                }
            }
            if (ok)
            {
                char asm_path[128];
                char ours_path[128];
                char llvm_path[128];
                snprintf(asm_path, sizeof(asm_path), "%s/align_nested.s", tools->dir);
                snprintf(ours_path, sizeof(ours_path), "%s/align_nested.ours.o", tools->dir);
                snprintf(llvm_path, sizeof(llvm_path), "%s/align_nested.llvm.o", tools->dir);
                char* argv[] = { (char*)tools->clang, "-c", "-x", "assembler", asm_path, "-o", llvm_path, NULL };
                char* const said = enc_write_object(ours_path, &s, &o) && enc_write_asm(asm_path, &s, false) ? wf_obj_run(argv, NULL, 0u) : NULL;
                WfObj ours;
                WfObj llvm;
                char why[1024] = "clang did not assemble align_nested.s";
                memset(&ours, 0, sizeof(ours));
                memset(&llvm, 0, sizeof(llvm));
                ok = said != NULL && wf_obj_load(&ours, ours_path, tools->objdump, tools->readobj) &&
                     wf_obj_load(&llvm, llvm_path, tools->objdump, tools->readobj) && wf_obj_same(&ours, &llvm, why, sizeof(why));
                if (!ok)
                {
                    fprintf(stderr, "align-nested B LLVM parity: %s\n", why);
                }
                free(said);
                wf_obj_free(&ours);
                wf_obj_free(&llvm);
                (void)unlink(asm_path);
                (void)unlink(ours_path);
                (void)unlink(llvm_path);
            }
            enc_output_free(&o);
        }
        enc_free(&s);
    }

    // Control C: branch growth shrinking a later 32B alignment pad (coupled monotonic convergence + LLVM parity).
    if (ok)
    {
        EncStream s;
        memset(&s, 0, sizeof(s));
        enc_begin(&s);
        const WfOptPhysMop jcc_far = { WF_MOP2_JCC, 0u, 4u, 0u, none, none, none, none, 1, 0 }; // over ~132B
        const WfOptPhysMop jcc_near = { WF_MOP2_JCC, 0u, 5u, 0u, none, none, none, none, 0, 0 }; // across align to L0
        enc_push(&s, jcc_far);
        enc_push(&s, jcc_near);
        for (uint32_t i = 0u; i < 20u; i += 1u)
        {
            enc_push(&s, add_op); // 60 B
        }
        const uint32_t l_mid = s.op_count;
        for (uint32_t i = 0u; i < 24u; i += 1u)
        {
            enc_push(&s, add_op); // 72 B
        }
        const uint32_t l_far = s.op_count;
        enc_push(&s, ret_op);
        enc_label(&s, l_mid);
        enc_label(&s, l_far);
        enc_end(&s);
        const WfOptEncAlign al = { .op_idx = l_mid, .span_op = 0u, .align_log2 = 5u, .max_pad = 31u };
        EncOutput o;
        ok = enc_output_init(&o, &s);
        if (ok)
        {
            const WfOptEncJob job = {
                .ops = s.ops,
                .op_count = s.op_count,
                .label_count = s.label_count,
                .label_op = s.labels,
                .label_off = o.label_off,
                .out = o.text,
                .out_cap = o.text_cap,
                .text_base = 0u,
                .relocs = o.relocs,
                .reloc_cap = o.reloc_cap,
                .isa = BUSTER_WF_ENC_ISA_ALL,
                .aligns = &al,
                .align_count = 1u,
            };
            const WfOptEncResult r = wf_opt_enc_job(&job, work);
            o.chunk_off[0] = 0u;
            o.chunk_off[1] = r.bytes;
            o.text_used = r.bytes;
            o.reloc_count = r.reloc_count;
            // Initially jcc_far=2, jcc_near=2, 20*3=60 -> l_mid at 64 (pad 0), l_far at 136 -> jcc_far grows +4B (6B),
            // shifting l_mid to 68 -> 32B align pads +28B to 96! Repeat with text_base=4: l_mid starts at 68 (pad 28),
            // jcc_far grows +4B -> l_mid moves to 72 -> pad shrinks 28 -> 24!
            ok = r.status == WF_ENC_OK && (o.label_off[0] & 31u) == 0u && r.long_branches >= 1u;
            if (ok)
            {
                const WfOptEncJob job_shrink = {
                    .ops = s.ops,
                    .op_count = s.op_count,
                    .label_count = s.label_count,
                    .label_op = s.labels,
                    .label_off = label_off,
                    .out = out,
                    .out_cap = sizeof(out),
                    .text_base = 4u,
                    .relocs = relocs,
                    .reloc_cap = 64u,
                    .isa = BUSTER_WF_ENC_ISA_ALL,
                    .aligns = &al,
                    .align_count = 1u,
                };
                const WfOptEncResult rs = wf_opt_enc_job(&job_shrink, work);
                ok = rs.status == WF_ENC_OK && ((4u + label_off[0]) & 31u) == 0u && rs.align_pad_bytes == 24u;
                if (!ok)
                {
                    fprintf(stderr, "align-nested C shrink: status=%u l0=%u pad=%u\n", rs.status, label_off[0], rs.align_pad_bytes);
                }
            }
            if (ok)
            {
                char asm_path[128];
                char ours_path[128];
                char llvm_path[128];
                snprintf(asm_path, sizeof(asm_path), "%s/align_shrink.s", tools->dir);
                snprintf(ours_path, sizeof(ours_path), "%s/align_shrink.ours.o", tools->dir);
                snprintf(llvm_path, sizeof(llvm_path), "%s/align_shrink.llvm.o", tools->dir);
                char* argv[] = { (char*)tools->clang, "-c", "-x", "assembler", asm_path, "-o", llvm_path, NULL };
                char* const said = enc_write_object(ours_path, &s, &o) && enc_write_asm(asm_path, &s, false) ? wf_obj_run(argv, NULL, 0u) : NULL;
                WfObj ours;
                WfObj llvm;
                char why[1024] = "clang did not assemble align_shrink.s";
                memset(&ours, 0, sizeof(ours));
                memset(&llvm, 0, sizeof(llvm));
                ok = said != NULL && wf_obj_load(&ours, ours_path, tools->objdump, tools->readobj) &&
                     wf_obj_load(&llvm, llvm_path, tools->objdump, tools->readobj) && wf_obj_same(&ours, &llvm, why, sizeof(why));
                if (!ok)
                {
                    fprintf(stderr, "align-nested C LLVM parity: %s\n", why);
                }
                free(said);
                wf_obj_free(&ours);
                wf_obj_free(&llvm);
                (void)unlink(asm_path);
                (void)unlink(ours_path);
                (void)unlink(llvm_path);
            }
            enc_output_free(&o);
        }
        enc_free(&s);
    }

    if (ok && !quiet)
    {
        printf("  nested-aln nested-loop overflow drop, dual 64B/32B live exec + LLVM MC parity, shrinking-pad relaxation\n");
    }
    return ok;
}

// Live AVX-512 silicon execution of K-Enc-encoded EVEX disp32 (+-8192B), rbp/r12/r13 Mod=01/SIB, {1to8} FMA,
// T1S vpcompress{b,d,q} (N=1/4/8), vpermb reversal, and optional 512-bit vpclmulqdq (ported from wide encoder suite).
// On hosts without AVX-512 (e.g. x86-64-v3 CI), every instruction still encodes and passes K-Enc checks while silicon
// execution is skipped (#6407 host-feature-aware execution policy).
static bool enc_test_wide_silicon(WfOptEncWork* work, bool quiet)
{
    __builtin_cpu_init();
    const bool has_avx512 = __builtin_cpu_supports("x86-64-v4") != 0 && __builtin_cpu_supports("avx512vbmi") != 0 &&
                            __builtin_cpu_supports("bmi") != 0 && __builtin_cpu_supports("bmi2") != 0;
    const bool has_vbmi2 = __builtin_cpu_supports("avx512vbmi2") != 0;
    const bool has_vpclmul = __builtin_cpu_supports("vpclmulqdq") != 0;
    const bool emit_vbmi2 = !has_avx512 || has_vbmi2;
    const bool emit_vpclmul = !has_avx512 || has_vpclmul;

    const uint8_t none = BUSTER_WF_ENC_TEST_NONE;
    const uint8_t mem = BUSTER_WF_PMOP_F_HAS_MEM;
    const uint8_t rdi = BUSTER_WF_B2_GPR_RDI;
    const uint8_t rsi = BUSTER_WF_B2_GPR_RSI;
    const uint8_t rbp = BUSTER_WF_B2_GPR_RBP;
    const uint8_t r12 = BUSTER_WF_B2_GPR_R12;
    const uint8_t r13 = BUSTER_WF_B2_GPR_R13;
    const uint8_t z16 = BUSTER_WF_B2_XMM_HIGH_BASE + 0u;
    const uint8_t z17 = BUSTER_WF_B2_XMM_HIGH_BASE + 1u;
    const uint8_t z18 = BUSTER_WF_B2_XMM_HIGH_BASE + 2u;
    const uint8_t z19 = BUSTER_WF_B2_XMM_HIGH_BASE + 3u;
    const uint8_t z20 = BUSTER_WF_B2_XMM_HIGH_BASE + 4u;
    const uint8_t z21 = BUSTER_WF_B2_XMM_HIGH_BASE + 5u;
    const uint8_t k1 = BUSTER_WF_B2_KMASK_BASE + 1u;
    WfOptPhysMop ops[48];
    uint32_t n = 0u;
    // Prologue: save rbp, r12, r13; rbp = r13 = rsi (src_mid); r12 = rdi (dst_mid).
    ops[n++] = (WfOptPhysMop){ WF_MACH_PUSH, 8u, 0u, 0u, none, rbp, none, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ WF_MACH_PUSH, 8u, 0u, 0u, none, r12, none, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ WF_MACH_PUSH, 8u, 0u, 0u, none, r13, none, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ WF_MOP2_MOV_RR, 8u, 0u, 0u, rbp, rsi, none, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ WF_MOP2_MOV_RR, 8u, 0u, 0u, r12, rdi, none, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ WF_MOP2_MOV_RR, 8u, 0u, 0u, r13, rsi, none, none, 0, 0 };
    // rbp disp0 (Mod=01 disp8=0), r12 SIB 0x24, +-8192/+8256 EVEX disp32 (>8B encoding, #5287).
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_LOAD_Q), 64u, wf_vi_cs(WF_VI_LOAD_Q), mem, z16, rbp, none, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_STORE_Q), 64u, wf_vi_cs(WF_VI_STORE_Q), mem, none, r12, none, z16, 0, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_LOAD_Q), 64u, wf_vi_cs(WF_VI_LOAD_Q), mem, z17, rbp, none, none, 8192, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_STORE_Q), 64u, wf_vi_cs(WF_VI_STORE_Q), mem, none, r12, none, z17, 8192, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_LOAD_Q), 64u, wf_vi_cs(WF_VI_LOAD_Q), mem, z18, r13, none, none, -8256, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_STORE_Q), 64u, wf_vi_cs(WF_VI_STORE_Q), mem, none, r12, none, z18, -8256, 0 };
    // vpermb reversal: z18 = perm(idx=[rbp+64], table=z16) -> [r12+64].
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_LOAD_Q), 64u, wf_vi_cs(WF_VI_LOAD_Q), mem, z19, rbp, none, none, 64, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_PERM_B), 64u, wf_vi_cs(WF_VI_PERM_B), 0u, z18, z19, z16, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_STORE_Q), 64u, wf_vi_cs(WF_VI_STORE_Q), mem, none, r12, none, z18, 64, 0 };
    // T1: vfmadd231pd z19 += z20 * {1to8}[rbp + 1024] -> [r12 + 128] (disp32 > 127*8).
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_LOAD_Q), 64u, wf_vi_cs(WF_VI_LOAD_Q), mem, z19, rbp, none, none, 128, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_LOAD_Q), 64u, wf_vi_cs(WF_VI_LOAD_Q), mem, z20, rbp, none, none, 192, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_MADD231_PD), 64u, wf_vi_cs(WF_VI_MADD231_PD), (uint8_t)(mem | BUSTER_WF_VI_F_REPEAT), z19, z19, z20, rbp, 1024, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_STORE_Q), 64u, wf_vi_cs(WF_VI_STORE_Q), mem, none, r12, none, z19, 128, 0 };
    // T2: k1 = [rbp + 256]; vpcompressd (N=4: -512 disp8, +512 disp32), vpcompressq (N=8: -1024 disp8, +1024 disp32), optional vpcompressb (VBMI2).
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_K_MOV), 8u, wf_vi_cs(WF_VI_K_MOV), mem, k1, rbp, none, none, 256, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_COMPRESS_D), 64u, (uint8_t)(wf_vi_cs(WF_VI_COMPRESS_D) | 1u), mem, none, r12, none, z16, -512, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_COMPRESS_D), 64u, (uint8_t)(wf_vi_cs(WF_VI_COMPRESS_D) | 1u), mem, none, r12, none, z16, 512, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_COMPRESS_Q), 64u, (uint8_t)(wf_vi_cs(WF_VI_COMPRESS_Q) | 1u), mem, none, r12, none, z16, -1024, 0 };
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_COMPRESS_Q), 64u, (uint8_t)(wf_vi_cs(WF_VI_COMPRESS_Q) | 1u), mem, none, r12, none, z16, 1024, 0 };
    if (emit_vbmi2)
    {
        ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_COMPRESS_B), 64u, (uint8_t)(wf_vi_cs(WF_VI_COMPRESS_B) | 1u), mem, none, r12, none, z16, -128, 0 };
        ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_COMPRESS_B), 64u, (uint8_t)(wf_vi_cs(WF_VI_COMPRESS_B) | 1u), mem, none, r12, none, z16, 256, 0 };
    }
    if (emit_vpclmul)
    {
        ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_CLMUL_Q), 64u, wf_vi_cs(WF_VI_CLMUL_Q), mem, z21, z16, rbp, none, 320, 0x00 };
        ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_STORE_Q), 64u, wf_vi_cs(WF_VI_STORE_Q), mem, none, r12, none, z21, 320, 0 };
    }
    // Epilogue: vzeroupper; pop r13, r12, rbp; ret.
    ops[n++] = (WfOptPhysMop){ wf_vi_op(WF_VI_ZEROUPPER), 16u, wf_vi_cs(WF_VI_ZEROUPPER), 0u, none, none, none, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ WF_MACH_POP, 8u, 0u, 0u, r13, none, none, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ WF_MACH_POP, 8u, 0u, 0u, r12, none, none, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ WF_MACH_POP, 8u, 0u, 0u, rbp, none, none, none, 0, 0 };
    ops[n++] = (WfOptPhysMop){ WF_MOP2_RET, 8u, 0u, 0u, none, none, none, none, 0, 0 };

    const size_t page_sz = 4096u;
    const size_t buf_sz = 32768u;
    const size_t mid = 16384u;
    uint8_t* const exec_pg = (uint8_t*)mmap(NULL, page_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint8_t* const src = has_avx512 ? (uint8_t*)calloc(1u, buf_sz) : NULL;
    uint8_t* const dst = has_avx512 ? (uint8_t*)calloc(1u, buf_sz) : NULL;
    WfOptEncReloc rels[8];
    uint32_t encoded_bytes = 0u;
    bool ok = exec_pg != MAP_FAILED && (!has_avx512 || (src != NULL && dst != NULL));
    if (ok)
    {
        const WfOptEncJob job = {
            .ops = ops,
            .op_count = n,
            .out = exec_pg,
            .out_cap = (uint32_t)page_sz,
            .relocs = rels,
            .reloc_cap = 8u,
            .isa = BUSTER_WF_ENC_ISA_ALL,
        };
        const WfOptEncResult r = wf_opt_enc_job(&job, work);
        encoded_bytes = r.bytes;
        ok = r.status == WF_ENC_OK && r.bytes > 0u;
    }
    if (ok && has_avx512)
    {
        ok = mprotect(exec_pg, page_sz, PROT_READ | PROT_EXEC) == 0;
        if (ok)
        {
            for (uint32_t i = 0u; i < 64u; i += 1u)
            {
                src[mid + i] = (uint8_t)(i + 1u);
                src[mid + 64u + i] = (uint8_t)(63u - i);
                src[mid + 8192u + i] = (uint8_t)(0xA0u ^ i);
                src[mid - 8256u + i] = (uint8_t)(0x55u ^ i);
            }
            // Low qwords of [mid + 0] for vpclmulqdq: set byte 0 of each 16B lane to 3 (rest kept nonzero in upper bytes).
            for (uint32_t lane = 0u; lane < 4u; lane += 1u)
            {
                const uint64_t a_val = 3u;
                const uint64_t b_val = 5u;
                memcpy(src + mid + (size_t)lane * 16u, &a_val, 8u);
                memcpy(src + mid + 320u + (size_t)lane * 16u, &b_val, 8u);
            }
            for (uint32_t i = 0u; i < 8u; i += 1u)
            {
                const double a = (double)(i + 1u);
                const double b = (double)(2u * i + 3u);
                memcpy(src + mid + 128u + (size_t)i * 8u, &a, 8u);
                memcpy(src + mid + 192u + (size_t)i * 8u, &b, 8u);
            }
            const double scalar = 2.5;
            memcpy(src + mid + 1024u, &scalar, 8u);
            const uint64_t km_val = UINT64_C(0x000000000000000B); // bits 0, 1, 3
            memcpy(src + mid + 256u, &km_val, 8u);

            enc_call_void_p2(exec_pg, dst + mid, src + mid);

            ok = memcmp(dst + mid, src + mid, 64u) == 0 && memcmp(dst + mid + 8192u, src + mid + 8192u, 64u) == 0 &&
                 memcmp(dst + mid - 8256u, src + mid - 8256u, 64u) == 0;
            for (uint32_t i = 0u; i < 64u && ok; i += 1u)
            {
                ok = dst[mid + 64u + i] == src[mid + (63u - i)];
            }
            for (uint32_t i = 0u; i < 8u && ok; i += 1u)
            {
                double got = 0.0;
                memcpy(&got, dst + mid + 128u + (size_t)i * 8u, 8u);
                const double want = (double)(i + 1u) + (double)(2u * i + 3u) * 2.5;
                ok = got == want;
            }
            static const uint32_t sel[3] = { 0u, 1u, 3u };
            for (uint32_t j = 0u; j < 3u && ok; j += 1u)
            {
                ok = memcmp(dst + mid - 512u + (size_t)j * 4u, src + mid + (size_t)sel[j] * 4u, 4u) == 0 &&
                     memcmp(dst + mid + 512u + (size_t)j * 4u, src + mid + (size_t)sel[j] * 4u, 4u) == 0 &&
                     memcmp(dst + mid - 1024u + (size_t)j * 8u, src + mid + (size_t)sel[j] * 8u, 8u) == 0 &&
                     memcmp(dst + mid + 1024u + (size_t)j * 8u, src + mid + (size_t)sel[j] * 8u, 8u) == 0;
                if (has_vbmi2)
                {
                    ok = ok && dst[mid - 128u + j] == src[mid + sel[j]] && dst[mid + 256u + j] == src[mid + sel[j]];
                }
            }
            for (uint32_t lane = 0u; lane < 4u && has_vpclmul && ok; lane += 1u)
            {
                uint64_t cl_got = 0u;
                memcpy(&cl_got, dst + mid + 320u + (size_t)lane * 16u, 8u);
                ok = cl_got == 0xFu; // 0x3 clmul 0x5 = 0xF
            }
            if (!ok)
            {
                fprintf(stderr, "silicon: EVEX disp32/rbp/r12/r13/vpermb/fma/vpcompress/vpclmulqdq mismatch\n");
            }
        }
    }
    if (exec_pg != MAP_FAILED)
    {
        (void)munmap(exec_pg, page_sz);
    }
    free(src);
    free(dst);
    if (ok && !quiet)
    {
        if (has_avx512)
        {
            printf("  silicon    live AVX-512 EVEX disp32 (+-8192B), rbp/r12/r13, {1to8} FMA, T1S vpcompress, vpermb%s%s\n",
                   has_vbmi2 ? ", vbmi2" : "", has_vpclmul ? ", vpclmulqdq" : "");
        }
        else
        {
            printf("  silicon    encoded %u bytes (silicon execution skipped: host lacks AVX-512 F/BW/VL/DQ/CD/VBMI)\n", encoded_bytes);
        }
    }
    return ok;
}

// Ported wide-encoder boundary & verifier tests (#5525): partition invariance across irregular chunks, RIP
// INT32_MIN/INT32_MAX signed addend boundaries on EVEX ops, and failing-control verifier mutations.
static bool enc_test_wide_ported(const EncTools* tools, WfOptEncWork* work, bool quiet)
{
    const uint8_t none = BUSTER_WF_ENC_TEST_NONE;
    const uint8_t rip = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
    bool ok = true;

    // 1. Partition invariance across irregular chunk sizes on a 140-op branch-free mixed scalar+EVEX stream.
    {
        EncStream s;
        memset(&s, 0, sizeof(s));
        EncRandom r = { .state = UINT64_C(55251) };
        for (uint32_t i = 0u; i < 140u; i += 1u)
        {
            enc_push(&s, i % 2u == 0u ? enc_vec_make(&r, enc_random(&r, WF_VI_COUNT), 0u)
                                      : enc_make(&r, &enc_rules[enc_random(&r, BUSTER_WF_ENC_RULE_COUNT)]));
        }
        uint8_t ref_bytes[140u * 16u + BUSTER_WF_ENC_OUT_SLACK];
        uint8_t part_bytes[140u * 16u + BUSTER_WF_ENC_OUT_SLACK];
        WfOptEncReloc ref_rels[140];
        WfOptEncReloc part_rels[140];
        const WfOptEncJob full_job = {
            .ops = s.ops,
            .op_count = s.op_count,
            .out = ref_bytes,
            .out_cap = sizeof(ref_bytes),
            .text_base = 0u,
            .relocs = ref_rels,
            .reloc_cap = 140u,
            .isa = BUSTER_WF_ENC_ISA_ALL,
        };
        const WfOptEncResult ref = wf_opt_enc_job(&full_job, work);
        ok = ref.status == WF_ENC_OK;
        static const uint32_t chunks[] = { 1u, 3u, 7u, 13u, 16u, 17u, 31u, 63u, 64u };
        uint32_t pos = 0u;
        uint32_t bpos = 0u;
        uint32_t rpos = 0u;
        uint32_t ci = 0u;
        while (ok && pos < s.op_count)
        {
            const uint32_t want = chunks[ci % (sizeof(chunks) / sizeof(chunks[0]))];
            const uint32_t take = s.op_count - pos < want ? s.op_count - pos : want;
            const WfOptEncJob pj = {
                .ops = s.ops + pos,
                .op_count = take,
                .out = part_bytes + bpos,
                .out_cap = (uint32_t)sizeof(part_bytes) - bpos,
                .text_base = bpos,
                .relocs = part_rels + rpos,
                .reloc_cap = 140u - rpos,
                .isa = BUSTER_WF_ENC_ISA_ALL,
            };
            const WfOptEncResult pr = wf_opt_enc_job(&pj, work);
            ok = pr.status == WF_ENC_OK;
            pos += take;
            bpos += pr.bytes;
            rpos += pr.reloc_count;
            ci += 1u;
        }
        ok = ok && bpos == ref.bytes && rpos == ref.reloc_count && memcmp(part_bytes, ref_bytes, ref.bytes) == 0 &&
             memcmp(part_rels, ref_rels, (size_t)ref.reloc_count * sizeof(ref_rels[0])) == 0;
        if (!ok)
        {
            fprintf(stderr, "partition: irregular chunk encode differed from single-call encode\n");
        }
        enc_free(&s);
    }

    // 2. EVEX RIP-relative INT32_MIN / INT32_MAX signed addend boundaries + failing-control verifier mutations.
    if (ok)
    {
        const uint8_t z16 = BUSTER_WF_B2_XMM_HIGH_BASE + 0u;
        const uint8_t z17 = BUSTER_WF_B2_XMM_HIGH_BASE + 1u;
        EncStream s;
        memset(&s, 0, sizeof(s));
        enc_begin(&s);
        enc_push(&s, (WfOptPhysMop){ wf_vi_op(WF_VI_LOAD_Q), 64u, wf_vi_cs(WF_VI_LOAD_Q), rip, z16, none, none, none, INT32_MIN + 4, 0 });
        enc_push(&s, (WfOptPhysMop){ wf_vi_op(WF_VI_LOAD_Q), 64u, wf_vi_cs(WF_VI_LOAD_Q), rip, z17, none, none, none, INT32_MAX, 1 });
        enc_push(&s, (WfOptPhysMop){ wf_vi_op(WF_VI_XOR_Q), 64u, wf_vi_cs(WF_VI_XOR_Q), rip, z16, z17, none, none, -128, 2 });
        enc_push(&s, (WfOptPhysMop){ wf_vi_op(WF_VI_STORE_Q), 64u, wf_vi_cs(WF_VI_STORE_Q), rip, none, none, none, z16, 127, 3 });
        enc_push(&s, (WfOptPhysMop){ WF_MOP2_RET, 8u, 0u, 0u, none, none, none, none, 0, 0 });
        enc_end(&s);

        ok = enc_check_stream(tools, &s, work, "evex-rip", true);
        if (ok)
        {
            EncOutput o;
            ok = enc_output_init(&o, &s) && enc_encode_stream(&s, work, &o, true);
            if (ok)
            {
                char asm_path[128];
                char llvm_path[128];
                char mut_path[128];
                snprintf(asm_path, sizeof(asm_path), "%s/mut_ctrl.s", tools->dir);
                snprintf(llvm_path, sizeof(llvm_path), "%s/mut_ctrl.llvm.o", tools->dir);
                snprintf(mut_path, sizeof(mut_path), "%s/mut_ctrl.mut.o", tools->dir);
                char* argv[] = { (char*)tools->clang, "-c", "-x", "assembler", asm_path, "-o", llvm_path, NULL };
                char* const said = enc_write_asm(asm_path, &s, false) ? wf_obj_run(argv, NULL, 0u) : NULL;
                WfObj llvm;
                memset(&llvm, 0, sizeof(llvm));
                ok = said != NULL && wf_obj_load(&llvm, llvm_path, tools->objdump, tools->readobj);
                if (ok)
                {
                    // Mutation 1: flip ModRM reg bit (zmm16 -> zmm17); valid instruction that verifier must reject.
                    o.text[5] ^= 0x08u;
                    WfObj m1;
                    char why[512] = "";
                    memset(&m1, 0, sizeof(m1));
                    ok = enc_write_object(mut_path, &s, &o) && wf_obj_load(&m1, mut_path, tools->objdump, tools->readobj) &&
                         !wf_obj_same(&m1, &llvm, why, sizeof(why));
                    wf_obj_free(&m1);
                    o.text[5] ^= 0x08u;
                    // Mutation 2: perturb relocation addend by +1; verifier must reject.
                    if (ok && o.reloc_count != 0u)
                    {
                        o.relocs[0].addend += 1;
                        WfObj m2;
                        memset(&m2, 0, sizeof(m2));
                        ok = enc_write_object(mut_path, &s, &o) && wf_obj_load(&m2, mut_path, tools->objdump, tools->readobj) &&
                             !wf_obj_same(&m2, &llvm, why, sizeof(why));
                        wf_obj_free(&m2);
                        o.relocs[0].addend -= 1;
                    }
                    if (!ok)
                    {
                        fprintf(stderr, "failing-ctrl: verifier failed to reject planted mutation\n");
                    }
                }
                free(said);
                wf_obj_free(&llvm);
                (void)unlink(asm_path);
                (void)unlink(llvm_path);
                (void)unlink(mut_path);
                enc_output_free(&o);
            }
        }
        enc_free(&s);
    }

    if (ok && !quiet)
    {
        printf("  ported-wide partition invariance (9 chunk sizes), EVEX RIP INT32_MIN/MAX parity, 2 planted failing controls\n");
    }
    return ok;
}

static bool enc_self_test(const EncTools* tools, bool quiet)
{
    EncStream ops;
    EncStream branches;
    EncStream vectors;
    EncStream mixed;
    memset(&ops, 0, sizeof(ops));
    memset(&branches, 0, sizeof(branches));
    memset(&vectors, 0, sizeof(vectors));
    memset(&mixed, 0, sizeof(mixed));
    enc_build_ops(&ops, 400u);
    enc_build_branches(&branches, 280u, 0u);
    enc_vec_build(&vectors, 240u, UINT64_C(61250));
    enc_build_branches(&mixed, 280u, 2u);
    WfOptIrArena arena;
    WfOptEncWork work;
    bool ok = enc_work(&arena, &work, (ops.op_count > vectors.op_count ? ops.op_count : vectors.op_count) + 64u);
    ok = ok && enc_test_lengths() && enc_test_refusals(&work, quiet) && enc_test_scalar_isa(&work, quiet);
    ok = ok && enc_test_alignment(tools, &work, quiet) && enc_test_alignment_nested(tools, &work, quiet);
    ok = ok && enc_test_pages(&work, false, quiet);
    ok = ok && enc_check_stream(tools, &ops, &work, "ops", quiet);
    ok = ok && enc_check_stream(tools, &branches, &work, "branches", quiet);
    ok = ok && enc_vec_test_shapes(quiet) && enc_vec_test_reads(&work, quiet) && enc_test_wide_silicon(&work, quiet);
    ok = ok && enc_vec_test_refusals(&work, quiet) && enc_vec_test_illegal(&work, quiet) && enc_test_pages(&work, true, quiet);
    ok = ok && enc_test_wide_ported(tools, &work, quiet);
    ok = ok && enc_vec_test_coverage(&vectors, quiet);
    ok = ok && enc_check_stream(tools, &vectors, &work, "vectors", quiet);
    ok = ok && enc_check_stream(tools, &mixed, &work, "mixed", quiet);
    ok = ok && enc_vec_test_features(tools, &work, quiet);
    wf_opt_ir_arena_destroy(&arena);
    enc_free(&ops);
    enc_free(&branches);
    enc_free(&vectors);
    enc_free(&mixed);
    printf("[SELF-TEST K-Enc] %s\n", ok ? "PASS: encoder, relaxation, alignment, silicon and ISA gates against LLVM MC, llvm-objdump and GNU as" : "FAIL");
    return ok;
}

int main(int argc, char** argv)
{
    int rc = 1;
    bool self_test = false;
    bool check = false;
    bool quiet = false;
    bool usage = false;
    bool vectors = false;
    const char* dump = NULL;
    uint32_t iters = 0u;
    EncTools tools;
    memset(&tools, 0, sizeof(tools));
    tools.clang = "clang";
    tools.as = "as";
    tools.objdump = "llvm-objdump";
    tools.readobj = "llvm-readobj";
    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--self-test") == 0)
        {
            self_test = true;
        }
        else if (strcmp(argv[i], "--check") == 0)
        {
            check = true;
        }
        else if (strcmp(argv[i], "--quiet") == 0)
        {
            quiet = true;
        }
        else if (strcmp(argv[i], "--vectors") == 0)
        {
            vectors = true;
        }
        else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc)
        {
            i += 1;
            dump = argv[i];
        }
        else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc)
        {
            i += 1;
            iters = (uint32_t)strtoul(argv[i], NULL, 10);
        }
        else if (strcmp(argv[i], "--clang") == 0 && i + 1 < argc)
        {
            i += 1;
            tools.clang = argv[i];
        }
        else if (strcmp(argv[i], "--as") == 0 && i + 1 < argc)
        {
            i += 1;
            tools.as = argv[i];
        }
        else if (strcmp(argv[i], "--llvm-objdump") == 0 && i + 1 < argc)
        {
            i += 1;
            tools.objdump = argv[i];
        }
        else if (strcmp(argv[i], "--llvm-readobj") == 0 && i + 1 < argc)
        {
            i += 1;
            tools.readobj = argv[i];
        }
        else
        {
            usage = true;
        }
    }
    snprintf(tools.dir, sizeof(tools.dir), "/tmp/wf_opt_enc_XXXXXX");
    if (usage || (self_test ? 1u : 0u) + (dump != NULL ? 1u : 0u) + (vectors ? 1u : 0u) != 1u)
    {
        fprintf(stderr, "usage: wf_opt_enc_test --self-test | --dump F.wfir [--iters N] [--check] | --vectors [--iters N] [--check]\n"
                        "       [--clang PATH] [--as PATH] [--llvm-objdump PATH] [--llvm-readobj PATH] [--quiet]\n");
    }
    else if (mkdtemp(tools.dir) == NULL)
    {
        fprintf(stderr, "wf_opt_enc_test: can't make a directory under /tmp\n");
    }
    else if (self_test)
    {
        rc = enc_self_test(&tools, quiet) ? 0 : 1;
        (void)rmdir(tools.dir);
    }
    else
    {
        EncStream s;
        memset(&s, 0, sizeof(s));
        WfOptIrArena arena;
        WfOptEncWork work;
        uint32_t dropped = 0u;
        bool ok = enc_work(&arena, &work, 1u << 20);
        if (vectors)
        {
            enc_vec_build(&s, 240u, UINT64_C(61251));
        }
        else
        {
            ok = ok && enc_load_b2(dump, &s, &work, &dropped);
        }
        if (ok && !quiet)
        {
            printf("[%s] %u ops in %u jobs; %u ops aren't one instruction and are left out\n", vectors ? "vectors" : "b2", s.op_count, s.chunk_count, dropped);
        }
        ok = ok && (!check || enc_check_stream(&tools, &s, &work, vectors ? "vectors" : "b2", quiet));
        ok = ok && (iters == 0u || enc_bench(&s, &work, iters));
        rc = ok ? 0 : 1;
        enc_free(&s);
        wf_opt_ir_arena_destroy(&arena);
        (void)rmdir(tools.dir);
    }
    return rc;
}
