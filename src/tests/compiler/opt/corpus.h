// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The encoder corpus's file formats (#5525 Opt-10.1), what bake-off B4's encoder arms read:
//   - WFO0 v2: a unit's -O0 machine ops, as wf_encode_flush consumed them, and all that turns them back into the unit's
//     .text: the tiles their labels are numbered in, the functions, the raw relocations and the symbols. buster-wf writes
//     it (--dump-mops) and proves it by encoding it again (--replay-mops, tests/compiler/mops.c).
//   - WFENC1: a unit's optimized scalar code as x86-64 instructions in their final order, one record each, with labels and
//     symbols resolved. wf_opt_b2_test writes it from B2's output (--dump-enc, tests/compiler/opt/finalize.c), and
//     wf_opt_corpus_test assembles and checks it.
// Both start with a WfCorpusPrefix whose CRC32C covers every byte after it. Integers are little-endian.
#pragma once

#include <buster/isa.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct WfCorpusPrefix WfCorpusPrefix;
struct WfCorpusPrefix
{
    uint64_t magic;
    uint32_t version;
    uint32_t crc32c;
};

// ---------------------------------------------------------------------------
// WFO0
// ---------------------------------------------------------------------------

#define BUSTER_WF_CORPUS_O0_MAGIC UINT64_C(0x31504F4D304F4657) // "WFO0MOP1"
#define BUSTER_WF_CORPUS_O0_VERSION 2u

// The file is this header, then in this order: mops (8 bytes each), tiles, functions, raw relocations, symbols,
// relocations and the symbols' names. text_crc32c and the relocations are what replaying the mops must give.
typedef struct WfCorpusO0Hdr WfCorpusO0Hdr;
struct WfCorpusO0Hdr
{
    WfCorpusPrefix prefix;
    uint32_t mop_count;
    uint32_t tile_count;
    uint32_t func_count;
    uint32_t raw_reloc_count;
    uint32_t sym_count;
    uint32_t reloc_count;
    uint32_t str_bytes;
    uint32_t text_bytes;
    uint32_t text_crc32c;
    uint32_t encoder_crc32c; // of the -O0 encoder's opcode tables, which give the mops their meaning
};
_Static_assert(sizeof(WfCorpusO0Hdr) == 56u, "WfCorpusO0Hdr must be 56 bytes");

// The mops and functions one tile encoded. A label is a number below label_count, placed once in its tile.
typedef struct WfCorpusO0Tile WfCorpusO0Tile;
struct WfCorpusO0Tile
{
    uint32_t mop_count;
    uint32_t func_count;
    uint32_t label_count;
};

typedef struct WfCorpusO0Func WfCorpusO0Func;
struct WfCorpusO0Func
{
    uint32_t sym_idx;
    uint32_t start_label;
    uint32_t end_label;
};

// The K-th label mop numbered BUSTER_WF_RAW_RELOC_LBL_BASE or higher places the K-th raw relocation, disp_off bytes on.
typedef struct WfCorpusO0RawReloc WfCorpusO0RawReloc;
struct WfCorpusO0RawReloc
{
    uint32_t disp_off;
    uint32_t sym_idx;
    int32_t addend;
    uint32_t type;
};

typedef struct WfCorpusO0Sym WfCorpusO0Sym;
struct WfCorpusO0Sym
{
    uint32_t name_off;
    uint32_t name_len;
    uint32_t value;
    uint32_t size;
    uint16_t shndx;
    uint8_t bind;
    uint8_t type;
};
_Static_assert(sizeof(WfCorpusO0Sym) == 20u, "WfCorpusO0Sym must be 20 bytes");

typedef struct WfCorpusO0Reloc WfCorpusO0Reloc;
struct WfCorpusO0Reloc
{
    uint32_t offset;
    uint32_t sym_idx;
    int32_t addend;
    uint32_t type;
};

// ---------------------------------------------------------------------------
// WFENC1
// ---------------------------------------------------------------------------

#define BUSTER_WF_CORPUS_ENC_MAGIC UINT64_C(0x000031434E454657) // "WFENC1"
#define BUSTER_WF_CORPUS_ENC_VERSION 1u
#define BUSTER_WF_CORPUS_REG_NONE UINT8_C(0xFF)

// How an instruction's operands are laid out in its record, and how AT&T syntax orders them.
enum WfCorpusEncForm
{
    WF_ENCF_LABEL,  // no instruction: places the label imm
    WF_ENCF_PLAIN,  // no operands
    WF_ENCF_RM,     // reg <- rm, or rm <- reg with F_STORE, or rm <- imm with F_IMM
    WF_ENCF_RM_IMM, // reg <- rm op imm, or rm <- reg op imm with F_STORE
    WF_ENCF_UNARY,  // rm
    WF_ENCF_VVVV,   // reg <- vvvv op rm
    WF_ENCF_SHIFTX, // reg <- rm shifted by vvvv
    WF_ENCF_BLS,    // vvvv <- rm
    WF_ENCF_VRM_IMM, // reg <- vvvv op rm, imm
    WF_ENCF_BRANCH, // to the label imm
    WF_ENCF_CALL,   // to the symbol imm
    WF_ENCF_TABLE,  // through table imm, disp bytes on, by index * 8
    WF_ENCF_ABS64,  // rm <- the 64 bits disp (low) and imm (high)
};

// NAME, form, AT&T mnemonic ("%w" is b, w, l or q by width, "%x" l or q, "%s" ss or sd, "%c" the condition), what the
// reg and rm operands are: 'g' a general register of the width, '1', '2', '4', '8' one of that size, 'x' a vector register.
#define BUSTER_WF_CORPUS_ENC_OPS(X)                 \
    X(LABEL, LABEL, "", '-', '-')                   \
    X(MOV, RM, "mov%w", 'g', 'g')                   \
    X(MOVABS, ABS64, "movabsq", '-', '8')           \
    X(MOVZX8, RM, "movzb%x", 'g', '1')              \
    X(MOVZX16, RM, "movzw%x", 'g', '2')             \
    X(MOVSX8, RM, "movsb%x", 'g', '1')              \
    X(MOVSX16, RM, "movsw%x", 'g', '2')             \
    X(MOVSXD, RM, "movslq", '8', '4')               \
    X(LEA, RM, "lea%x", 'g', '-')                   \
    X(XCHG, RM, "xchg%w", 'g', 'g')                 \
    X(ADD, RM, "add%w", 'g', 'g')                   \
    X(OR, RM, "or%w", 'g', 'g')                     \
    X(AND, RM, "and%w", 'g', 'g')                   \
    X(SUB, RM, "sub%w", 'g', 'g')                   \
    X(XOR, RM, "xor%w", 'g', 'g')                   \
    X(CMP, RM, "cmp%w", 'g', 'g')                   \
    X(TEST, RM, "test%w", 'g', 'g')                 \
    X(IMUL, RM, "imul%x", 'g', 'g')                 \
    X(IMUL_IMM, RM_IMM, "imul%x", 'g', 'g')         \
    X(SHL, RM, "shl%w", 'g', 'g')                   \
    X(SHR, RM, "shr%w", 'g', 'g')                   \
    X(SAR, RM, "sar%w", 'g', 'g')                   \
    X(SHLX, SHIFTX, "shlx%x", 'g', 'g')             \
    X(SHRX, SHIFTX, "shrx%x", 'g', 'g')             \
    X(SARX, SHIFTX, "sarx%x", 'g', 'g')             \
    X(ANDN, VVVV, "andn%x", 'g', 'g')               \
    X(BLSR, BLS, "blsr%x", 'g', 'g')                \
    X(BLSI, BLS, "blsi%x", 'g', 'g')                \
    X(NEG, UNARY, "neg%w", '-', 'g')                \
    X(NOT, UNARY, "not%w", '-', 'g')                \
    X(CDQ, PLAIN, "cltd", '-', '-')                 \
    X(CQO, PLAIN, "cqto", '-', '-')                 \
    X(DIV, UNARY, "div%x", '-', 'g')                \
    X(IDIV, UNARY, "idiv%x", '-', 'g')              \
    X(SETCC, UNARY, "set%c", '-', '1')              \
    X(CMOVCC, RM, "cmov%c%x", 'g', 'g')             \
    X(PUSH, UNARY, "pushq", '-', '8')               \
    X(POP, UNARY, "popq", '-', '8')                 \
    X(LEAVE, PLAIN, "leave", '-', '-')              \
    X(RET, PLAIN, "retq", '-', '-')                 \
    X(UD2, PLAIN, "ud2", '-', '-')                  \
    X(MFENCE, PLAIN, "mfence", '-', '-')            \
    X(JMP, BRANCH, "jmp", '-', '-')                 \
    X(JCC, BRANCH, "j%c", '-', '-')                 \
    X(JMP_RM, UNARY, "jmpq *", '-', '8')            \
    X(JMP_TABLE, TABLE, "jmpq *", '-', '-')         \
    X(CALL, CALL, "callq", '-', '-')                \
    X(CALL_RM, UNARY, "callq *", '-', '8')          \
    X(LOCK_XADD, RM, "lock xadd%w", 'g', 'g')       \
    X(LOCK_CMPXCHG, RM, "lock cmpxchg%w", 'g', 'g') \
    X(VMOVS, RM, "vmov%s", 'x', 'x')                \
    X(VMOVAPS, RM, "vmovaps", 'x', 'x')             \
    X(VMOVUPS, RM, "vmovups", 'x', 'x')             \
    X(VMOVD, RM, "vmovd", 'x', '4')                 \
    X(VMOVQ, RM, "vmovq", 'x', '8')                 \
    X(VADD, VVVV, "vadd%s", 'x', 'x')               \
    X(VSUB, VVVV, "vsub%s", 'x', 'x')               \
    X(VMUL, VVVV, "vmul%s", 'x', 'x')               \
    X(VDIV, VVVV, "vdiv%s", 'x', 'x')               \
    X(VXORPS, VVVV, "vxorps", 'x', 'x')             \
    X(VUCOMIS, RM, "vucomi%s", 'x', 'x')            \
    X(VCVTSI2S_32, VVVV, "vcvtsi2%sl", 'x', '4')    \
    X(VCVTSI2S_64, VVVV, "vcvtsi2%sq", 'x', '8')    \
    X(VCVTTSS2SI, RM, "vcvttss2si", 'g', 'x')       \
    X(VCVTTSD2SI, RM, "vcvttsd2si", 'g', 'x')       \
    X(VCVTSS2SD, VVVV, "vcvtss2sd", 'x', 'x')       \
    X(VCVTSD2SS, VVVV, "vcvtsd2ss", 'x', 'x')       \
    X(VPINSRQ, VRM_IMM, "vpinsrq", 'x', '8')        \
    X(VPEXTRQ, RM_IMM, "vpextrq", 'x', '8')         \
    X(TZCNT, RM, "tzcnt%x", 'g', 'g')               \
    X(BSR, RM, "bsr%x", 'g', 'g')                   \
    X(LZCNT, RM, "lzcnt%x", 'g', 'g')               \
    X(POPCNT, RM, "popcnt%x", 'g', 'g')             \
    X(BSWAP, UNARY, "bswap%x", '-', 'g')            \
    X(BZHI, SHIFTX, "bzhi%x", 'g', 'g')             \
    X(PREFETCHNTA, UNARY, "prefetchnta", '-', '-')  \
    X(PREFETCHT2, UNARY, "prefetcht2", '-', '-')    \
    X(PREFETCHT1, UNARY, "prefetcht1", '-', '-')    \
    X(PREFETCHT0, UNARY, "prefetcht0", '-', '-')    \
    /* pshufd, pmovmskb and vec.bin's instructions, in the order of enum WfOptVec. The sha ones have no VEX form */ \
    X(VPSHUFD, RM_IMM, "vpshufd", 'x', 'x')         \
    X(VPMOVMSKB, RM, "vpmovmskb", 'g', 'x')         \
    X(VPAND, VVVV, "vpand", 'x', 'x')               \
    X(VPOR, VVVV, "vpor", 'x', 'x')                 \
    X(VPXOR, VVVV, "vpxor", 'x', 'x')               \
    X(VPADDB, VVVV, "vpaddb", 'x', 'x')             \
    X(VPADDW, VVVV, "vpaddw", 'x', 'x')             \
    X(VPADDD, VVVV, "vpaddd", 'x', 'x')             \
    X(VPADDQ, VVVV, "vpaddq", 'x', 'x')             \
    X(VPSUBB, VVVV, "vpsubb", 'x', 'x')             \
    X(VPSUBW, VVVV, "vpsubw", 'x', 'x')             \
    X(VPSUBD, VVVV, "vpsubd", 'x', 'x')             \
    X(VPSUBQ, VVVV, "vpsubq", 'x', 'x')             \
    X(VPMULLW, VVVV, "vpmullw", 'x', 'x')           \
    X(VPMULUDQ, VVVV, "vpmuludq", 'x', 'x')         \
    X(VPCMPEQB, VVVV, "vpcmpeqb", 'x', 'x')         \
    X(VPCMPEQW, VVVV, "vpcmpeqw", 'x', 'x')         \
    X(VPCMPEQD, VVVV, "vpcmpeqd", 'x', 'x')         \
    X(VPCMPGTB, VVVV, "vpcmpgtb", 'x', 'x')         \
    X(VPCMPGTW, VVVV, "vpcmpgtw", 'x', 'x')         \
    X(VPCMPGTD, VVVV, "vpcmpgtd", 'x', 'x')         \
    X(VADDPS, VVVV, "vaddps", 'x', 'x')             \
    X(VADDPD, VVVV, "vaddpd", 'x', 'x')             \
    X(VSUBPS, VVVV, "vsubps", 'x', 'x')             \
    X(VSUBPD, VVVV, "vsubpd", 'x', 'x')             \
    X(VMULPS, VVVV, "vmulps", 'x', 'x')             \
    X(VMULPD, VVVV, "vmulpd", 'x', 'x')             \
    X(VDIVPS, VVVV, "vdivps", 'x', 'x')             \
    X(VDIVPD, VVVV, "vdivpd", 'x', 'x')             \
    X(VCMPPS, VRM_IMM, "vcmpps", 'x', 'x')          \
    X(VCMPPD, VRM_IMM, "vcmppd", 'x', 'x')          \
    X(VPUNPCKLDQ, VVVV, "vpunpckldq", 'x', 'x')     \
    X(VPUNPCKLQDQ, VVVV, "vpunpcklqdq", 'x', 'x')   \
    X(VPSLLW, VVVV, "vpsllw", 'x', 'x')             \
    X(VPSLLD, VVVV, "vpslld", 'x', 'x')             \
    X(VPSLLQ, VVVV, "vpsllq", 'x', 'x')             \
    X(VPSRLW, VVVV, "vpsrlw", 'x', 'x')             \
    X(VPSRLD, VVVV, "vpsrld", 'x', 'x')             \
    X(VPSRLQ, VVVV, "vpsrlq", 'x', 'x')             \
    X(VPSRAW, VVVV, "vpsraw", 'x', 'x')             \
    X(VPSRAD, VVVV, "vpsrad", 'x', 'x')             \
    X(VPUNPCKLBW, VVVV, "vpunpcklbw", 'x', 'x')     \
    X(VPUNPCKLWD, VVVV, "vpunpcklwd", 'x', 'x')     \
    X(VPUNPCKHBW, VVVV, "vpunpckhbw", 'x', 'x')     \
    X(VPUNPCKHWD, VVVV, "vpunpckhwd", 'x', 'x')     \
    X(VPUNPCKHDQ, VVVV, "vpunpckhdq", 'x', 'x')     \
    X(VPUNPCKHQDQ, VVVV, "vpunpckhqdq", 'x', 'x')   \
    X(VSHUFPS, VRM_IMM, "vshufps", 'x', 'x')        \
    X(VPALIGNR, VRM_IMM, "vpalignr", 'x', 'x')      \
    X(VPSHUFB, VVVV, "vpshufb", 'x', 'x')           \
    X(SHA1NEXTE, RM, "sha1nexte", 'x', 'x')         \
    X(SHA1MSG1, RM, "sha1msg1", 'x', 'x')           \
    X(SHA1MSG2, RM, "sha1msg2", 'x', 'x')           \
    X(SHA1RNDS4, RM_IMM, "sha1rnds4", 'x', 'x')     \
    X(SHA256MSG1, RM, "sha256msg1", 'x', 'x')       \
    X(SHA256MSG2, RM, "sha256msg2", 'x', 'x')       \
    X(ROL, RM, "rol%w", '1', 'g')                   \
    X(ROR, RM, "ror%w", '1', 'g')                   \
    X(RORX, RM_IMM, "rorx%x", 'g', 'g')             \
    X(VPADDSB, VVVV, "vpaddsb", 'x', 'x')           \
    X(VPADDSW, VVVV, "vpaddsw", 'x', 'x')           \
    X(VPADDUSB, VVVV, "vpaddusb", 'x', 'x')         \
    X(VPADDUSW, VVVV, "vpaddusw", 'x', 'x')         \
    X(VPSUBSB, VVVV, "vpsubsb", 'x', 'x')           \
    X(VPSUBSW, VVVV, "vpsubsw", 'x', 'x')           \
    X(VPSUBUSB, VVVV, "vpsubusb", 'x', 'x')         \
    X(VPSUBUSW, VVVV, "vpsubusw", 'x', 'x')

enum WfCorpusEncOp
{
#define BUSTER_WF_CORPUS_ENC_NAME(name, form, text, reg, rm) WF_ENC_##name,
    BUSTER_WF_CORPUS_ENC_OPS(BUSTER_WF_CORPUS_ENC_NAME)
#undef BUSTER_WF_CORPUS_ENC_NAME
        WF_ENC_OP_COUNT,
};

#define BUSTER_WF_CORPUS_ENC_F_MEM 0x01u   // rm is memory: disp(rm, index, 1 << scale), either register NONE when absent
#define BUSTER_WF_CORPUS_ENC_F_STORE 0x02u // rm is the destination
#define BUSTER_WF_CORPUS_ENC_F_IMM 0x04u   // the source is imm, sign-extended to the width
#define BUSTER_WF_CORPUS_ENC_F_RIP 0x08u   // with F_MEM: symbol imm + disp, RIP-relative, so never with F_IMM
#define BUSTER_WF_CORPUS_ENC_F_LABEL 0x10u // with F_RIP: imm is a label, not a symbol

typedef struct WfCorpusEncInsn WfCorpusEncInsn;
struct WfCorpusEncInsn
{
    uint8_t op;
    uint8_t width;    // operand bytes: 1, 2, 4 or 8, and 16, 32 or 64 for a vector
    uint8_t cc_scale; // the condition in bits 0-3, the index's shift in bits 4-5
    uint8_t flags;
    uint8_t reg;
    uint8_t rm;
    uint8_t index;
    uint8_t vvvv;
    int32_t disp;
    int32_t imm;
};
_Static_assert(sizeof(WfCorpusEncInsn) == 16u, "WfCorpusEncInsn must be 16 bytes");

// The file is this header, then in this order: instructions, functions, tables, the tables' labels, symbols and names.
// Labels are numbered over the whole unit; one that something names is placed once, in the function that names it.
typedef struct WfCorpusEncHdr WfCorpusEncHdr;
struct WfCorpusEncHdr
{
    WfCorpusPrefix prefix;
    uint32_t insn_count;
    uint32_t func_count;
    uint32_t table_count;
    uint32_t entry_count;
    uint32_t sym_count;
    uint32_t str_bytes;
    uint32_t label_count;
    uint32_t reserved;
};
_Static_assert(sizeof(WfCorpusEncHdr) == 48u, "WfCorpusEncHdr must be 48 bytes");

typedef struct WfCorpusEncFunc WfCorpusEncFunc;
struct WfCorpusEncFunc
{
    uint32_t sym_idx;
    uint32_t insn_count;
};

typedef struct WfCorpusEncTable WfCorpusEncTable;
struct WfCorpusEncTable
{
    uint32_t entry_first;
    uint32_t entry_count;
};

typedef struct WfCorpusEncSym WfCorpusEncSym;
struct WfCorpusEncSym
{
    uint32_t name_off;
    uint32_t name_len;
    uint32_t is_global;
};

// ---------------------------------------------------------------------------
// Reading and writing
// ---------------------------------------------------------------------------

typedef struct WfCorpusPart WfCorpusPart;
struct WfCorpusPart
{
    const void* data;
    uint64_t bytes;
};

// A growing array of records. Out of memory, `failed` stays set and additions return NULL.
typedef struct WfCorpusVec WfCorpusVec;
struct WfCorpusVec
{
    void* data;
    uint32_t count;
    uint32_t cap;
    bool failed;
};

// N zeroed records of SIZE bytes at V's end.
static inline void* wf_corpus_vec_add(WfCorpusVec* v, uint32_t n, uint32_t size)
{
    if (!v->failed && n > v->cap - v->count)
    {
        uint64_t cap = v->cap != 0u ? v->cap : 1024u;
        while (cap < (uint64_t)v->count + n)
        {
            cap *= 2u;
        }
        void* const grown = cap <= UINT32_MAX ? realloc(v->data, (size_t)(cap * size)) : NULL;
        v->failed = grown == NULL;
        if (!v->failed)
        {
            v->data = grown;
            v->cap = (uint32_t)cap;
        }
    }
    uint8_t* added = NULL;
    if (!v->failed)
    {
        added = (uint8_t*)v->data + (uint64_t)v->count * size;
        memset(added, 0, (size_t)n * size);
        v->count += n;
    }
    return added;
}

static inline uint32_t wf_corpus_crc32c(uint32_t crc, const void* data, uint64_t bytes)
{
    const uint8_t* const p = (const uint8_t*)data;
    uint64_t c = (uint64_t)(uint32_t)~crc;
    uint64_t i = 0u;
    for (; i + 8u <= bytes; i += 8u)
    {
        uint64_t w;
        memcpy(&w, p + i, 8u);
        c = _mm_crc32_u64(c, w);
    }
    for (; i < bytes; i += 1u)
    {
        c = _mm_crc32_u8((uint32_t)c, p[i]);
    }
    return ~(uint32_t)c;
}

static inline uint8_t* wf_corpus_read_file(const char* path, uint64_t* out_bytes)
{
    uint8_t* data = NULL;
    *out_bytes = 0u;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        const long size = fseek(fp, 0, SEEK_END) == 0 ? ftell(fp) : -1;
        if (size >= 0 && fseek(fp, 0, SEEK_SET) == 0)
        {
            // One more byte, zero, so that a text file reads as a string.
            data = (uint8_t*)malloc((size_t)size + 1u);
            if (data != NULL && fread(data, 1u, (size_t)size, fp) == (size_t)size)
            {
                data[size] = 0u;
                *out_bytes = (uint64_t)size;
            }
            else
            {
                free(data);
                data = NULL;
            }
        }
        (void)fclose(fp);
    }
    return data;
}

// Writes HDR, whose prefix gets the CRC, and then the parts.
static inline bool wf_corpus_write(const char* path, void* hdr, uint32_t hdr_bytes, const WfCorpusPart* parts, uint32_t part_count)
{
    WfCorpusPrefix* const prefix = (WfCorpusPrefix*)hdr;
    uint32_t crc = wf_corpus_crc32c(0u, (const uint8_t*)hdr + sizeof(*prefix), hdr_bytes - sizeof(*prefix));
    for (uint32_t i = 0u; i < part_count; i += 1u)
    {
        crc = wf_corpus_crc32c(crc, parts[i].data, parts[i].bytes);
    }
    prefix->crc32c = crc;
    FILE* const fp = fopen(path, "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        ok = fwrite(hdr, 1u, hdr_bytes, fp) == hdr_bytes;
        for (uint32_t i = 0u; i < part_count && ok; i += 1u)
        {
            ok = parts[i].bytes == 0u || fwrite(parts[i].data, 1u, parts[i].bytes, fp) == parts[i].bytes;
        }
        ok = fclose(fp) == 0 && ok;
    }
    return ok;
}

// The file's bytes when its magic, version and CRC are right, else NULL and the reason.
static inline uint8_t* wf_corpus_read(const char* path, uint64_t magic, uint32_t version, uint32_t hdr_bytes, uint64_t* out_bytes,
                               const char** why)
{
    uint8_t* raw = wf_corpus_read_file(path, out_bytes);
    WfCorpusPrefix prefix;
    if (raw == NULL || *out_bytes < hdr_bytes)
    {
        *why = "cannot read the file, or it is shorter than its header";
    }
    else
    {
        memcpy(&prefix, raw, sizeof(prefix));
        *why = prefix.magic != magic ? "wrong magic"
               : prefix.version != version ? "wrong version"
               : prefix.crc32c != wf_corpus_crc32c(0u, raw + sizeof(prefix), *out_bytes - sizeof(prefix))
                   ? "wrong CRC32C"
                   : NULL;
    }
    if (*why != NULL)
    {
        free(raw);
        raw = NULL;
    }
    return raw;
}

// The next COUNT records of SIZE bytes at *at, or NULL past the end.
static inline const void* wf_corpus_slice(const uint8_t* raw, uint64_t bytes, uint64_t* at, uint32_t count, uint32_t size)
{
    const uint64_t need = (uint64_t)count * size;
    const void* const slice = *at <= bytes && need <= bytes - *at ? raw + *at : NULL;
    *at += need;
    return slice;
}

typedef struct WfCorpusO0 WfCorpusO0;
struct WfCorpusO0
{
    uint8_t* raw;
    const WfCorpusO0Hdr* hdr;
    const uint64_t* mops;
    const WfCorpusO0Tile* tiles;
    const WfCorpusO0Func* funcs;
    const WfCorpusO0RawReloc* raw_relocs;
    const WfCorpusO0Sym* syms;
    const WfCorpusO0Reloc* relocs;
    const char* str;
};

// Free O->raw after use.
static inline bool wf_corpus_o0_load(const char* path, WfCorpusO0* o, const char** why)
{
    memset(o, 0, sizeof(*o));
    uint64_t bytes = 0u;
    o->raw = wf_corpus_read(path, BUSTER_WF_CORPUS_O0_MAGIC, BUSTER_WF_CORPUS_O0_VERSION, sizeof(WfCorpusO0Hdr), &bytes, why);
    if (o->raw != NULL)
    {
        const WfCorpusO0Hdr* const h = (const WfCorpusO0Hdr*)(const void*)o->raw;
        uint64_t at = sizeof(*h);
        o->hdr = h;
        o->mops = (const uint64_t*)wf_corpus_slice(o->raw, bytes, &at, h->mop_count, 8u);
        o->tiles = (const WfCorpusO0Tile*)wf_corpus_slice(o->raw, bytes, &at, h->tile_count, sizeof(WfCorpusO0Tile));
        o->funcs = (const WfCorpusO0Func*)wf_corpus_slice(o->raw, bytes, &at, h->func_count, sizeof(WfCorpusO0Func));
        o->raw_relocs = (const WfCorpusO0RawReloc*)wf_corpus_slice(o->raw, bytes, &at, h->raw_reloc_count, sizeof(WfCorpusO0RawReloc));
        o->syms = (const WfCorpusO0Sym*)wf_corpus_slice(o->raw, bytes, &at, h->sym_count, sizeof(WfCorpusO0Sym));
        o->relocs = (const WfCorpusO0Reloc*)wf_corpus_slice(o->raw, bytes, &at, h->reloc_count, sizeof(WfCorpusO0Reloc));
        o->str = (const char*)wf_corpus_slice(o->raw, bytes, &at, h->str_bytes, 1u);
        uint64_t mops = 0u;
        uint64_t funcs = 0u;
        bool ok = at == bytes;
        for (uint32_t i = 0u; i < h->tile_count && ok; i += 1u)
        {
            mops += o->tiles[i].mop_count;
            funcs += o->tiles[i].func_count;
        }
        for (uint32_t i = 0u; i < h->sym_count && ok; i += 1u)
        {
            ok = (uint64_t)o->syms[i].name_off + o->syms[i].name_len <= h->str_bytes;
        }
        if (!ok || mops != h->mop_count || funcs != h->func_count)
        {
            *why = "its counts do not match its contents";
            free(o->raw);
            o->raw = NULL;
        }
    }
    return o->raw != NULL;
}

typedef struct WfCorpusEnc WfCorpusEnc;
struct WfCorpusEnc
{
    uint8_t* raw;
    const WfCorpusEncHdr* hdr;
    const WfCorpusEncInsn* insns;
    const WfCorpusEncFunc* funcs;
    const WfCorpusEncTable* tables;
    const uint32_t* entries;
    const WfCorpusEncSym* syms;
    const char* str;
};

// Free E->raw after use.
static inline bool wf_corpus_enc_load(const char* path, WfCorpusEnc* e, const char** why)
{
    memset(e, 0, sizeof(*e));
    uint64_t bytes = 0u;
    e->raw = wf_corpus_read(path, BUSTER_WF_CORPUS_ENC_MAGIC, BUSTER_WF_CORPUS_ENC_VERSION, sizeof(WfCorpusEncHdr), &bytes, why);
    if (e->raw != NULL)
    {
        const WfCorpusEncHdr* const h = (const WfCorpusEncHdr*)(const void*)e->raw;
        uint64_t at = sizeof(*h);
        e->hdr = h;
        e->insns = (const WfCorpusEncInsn*)wf_corpus_slice(e->raw, bytes, &at, h->insn_count, sizeof(WfCorpusEncInsn));
        e->funcs = (const WfCorpusEncFunc*)wf_corpus_slice(e->raw, bytes, &at, h->func_count, sizeof(WfCorpusEncFunc));
        e->tables = (const WfCorpusEncTable*)wf_corpus_slice(e->raw, bytes, &at, h->table_count, sizeof(WfCorpusEncTable));
        e->entries = (const uint32_t*)wf_corpus_slice(e->raw, bytes, &at, h->entry_count, 4u);
        e->syms = (const WfCorpusEncSym*)wf_corpus_slice(e->raw, bytes, &at, h->sym_count, sizeof(WfCorpusEncSym));
        e->str = (const char*)wf_corpus_slice(e->raw, bytes, &at, h->str_bytes, 1u);
        uint64_t insns = 0u;
        bool ok = at == bytes;
        for (uint32_t i = 0u; i < h->func_count && ok; i += 1u)
        {
            insns += e->funcs[i].insn_count;
            ok = e->funcs[i].sym_idx < h->sym_count;
        }
        for (uint32_t i = 0u; i < h->table_count && ok; i += 1u)
        {
            ok = (uint64_t)e->tables[i].entry_first + e->tables[i].entry_count <= h->entry_count;
        }
        for (uint32_t i = 0u; i < h->sym_count && ok; i += 1u)
        {
            ok = (uint64_t)e->syms[i].name_off + e->syms[i].name_len <= h->str_bytes;
        }
        if (!ok || insns != h->insn_count)
        {
            *why = "its counts do not match its contents";
            free(e->raw);
            e->raw = NULL;
        }
    }
    return e->raw != NULL;
}
