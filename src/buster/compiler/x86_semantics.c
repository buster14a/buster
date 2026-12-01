// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the x86 forms a code generator emits mean to the compiler (#221). The encoder (x86_64_encoder.c) writes a record
// already selected and trusts it; this file says what the record does, and which record keeps the value a selector asks
// for, in tables of its own keyed by X86Form, so that X86Instruction stays the encoder's 16 bytes:
//   - Effects (X86Effects, one per covered form): which explicit operands, by encoding role (reg, rm and vvvv), the form
//     reads and writes (one both read and written is tied), the fixed registers it reads and writes besides them (div's
//     RDX:RAX, a shift's CL, push's RSP), how much of a destination register it defines and what happens to the rest (an
//     8- or 16-bit write keeps it, a 32-bit one zeroes it, SSE's scalar operations keep the rest of the XMM register, and
//     legacy SSE keeps the bits above 127), the flags it reads, defines and leaves undefined, memory (an operand read or
//     written, lea's address alone, the stack, alignment, atomicity, fences), control transfers, faults, MXCSR, and how
//     its immediate's bits become a value. A form outside the covered subset maps to a conservative record that reads and
//     writes everything, so a missing row never looks free of effects. The effects are architectural: a call's clobbers
//     are the calling convention's (#137).
//   - The immediate's contract: a selector asks for a value (an integer of the operation's width), and a form's field
//     holds bits that the form extends (x86_immediate_encodes, x86_immediate_field and x86_immediate_value). add rax, 200
//     needs an imm32: an imm8 of 0xc8 encodes, but adds -56.
//   - Operand-resolved effects (x86_instructions_effects, AVX-512, 8 records at a time; one record is a count of 1):
//     each record's registers, flags and memory read and written, as two 64-bit sets
//     (BUSTER_X86_RESOURCE_*), with what its operands decide: a memory operand's base and index, a zero idiom (xor eax,
//     eax reads nothing), a shift by an immediate (by zero, the flags stay).
//   - Form choice (x86_choose_forms, AVX-512, 32 requests at a time; one request is a count of 1): for a
//     machine operation with an immediate (a row: the operation and its width), the first of the row's candidate forms
//     whose conditions the request meets: the value's class (it fits a sign-extended imm8, an imm32, ...), the
//     destination (a register, RAX) and the flags live after it. Encodings of the same instruction come shortest first;
//     another instruction (inc for add 1, xor for mov 0, test r, r for cmp 0, a narrower test) only where the live flags
//     allow, which initialization works out from the effects (x86_flags_substitutable). Which forms the generated code
//     may use is #180's, and which sequence is faster #181's: the rows hold baseline forms only.
// Entry points: x86_semantics_initialize (builds the tables; call it once), x86_effects, x86_effects_role,
// x86_immediate_encodes, x86_immediate_field, x86_immediate_value, x86_instruction_flags, x86_flags_substitutable (and
// x86_instruction_flags_substitutable), x86_instructions_effects (and _opmasks), x86_choice_row, x86_choose_forms and
// x86_choice_instruction.
// docs/x86-semantics.md has the contract, the covered subset, how to add a form and the 9700X's numbers. Files that use
// it include it after the encoder; every function in it is static.
//
// Layout, in this order:
//   - Effects: the flags (BUSTER_X86_FLAG_*), the explicit operands' roles (BUSTER_X86_ROLE_*) and what a write does to
//     the rest of a register (BUSTER_X86_REST_*), memory (BUSTER_X86_MEMORY_EFFECT_*), the properties
//     (BUSTER_X86_EFFECT_*), the immediate's kinds (BUSTER_X86_IMMEDIATE_*), control (BUSTER_X86_CONTROL_*),
//     X86Operation, X86Effects, the covered forms (BUSTER_X86_EFFECT_ROWS, with X86Pattern), the tables
//     (x86_effects_index, x86_effects_by_form and x86_effects_records), x86_semantics_row, x86_effects and
//     x86_effects_role.
//   - The immediate's contract (x86_immediate_encodes, x86_immediate_field and x86_immediate_value) and the flags
//     (x86_instruction_flags, X86FlagEffects, x86_flags_substitutable and x86_instruction_flags_substitutable).
//   - Operand-resolved effects: BUSTER_X86_RESOURCE_*, x86_effects_rare_records (the rare records' terms) and
//     x86_instructions_effects.
//   - Form choice: the classes and the context (BUSTER_X86_CHOICE_* and BUSTER_X86_CONTEXT_*), the rows
//     (BUSTER_X86_CHOICE_SOURCES, X86ChoiceSource), X86ChoiceRow and its tables, x86_choice_row, x86_choice_classes,
//     x86_choose_forms and x86_choice_instruction.
//   - Initialization: x86_effects_slots, x86_effects_build, x86_choice_build and x86_semantics_initialize.

#include "baked.h"

// ---------------------------------------------------------------------------------------------------------------------
// Effects

// The flags, as X86Effects's masks have them: the status flags in RFLAGS's order, then DF.
#define BUSTER_X86_FLAG_CF 0x01
#define BUSTER_X86_FLAG_PF 0x02
#define BUSTER_X86_FLAG_AF 0x04
#define BUSTER_X86_FLAG_ZF 0x08
#define BUSTER_X86_FLAG_SF 0x10
#define BUSTER_X86_FLAG_OF 0x20
#define BUSTER_X86_FLAG_DF 0x40
#define BUSTER_X86_FLAGS_STATUS 0x3f
#define BUSTER_X86_FLAGS_ALL 0x7f
// What the logical instructions define (CF and OF as zero): all the status flags but AF, which they leave undefined.
#define BUSTER_X86_FLAGS_LOGICAL (BUSTER_X86_FLAGS_STATUS & ~BUSTER_X86_FLAG_AF)
// What inc and dec define: all but CF, which they keep.
#define BUSTER_X86_FLAGS_STEP (BUSTER_X86_FLAGS_STATUS & ~BUSTER_X86_FLAG_CF)
// What multiplication defines (and rotation affects): CF and OF.
#define BUSTER_X86_FLAGS_CO (BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_OF)
#define BUSTER_X86_FLAGS_SZAP (BUSTER_X86_FLAGS_STATUS & ~BUSTER_X86_FLAGS_CO)

// A general register as an implicit operand's bit (X86Effects.implicit_reads and implicit_writes).
#define BUSTER_X86_GPR(name) (1u << X86_REGISTER_##name)

// The explicit operands by encoding role, as X86Instruction has them: ModRM.reg, ModRM.rm (or a +r form's register, or
// a memory operand) and VEX.vvvv. X86Effects.operands has BUSTER_X86_ROLE_BITS bits per role: whether the form reads the
// operand and writes it (both: a tied operand), what a register write does to the rest of the register
// (BUSTER_X86_REST_*), and whether the register is a vector one (XMM, YMM or ZMM; otherwise a general register). With a
// memory operand in rm, READ and WRITE are the memory's: a load and a store (but for lea, which reads neither:
// BUSTER_X86_MEMORY_EFFECT_ADDRESS).
#define BUSTER_X86_ROLE_REG 0
#define BUSTER_X86_ROLE_RM 1
#define BUSTER_X86_ROLE_VVVV 2
#define BUSTER_X86_ROLES 3
#define BUSTER_X86_ROLE_BITS 5
#define BUSTER_X86_ROLE_READ 0x01
#define BUSTER_X86_ROLE_WRITE 0x02
#define BUSTER_X86_ROLE_REST_SHIFT 2
#define BUSTER_X86_ROLE_REST 0x0c
#define BUSTER_X86_ROLE_VECTOR 0x10
// What a register write does to the register's bits past the ones the form defines (X86Effects.write_bytes): nothing to
// keep (a 64-bit write, or a whole XMM register's); zeroes them (a 32-bit general register; movd, movq and a load of
// movss or movsd into an XMM register); keeps them (an 8- or 16-bit general register, AH among them; SSE's scalar
// operations, whose element is the low 4 or 8 bytes), so the write reads the register too; or keeps them when rm is a
// register and zeroes them when it is memory (movss's and movsd's loads). Legacy SSE forms keep the bits above 127 too
// (BUSTER_X86_EFFECT_KEEP_UPPER).
#define BUSTER_X86_REST_WHOLE 0
#define BUSTER_X86_REST_ZERO 1
#define BUSTER_X86_REST_MERGE 2
#define BUSTER_X86_REST_MERGE_IF_REGISTER 3

// X86Effects.memory: what a memory operand (in rm) is, and the memory the form reaches without one.
//   - ADDRESS: rm's address is computed (from its base and index) but not accessed: lea.
//   - ALIGNED: a memory operand must be aligned to its size or the instruction faults (legacy SSE's 16-byte operands).
//   - STACK_READ and STACK_WRITE: reads [rsp] (pop, ret; leave's [rbp]) or writes below it (push and call's [rsp - 8],
//     pushw's [rsp - 2]).
//   - ATOMIC: a memory operand is read and written in one locked access (lock, xchg with memory), which orders every
//     memory access around it.
//   - FENCE: orders memory accesses, without an operand (mfence).
//   - BIT_STRING: bt's register offset reaches past the operand, to the bit at that offset from its address.
#define BUSTER_X86_MEMORY_EFFECT_ADDRESS 0x01
#define BUSTER_X86_MEMORY_EFFECT_ALIGNED 0x02
#define BUSTER_X86_MEMORY_EFFECT_STACK_READ 0x04
#define BUSTER_X86_MEMORY_EFFECT_STACK_WRITE 0x08
#define BUSTER_X86_MEMORY_EFFECT_ATOMIC 0x10
#define BUSTER_X86_MEMORY_EFFECT_FENCE 0x20
#define BUSTER_X86_MEMORY_EFFECT_BIT_STRING 0x40
#define BUSTER_X86_MEMORY_EFFECTS_ALL 0x7f

// X86Effects.properties:
//   - FAULT: can fault without a memory operand: a divide error (div, idiv), #UD (ud2), #BP (int3). (Any memory access
//     can fault too.)
//   - ZERO_IDIOM: with the same register in its two sources (reg and rm; a VEX or EVEX form's vvvv and rm, which write
//     reg), the result is zero whatever the register held, so it reads nothing of what it writes (xor, sub and their
//     vector kin; for a general register only where the write leaves no old bits). A legacy SSE one keeps its
//     register's bits above 127 (KEEP_UPPER), which its resolved effects read.
//   - KEEP_UPPER: a legacy SSE form: a vector register it writes keeps its bits above 127. It is the top bit, bit 63 of
//     the record's first 8 bytes, which x86_instructions_effects spreads over a lane with one arithmetic shift.
//   - MXCSR: reads MXCSR's controls (rounding, DAZ and FTZ).
//   - FP_EXCEPTION: may raise floating-point exceptions (setting MXCSR's status flags, or an x87 form's in its status
//     word, or trapping if unmasked).
//   - COUNT: a shift or rotate by a count (CL, or an immediate that x86_instruction_flags reads): a count of zero (after
//     masking) leaves the flags as they were, and one other than 1 leaves OF undefined. X86Effects describes any count,
//     so it reads the flags it may keep and leaves undefined those it may change; those are kept for a count of zero, so
//     x86_flags_substitutable doesn't take them for flags nothing may rely on.
//   - ZERO_SOURCE: bsf and bsr: with a zero source the destination is undefined (Intel) or kept (AMD), so it is read.
//   - CONDITIONAL: writes its destination (cmov), or rm and RAX (cmpxchg), only under a condition; cmov's 32-bit form
//     zeroes the upper half either way, and cmpxchg's RAX keeps all of its bits when it isn't written.
//   - X87: an x87 form: reads and writes the x87's state (its registers, the stack's top and tags, and its status word,
//     whose condition codes every x87 instruction may change) and reads its control word (precision and rounding). An
//     x87 register operand (ST(i)) is part of that state, not a role. X87_CONTROL: writes the control word too (fldcw).
//   - ZERO_UPPER: zeroes the bits above 127 of ZMM0 to ZMM15 and keeps the rest (vzeroupper): reads and writes them.
//   - OPMASK_REG, OPMASK_RM and OPMASK_VVVV: the role's register is an opmask register, K0 to K7 (the initialization's,
//     from the form's operands: kmov, kand, a compare's destination). A form whose roles have none takes K1 to K7 only
//     as its record's opmask (X86Instruction.decorations), which reads it, and makes a vector destination merge into its
//     old elements unless it zeroes them.
//   - RARE: x86_effects_rare_records completes the record after its block (x86_effects_operands' byte): it reads an
//     operand that no role names (an /is4 register, in the immediate's bits 7 to 4, or a VSIB memory operand's vector
//     index, a gather's or a scatter's, which clears its opmask too), or writes a pair of opmask registers
//     (vp2intersect's). The initialization's, from the form's operands.
//   - IMPLICIT_VECTORS: reads or writes vector registers that no role names: Key Locker's XMM0 to XMM7, whose sets
//     x86_implicit_vectors gives. x86_effects_rare_records adds them, as it does RARE's operands.
#define BUSTER_X86_EFFECT_FAULT 0x0001
#define BUSTER_X86_EFFECT_ZERO_IDIOM 0x0002
#define BUSTER_X86_EFFECT_RARE 0x0004
#define BUSTER_X86_EFFECT_MXCSR 0x0008
#define BUSTER_X86_EFFECT_FP_EXCEPTION 0x0010
#define BUSTER_X86_EFFECT_COUNT 0x0020
#define BUSTER_X86_EFFECT_ZERO_SOURCE 0x0040
#define BUSTER_X86_EFFECT_CONDITIONAL 0x0080
#define BUSTER_X86_EFFECT_X87 0x0100
#define BUSTER_X86_EFFECT_X87_CONTROL 0x0200
#define BUSTER_X86_EFFECT_ZERO_UPPER 0x0400
#define BUSTER_X86_EFFECT_OPMASK(role) (0x0800u << (role))
#define BUSTER_X86_EFFECT_OPMASK_REG 0x0800
#define BUSTER_X86_EFFECT_OPMASK_RM 0x1000
#define BUSTER_X86_EFFECT_OPMASK_VVVV 0x2000
#define BUSTER_X86_EFFECT_OPMASKS (BUSTER_X86_EFFECT_OPMASK_REG | BUSTER_X86_EFFECT_OPMASK_RM | BUSTER_X86_EFFECT_OPMASK_VVVV)
#define BUSTER_X86_EFFECT_IMPLICIT_VECTORS 0x4000
#define BUSTER_X86_EFFECT_KEEP_UPPER 0x8000

// How the form's immediate becomes a value (X86Effects.kinds's low nibble; NONE without an immediate):
//   - VALUE: an integer operand: the field's bytes sign-extended to the form's width (an imm8 in add rax, imm8 is -128
//     to 127; an imm32 in a 32-bit form is any 32-bit pattern).
//   - COUNT: a shift's or rotate's count: the field masked to 5 bits, or 6 for a 64-bit operand.
//   - BIT: bt's bit index: the field masked to the width's bits.
//   - CONTROL: bits the instruction decodes, the field as an unsigned number: ret's byte count, roundsd's mode, cmpsd's
//     predicate.
#define BUSTER_X86_IMMEDIATE_NONE 0
#define BUSTER_X86_IMMEDIATE_VALUE 1
#define BUSTER_X86_IMMEDIATE_COUNT 2
#define BUSTER_X86_IMMEDIATE_BIT 3
#define BUSTER_X86_IMMEDIATE_CONTROL 4

// Where control goes (X86Effects.kinds's high nibble): on (NONE), to a jump's target, to a conditional branch's target
// or on, to a call's target and back, to the return address, to a trap's handler (int3, ud2), or anywhere (an uncovered
// form).
#define BUSTER_X86_CONTROL_NONE 0
#define BUSTER_X86_CONTROL_JUMP 1
#define BUSTER_X86_CONTROL_BRANCH 2
#define BUSTER_X86_CONTROL_CALL 3
#define BUSTER_X86_CONTROL_RETURN 4
#define BUSTER_X86_CONTROL_TRAP 5
#define BUSTER_X86_CONTROL_UNKNOWN 6

// What a covered form computes, for its consumers to group forms by (and the form choice's rows).
typedef enum X86Operation
{
    X86_OPERATION_NONE,
    // The arithmetic group, in its ModRM digits' order.
    X86_OPERATION_ADD,
    X86_OPERATION_OR,
    X86_OPERATION_ADC,
    X86_OPERATION_SBB,
    X86_OPERATION_AND,
    X86_OPERATION_SUB,
    X86_OPERATION_XOR,
    X86_OPERATION_CMP,
    X86_OPERATION_TEST,
    X86_OPERATION_MOV,
    X86_OPERATION_MOVZX,
    // movsx and movsxd.
    X86_OPERATION_MOVSX,
    X86_OPERATION_LEA,
    X86_OPERATION_XCHG,
    X86_OPERATION_NOT,
    X86_OPERATION_NEG,
    X86_OPERATION_INC,
    X86_OPERATION_DEC,
    X86_OPERATION_MUL,
    // The one-operand form (RDX:RAX), the two-operand one and the one with an immediate.
    X86_OPERATION_IMUL,
    X86_OPERATION_DIV,
    X86_OPERATION_IDIV,
    X86_OPERATION_ROL,
    X86_OPERATION_ROR,
    X86_OPERATION_SHL,
    X86_OPERATION_SHR,
    X86_OPERATION_SAR,
    X86_OPERATION_PUSH,
    X86_OPERATION_POP,
    X86_OPERATION_CALL,
    X86_OPERATION_JMP,
    X86_OPERATION_JCC,
    X86_OPERATION_SETCC,
    X86_OPERATION_CMOVCC,
    X86_OPERATION_RET,
    X86_OPERATION_LEAVE,
    // cbw, cwde and cdqe: the accumulator's lower half sign-extended into it.
    X86_OPERATION_SIGN_EXTEND,
    // cwd, cdq and cqo: the accumulator's sign into RDX (EDX, DX).
    X86_OPERATION_SIGN_SPLIT,
    // nop and its multi-byte forms, and pause (#1059), a spin loop's hint that changes no state.
    X86_OPERATION_NOP,
    // int3 and ud2.
    X86_OPERATION_TRAP,
    X86_OPERATION_ENDBR,
    // mfence, lfence and sfence (#1059: each a whole fence to the effects' consumers, which keep memory accesses on
    // their sides), and serialize.
    X86_OPERATION_FENCE,
    X86_OPERATION_BSWAP,
    X86_OPERATION_BT,
    X86_OPERATION_BSF,
    X86_OPERATION_BSR,
    X86_OPERATION_TZCNT,
    X86_OPERATION_LZCNT,
    X86_OPERATION_POPCNT,
    X86_OPERATION_CMPXCHG,
    X86_OPERATION_XADD,
    // SSE and SSE2, and SSE4.1's roundss and roundsd: movss and movsd.
    X86_OPERATION_FMOVE,
    X86_OPERATION_FADD,
    X86_OPERATION_FSUB,
    X86_OPERATION_FMUL,
    X86_OPERATION_FDIV,
    X86_OPERATION_FMIN,
    X86_OPERATION_FMAX,
    X86_OPERATION_FSQRT,
    X86_OPERATION_FROUND,
    // ucomiss and ucomisd, comiss and comisd (which signal on a quiet NaN too), and cmpss and cmpsd (a mask).
    X86_OPERATION_FCOMPARE,
    X86_OPERATION_FCOMPARE_SIGNALING,
    X86_OPERATION_FCOMPARE_MASK,
    // cvtsi2ss and cvtsi2sd, cvttss2si and cvttsd2si, and cvtss2sd and cvtsd2ss.
    X86_OPERATION_INT_TO_FLOAT,
    X86_OPERATION_FLOAT_TO_INT,
    X86_OPERATION_FLOAT_TO_FLOAT,
    // movd and movq, between general and XMM registers or memory, or between XMM registers.
    X86_OPERATION_MOVD,
    // movaps, movups, movapd, movupd, movdqa and movdqu.
    X86_OPERATION_VECTOR_MOVE,
    X86_OPERATION_VECTOR_AND,
    X86_OPERATION_VECTOR_ANDN,
    X86_OPERATION_VECTOR_OR,
    X86_OPERATION_VECTOR_XOR,
    X86_OPERATION_SHLD,
    X86_OPERATION_SHRD,
    // vzeroupper.
    X86_OPERATION_ZERO_UPPER,
    // stmxcsr.
    X86_OPERATION_STORE_MXCSR,
    // The x87: fld, fild and the constants (fldz, fld1); fst, fstp, fist and fistp; the arithmetic (fadd, fsub, fsubr,
    // fmul, fdiv and fdivr, with a pop or without, fchs and fabs); fcmovcc; fcomi, fcomip, fucomi and fucomip, which
    // set EFLAGS; and fldcw and fnstcw.
    X86_OPERATION_X87_LOAD,
    X86_OPERATION_X87_STORE,
    X86_OPERATION_X87_ARITHMETIC,
    X86_OPERATION_X87_CMOVCC,
    X86_OPERATION_X87_EXCHANGE,
    X86_OPERATION_X87_COMPARE,
    X86_OPERATION_X87_CONTROL,
    // The VEX and EVEX forms of the front end's X86 rows (#760), by kind: integer arithmetic on elements (add, sub,
    // multiply, averages, horizontal sums, sum of differences, conflict detection, the bits' multishift, and the
    // accumulating dot products and multiply-adds); vpternlog's bitwise function; shifts and rotates of elements; moves
    // of elements and lanes within and between registers (permutes, shuffles, alignment, broadcasts, inserts, extracts,
    // packs and narrowing moves, compresses and expands); compares into an opmask or a vector; a vector's signs, bytes or
    // bits into a general or opmask register; vpblendvb's, vblendvps's and vblendvpd's selects by a register's signs;
    // gathers and scatters; AES rounds and GF(2^8) transforms; the opmask registers' moves and arithmetic; BMI's bit
    // fields (andn, bextr, bzhi, pdep, pext); the instruction prefetches, and the data ones (prefetch, prefetchw,
    // prefetchnta, prefetcht0 to prefetcht2 and prefetchwt1, #1059); the fused multiply-adds (FMA's, AVX512-FP16's
    // complex ones) and AVX512BF16's dot product; the approximations of reciprocals and reciprocal square roots
    // (rcp, rsqrt and their 14-bit and half-precision forms); getexp's exponent and scalef's scaling; vptest's, vtestps's,
    // vtestpd's, kortest's and ktest's tests into the flags; and an opmask register's bits into a vector's elements
    // (vpmovm2b and its kin).
    X86_OPERATION_VECTOR_ARITHMETIC,
    X86_OPERATION_VECTOR_LOGIC,
    X86_OPERATION_VECTOR_SHIFT,
    X86_OPERATION_VECTOR_SHUFFLE,
    X86_OPERATION_VECTOR_COMPARE,
    X86_OPERATION_VECTOR_TO_MASK,
    X86_OPERATION_VECTOR_BLEND,
    X86_OPERATION_VECTOR_GATHER,
    X86_OPERATION_VECTOR_SCATTER,
    X86_OPERATION_VECTOR_CRYPTO,
    X86_OPERATION_OPMASK,
    X86_OPERATION_BIT_FIELD,
    X86_OPERATION_PREFETCH,
    X86_OPERATION_FMA,
    X86_OPERATION_FAPPROXIMATE,
    X86_OPERATION_FSCALE,
    X86_OPERATION_VECTOR_TEST,
    X86_OPERATION_MASK_TO_VECTOR,
    // An instruction on state the effects don't model, beside its operands, flags and memory (the extensions' x86 rows,
    // c_check_program_x86.c): a transaction's (xend, xtest, xsusldtrk, xresldtrk), the user interrupts' flag and their
    // sending (clui, stui, testui, senduipi), the tiles' configuration (ldtilecfg, sttilecfg, tilerelease), a monitor's
    // address (umonitor), LWP's control block (llwpcb, slwpcb), trace packets (ptwrite), enqueued commands (enqcmd and
    // enqcmds, whose destination is a device's) and MSRs (urdmsr, uwrmsr).
    X86_OPERATION_SYSTEM,
    X86_OPERATION_COUNT,
} X86Operation;

// A form's effects, 16 bytes: x86_effects's answer.
typedef struct X86Effects X86Effects;
struct X86Effects
{
    // General registers read and written besides the explicit operands: RAX = bit 0 ... R15 = bit 15. An implicit write
    // of a form narrower than 4 bytes (width) keeps the register's other bits, so the register is a read too.
    uint16_t implicit_reads;
    uint16_t implicit_writes;
    // BUSTER_X86_ROLE_BITS per role, BUSTER_X86_ROLE_REG's first (x86_effects_role).
    uint16_t operands;
    // BUSTER_X86_EFFECT_*.
    uint16_t properties;
    // The flags (BUSTER_X86_FLAG_*) read, written with a defined value, and changed to an undefined one (or maybe kept:
    // nothing after the instruction may rely on them). A status flag in none of the three is kept.
    uint8_t flags_read;
    uint8_t flags_written;
    uint8_t flags_undefined;
    // BUSTER_X86_MEMORY_EFFECT_*.
    uint8_t memory;
    // X86Operation, X86_OPERATION_NONE for an uncovered form.
    uint8_t operation;
    // The operation's operand size in bytes: an integer form's (the destination register's for movzx, movsx, lea and
    // cvttsd2si), a floating-point one's element (its memory operand's size).
    uint8_t width;
    // How many bytes of a destination register the form defines, the rest as BUSTER_X86_REST_* says; 0 without one.
    uint8_t write_bytes;
    // The immediate's kind (BUSTER_X86_IMMEDIATE_*) in the low nibble and control (BUSTER_X86_CONTROL_*) in the high one.
    uint8_t kinds;
};
_Static_assert(sizeof(X86Effects) == 16, "a form's effects are one XMM register");

// How a form accesses the operands its syntax lists, in that order (the syntax's ACC and CL are the implicit RAX and
// RCX): MODIFY reads and writes the first and reads the rest (add, cmov, a shift's count), READ reads them all (cmp,
// push, a branch through a register), MOVE writes the first and reads the rest (mov, lea, setcc, pop), SWAP reads and
// writes them all (xchg, xadd), and NONE touches none (a multi-byte nop's operand isn't accessed).
typedef enum X86Pattern
{
    X86_PATTERN_NONE,
    X86_PATTERN_MODIFY,
    X86_PATTERN_READ,
    X86_PATTERN_MOVE,
    X86_PATTERN_SWAP,
} X86Pattern;

// A vector destination's write in an effects row: the rest's kind (BUSTER_X86_REST_*) and the bytes defined (to 64).
#define BUSTER_X86_VECTOR_WRITE(rest, bytes) ((BUSTER_X86_REST_##rest) << 8 | (bytes))

#define BUSTER_X86_SHIFT_EFFECTS(X, N, written_1, undefined_1, affected) \
    X(N##_RM8_1, N##_RM64_1, N, MODIFY, 0, 0, 0, written_1, undefined_1, 0, 0, 0, NONE, NONE, 0) \
    X(N##_RM8_CL, N##_RM64_CL, N, MODIFY, 0, 0, affected, 0, affected, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_COUNT) \
    X(N##_RM8_IMM8, N##_RM64_IMM8, N, MODIFY, 0, 0, affected, 0, affected, 0, 0, 0, COUNT, NONE, BUSTER_X86_EFFECT_COUNT)

// A condition's jumps, setcc and cmovs, reading the flags the condition tests.
#define BUSTER_X86_CONDITION_EFFECTS(X, CC, flags) \
    X(J##CC##_REL8, J##CC##_REL32, JCC, NONE, 0, 0, flags, 0, 0, 0, 0, 0, NONE, BRANCH, 0) \
    X(SET##CC##_RM8, SET##CC##_RM8, SETCC, MOVE, 0, 0, flags, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(CMOV##CC##_R16_RM16, CMOV##CC##_R64_RM64, CMOVCC, MODIFY, 0, 0, flags, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_CONDITIONAL)

// An x87 conditional move, fcmovcc ST(0), ST(i), reading the flags its condition tests.
#define BUSTER_X86_X87_FCMOV_EFFECTS(X, CC, flags) \
    X(FCMOV##CC##_ST0_ST, FCMOV##CC##_ST0_ST, X87_CMOVCC, NONE, 0, 0, flags, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_X87_EXCEPTIONS)

// An x87 form that may raise an x87 exception: one that computes, converts, compares, or loads or stores a register of
// the stack, whose underflow or overflow is one (but fnstcw and fldcw).
#define BUSTER_X86_X87_EXCEPTIONS (BUSTER_X86_EFFECT_X87 | BUSTER_X86_EFFECT_FP_EXCEPTION)

// The locked arithmetic on memory: the unlocked group's effects, atomic.
#define BUSTER_X86_LOCKED_EFFECTS(X, N, read, written, undefined) \
    X(LOCK_##N##_M8_R8, LOCK_##N##_M64_IMM8, N, MODIFY, 0, 0, read, written, undefined, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, VALUE, NONE, 0)

// Legacy SSE: an operation on a scalar's low element (the rest of the destination kept), 4 or 8 bytes.
#define BUSTER_X86_SSE_SCALAR_EFFECTS(X, form, operation, pattern, bytes) \
    X(form, form, operation, pattern, 0, BUSTER_X86_VECTOR_WRITE(MERGE, bytes), 0, 0, 0, 0, 0, 0, NONE, NONE, \
      BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION | BUSTER_X86_EFFECT_KEEP_UPPER)

// Legacy SSE's bitwise operations on whole registers, with an aligned 16-byte memory operand.
#define BUSTER_X86_SSE_LOGIC_EFFECTS(X, form, operation, properties) \
    X(form, form, operation, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, \
      BUSTER_X86_EFFECT_KEEP_UPPER | (properties))

// The covered forms, in runs of consecutive X86Forms that share their meaning: X(first, last, operation, pattern, width,
// vector, flags read, written, undefined, implicit reads, implicit writes, memory, immediate, control, properties), for
// the forms first to last:
//   - pattern: X86Pattern;
//   - width: the operation's operand size, or 0 for the destination general register's size, or without one the form's
//     operand_bytes;
//   - vector: a vector destination's write (BUSTER_X86_VECTOR_WRITE), or 0;
//   - implicit reads and writes: BUSTER_X86_GPR masks, which the syntax's ACC and CL add to;
//   - memory: BUSTER_X86_MEMORY_EFFECT_* bits; immediate: BUSTER_X86_IMMEDIATE_*, for the forms with one; control:
//     BUSTER_X86_CONTROL_*; properties: BUSTER_X86_EFFECT_* bits (a zero idiom only where the destination keeps no old
//     bits: initialization drops it from the 8- and 16-bit forms).
// The flags follow Intel's and AMD's manuals, taking the union where they differ (bt's ZF, which Intel keeps and AMD
// leaves undefined, is undefined). docs/x86-semantics.md lists the subset; test-x86-semantics executes every row.
#define BUSTER_X86_EFFECT_ROWS(X) \
    X(ADD_RM8_R8, ADD_RM64_IMM8, ADD, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, VALUE, NONE, 0) \
    X(OR_RM8_R8, OR_RM64_IMM8, OR, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_LOGICAL, BUSTER_X86_FLAG_AF, 0, 0, 0, VALUE, NONE, 0) \
    X(ADC_RM8_R8, ADC_RM64_IMM8, ADC, MODIFY, 0, 0, BUSTER_X86_FLAG_CF, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, VALUE, NONE, 0) \
    X(SBB_RM8_R8, SBB_RM64_IMM8, SBB, MODIFY, 0, 0, BUSTER_X86_FLAG_CF, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, VALUE, NONE, 0) \
    X(AND_RM8_R8, AND_RM64_IMM8, AND, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_LOGICAL, BUSTER_X86_FLAG_AF, 0, 0, 0, VALUE, NONE, 0) \
    X(SUB_RM8_R8, SUB_RM64_IMM8, SUB, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, VALUE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(XOR_RM8_R8, XOR_RM64_IMM8, XOR, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_LOGICAL, BUSTER_X86_FLAG_AF, 0, 0, 0, VALUE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(CMP_RM8_R8, CMP_RM64_IMM8, CMP, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, VALUE, NONE, 0) \
    X(MOV_RM8_R8, MOV_RM64_IMM32, MOV, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, VALUE, NONE, 0) \
    X(MOVZX_R16_RM8, MOVZX_R64_RM16, MOVZX, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(MOVSX_R16_RM8, MOVSXD_R64_RM32, MOVSX, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(LEA_R16_M, LEA_R64_M, LEA, MOVE, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ADDRESS, NONE, NONE, 0) \
    X(TEST_RM8_R8, TEST_RAX_IMM32, TEST, READ, 0, 0, 0, BUSTER_X86_FLAGS_LOGICAL, BUSTER_X86_FLAG_AF, 0, 0, 0, VALUE, NONE, 0) \
    X(XCHG_RM8_R8, XCHG_RM64_R64, XCHG, SWAP, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    X(NOT_RM8, NOT_RM64, NOT, MODIFY, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(NEG_RM8, NEG_RM64, NEG, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, 0) \
    X(MUL_RM8, MUL_RM8, MUL, READ, 0, 0, 0, BUSTER_X86_FLAGS_CO, BUSTER_X86_FLAGS_SZAP, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX), 0, NONE, NONE, 0) \
    X(MUL_RM16, MUL_RM64, MUL, READ, 0, 0, 0, BUSTER_X86_FLAGS_CO, BUSTER_X86_FLAGS_SZAP, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX) | BUSTER_X86_GPR(RDX), 0, NONE, NONE, 0) \
    X(IMUL_RM8, IMUL_RM8, IMUL, READ, 0, 0, 0, BUSTER_X86_FLAGS_CO, BUSTER_X86_FLAGS_SZAP, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX), 0, NONE, NONE, 0) \
    X(IMUL_RM16, IMUL_RM64, IMUL, READ, 0, 0, 0, BUSTER_X86_FLAGS_CO, BUSTER_X86_FLAGS_SZAP, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX) | BUSTER_X86_GPR(RDX), 0, NONE, NONE, 0) \
    X(DIV_RM8, DIV_RM8, DIV, READ, 0, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX), 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(DIV_RM16, DIV_RM64, DIV, READ, 0, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, BUSTER_X86_GPR(RAX) | BUSTER_X86_GPR(RDX), BUSTER_X86_GPR(RAX) | BUSTER_X86_GPR(RDX), 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(IDIV_RM8, IDIV_RM8, IDIV, READ, 0, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX), 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(IDIV_RM16, IDIV_RM64, IDIV, READ, 0, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, BUSTER_X86_GPR(RAX) | BUSTER_X86_GPR(RDX), BUSTER_X86_GPR(RAX) | BUSTER_X86_GPR(RDX), 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(INC_RM8, INC_RM64, INC, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_STEP, 0, 0, 0, 0, NONE, NONE, 0) \
    X(DEC_RM8, DEC_RM64, DEC, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_STEP, 0, 0, 0, 0, NONE, NONE, 0) \
    X(IMUL_R16_RM16, IMUL_R64_RM64, IMUL, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_CO, BUSTER_X86_FLAGS_SZAP, 0, 0, 0, NONE, NONE, 0) \
    X(IMUL_R16_RM16_IMM8, IMUL_R64_RM64_IMM32, IMUL, MOVE, 0, 0, 0, BUSTER_X86_FLAGS_CO, BUSTER_X86_FLAGS_SZAP, 0, 0, 0, VALUE, NONE, 0) \
    BUSTER_X86_SHIFT_EFFECTS(X, ROL, BUSTER_X86_FLAGS_CO, 0, BUSTER_X86_FLAGS_CO) \
    BUSTER_X86_SHIFT_EFFECTS(X, ROR, BUSTER_X86_FLAGS_CO, 0, BUSTER_X86_FLAGS_CO) \
    BUSTER_X86_SHIFT_EFFECTS(X, SHL, BUSTER_X86_FLAGS_LOGICAL, BUSTER_X86_FLAG_AF, BUSTER_X86_FLAGS_STATUS) \
    BUSTER_X86_SHIFT_EFFECTS(X, SHR, BUSTER_X86_FLAGS_LOGICAL, BUSTER_X86_FLAG_AF, BUSTER_X86_FLAGS_STATUS) \
    BUSTER_X86_SHIFT_EFFECTS(X, SAR, BUSTER_X86_FLAGS_LOGICAL, BUSTER_X86_FLAG_AF, BUSTER_X86_FLAGS_STATUS) \
    X(PUSH_R64, PUSH_R64, PUSH, READ, 8, 0, 0, 0, 0, BUSTER_X86_GPR(RSP), BUSTER_X86_GPR(RSP), BUSTER_X86_MEMORY_EFFECT_STACK_WRITE, NONE, NONE, 0) \
    X(POP_R64, POP_R64, POP, MOVE, 8, 0, 0, 0, 0, BUSTER_X86_GPR(RSP), BUSTER_X86_GPR(RSP), BUSTER_X86_MEMORY_EFFECT_STACK_READ, NONE, NONE, 0) \
    X(PUSH_RM64, PUSH_RM64, PUSH, READ, 8, 0, 0, 0, 0, BUSTER_X86_GPR(RSP), BUSTER_X86_GPR(RSP), BUSTER_X86_MEMORY_EFFECT_STACK_WRITE, NONE, NONE, 0) \
    X(POP_RM64, POP_RM64, POP, MOVE, 8, 0, 0, 0, 0, BUSTER_X86_GPR(RSP), BUSTER_X86_GPR(RSP), BUSTER_X86_MEMORY_EFFECT_STACK_READ, NONE, NONE, 0) \
    X(PUSH_IMM8, PUSH_IMM32, PUSH, READ, 8, 0, 0, 0, 0, BUSTER_X86_GPR(RSP), BUSTER_X86_GPR(RSP), BUSTER_X86_MEMORY_EFFECT_STACK_WRITE, VALUE, NONE, 0) \
    X(PUSHW_IMM16, PUSHW_IMM8, PUSH, READ, 2, 0, 0, 0, 0, BUSTER_X86_GPR(RSP), BUSTER_X86_GPR(RSP), BUSTER_X86_MEMORY_EFFECT_STACK_WRITE, VALUE, NONE, 0) \
    X(CALL_REL32, CALL_RM64, CALL, READ, 8, 0, 0, 0, 0, BUSTER_X86_GPR(RSP), BUSTER_X86_GPR(RSP), BUSTER_X86_MEMORY_EFFECT_STACK_WRITE, NONE, CALL, 0) \
    X(JMP_REL8, JMP_RM64, JMP, READ, 8, 0, 0, 0, 0, 0, 0, 0, NONE, JUMP, 0) \
    BUSTER_X86_CONDITION_EFFECTS(X, O, BUSTER_X86_FLAG_OF) \
    BUSTER_X86_CONDITION_EFFECTS(X, NO, BUSTER_X86_FLAG_OF) \
    BUSTER_X86_CONDITION_EFFECTS(X, B, BUSTER_X86_FLAG_CF) \
    BUSTER_X86_CONDITION_EFFECTS(X, AE, BUSTER_X86_FLAG_CF) \
    BUSTER_X86_CONDITION_EFFECTS(X, E, BUSTER_X86_FLAG_ZF) \
    BUSTER_X86_CONDITION_EFFECTS(X, NE, BUSTER_X86_FLAG_ZF) \
    BUSTER_X86_CONDITION_EFFECTS(X, BE, BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_ZF) \
    BUSTER_X86_CONDITION_EFFECTS(X, A, BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_ZF) \
    BUSTER_X86_CONDITION_EFFECTS(X, S, BUSTER_X86_FLAG_SF) \
    BUSTER_X86_CONDITION_EFFECTS(X, NS, BUSTER_X86_FLAG_SF) \
    BUSTER_X86_CONDITION_EFFECTS(X, P, BUSTER_X86_FLAG_PF) \
    BUSTER_X86_CONDITION_EFFECTS(X, NP, BUSTER_X86_FLAG_PF) \
    BUSTER_X86_CONDITION_EFFECTS(X, L, BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_OF) \
    BUSTER_X86_CONDITION_EFFECTS(X, GE, BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_OF) \
    BUSTER_X86_CONDITION_EFFECTS(X, LE, BUSTER_X86_FLAG_ZF | BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_OF) \
    BUSTER_X86_CONDITION_EFFECTS(X, G, BUSTER_X86_FLAG_ZF | BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_OF) \
    X(RET, RET_IMM16, RET, NONE, 8, 0, 0, 0, 0, BUSTER_X86_GPR(RSP), BUSTER_X86_GPR(RSP), BUSTER_X86_MEMORY_EFFECT_STACK_READ, CONTROL, RETURN, 0) \
    X(NOP, NOP_RM32, NOP, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(CLD, CLD, NOP, NONE, 0, 0, 0, BUSTER_X86_FLAG_DF, 0, 0, 0, 0, NONE, NONE, 0) \
    X(INT3, INT3, TRAP, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, TRAP, BUSTER_X86_EFFECT_FAULT) \
    X(UD2, UD2, TRAP, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, TRAP, BUSTER_X86_EFFECT_FAULT) \
    X(LEAVE, LEAVE, LEAVE, NONE, 8, 0, 0, 0, 0, BUSTER_X86_GPR(RBP), BUSTER_X86_GPR(RSP) | BUSTER_X86_GPR(RBP), BUSTER_X86_MEMORY_EFFECT_STACK_READ, NONE, NONE, 0) \
    X(CBW, CBW, SIGN_EXTEND, NONE, 2, 0, 0, 0, 0, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX), 0, NONE, NONE, 0) \
    X(CWDE, CWDE, SIGN_EXTEND, NONE, 4, 0, 0, 0, 0, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX), 0, NONE, NONE, 0) \
    X(CDQE, CDQE, SIGN_EXTEND, NONE, 8, 0, 0, 0, 0, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX), 0, NONE, NONE, 0) \
    X(CWD, CWD, SIGN_SPLIT, NONE, 2, 0, 0, 0, 0, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RDX), 0, NONE, NONE, 0) \
    X(CDQ, CDQ, SIGN_SPLIT, NONE, 4, 0, 0, 0, 0, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RDX), 0, NONE, NONE, 0) \
    X(CQO, CQO, SIGN_SPLIT, NONE, 8, 0, 0, 0, 0, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RDX), 0, NONE, NONE, 0) \
    X(ENDBR64, ENDBR64, ENDBR, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(MFENCE, MFENCE, FENCE, NONE, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_FENCE, NONE, NONE, 0) \
    X(LFENCE, SFENCE, FENCE, NONE, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_FENCE, NONE, NONE, 0) \
    X(PAUSE, PAUSE, NOP, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(PREFETCH_M8, PREFETCHWT1_M8, PREFETCH, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(BSWAP_R32, BSWAP_R64, BSWAP, MODIFY, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(BT_RM16_R16, BT_RM16_R16, BT, READ, 0, 0, 0, BUSTER_X86_FLAG_CF, BUSTER_X86_FLAGS_STEP, 0, 0, BUSTER_X86_MEMORY_EFFECT_BIT_STRING, NONE, NONE, 0) \
    X(BT_RM16_IMM8, BT_RM16_IMM8, BT, READ, 0, 0, 0, BUSTER_X86_FLAG_CF, BUSTER_X86_FLAGS_STEP, 0, 0, 0, BIT, NONE, 0) \
    X(BT_RM32_R32, BT_RM64_R64, BT, READ, 0, 0, 0, BUSTER_X86_FLAG_CF, BUSTER_X86_FLAGS_STEP, 0, 0, BUSTER_X86_MEMORY_EFFECT_BIT_STRING, NONE, NONE, 0) \
    X(BT_RM32_IMM8, BT_RM64_IMM8, BT, READ, 0, 0, 0, BUSTER_X86_FLAG_CF, BUSTER_X86_FLAGS_STEP, 0, 0, 0, BIT, NONE, 0) \
    X(BSF_R16_RM16, BSF_R64_RM64, BSF, MODIFY, 0, 0, 0, BUSTER_X86_FLAG_ZF, BUSTER_X86_FLAGS_STATUS & ~BUSTER_X86_FLAG_ZF, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_SOURCE) \
    X(BSR_R16_RM16, BSR_R64_RM64, BSR, MODIFY, 0, 0, 0, BUSTER_X86_FLAG_ZF, BUSTER_X86_FLAGS_STATUS & ~BUSTER_X86_FLAG_ZF, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_SOURCE) \
    X(TZCNT_R16_RM16, TZCNT_R64_RM64, TZCNT, MOVE, 0, 0, 0, BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_ZF, (BUSTER_X86_FLAGS_SZAP & ~BUSTER_X86_FLAG_ZF) | BUSTER_X86_FLAG_OF, 0, 0, 0, NONE, NONE, 0) \
    X(LZCNT_R16_RM16, LZCNT_R64_RM64, LZCNT, MOVE, 0, 0, 0, BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_ZF, (BUSTER_X86_FLAGS_SZAP & ~BUSTER_X86_FLAG_ZF) | BUSTER_X86_FLAG_OF, 0, 0, 0, NONE, NONE, 0) \
    X(POPCNT_R16_RM16, POPCNT_R64_RM64, POPCNT, MOVE, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, 0) \
    X(LOCK_CMPXCHG_M8_R8, LOCK_CMPXCHG_M64_R64, CMPXCHG, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX), BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, BUSTER_X86_EFFECT_CONDITIONAL) \
    X(LOCK_XCHG_M8_R8, LOCK_XCHG_M64_R64, XCHG, SWAP, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    X(LOCK_XADD_M8_R8, LOCK_XADD_M64_R64, XADD, SWAP, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    BUSTER_X86_LOCKED_EFFECTS(X, ADD, 0, BUSTER_X86_FLAGS_STATUS, 0) \
    BUSTER_X86_LOCKED_EFFECTS(X, OR, 0, BUSTER_X86_FLAGS_LOGICAL, BUSTER_X86_FLAG_AF) \
    BUSTER_X86_LOCKED_EFFECTS(X, ADC, BUSTER_X86_FLAG_CF, BUSTER_X86_FLAGS_STATUS, 0) \
    BUSTER_X86_LOCKED_EFFECTS(X, SBB, BUSTER_X86_FLAG_CF, BUSTER_X86_FLAGS_STATUS, 0) \
    BUSTER_X86_LOCKED_EFFECTS(X, AND, 0, BUSTER_X86_FLAGS_LOGICAL, BUSTER_X86_FLAG_AF) \
    BUSTER_X86_LOCKED_EFFECTS(X, SUB, 0, BUSTER_X86_FLAGS_STATUS, 0) \
    BUSTER_X86_LOCKED_EFFECTS(X, XOR, 0, BUSTER_X86_FLAGS_LOGICAL, BUSTER_X86_FLAG_AF) \
    X(LOCK_INC_M8, LOCK_INC_M64, INC, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_STEP, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    X(LOCK_DEC_M8, LOCK_DEC_M64, DEC, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_STEP, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    X(LOCK_NOT_M8, LOCK_NOT_M64, NOT, MODIFY, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    X(LOCK_NEG_M8, LOCK_NEG_M64, NEG, MODIFY, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    X(MOVSS_X_XM32, MOVSS_X_XM32, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(MERGE_IF_REGISTER, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVSS_XM32_X, MOVSS_XM32_X, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(MERGE, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVSD_X_XM64, MOVSD_X_XM64, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(MERGE_IF_REGISTER, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVSD_XM64_X, MOVSD_XM64_X, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(MERGE, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVHPS_X_M64, MOVHPS_X_M64, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, ADDSS_X_XM32, FADD, MODIFY, 4) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, ADDSD_X_XM64, FADD, MODIFY, 8) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, MULSS_X_XM32, FMUL, MODIFY, 4) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, MULSD_X_XM64, FMUL, MODIFY, 8) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, SUBSS_X_XM32, FSUB, MODIFY, 4) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, SUBSD_X_XM64, FSUB, MODIFY, 8) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, MINSS_X_XM32, FMIN, MODIFY, 4) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, MINSD_X_XM64, FMIN, MODIFY, 8) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, DIVSS_X_XM32, FDIV, MODIFY, 4) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, DIVSD_X_XM64, FDIV, MODIFY, 8) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, MAXSS_X_XM32, FMAX, MODIFY, 4) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, MAXSD_X_XM64, FMAX, MODIFY, 8) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, SQRTSS_X_XM32, FSQRT, MOVE, 4) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, SQRTSD_X_XM64, FSQRT, MOVE, 8) \
    X(UCOMISS_X_XM32, UCOMISD_X_XM64, FCOMPARE, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(COMISS_X_XM32, COMISD_X_XM64, FCOMPARE_SIGNALING, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, CVTSI2SS_X_RM32, INT_TO_FLOAT, MOVE, 4) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, CVTSI2SS_X_RM64, INT_TO_FLOAT, MOVE, 4) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, CVTSI2SD_X_RM32, INT_TO_FLOAT, MOVE, 8) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, CVTSI2SD_X_RM64, INT_TO_FLOAT, MOVE, 8) \
    X(CVTTSS2SI_R32_XM32, CVTTSD2SI_R64_XM64, FLOAT_TO_INT, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, CVTSS2SD_X_XM32, FLOAT_TO_FLOAT, MOVE, 8) \
    BUSTER_X86_SSE_SCALAR_EFFECTS(X, CVTSD2SS_X_XM64, FLOAT_TO_FLOAT, MOVE, 4) \
    X(MOVAPS_X_XM, MOVAPS_XM_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVUPS_X_XM, MOVUPS_XM_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVAPD_X_XM, MOVAPD_XM_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVUPD_X_XM, MOVUPD_XM_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVDQA_X_XM, MOVDQA_XM_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVDQU_X_XM, MOVDQU_XM_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, XORPS_X_XM128, VECTOR_XOR, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, XORPD_X_XM128, VECTOR_XOR, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, ANDPS_X_XM128, VECTOR_AND, 0) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, ANDPD_X_XM128, VECTOR_AND, 0) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, ANDNPS_X_XM128, VECTOR_ANDN, 0) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, ORPS_X_XM128, VECTOR_OR, 0) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, PXOR_X_XM128, VECTOR_XOR, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, PAND_X_XM128, VECTOR_AND, 0) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, PANDN_X_XM128, VECTOR_ANDN, 0) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, POR_X_XM128, VECTOR_OR, 0) \
    X(MOVD_X_RM32, MOVD_X_RM32, MOVD, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVD_RM32_X, MOVD_RM32_X, MOVD, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(MOVQ_X_RM64, MOVQ_X_RM64, MOVD, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVQ_RM64_X, MOVQ_RM64_X, MOVD, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(MOVQ_X_XM64, MOVQ_XM64_X, MOVD, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(ROUNDSS_X_XM32_IMM8, ROUNDSS_X_XM32_IMM8, FROUND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(MERGE, 4), 0, 0, 0, 0, 0, 0, CONTROL, NONE, \
      BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION | BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(ROUNDSD_X_XM64_IMM8, ROUNDSD_X_XM64_IMM8, FROUND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(MERGE, 8), 0, 0, 0, 0, 0, 0, CONTROL, NONE, \
      BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION | BUSTER_X86_EFFECT_KEEP_UPPER) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, ANDNPD_X_XM128, VECTOR_ANDN, 0) \
    BUSTER_X86_SSE_LOGIC_EFFECTS(X, ORPD_X_XM128, VECTOR_OR, 0) \
    X(CMPSS_X_XM32_IMM8, CMPSS_X_XM32_IMM8, FCOMPARE_MASK, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(MERGE, 4), 0, 0, 0, 0, 0, 0, CONTROL, NONE, \
      BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION | BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(CMPSD_X_XM64_IMM8, CMPSD_X_XM64_IMM8, FCOMPARE_MASK, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(MERGE, 8), 0, 0, 0, 0, 0, 0, CONTROL, NONE, \
      BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION | BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(STMXCSR_M32, STMXCSR_M32, STORE_MXCSR, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(SHLD_RM32_R32_IMM8, SHLD_RM64_R64_IMM8, SHLD, MODIFY, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, COUNT, NONE, BUSTER_X86_EFFECT_COUNT) \
    X(SHLD_RM32_R32_CL, SHLD_RM64_R64_CL, SHLD, MODIFY, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_COUNT) \
    X(SHRD_RM32_R32_IMM8, SHRD_RM64_R64_IMM8, SHRD, MODIFY, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, COUNT, NONE, BUSTER_X86_EFFECT_COUNT) \
    X(SHRD_RM32_R32_CL, SHRD_RM64_R64_CL, SHRD, MODIFY, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_COUNT) \
    X(VMOVDQU_X_XM128, VMOVDQU_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU_Y_YM256, VMOVDQU_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQA_X_XM128, VMOVDQA_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVDQA_Y_YM256, VMOVDQA_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VZEROUPPER, VZEROUPPER, ZERO_UPPER, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_UPPER) \
    X(VMOVDQU64_Z_ZM512, VMOVDQU64_ZM512_Z, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU64_X_XM128, VMOVDQU64_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU64_Y_YM256, VMOVDQU64_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPXOR_X_X_XM128, VPXOR_X_X_XM128, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPXOR_Y_Y_YM256, VPXOR_Y_Y_YM256, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPXORD_Z_Z_ZM512, VPXORD_Z_Z_M32BCST, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPXORD_X_X_XM128, VPXORD_X_X_M32BCST, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPXORD_Y_Y_YM256, VPXORD_Y_Y_M32BCST, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(FADD_M32, FDIVRP_ST_ST0, X87_ARITHMETIC, READ, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_X87_EXCEPTIONS) \
    X(FLD_M32, FLD_ST, X87_LOAD, READ, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_X87_EXCEPTIONS) \
    X(FST_M32, FSTP_ST, X87_STORE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_X87_EXCEPTIONS) \
    X(FILD_M16, FILD_M64, X87_LOAD, READ, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_X87_EXCEPTIONS) \
    X(FIST_M16, FISTP_M64, X87_STORE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_X87_EXCEPTIONS) \
    BUSTER_X86_X87_FCMOV_EFFECTS(X, B, BUSTER_X86_FLAG_CF) \
    BUSTER_X86_X87_FCMOV_EFFECTS(X, E, BUSTER_X86_FLAG_ZF) \
    BUSTER_X86_X87_FCMOV_EFFECTS(X, BE, BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_ZF) \
    BUSTER_X86_X87_FCMOV_EFFECTS(X, U, BUSTER_X86_FLAG_PF) \
    BUSTER_X86_X87_FCMOV_EFFECTS(X, NB, BUSTER_X86_FLAG_CF) \
    BUSTER_X86_X87_FCMOV_EFFECTS(X, NE, BUSTER_X86_FLAG_ZF) \
    BUSTER_X86_X87_FCMOV_EFFECTS(X, NBE, BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_ZF) \
    BUSTER_X86_X87_FCMOV_EFFECTS(X, NU, BUSTER_X86_FLAG_PF) \
    X(FCOMI_ST0_ST, FUCOMIP_ST0_ST, X87_COMPARE, NONE, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_X87_EXCEPTIONS) \
    X(FLDCW_M16, FLDCW_M16, X87_CONTROL, READ, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_X87 | BUSTER_X86_EFFECT_X87_CONTROL) \
    X(FNSTCW_M16, FNSTCW_M16, X87_CONTROL, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_X87) \
    X(FXCH_ST, FXCH_ST, X87_EXCHANGE, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_X87_EXCEPTIONS) \
    X(FCHS, FABS, X87_ARITHMETIC, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_X87_EXCEPTIONS) \
    X(FLD1, FLDZ, X87_LOAD, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_X87_EXCEPTIONS) \
    /* Baseline vector rows (#775): legacy destinations are tied, while VEX destinations are independent. */ \
    X(PSHUFD_X_XM128_IMM8, PSHUFD_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSHUFHW_X_XM128_IMM8, PSHUFHW_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSHUFLW_X_XM128_IMM8, PSHUFLW_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PEXTRW_R32_X_IMM8, PEXTRW_R32_X_IMM8, VECTOR_SHUFFLE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(CVTDQ2PS_X_XM128, CVTDQ2PS_X_XM128, INT_TO_FLOAT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(CVTPS2DQ_X_XM128, CVTPS2DQ_X_XM128, FLOAT_TO_INT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(CVTTPS2DQ_X_XM128, CVTTPS2DQ_X_XM128, FLOAT_TO_INT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VXORPS_X_X_XM128, VXORPS_X_X_XM128, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VXORPS_Y_Y_YM256, VXORPS_Y_Y_YM256, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VANDPS_X_X_XM128, VANDPS_X_X_XM128, VECTOR_AND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VANDPS_Y_Y_YM256, VANDPS_Y_Y_YM256, VECTOR_AND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VORPS_X_X_XM128, VORPS_X_X_XM128, VECTOR_OR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VORPS_Y_Y_YM256, VORPS_Y_Y_YM256, VECTOR_OR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VANDNPS_X_X_XM128, VANDNPS_X_X_XM128, VECTOR_ANDN, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VANDNPS_Y_Y_YM256, VANDNPS_Y_Y_YM256, VECTOR_ANDN, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VANDPD_X_X_XM128, VANDPD_X_X_XM128, VECTOR_AND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VANDPD_Y_Y_YM256, VANDPD_Y_Y_YM256, VECTOR_AND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VANDNPD_X_X_XM128, VANDNPD_X_X_XM128, VECTOR_ANDN, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VANDNPD_Y_Y_YM256, VANDNPD_Y_Y_YM256, VECTOR_ANDN, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VORPD_X_X_XM128, VORPD_X_X_XM128, VECTOR_OR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VORPD_Y_Y_YM256, VORPD_Y_Y_YM256, VECTOR_OR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VXORPD_X_X_XM128, VXORPD_X_X_XM128, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VXORPD_Y_Y_YM256, VXORPD_Y_Y_YM256, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(PADDB_X_XM128, PADDB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PADDW_X_XM128, PADDW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PADDQ_X_XM128, PADDQ_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSUBB_X_XM128, PSUBB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSUBW_X_XM128, PSUBW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSUBD_X_XM128, PSUBD_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSUBQ_X_XM128, PSUBQ_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMULLW_X_XM128, PMULLW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMULLD_X_XM128, PMULLD_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMULUDQ_X_XM128, PMULUDQ_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMULDQ_X_XM128, PMULDQ_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMULHW_X_XM128, PMULHW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMULHUW_X_XM128, PMULHUW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMADDWD_X_XM128, PMADDWD_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PACKSSWB_X_XM128, PACKSSWB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PACKSSDW_X_XM128, PACKSSDW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PACKUSWB_X_XM128, PACKUSWB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PCMPEQB_X_XM128, PCMPEQB_X_XM128, VECTOR_COMPARE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PCMPEQW_X_XM128, PCMPEQW_X_XM128, VECTOR_COMPARE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PCMPEQD_X_XM128, PCMPEQD_X_XM128, VECTOR_COMPARE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PCMPEQQ_X_XM128, PCMPEQQ_X_XM128, VECTOR_COMPARE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PCMPGTB_X_XM128, PCMPGTB_X_XM128, VECTOR_COMPARE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PCMPGTW_X_XM128, PCMPGTW_X_XM128, VECTOR_COMPARE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PCMPGTD_X_XM128, PCMPGTD_X_XM128, VECTOR_COMPARE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PCMPGTQ_X_XM128, PCMPGTQ_X_XM128, VECTOR_COMPARE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PUNPCKLBW_X_XM128, PUNPCKLBW_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PUNPCKLWD_X_XM128, PUNPCKLWD_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PUNPCKLDQ_X_XM128, PUNPCKLDQ_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(ADDPS_X_XM128, ADDPS_X_XM128, FADD, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(SUBPS_X_XM128, SUBPS_X_XM128, FSUB, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(MULPS_X_XM128, MULPS_X_XM128, FMUL, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(DIVPS_X_XM128, DIVPS_X_XM128, FDIV, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(MINPS_X_XM128, MINPS_X_XM128, FMIN, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(MAXPS_X_XM128, MAXPS_X_XM128, FMAX, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(CMPPS_X_XM128_IMM8, CMPPS_X_XM128_IMM8, FCOMPARE_MASK, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(SHUFPS_X_XM128_IMM8, SHUFPS_X_XM128_IMM8, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(ADDPD_X_XM128, ADDPD_X_XM128, FADD, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(SUBPD_X_XM128, SUBPD_X_XM128, FSUB, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(MULPD_X_XM128, MULPD_X_XM128, FMUL, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(DIVPD_X_XM128, DIVPD_X_XM128, FDIV, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(MINPD_X_XM128, MINPD_X_XM128, FMIN, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(MAXPD_X_XM128, MAXPD_X_XM128, FMAX, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(CMPPD_X_XM128_IMM8, CMPPD_X_XM128_IMM8, FCOMPARE_MASK, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(SHUFPD_X_XM128_IMM8, SHUFPD_X_XM128_IMM8, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSLLW_X_XM128, PSLLW_X_XM128, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSLLW_X_IMM8, PSLLW_X_IMM8, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSLLD_X_XM128, PSLLD_X_XM128, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSLLD_X_IMM8, PSLLD_X_IMM8, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSLLQ_X_XM128, PSLLQ_X_XM128, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSLLQ_X_IMM8, PSLLQ_X_IMM8, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRLW_X_XM128, PSRLW_X_XM128, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRLW_X_IMM8, PSRLW_X_IMM8, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRLD_X_XM128, PSRLD_X_XM128, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRLD_X_IMM8, PSRLD_X_IMM8, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRLQ_X_XM128, PSRLQ_X_XM128, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRLQ_X_IMM8, PSRLQ_X_IMM8, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRAW_X_XM128, PSRAW_X_XM128, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRAW_X_IMM8, PSRAW_X_IMM8, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRAD_X_XM128, PSRAD_X_XM128, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRAD_X_IMM8, PSRAD_X_IMM8, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSLLDQ_X_IMM8, PSLLDQ_X_IMM8, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSRLDQ_X_IMM8, PSRLDQ_X_IMM8, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PINSRW_X_RM32_IMM8, PINSRW_X_RM32_IMM8, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(VPCMPEQW_X_X_XM128, VPCMPEQW_X_X_XM128, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPEQW_Y_Y_YM256, VPCMPEQW_Y_Y_YM256, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPEQQ_X_X_XM128, VPCMPEQQ_X_X_XM128, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPEQQ_Y_Y_YM256, VPCMPEQQ_Y_Y_YM256, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPGTB_X_X_XM128, VPCMPGTB_X_X_XM128, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPGTB_Y_Y_YM256, VPCMPGTB_Y_Y_YM256, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPGTW_X_X_XM128, VPCMPGTW_X_X_XM128, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPGTW_Y_Y_YM256, VPCMPGTW_Y_Y_YM256, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPGTD_X_X_XM128, VPCMPGTD_X_X_XM128, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPGTD_Y_Y_YM256, VPCMPGTD_Y_Y_YM256, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPGTQ_X_X_XM128, VPCMPGTQ_X_X_XM128, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPGTQ_Y_Y_YM256, VPCMPGTQ_Y_Y_YM256, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKLBW_X_X_XM128, VPUNPCKLBW_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKLBW_Y_Y_YM256, VPUNPCKLBW_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKLWD_X_X_XM128, VPUNPCKLWD_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKLWD_Y_Y_YM256, VPUNPCKLWD_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VINSERTF128_Y_Y_XM128_IMM8, VINSERTF128_Y_Y_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTF128_XM128_Y_IMM8, VEXTRACTF128_XM128_Y_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    /* #775: the rest of SSE and SSE2's packed forms the baseline's rows take (legacy destinations tied), and AVX's unpacks. */ \
    X(PUNPCKHBW_X_XM128, PUNPCKHBW_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PUNPCKHWD_X_XM128, PUNPCKHWD_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PUNPCKHDQ_X_XM128, PUNPCKHDQ_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PUNPCKLQDQ_X_XM128, PUNPCKLQDQ_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PUNPCKHQDQ_X_XM128, PUNPCKHQDQ_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(UNPCKLPS_X_XM128, UNPCKLPS_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(UNPCKHPS_X_XM128, UNPCKHPS_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSHUFB_X_XM128, PSHUFB_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVHLPS_X_X, MOVHLPS_X_X, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVLHPS_X_X, MOVLHPS_X_X, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PAVGB_X_XM128, PAVGB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PAVGW_X_XM128, PAVGW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSADBW_X_XM128, PSADBW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMINUB_X_XM128, PMINUB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMAXUB_X_XM128, PMAXUB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMINSW_X_XM128, PMINSW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMAXSW_X_XM128, PMAXSW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMINSB_X_XM128, PMINSB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMAXSB_X_XM128, PMAXSB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMINUW_X_XM128, PMINUW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMAXUW_X_XM128, PMAXUW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMINSD_X_XM128, PMINSD_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMAXSD_X_XM128, PMAXSD_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMINUD_X_XM128, PMINUD_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMAXUD_X_XM128, PMAXUD_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PADDSB_X_XM128, PADDSB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PADDSW_X_XM128, PADDSW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PADDUSB_X_XM128, PADDUSB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PADDUSW_X_XM128, PADDUSW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSUBSB_X_XM128, PSUBSB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSUBSW_X_XM128, PSUBSW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSUBUSB_X_XM128, PSUBUSB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSUBUSW_X_XM128, PSUBUSW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PABSB_X_XM128, PABSB_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PABSW_X_XM128, PABSW_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PABSD_X_XM128, PABSD_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(ADDSUBPS_X_XM128, ADDSUBPS_X_XM128, FADD, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(ADDSUBPD_X_XM128, ADDSUBPD_X_XM128, FADD, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(HADDPS_X_XM128, HADDPS_X_XM128, FADD, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(HADDPD_X_XM128, HADDPD_X_XM128, FADD, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(HSUBPS_X_XM128, HSUBPS_X_XM128, FADD, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(HSUBPD_X_XM128, HSUBPD_X_XM128, FADD, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(PHADDW_X_XM128, PHADDW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PHADDD_X_XM128, PHADDD_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PHADDSW_X_XM128, PHADDSW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PHSUBW_X_XM128, PHSUBW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PHSUBD_X_XM128, PHSUBD_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PHSUBSW_X_XM128, PHSUBSW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSIGNB_X_XM128, PSIGNB_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSIGNW_X_XM128, PSIGNW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PSIGND_X_XM128, PSIGND_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMADDUBSW_X_XM128, PMADDUBSW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMULHRSW_X_XM128, PMULHRSW_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PACKUSDW_X_XM128, PACKUSDW_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PALIGNR_X_XM128_IMM8, PALIGNR_X_XM128_IMM8, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PHMINPOSUW_X_XM128, PHMINPOSUW_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PTEST_X_XM128, PTEST_X_XM128, VECTOR_TEST, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(PMOVSXBW_X_XM64, PMOVSXBW_X_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVSXBD_X_XM32, PMOVSXBD_X_XM32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVSXBQ_X_XM16, PMOVSXBQ_X_XM16, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVSXWD_X_XM64, PMOVSXWD_X_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVSXWQ_X_XM32, PMOVSXWQ_X_XM32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVSXDQ_X_XM64, PMOVSXDQ_X_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVZXBW_X_XM64, PMOVZXBW_X_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVZXBD_X_XM32, PMOVZXBD_X_XM32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVZXBQ_X_XM16, PMOVZXBQ_X_XM16, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVZXWD_X_XM64, PMOVZXWD_X_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVZXWQ_X_XM32, PMOVZXWQ_X_XM32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PMOVZXDQ_X_XM64, PMOVZXDQ_X_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(MOVNTPS_M128_X, MOVNTPS_M128_X, VECTOR_MOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(MOVNTPD_M128_X, MOVNTPD_M128_X, VECTOR_MOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(MOVNTDQ_M128_X, MOVNTDQ_M128_X, VECTOR_MOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(MOVNTDQA_X_M128, MOVNTDQA_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PBLENDW_X_XM128_IMM8, PBLENDW_X_XM128_IMM8, VECTOR_BLEND, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(BLENDPS_X_XM128_IMM8, BLENDPS_X_XM128_IMM8, VECTOR_BLEND, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(BLENDPD_X_XM128_IMM8, BLENDPD_X_XM128_IMM8, VECTOR_BLEND, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(DPPS_X_XM128_IMM8, DPPS_X_XM128_IMM8, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(DPPD_X_XM128_IMM8, DPPD_X_XM128_IMM8, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(ROUNDPS_X_XM128_IMM8, ROUNDPS_X_XM128_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(ROUNDPD_X_XM128_IMM8, ROUNDPD_X_XM128_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(MPSADBW_X_XM128_IMM8, MPSADBW_X_XM128_IMM8, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PEXTRB_RM32_X_IMM8, PEXTRB_RM32_X_IMM8, VECTOR_SHUFFLE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(PEXTRD_RM32_X_IMM8, PEXTRD_RM32_X_IMM8, VECTOR_SHUFFLE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(PEXTRQ_RM64_X_IMM8, PEXTRQ_RM64_X_IMM8, VECTOR_SHUFFLE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(PINSRB_X_RM32_IMM8, PINSRB_X_RM32_IMM8, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PINSRD_X_RM32_IMM8, PINSRD_X_RM32_IMM8, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PINSRQ_X_RM64_IMM8, PINSRQ_X_RM64_IMM8, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(VSHUFPD_Y_Y_YM256_IMM8, VSHUFPD_Y_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(SQRTPS_X_XM128, SQRTPS_X_XM128, FSQRT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(SQRTPD_X_XM128, SQRTPD_X_XM128, FSQRT, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(CVTPS2PD_X_XM64, CVTPS2PD_X_XM64, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(CVTDQ2PD_X_XM64, CVTDQ2PD_X_XM64, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(CVTPD2DQ_X_XM128, CVTPD2DQ_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(CVTTPD2DQ_X_XM128, CVTTPD2DQ_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(CVTPD2PS_X_XM128, CVTPD2PS_X_XM128, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(RCPPS_X_XM128, RCPPS_X_XM128, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR) \
    X(RSQRTPS_X_XM128, RSQRTPS_X_XM128, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR) \
    X(RCPSS_X_XM32, RCPSS_X_XM32, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(MERGE, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR) \
    X(RSQRTSS_X_XM32, RSQRTSS_X_XM32, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(MERGE, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER | BUSTER_X86_EFFECT_MXCSR) \
    X(VPUNPCKHBW_X_X_XM128, VPUNPCKHBW_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKHBW_Y_Y_YM256, VPUNPCKHBW_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKHWD_X_X_XM128, VPUNPCKHWD_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKHWD_Y_Y_YM256, VPUNPCKHWD_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKHDQ_X_X_XM128, VPUNPCKHDQ_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKHDQ_Y_Y_YM256, VPUNPCKHDQ_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKLDQ_X_X_XM128, VPUNPCKLDQ_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKLDQ_Y_Y_YM256, VPUNPCKLDQ_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKLQDQ_X_X_XM128, VPUNPCKLQDQ_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVHPS_X_X_M64, VMOVHPS_X_X_M64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKLQDQ_Y_Y_YM256, VPUNPCKLQDQ_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKHQDQ_X_X_XM128, VPUNPCKHQDQ_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPUNPCKHQDQ_Y_Y_YM256, VPUNPCKHQDQ_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    /* #1193: the legacy sign masks and conversions by MXCSR's rounding, which write a general register alone. */ \
    X(PMOVMSKB_R32_X, MOVMSKPS_R32_X, VECTOR_TO_MASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(MOVMSKPD_R32_X, MOVMSKPD_R32_X, VECTOR_TO_MASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(CVTSS2SI_R32_XM32, CVTSD2SI_R64_XM64, FLOAT_TO_INT, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    /* The VEX and EVEX forms of the front end's X86 rows and their families (#760). */ \
    X(PADDD_X_XM128, PADDD_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(PREFETCHIT0_M8, PREFETCHIT1_M8, PREFETCH, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVUPS_X_XM128, VMOVUPS_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVUPS_Y_YM256, VMOVUPS_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVUPD_X_XM128, VMOVUPD_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVUPD_Y_YM256, VMOVUPD_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVAPS_X_XM128, VMOVAPS_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVAPS_Y_YM256, VMOVAPS_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVAPD_X_XM128, VMOVAPD_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVAPD_Y_YM256, VMOVAPD_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVSS_X_M32, VMOVSS_X_M32, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSS_M32_X, VMOVSS_M32_X, FMOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSS_X_X_X, VMOVSS_X_X_X, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSD_X_M64, VMOVSD_X_M64, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSD_M64_X, VMOVSD_M64_X, FMOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSD_X_X_X, VMOVSD_X_X_X, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVD_X_RM32, VMOVD_X_RM32, MOVD, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVD_RM32_X, VMOVD_RM32_X, MOVD, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVQ_X_RM64, VMOVQ_X_RM64, MOVD, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVQ_RM64_X, VMOVQ_RM64_X, MOVD, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVQ_X_XM64, VMOVQ_XM64_X, MOVD, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBROADCASTSS_X_XM32, VBROADCASTSS_X_XM32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBROADCASTSS_Y_XM32, VBROADCASTSD_Y_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTB_X_XM8, VPBROADCASTB_X_XM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTB_Y_XM8, VPBROADCASTB_Y_XM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTD_X_XM32, VPBROADCASTD_X_XM32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTD_Y_XM32, VPBROADCASTD_Y_XM32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTQ_X_XM64, VPBROADCASTQ_X_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTQ_Y_XM64, VPBROADCASTQ_Y_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMQ_Y_YM256_IMM8, VPERMQ_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMD_Y_Y_YM256, VPERMD_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVMSKB_R32_X, VMOVMSKPS_R32_Y, VECTOR_TO_MASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VADDPS_X_X_XM128, VADDPS_X_X_XM128, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDPS_Y_Y_YM256, VADDPS_Y_Y_YM256, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDPD_X_X_XM128, VADDPD_X_X_XM128, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDPD_Y_Y_YM256, VADDPD_Y_Y_YM256, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPS_X_X_XM128, VSUBPS_X_X_XM128, FSUB, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPS_Y_Y_YM256, VSUBPS_Y_Y_YM256, FSUB, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPD_X_X_XM128, VSUBPD_X_X_XM128, FSUB, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPD_Y_Y_YM256, VSUBPD_Y_Y_YM256, FSUB, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPS_X_X_XM128, VMULPS_X_X_XM128, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPS_Y_Y_YM256, VMULPS_Y_Y_YM256, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPD_X_X_XM128, VMULPD_X_X_XM128, FMUL, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPD_Y_Y_YM256, VMULPD_Y_Y_YM256, FMUL, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPS_X_X_XM128, VDIVPS_X_X_XM128, FDIV, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPS_Y_Y_YM256, VDIVPS_Y_Y_YM256, FDIV, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPD_X_X_XM128, VDIVPD_X_X_XM128, FDIV, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPD_Y_Y_YM256, VDIVPD_Y_Y_YM256, FDIV, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPS_X_X_XM128, VMINPS_X_X_XM128, FMIN, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPS_Y_Y_YM256, VMINPS_Y_Y_YM256, FMIN, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPS_X_X_XM128, VMAXPS_X_X_XM128, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPS_Y_Y_YM256, VMAXPS_Y_Y_YM256, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPS_X_XM128, VSQRTPS_X_XM128, FSQRT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPS_Y_YM256, VSQRTPS_Y_YM256, FSQRT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPD_X_XM128, VSQRTPD_X_XM128, FSQRT, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPD_Y_YM256, VSQRTPD_Y_YM256, FSQRT, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PS_X_XM128, VCVTDQ2PS_X_XM128, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PS_Y_YM256, VCVTDQ2PS_Y_YM256, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQ_X_XM128, VCVTTPS2DQ_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQ_Y_YM256, VCVTTPS2DQ_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDSS_X_X_XM32, VADDSS_X_X_XM32, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDSD_X_X_XM64, VADDSD_X_X_XM64, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULSS_X_X_XM32, VMULSS_X_X_XM32, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULSD_X_X_XM64, VMULSD_X_X_XM64, FMUL, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBSS_X_X_XM32, VSUBSS_X_X_XM32, FSUB, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBSD_X_X_XM64, VSUBSD_X_X_XM64, FSUB, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVSS_X_X_XM32, VDIVSS_X_X_XM32, FDIV, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVSD_X_X_XM64, VDIVSD_X_X_XM64, FDIV, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINSS_X_X_XM32, VMINSS_X_X_XM32, FMIN, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINSD_X_X_XM64, VMINSD_X_X_XM64, FMIN, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXSS_X_X_XM32, VMAXSS_X_X_XM32, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXSD_X_X_XM64, VMAXSD_X_X_XM64, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTSS_X_X_XM32, VSQRTSS_X_X_XM32, FSQRT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTSD_X_X_XM64, VSQRTSD_X_X_XM64, FSQRT, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VUCOMISS_X_XM32, VUCOMISS_X_XM32, FCOMPARE, READ, 4, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VUCOMISD_X_XM64, VUCOMISD_X_XM64, FCOMPARE, READ, 8, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCOMISS_X_XM32, VCOMISS_X_XM32, FCOMPARE_SIGNALING, READ, 4, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCOMISD_X_XM64, VCOMISD_X_XM64, FCOMPARE_SIGNALING, READ, 8, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTSS2SI_R32_XM32, VCVTTSD2SI_R64_XM64, FLOAT_TO_INT, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTSI2SS_X_X_RM32, VCVTSI2SD_X_X_RM64, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTSS2SD_X_X_XM32, VCVTSD2SS_X_X_XM64, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VPADDB_X_X_XM128, VPADDB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDB_Y_Y_YM256, VPADDB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDW_X_X_XM128, VPADDW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDW_Y_Y_YM256, VPADDW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDD_X_X_XM128, VPADDD_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDD_Y_Y_YM256, VPADDD_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDQ_X_X_XM128, VPADDQ_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDQ_Y_Y_YM256, VPADDQ_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSUBB_X_X_XM128, VPSUBB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBB_Y_Y_YM256, VPSUBB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBD_X_X_XM128, VPSUBD_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBD_Y_Y_YM256, VPSUBD_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBQ_X_X_XM128, VPSUBQ_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBQ_Y_Y_YM256, VPSUBQ_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPCMPEQB_X_X_XM128, VPCMPEQB_X_X_XM128, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPEQB_Y_Y_YM256, VPCMPEQB_Y_Y_YM256, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPEQD_X_X_XM128, VPCMPEQD_X_X_XM128, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPEQD_Y_Y_YM256, VPCMPEQD_Y_Y_YM256, VECTOR_COMPARE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPAND_X_X_XM128, VPAND_X_X_XM128, VECTOR_AND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPAND_Y_Y_YM256, VPAND_Y_Y_YM256, VECTOR_AND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPANDN_X_X_XM128, VPANDN_X_X_XM128, VECTOR_ANDN, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPANDN_Y_Y_YM256, VPANDN_Y_Y_YM256, VECTOR_ANDN, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOR_X_X_XM128, VPOR_X_X_XM128, VECTOR_OR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOR_Y_Y_YM256, VPOR_Y_Y_YM256, VECTOR_OR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUB_X_X_XM128, VPMINUB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUB_Y_Y_YM256, VPMINUB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUB_X_X_XM128, VPMAXUB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUB_Y_Y_YM256, VPMAXUB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLW_X_X_XM128, VPMULLW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLW_Y_Y_YM256, VPMULLW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKUSWB_X_X_XM128, VPACKUSWB_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKUSWB_Y_Y_YM256, VPACKUSWB_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSADBW_X_X_XM128, VPSADBW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSADBW_Y_Y_YM256, VPSADBW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHUFB_X_X_XM128, VPSHUFB_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHUFB_Y_Y_YM256, VPSHUFB_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUD_X_X_XM128, VPMINUD_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUD_Y_Y_YM256, VPMINUD_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSD_X_X_XM128, VPMAXSD_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSD_Y_Y_YM256, VPMAXSD_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLD_X_X_XM128, VPMULLD_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLD_Y_Y_YM256, VPMULLD_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVD_X_X_XM128, VPSRLVD_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVD_Y_Y_YM256, VPSRLVD_Y_Y_YM256, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVD_X_X_XM128, VPSRAVD_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVD_Y_Y_YM256, VPSRAVD_Y_Y_YM256, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVD_X_X_XM128, VPSLLVD_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVD_Y_Y_YM256, VPSLLVD_Y_Y_YM256, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVQ_X_X_XM128, VPSLLVQ_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVQ_Y_Y_YM256, VPSLLVQ_Y_Y_YM256, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFMADDSUB213PS_X_X_XM128, VFMADDSUB213PS_X_X_XM128, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PS_Y_Y_YM256, VFMADDSUB213PS_Y_Y_YM256, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PD_X_X_XM128, VFMADDSUB213PD_X_X_XM128, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PD_Y_Y_YM256, VFMADDSUB213PD_Y_Y_YM256, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PS_X_X_XM128, VFMADDSUB231PS_X_X_XM128, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PS_Y_Y_YM256, VFMADDSUB231PS_Y_Y_YM256, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PD_X_X_XM128, VFMADDSUB231PD_X_X_XM128, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PD_Y_Y_YM256, VFMADDSUB231PD_Y_Y_YM256, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PS_X_X_XM128, VFMSUBADD231PS_X_X_XM128, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PS_Y_Y_YM256, VFMSUBADD231PS_Y_Y_YM256, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PD_X_X_XM128, VFMSUBADD231PD_X_X_XM128, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PD_Y_Y_YM256, VFMSUBADD231PD_Y_Y_YM256, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132PS_X_X_XM128, VFMADD132PS_X_X_XM128, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PS_X_X_XM128, VFMADD213PS_X_X_XM128, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PS_X_X_XM128, VFMADD231PS_X_X_XM128, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132PS_Y_Y_YM256, VFMADD132PS_Y_Y_YM256, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PS_Y_Y_YM256, VFMADD213PS_Y_Y_YM256, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PS_Y_Y_YM256, VFMADD231PS_Y_Y_YM256, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132PD_X_X_XM128, VFMADD132PD_X_X_XM128, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PD_X_X_XM128, VFMADD213PD_X_X_XM128, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PD_X_X_XM128, VFMADD231PD_X_X_XM128, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132PD_Y_Y_YM256, VFMADD132PD_Y_Y_YM256, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PD_Y_Y_YM256, VFMADD213PD_Y_Y_YM256, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PD_Y_Y_YM256, VFMADD231PD_Y_Y_YM256, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132SS_X_X_XM32, VFMADD132SS_X_X_XM32, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132SD_X_X_XM64, VFMADD132SD_X_X_XM64, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213SS_X_X_XM32, VFMADD213SS_X_X_XM32, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213SD_X_X_XM64, VFMADD213SD_X_X_XM64, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231SS_X_X_XM32, VFMADD231SS_X_X_XM32, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231SD_X_X_XM64, VFMADD231SD_X_X_XM64, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUB231SS_X_X_XM32, VFMSUB231SS_X_X_XM32, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUB231SD_X_X_XM64, VFMSUB231SD_X_X_XM64, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VPSLLD_X_X_IMM8, VPSLLD_X_X_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLD_Y_Y_IMM8, VPSLLD_Y_Y_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLD_X_X_IMM8, VPSRLD_X_X_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLD_Y_Y_IMM8, VPSRLD_Y_Y_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAD_X_X_IMM8, VPSRAD_X_X_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAD_Y_Y_IMM8, VPSRAD_Y_Y_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLQ_X_X_IMM8, VPSLLQ_X_X_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLQ_Y_Y_IMM8, VPSLLQ_Y_Y_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLQ_X_X_IMM8, VPSRLQ_X_X_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLQ_Y_Y_IMM8, VPSRLQ_Y_Y_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLDQ_X_X_IMM8, VPSLLDQ_X_X_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLDQ_Y_Y_IMM8, VPSLLDQ_Y_Y_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLDQ_X_X_IMM8, VPSRLDQ_X_X_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLDQ_Y_Y_IMM8, VPSRLDQ_Y_Y_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFD_X_XM128_IMM8, VPSHUFD_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFD_Y_YM256_IMM8, VPSHUFD_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFPS_X_X_XM128_IMM8, VSHUFPS_X_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFPS_Y_Y_YM256_IMM8, VSHUFPS_Y_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFPD_X_X_XM128_IMM8, VSHUFPD_X_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPBLENDW_X_X_XM128_IMM8, VPBLENDW_X_X_XM128_IMM8, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPBLENDW_Y_Y_YM256_IMM8, VPBLENDW_Y_Y_YM256_IMM8, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPBLENDD_X_X_XM128_IMM8, VPBLENDD_X_X_XM128_IMM8, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPBLENDD_Y_Y_YM256_IMM8, VPBLENDD_Y_Y_YM256_IMM8, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VBLENDPS_X_X_XM128_IMM8, VBLENDPS_X_X_XM128_IMM8, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VBLENDPS_Y_Y_YM256_IMM8, VBLENDPS_Y_Y_YM256_IMM8, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VBLENDPD_X_X_XM128_IMM8, VBLENDPD_X_X_XM128_IMM8, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VBLENDPD_Y_Y_YM256_IMM8, VBLENDPD_Y_Y_YM256_IMM8, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERM2F128_Y_Y_YM256_IMM8, VPERM2F128_Y_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTPS_X_X_XM32_IMM8, VINSERTPS_X_X_XM32_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERM2I128_Y_Y_YM256_IMM8, VPERM2I128_Y_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPALIGNR_X_X_XM128_IMM8, VPALIGNR_X_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPALIGNR_Y_Y_YM256_IMM8, VPALIGNR_Y_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPTEST_X_XM128, VPTEST_Y_YM256, VECTOR_TEST, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXTRB_RM32_X_IMM8, VPEXTRQ_RM64_X_IMM8, VECTOR_SHUFFLE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPINSRB_X_X_RM32_IMM8, VPINSRQ_X_X_RM64_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VADDSUBPD_X_X_XM128, VADDSUBPD_X_X_XM128, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDSUBPD_Y_Y_YM256, VADDSUBPD_Y_Y_YM256, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDSUBPS_X_X_XM128, VADDSUBPS_X_X_XM128, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDSUBPS_Y_Y_YM256, VADDSUBPS_Y_Y_YM256, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPD_X_X_XM128, VMINPD_X_X_XM128, FMIN, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPD_Y_Y_YM256, VMINPD_Y_Y_YM256, FMIN, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPD_X_X_XM128, VMAXPD_X_X_XM128, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPD_Y_Y_YM256, VMAXPD_Y_Y_YM256, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VHADDPD_X_X_XM128, VHADDPD_X_X_XM128, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VHADDPD_Y_Y_YM256, VHADDPD_Y_Y_YM256, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VHADDPS_X_X_XM128, VHADDPS_X_X_XM128, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VHADDPS_Y_Y_YM256, VHADDPS_Y_Y_YM256, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VHSUBPD_X_X_XM128, VHSUBPD_X_X_XM128, FSUB, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VHSUBPD_Y_Y_YM256, VHSUBPD_Y_Y_YM256, FSUB, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VHSUBPS_X_X_XM128, VHSUBPS_X_X_XM128, FSUB, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VHSUBPS_Y_Y_YM256, VHSUBPS_Y_Y_YM256, FSUB, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VPERMILPS_X_X_XM128, VPERMILPS_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMILPS_Y_Y_YM256, VPERMILPS_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMILPD_X_X_XM128, VPERMILPD_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMILPD_Y_Y_YM256, VPERMILPD_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCMPPS_X_X_XM128_IMM8, VCMPPS_X_X_XM128_IMM8, FCOMPARE_MASK, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCMPPS_Y_Y_YM256_IMM8, VCMPPS_Y_Y_YM256_IMM8, FCOMPARE_MASK, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCMPPD_X_X_XM128_IMM8, VCMPPD_X_X_XM128_IMM8, FCOMPARE_MASK, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCMPPD_Y_Y_YM256_IMM8, VCMPPD_Y_Y_YM256_IMM8, FCOMPARE_MASK, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCMPSS_X_X_XM32_IMM8, VCMPSS_X_X_XM32_IMM8, FCOMPARE_MASK, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCMPSD_X_X_XM64_IMM8, VCMPSD_X_X_XM64_IMM8, FCOMPARE_MASK, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRSQRTSS_X_X_XM32, VRSQRTPS_X_XM128, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRTPS_Y_YM256, VRSQRTPS_Y_YM256, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCPPS_X_XM128, VRCPPS_X_XM128, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCPPS_Y_YM256, VRCPPS_Y_YM256, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VTESTPS_X_XM128, VTESTPD_Y_YM256, VECTOR_TEST, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMILPS_X_XM128_IMM8, VPERMILPS_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMILPS_Y_YM256_IMM8, VPERMILPS_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMILPD_X_XM128_IMM8, VPERMILPD_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMILPD_Y_YM256_IMM8, VPERMILPD_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMPS_Y_Y_YM256, VPERMPS_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMPD_Y_YM256_IMM8, VPERMPD_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VMOVSHDUP_X_XM128, VMOVSHDUP_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSHDUP_Y_YM256, VMOVSHDUP_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVMSKPD_R32_X, VMOVMSKPD_R32_Y, VECTOR_TO_MASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMASKMOVPS_X_X_M128, VMASKMOVPS_X_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMASKMOVPS_Y_Y_M256, VMASKMOVPS_Y_Y_M256, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMASKMOVPS_M128_X_X, VMASKMOVPS_M256_Y_Y, VECTOR_MOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMASKMOVPD_X_X_M128, VMASKMOVPD_X_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMASKMOVPD_Y_Y_M256, VMASKMOVPD_Y_Y_M256, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMASKMOVPD_M128_X_X, VMASKMOVPD_M256_Y_Y, VECTOR_MOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMASKMOVD_X_X_M128, VPMASKMOVD_X_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMASKMOVD_Y_Y_M256, VPMASKMOVD_Y_Y_M256, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMASKMOVD_M128_X_X, VPMASKMOVD_M256_Y_Y, VECTOR_MOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMASKMOVQ_X_X_M128, VPMASKMOVQ_X_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMASKMOVQ_Y_Y_M256, VPMASKMOVQ_Y_Y_M256, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMASKMOVQ_M128_X_X, VPMASKMOVQ_M256_Y_Y, VECTOR_MOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTW_X_XM16, VPBROADCASTW_X_XM16, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTW_Y_XM16, VPBROADCASTW_Y_XM16, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVNTPS_M128_X, VMOVNTDQ_M256_Y, VECTOR_MOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVNTDQA_X_M128, VMOVNTDQA_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVNTDQA_Y_M256, VMOVNTDQA_Y_M256, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VLDDQU_X_M128, VLDDQU_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VLDDQU_Y_M256, VLDDQU_Y_M256, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERDD_X_VM32X_X, VPGATHERDD_X_VM32X_X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERDD_Y_VM32Y_Y, VPGATHERDD_Y_VM32Y_Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERDQ_X_VM32X_X, VPGATHERDQ_X_VM32X_X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERDQ_Y_VM32X_Y, VPGATHERDQ_Y_VM32X_Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERQQ_X_VM64X_X, VPGATHERQQ_X_VM64X_X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERQQ_Y_VM64Y_Y, VPGATHERQQ_Y_VM64Y_Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERQD_X_VM64X_X, VPGATHERQD_X_VM64X_X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERQD_X_VM64Y_X, VPGATHERQD_X_VM64Y_X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERDPS_X_VM32X_X, VGATHERDPS_X_VM32X_X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERDPS_Y_VM32Y_Y, VGATHERDPS_Y_VM32Y_Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERDPD_X_VM32X_X, VGATHERDPD_X_VM32X_X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERDPD_Y_VM32X_Y, VGATHERDPD_Y_VM32X_Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERQPS_X_VM64X_X, VGATHERQPS_X_VM64X_X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERQPS_X_VM64Y_X, VGATHERQPS_X_VM64Y_X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERQPD_X_VM64X_X, VGATHERQPD_X_VM64X_X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERQPD_Y_VM64Y_Y, VGATHERQPD_Y_VM64Y_Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTPS2DQ_X_XM128, VCVTPS2DQ_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2DQ_Y_YM256, VCVTPS2DQ_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PD_X_XM64, VCVTDQ2PD_X_XM64, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PD_Y_XM128, VCVTDQ2PD_Y_XM128, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PD_X_XM64, VCVTPS2PD_X_XM64, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PD_Y_XM128, VCVTPS2PD_Y_XM128, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2DQ_X_XM128, VCVTTPD2DQ_X_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2PS_X_XM128, VCVTPD2PS_X_YM256, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTSS2SI_R32_XM32, VCVTSD2SI_R64_XM64, FLOAT_TO_INT, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PS_X_XM64, VCVTPH2PS_X_XM64, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PS_Y_XM128, VCVTPH2PS_Y_XM128, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PH_XM64_X_IMM8, VCVTPS2PH_XM64_X_IMM8, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PH_XM128_Y_IMM8, VCVTPS2PH_XM128_Y_IMM8, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VPADDSB_X_X_XM128, VPADDSB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDSB_Y_Y_YM256, VPADDSB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDSW_X_X_XM128, VPADDSW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDSW_Y_Y_YM256, VPADDSW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDUSB_X_X_XM128, VPADDUSB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDUSB_Y_Y_YM256, VPADDUSB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDUSW_X_X_XM128, VPADDUSW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDUSW_Y_Y_YM256, VPADDUSW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSUBW_X_X_XM128, VPSUBW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBW_Y_Y_YM256, VPSUBW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBSB_X_X_XM128, VPSUBSB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBSB_Y_Y_YM256, VPSUBSB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBSW_X_X_XM128, VPSUBSW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBSW_Y_Y_YM256, VPSUBSW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBUSB_X_X_XM128, VPSUBUSB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBUSB_Y_Y_YM256, VPSUBUSB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBUSW_X_X_XM128, VPSUBUSW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBUSW_Y_Y_YM256, VPSUBUSW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPAVGB_X_X_XM128, VPAVGB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPAVGB_Y_Y_YM256, VPAVGB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPAVGW_X_X_XM128, VPAVGW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPAVGW_Y_Y_YM256, VPAVGW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADDWD_X_X_XM128, VPMADDWD_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADDWD_Y_Y_YM256, VPMADDWD_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADDUBSW_X_X_XM128, VPMADDUBSW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADDUBSW_Y_Y_YM256, VPMADDUBSW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSB_X_X_XM128, VPMAXSB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSB_Y_Y_YM256, VPMAXSB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSW_X_X_XM128, VPMAXSW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSW_Y_Y_YM256, VPMAXSW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUW_X_X_XM128, VPMAXUW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUW_Y_Y_YM256, VPMAXUW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUD_X_X_XM128, VPMAXUD_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUD_Y_Y_YM256, VPMAXUD_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSB_X_X_XM128, VPMINSB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSB_Y_Y_YM256, VPMINSB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSW_X_X_XM128, VPMINSW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSW_Y_Y_YM256, VPMINSW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSD_X_X_XM128, VPMINSD_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSD_Y_Y_YM256, VPMINSD_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUW_X_X_XM128, VPMINUW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUW_Y_Y_YM256, VPMINUW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHUW_X_X_XM128, VPMULHUW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHUW_Y_Y_YM256, VPMULHUW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHW_X_X_XM128, VPMULHW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHW_Y_Y_YM256, VPMULHW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHRSW_X_X_XM128, VPMULHRSW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHRSW_Y_Y_YM256, VPMULHRSW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULUDQ_X_X_XM128, VPMULUDQ_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULUDQ_Y_Y_YM256, VPMULUDQ_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULDQ_X_X_XM128, VPMULDQ_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULDQ_Y_Y_YM256, VPMULDQ_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSIGNB_X_X_XM128, VPSIGNB_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSIGNB_Y_Y_YM256, VPSIGNB_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSIGNW_X_X_XM128, VPSIGNW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSIGNW_Y_Y_YM256, VPSIGNW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSIGND_X_X_XM128, VPSIGND_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSIGND_Y_Y_YM256, VPSIGND_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHADDW_X_X_XM128, VPHADDW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHADDW_Y_Y_YM256, VPHADDW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHADDD_X_X_XM128, VPHADDD_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHADDD_Y_Y_YM256, VPHADDD_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHADDSW_X_X_XM128, VPHADDSW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHADDSW_Y_Y_YM256, VPHADDSW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHSUBW_X_X_XM128, VPHSUBW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHSUBW_Y_Y_YM256, VPHSUBW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHSUBD_X_X_XM128, VPHSUBD_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHSUBD_Y_Y_YM256, VPHSUBD_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHSUBSW_X_X_XM128, VPHSUBSW_X_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHSUBSW_Y_Y_YM256, VPHSUBSW_Y_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKSSWB_X_X_XM128, VPACKSSWB_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKSSWB_Y_Y_YM256, VPACKSSWB_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKSSDW_X_X_XM128, VPACKSSDW_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKSSDW_Y_Y_YM256, VPACKSSDW_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKUSDW_X_X_XM128, VPACKUSDW_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKUSDW_Y_Y_YM256, VPACKUSDW_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVQ_X_X_XM128, VPSRLVQ_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVQ_Y_Y_YM256, VPSRLVQ_Y_Y_YM256, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSB_X_XM128, VPABSB_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSB_Y_YM256, VPABSB_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSW_X_XM128, VPABSW_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSW_Y_YM256, VPABSW_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSD_X_XM128, VPABSD_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSD_Y_YM256, VPABSD_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPHMINPOSUW_X_XM128, VPHMINPOSUW_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHUFHW_X_XM128_IMM8, VPSHUFHW_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFHW_Y_YM256_IMM8, VPSHUFHW_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFLW_X_XM128_IMM8, VPSHUFLW_X_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFLW_Y_YM256_IMM8, VPSHUFLW_Y_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPMOVSXBW_X_XM64, VPMOVSXDQ_X_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSXBW_Y_XM128, VPMOVSXDQ_Y_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVZXBW_X_XM64, VPMOVZXDQ_X_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVZXBW_Y_XM128, VPMOVZXDQ_Y_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLW_X_X_IMM8, VPSRLW_X_X_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLW_Y_Y_IMM8, VPSRLW_Y_Y_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAW_X_X_IMM8, VPSRAW_X_X_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAW_Y_Y_IMM8, VPSRAW_Y_Y_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLW_X_X_IMM8, VPSLLW_X_X_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLW_Y_Y_IMM8, VPSLLW_Y_Y_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLW_X_X_XM128, VPSRLW_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLW_Y_Y_XM128, VPSRLW_Y_Y_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLD_X_X_XM128, VPSRLD_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLD_Y_Y_XM128, VPSRLD_Y_Y_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLQ_X_X_XM128, VPSRLQ_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLQ_Y_Y_XM128, VPSRLQ_Y_Y_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAW_X_X_XM128, VPSRAW_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAW_Y_Y_XM128, VPSRAW_Y_Y_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAD_X_X_XM128, VPSRAD_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAD_Y_Y_XM128, VPSRAD_Y_Y_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLW_X_X_XM128, VPSLLW_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLW_Y_Y_XM128, VPSLLW_Y_Y_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLD_X_X_XM128, VPSLLD_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLD_Y_Y_XM128, VPSLLD_Y_Y_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLQ_X_X_XM128, VPSLLQ_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLQ_Y_Y_XM128, VPSLLQ_Y_Y_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPINSRW_X_X_RM32_IMM8, VPINSRW_X_X_RM32_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPEXTRW_R32_X_IMM8, VPEXTRW_M16_X_IMM8, VECTOR_SHUFFLE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VAESKEYGENASSIST_X_XM128_IMM8, VAESKEYGENASSIST_X_XM128_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VROUNDPS_X_XM128_IMM8, VROUNDPS_X_XM128_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VROUNDPS_Y_YM256_IMM8, VROUNDPS_Y_YM256_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VROUNDPD_X_XM128_IMM8, VROUNDPD_X_XM128_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VROUNDPD_Y_YM256_IMM8, VROUNDPD_Y_YM256_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VROUNDSS_X_X_XM32_IMM8, VROUNDSS_X_X_XM32_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VROUNDSD_X_X_XM64_IMM8, VROUNDSD_X_X_XM64_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDPPS_X_X_XM128_IMM8, VDPPS_X_X_XM128_IMM8, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDPPS_Y_Y_YM256_IMM8, VDPPS_Y_Y_YM256_IMM8, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDPPD_X_X_XM128_IMM8, VDPPD_X_X_XM128_IMM8, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VAESENC_X_X_XM128, VAESENC_X_X_XM128, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESENC_Y_Y_YM256, VAESENC_Y_Y_YM256, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESENCLAST_X_X_XM128, VAESENCLAST_X_X_XM128, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESENCLAST_Y_Y_YM256, VAESENCLAST_Y_Y_YM256, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESDEC_X_X_XM128, VAESDEC_X_X_XM128, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESDEC_Y_Y_YM256, VAESDEC_Y_Y_YM256, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESDECLAST_X_X_XM128, VAESDECLAST_X_X_XM128, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESDECLAST_Y_Y_YM256, VAESDECLAST_Y_Y_YM256, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESIMC_X_XM128, VAESIMC_X_XM128, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGF2P8AFFINEQB_X_X_XM128_IMM8, VGF2P8AFFINEQB_X_X_XM128_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    /* SHA512's message steps and rounds and SM3's message steps, into their first operand, and AVX10.2's EVEX forms of \
       SM4's key expansion and rounds of 64 bytes. */ \
    X(VSHA512MSG1_Y_X, VSHA512RNDS2_Y_Y_X, VECTOR_CRYPTO, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSM3MSG1_X_X_XM128, VSM3MSG2_X_X_XM128, VECTOR_CRYPTO, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSM4KEY4_Z_Z_ZM512, VSM4KEY4_Z_Z_ZM512, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSM4RNDS4_Z_Z_ZM512, VSM4RNDS4_Z_Z_ZM512, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGF2P8AFFINEQB_Y_Y_YM256_IMM8, VGF2P8AFFINEQB_Y_Y_YM256_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VGF2P8MULB_X_X_XM128, VGF2P8MULB_X_X_XM128, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGF2P8MULB_Y_Y_YM256, VGF2P8MULB_Y_Y_YM256, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUSD_X_X_XM128, VPDPBUSD_X_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUSD_Y_Y_YM256, VPDPBUSD_Y_Y_YM256, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUSDS_X_X_XM128, VPDPBUSDS_X_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUSDS_Y_Y_YM256, VPDPBUSDS_Y_Y_YM256, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSSD_X_X_XM128, VPDPWSSD_X_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSSD_Y_Y_YM256, VPDPWSSD_Y_Y_YM256, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSSDS_X_X_XM128, VPDPWSSDS_X_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSSDS_Y_Y_YM256, VPDPWSSDS_Y_Y_YM256, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADD52LUQ_X_X_XM128, VPMADD52LUQ_X_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADD52LUQ_Y_Y_YM256, VPMADD52LUQ_Y_Y_YM256, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADD52HUQ_X_X_XM128, VPMADD52HUQ_X_X_XM128, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADD52HUQ_Y_Y_YM256, VPMADD52HUQ_Y_Y_YM256, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNEPS2BF16_X_XM128, VCVTNEPS2BF16_X_YM256, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    /* AVX-NE-CONVERT's loads: a bf16 or a half broadcast, or a vector's even or odd ones, converted to floats, as \
       VCVTNEPS2BF16 without MXCSR or exceptions. */ \
    X(VBCSTNEBF162PS_X_M16, VBCSTNEBF162PS_X_M16, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBCSTNEBF162PS_Y_M16, VBCSTNEBF162PS_Y_M16, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBCSTNESH2PS_X_M16, VBCSTNESH2PS_X_M16, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBCSTNESH2PS_Y_M16, VBCSTNESH2PS_Y_M16, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNEEBF162PS_X_M128, VCVTNEEBF162PS_X_M128, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNEEBF162PS_Y_M256, VCVTNEEBF162PS_Y_M256, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNEEPH2PS_X_M128, VCVTNEEPH2PS_X_M128, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNEEPH2PS_Y_M256, VCVTNEEPH2PS_Y_M256, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNEOBF162PS_X_M128, VCVTNEOBF162PS_X_M128, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNEOBF162PS_Y_M256, VCVTNEOBF162PS_Y_M256, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNEOPH2PS_X_M128, VCVTNEOPH2PS_X_M128, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNEOPH2PS_Y_M256, VCVTNEOPH2PS_Y_M256, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBLENDVPS_X_X_XM128_X, VBLENDVPS_X_X_XM128_X, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBLENDVPS_Y_Y_YM256_Y, VBLENDVPS_Y_Y_YM256_Y, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBLENDVPD_X_X_XM128_X, VBLENDVPD_X_X_XM128_X, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBLENDVPD_Y_Y_YM256_Y, VBLENDVPD_Y_Y_YM256_Y, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDVB_X_X_XM128_X, VPBLENDVB_X_X_XM128_X, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDVB_Y_Y_YM256_Y, VPBLENDVB_Y_Y_YM256_Y, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(ANDN_R32_R32_RM32, ANDN_R64_R64_RM64, BIT_FIELD, MOVE, 0, 0, 0, (BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_ZF | BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_OF), (BUSTER_X86_FLAG_AF | BUSTER_X86_FLAG_PF), 0, 0, 0, NONE, NONE, 0) \
    X(BEXTR_R32_RM32_R32, BEXTR_R64_RM64_R64, BIT_FIELD, MOVE, 0, 0, 0, (BUSTER_X86_FLAG_ZF | BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_OF), (BUSTER_X86_FLAG_AF | BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_PF), 0, 0, 0, NONE, NONE, 0) \
    X(BZHI_R32_RM32_R32, BZHI_R64_RM64_R64, BIT_FIELD, MOVE, 0, 0, 0, (BUSTER_X86_FLAG_ZF | BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_OF), (BUSTER_X86_FLAG_AF | BUSTER_X86_FLAG_PF), 0, 0, 0, NONE, NONE, 0) \
    X(PDEP_R32_R32_RM32, PEXT_R64_R64_RM64, BIT_FIELD, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(KMOVB_K_K, KNOTQ_K_K, OPMASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(KORTESTB_K_K, KTESTQ_K_K, VECTOR_TEST, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, 0) \
    X(KSHIFTLW_K_K_IMM8, KSHIFTLW_K_K_IMM8, OPMASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(KSHIFTLQ_K_K_IMM8, KSHIFTLQ_K_K_IMM8, OPMASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(KSHIFTRB_K_K_IMM8, KSHIFTRQ_K_K_IMM8, OPMASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(KSHIFTLB_K_K_IMM8, KSHIFTLB_K_K_IMM8, OPMASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(KSHIFTLD_K_K_IMM8, KSHIFTLD_K_K_IMM8, OPMASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VMOVUPS_Z_ZM512, VMOVUPS_ZM512_Z, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVUPS_X_XM128_EVEX, VMOVUPS_XM128_X_EVEX, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVUPS_Y_YM256_EVEX, VMOVUPS_YM256_Y_EVEX, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVUPD_Z_ZM512, VMOVUPD_ZM512_Z, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVUPD_X_XM128_EVEX, VMOVUPD_XM128_X_EVEX, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVUPD_Y_YM256_EVEX, VMOVUPD_YM256_Y_EVEX, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVAPS_Z_ZM512, VMOVAPS_ZM512_Z, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVAPS_X_XM128_EVEX, VMOVAPS_XM128_X_EVEX, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVAPS_Y_YM256_EVEX, VMOVAPS_YM256_Y_EVEX, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVAPD_Z_ZM512, VMOVAPD_ZM512_Z, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVAPD_X_XM128_EVEX, VMOVAPD_XM128_X_EVEX, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVAPD_Y_YM256_EVEX, VMOVAPD_YM256_Y_EVEX, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVDQA32_Z_ZM512, VMOVDQA32_ZM512_Z, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVDQA32_X_XM128, VMOVDQA32_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVDQA32_Y_YM256, VMOVDQA32_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVDQA64_Z_ZM512, VMOVDQA64_ZM512_Z, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVDQA64_X_XM128, VMOVDQA64_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVDQA64_Y_YM256, VMOVDQA64_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVDQU8_Z_ZM512, VMOVDQU8_ZM512_Z, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU8_X_XM128, VMOVDQU8_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU8_Y_YM256, VMOVDQU8_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU16_Z_ZM512, VMOVDQU16_ZM512_Z, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU16_X_XM128, VMOVDQU16_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU16_Y_YM256, VMOVDQU16_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU32_Z_ZM512, VMOVDQU32_ZM512_Z, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU32_X_XM128, VMOVDQU32_XM128_X, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVDQU32_Y_YM256, VMOVDQU32_YM256_Y, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVNTPS_M512_Z, VMOVNTDQ_M256_Y_EVEX, VECTOR_MOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVNTDQA_Z_M512, VMOVNTDQA_Z_M512, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVNTDQA_X_M128_EVEX, VMOVNTDQA_X_M128_EVEX, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVNTDQA_Y_M256_EVEX, VMOVNTDQA_Y_M256_EVEX, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ALIGNED, NONE, NONE, 0) \
    X(VMOVSHDUP_Z_ZM512, VMOVSHDUP_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSHDUP_X_XM128_EVEX, VMOVSHDUP_X_XM128_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSHDUP_Y_YM256_EVEX, VMOVSHDUP_Y_YM256_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVD_X_RM32_EVEX, VMOVD_X_RM32_EVEX, MOVD, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVD_RM32_X_EVEX, VMOVD_RM32_X_EVEX, MOVD, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVQ_X_RM64_EVEX, VMOVQ_X_RM64_EVEX, MOVD, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVQ_RM64_X_EVEX, VMOVQ_RM64_X_EVEX, MOVD, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSS_X_M32_EVEX, VMOVSS_X_M32_EVEX, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSS_M32_X_EVEX, VMOVSS_M32_X_EVEX, FMOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSS_X_X_X_EVEX, VMOVSS_X_X_X_EVEX, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSD_X_M64_EVEX, VMOVSD_X_M64_EVEX, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSD_M64_X_EVEX, VMOVSD_M64_X_EVEX, FMOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSD_X_X_X_EVEX, VMOVSD_X_X_X_EVEX, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVQ_X_XM64_EVEX, VMOVQ_XM64_X_EVEX, MOVD, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTB_Z_XM8, VPBROADCASTW_Z_XM16, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTB_X_XM8_EVEX, VPBROADCASTB_X_XM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTB_Y_XM8_EVEX, VPBROADCASTB_Y_XM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTW_X_XM16_EVEX, VPBROADCASTW_X_XM16_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTW_Y_XM16_EVEX, VPBROADCASTW_Y_XM16_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTD_Z_XM32, VPBROADCASTQ_Z_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTD_X_XM32_EVEX, VPBROADCASTD_X_XM32_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTD_Y_XM32_EVEX, VPBROADCASTD_Y_XM32_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTQ_X_XM64_EVEX, VPBROADCASTQ_X_XM64_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTQ_Y_XM64_EVEX, VPBROADCASTQ_Y_XM64_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTB_Z_R32, VPBROADCASTB_Z_R32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTB_X_R32, VPBROADCASTB_X_R32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTB_Y_R32, VPBROADCASTB_Y_R32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTW_Z_R32, VPBROADCASTW_Z_R32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTW_X_R32, VPBROADCASTW_X_R32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTW_Y_R32, VPBROADCASTW_Y_R32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTD_Z_R32, VPBROADCASTQ_Z_R64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTD_X_R32, VPBROADCASTD_X_R32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTD_Y_R32, VPBROADCASTD_Y_R32, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTQ_X_R64, VPBROADCASTQ_X_R64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBROADCASTQ_Y_R64, VPBROADCASTQ_Y_R64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBROADCASTSS_Z_XM32, VBROADCASTSD_Z_XM64, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBROADCASTSS_X_XM32_EVEX, VBROADCASTSS_X_XM32_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBROADCASTSS_Y_XM32_EVEX, VBROADCASTSD_Y_XM64_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBROADCASTF32X4_Z_M128, VBROADCASTF32X4_Z_M128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VINSERTI32X4_Z_Z_XM128_IMM8, VINSERTI32X4_Z_Z_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTI32X4_XM128_Z_IMM8, VEXTRACTI32X4_XM128_Z_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTI32X4_Y_Y_XM128_IMM8, VINSERTI32X4_Y_Y_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTI32X4_XM128_Y_IMM8, VEXTRACTI32X4_XM128_Y_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTI64X4_Z_Z_YM256_IMM8, VINSERTI64X4_Z_Z_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTI64X4_YM256_Z_IMM8, VEXTRACTI64X4_YM256_Z_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTF64X4_Z_Z_YM256_IMM8, VINSERTF64X4_Z_Z_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTF32X4_XM128_Z_IMM8, VEXTRACTF32X4_XM128_Z_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTF32X4_XM128_Y_IMM8, VEXTRACTF32X4_XM128_Y_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTF64X4_YM256_Z_IMM8, VEXTRACTF64X4_YM256_Z_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTF32X4_Z_Z_XM128_IMM8, VINSERTF32X4_Z_Z_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTF32X4_Y_Y_XM128_IMM8, VINSERTF32X4_Y_Y_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTI64X2_Z_Z_XM128_IMM8, VINSERTI64X2_Z_Z_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTI64X2_XM128_Z_IMM8, VEXTRACTI64X2_XM128_Z_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTI64X2_Y_Y_XM128_IMM8, VINSERTI64X2_Y_Y_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTI64X2_XM128_Y_IMM8, VEXTRACTI64X2_XM128_Y_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTI32X8_Z_Z_YM256_IMM8, VINSERTI32X8_Z_Z_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTI32X8_YM256_Z_IMM8, VEXTRACTI32X8_YM256_Z_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTF64X2_Z_Z_XM128_IMM8, VINSERTF64X2_Z_Z_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTF64X2_XM128_Z_IMM8, VEXTRACTF64X2_XM128_Z_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTF64X2_Y_Y_XM128_IMM8, VINSERTF64X2_Y_Y_XM128_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTF64X2_XM128_Y_IMM8, VEXTRACTF64X2_XM128_Y_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTF32X8_Z_Z_YM256_IMM8, VINSERTF32X8_Z_Z_YM256_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VEXTRACTF32X8_YM256_Z_IMM8, VEXTRACTF32X8_YM256_Z_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VINSERTPS_X_X_XM32_IMM8_EVEX, VINSERTPS_X_X_XM32_IMM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPEXTRB_RM32_X_IMM8_EVEX, VPEXTRQ_RM64_X_IMM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPINSRB_X_X_RM32_IMM8_EVEX, VPINSRQ_X_X_RM64_IMM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPCOMPRESSB_ZM512_Z, VPCOMPRESSB_ZM512_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSB_XM128_X, VPCOMPRESSB_XM128_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSB_YM256_Y, VPCOMPRESSB_YM256_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSW_ZM512_Z, VPCOMPRESSW_ZM512_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSW_XM128_X, VPCOMPRESSW_XM128_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSW_YM256_Y, VPCOMPRESSW_YM256_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSD_ZM512_Z, VPCOMPRESSD_ZM512_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSD_XM128_X, VPCOMPRESSD_XM128_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSD_YM256_Y, VPCOMPRESSD_YM256_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSQ_ZM512_Z, VPCOMPRESSQ_ZM512_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSQ_XM128_X, VPCOMPRESSQ_XM128_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCOMPRESSQ_YM256_Y, VPCOMPRESSQ_YM256_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDB_Z_ZM512, VPEXPANDB_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDB_X_XM128, VPEXPANDB_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDB_Y_YM256, VPEXPANDB_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDW_Z_ZM512, VPEXPANDW_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDW_X_XM128, VPEXPANDW_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDW_Y_YM256, VPEXPANDW_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDD_Z_ZM512, VPEXPANDD_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDD_X_XM128, VPEXPANDD_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDD_Y_YM256, VPEXPANDD_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDQ_Z_ZM512, VPEXPANDQ_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDQ_X_XM128, VPEXPANDQ_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPEXPANDQ_Y_YM256, VPEXPANDQ_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCOMPRESSPS_ZM512_Z, VCOMPRESSPS_ZM512_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCOMPRESSPS_XM128_X, VCOMPRESSPS_XM128_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCOMPRESSPS_YM256_Y, VCOMPRESSPS_YM256_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCOMPRESSPD_ZM512_Z, VCOMPRESSPD_ZM512_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCOMPRESSPD_XM128_X, VCOMPRESSPD_XM128_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCOMPRESSPD_YM256_Y, VCOMPRESSPD_YM256_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VEXPANDPS_Z_ZM512, VEXPANDPS_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VEXPANDPS_X_XM128, VEXPANDPS_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VEXPANDPS_Y_YM256, VEXPANDPS_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VEXPANDPD_Z_ZM512, VEXPANDPD_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VEXPANDPD_X_XM128, VEXPANDPD_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VEXPANDPD_Y_YM256, VEXPANDPD_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERDD_Z_VM32Z, VPGATHERDD_Z_VM32Z, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERDD_X_VM32X, VPGATHERDD_X_VM32X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERDD_Y_VM32Y, VPGATHERDD_Y_VM32Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERDQ_Z_VM32Y, VPGATHERDQ_Z_VM32Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERDQ_X_VM32X, VPGATHERDQ_X_VM32X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERDQ_Y_VM32X, VPGATHERDQ_Y_VM32X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERQQ_Z_VM64Z, VPGATHERQQ_Z_VM64Z, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERQQ_X_VM64X, VPGATHERQQ_X_VM64X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERQQ_Y_VM64Y, VPGATHERQQ_Y_VM64Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERQD_Y_VM64Z, VPGATHERQD_Y_VM64Z, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERQD_X_VM64X, VPGATHERQD_X_VM64X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPGATHERQD_X_VM64Y, VPGATHERQD_X_VM64Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERDPS_Z_VM32Z, VGATHERDPS_Z_VM32Z, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERDPS_X_VM32X, VGATHERDPS_X_VM32X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERDPS_Y_VM32Y, VGATHERDPS_Y_VM32Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERQPD_Z_VM64Z, VGATHERQPD_Z_VM64Z, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERQPD_X_VM64X, VGATHERQPD_X_VM64X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERQPD_Y_VM64Y, VGATHERQPD_Y_VM64Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERDPD_Z_VM32Y, VGATHERDPD_Z_VM32Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERDPD_X_VM32X, VGATHERDPD_X_VM32X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERDPD_Y_VM32X, VGATHERDPD_Y_VM32X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERQPS_Y_VM64Z, VGATHERQPS_Y_VM64Z, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERQPS_X_VM64X, VGATHERQPS_X_VM64X, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGATHERQPS_X_VM64Y, VGATHERQPS_X_VM64Y, VECTOR_GATHER, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSCATTERDD_VM32Z_Z, VPSCATTERDD_VM32Y_Y, VECTOR_SCATTER, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSCATTERQD_VM64Z_Y, VPSCATTERQQ_VM64Y_Y, VECTOR_SCATTER, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSCATTERDQ_VM32Y_Z, VPSCATTERDQ_VM32X_Y, VECTOR_SCATTER, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSCATTERDPS_VM32Z_Z, VSCATTERQPD_VM64Y_Y, VECTOR_SCATTER, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVDB_XM128_Z, VPMOVDB_XM128_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVQB_XM64_Z, VPMOVQB_XM64_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVDW_YM256_Z, VPMOVDW_YM256_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVQW_XM128_Z, VPMOVQW_XM128_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVQD_YM256_Z, VPMOVQD_YM256_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVDB_XM32_X, VPMOVDB_XM32_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVDB_XM64_Y, VPMOVDB_XM64_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVQB_XM16_X, VPMOVQB_XM16_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 2), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVQB_XM32_Y, VPMOVQB_XM32_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVDW_XM64_X, VPMOVDW_XM64_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVDW_XM128_Y, VPMOVDW_XM128_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVQW_XM32_X, VPMOVQW_XM32_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVQW_XM64_Y, VPMOVQD_XM64_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVQD_XM128_Y, VPMOVSDB_XM128_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSQB_XM64_Z, VPMOVSQB_XM64_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSDW_YM256_Z, VPMOVSDW_YM256_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSQW_XM128_Z, VPMOVSQW_XM128_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSQD_YM256_Z, VPMOVSQD_YM256_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSDB_XM32_X, VPMOVSDB_XM32_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSDB_XM64_Y, VPMOVSDB_XM64_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSQB_XM16_X, VPMOVSQB_XM16_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 2), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSQB_XM32_Y, VPMOVSQB_XM32_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSDW_XM64_X, VPMOVSDW_XM64_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSDW_XM128_Y, VPMOVSDW_XM128_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSQW_XM32_X, VPMOVSQW_XM32_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSQW_XM64_Y, VPMOVSQD_XM64_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSQD_XM128_Y, VPMOVUSDB_XM128_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSQB_XM64_Z, VPMOVUSQB_XM64_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSDW_YM256_Z, VPMOVUSDW_YM256_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSQW_XM128_Z, VPMOVUSQW_XM128_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSQD_YM256_Z, VPMOVUSQD_YM256_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSDB_XM32_X, VPMOVUSDB_XM32_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSDB_XM64_Y, VPMOVUSDB_XM64_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSQB_XM16_X, VPMOVUSQB_XM16_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 2), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSQB_XM32_Y, VPMOVUSQB_XM32_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSDW_XM64_X, VPMOVUSDW_XM64_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSDW_XM128_Y, VPMOVUSDW_XM128_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSQW_XM32_X, VPMOVUSQW_XM32_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 4), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSQW_XM64_Y, VPMOVUSQD_XM64_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSQD_XM128_Y, VPMOVUSQD_XM128_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVWB_YM256_Z, VPMOVWB_YM256_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVWB_XM64_X, VPMOVWB_XM64_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVWB_XM128_Y, VPMOVWB_XM128_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSWB_YM256_Z, VPMOVSWB_YM256_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSWB_XM64_X, VPMOVSWB_XM64_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSWB_XM128_Y, VPMOVSWB_XM128_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSWB_YM256_Z, VPMOVUSWB_YM256_Z, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSWB_XM64_X, VPMOVUSWB_XM64_X, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVUSWB_XM128_Y, VPMOVUSWB_XM128_Y, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSXBW_Z_YM256, VPMOVSXBW_Z_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSXBW_X_XM64_EVEX, VPMOVSXBW_X_XM64_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSXBW_Y_XM128_EVEX, VPMOVSXBW_Y_XM128_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVZXBW_Z_YM256, VPMOVZXBW_Z_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVZXBW_X_XM64_EVEX, VPMOVZXBW_X_XM64_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVZXBW_Y_XM128_EVEX, VPMOVZXBW_Y_XM128_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSXBD_Z_XM128, VPMOVSXDQ_Z_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSXBD_X_XM32_EVEX, VPMOVSXDQ_X_XM64_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVSXBD_Y_XM64_EVEX, VPMOVSXDQ_Y_XM128_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVZXBD_Z_XM128, VPMOVZXDQ_Z_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVZXBD_X_XM32_EVEX, VPMOVZXDQ_X_XM64_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVZXBD_Y_XM64_EVEX, VPMOVZXDQ_Y_XM128_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2B_Z_K, VPMOVM2B_Z_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2B_X_K, VPMOVM2B_X_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2B_Y_K, VPMOVM2B_Y_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2W_Z_K, VPMOVM2W_Z_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2W_X_K, VPMOVM2W_X_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2W_Y_K, VPMOVM2W_Y_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2D_Z_K, VPMOVM2D_Z_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2D_X_K, VPMOVM2D_X_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2D_Y_K, VPMOVM2D_Y_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2Q_Z_K, VPMOVM2Q_Z_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2Q_X_K, VPMOVM2Q_X_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVM2Q_Y_K, VPMOVM2Q_Y_K, MASK_TO_VECTOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMOVB2M_K_Z, VPMOVQ2M_K_Y, VECTOR_TO_MASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VADDPS_Z_Z_ZM512, VADDPS_Z_Z_Z_ER, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDPS_X_X_XM128_EVEX, VADDPS_X_X_M32BCST, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDPS_Y_Y_YM256_EVEX, VADDPS_Y_Y_M32BCST, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDPD_Z_Z_ZM512, VADDPD_Z_Z_Z_ER, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDPD_X_X_XM128_EVEX, VADDPD_X_X_M64BCST, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDPD_Y_Y_YM256_EVEX, VADDPD_Y_Y_M64BCST, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPS_Z_Z_ZM512, VSUBPS_Z_Z_Z_ER, FSUB, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPS_X_X_XM128_EVEX, VSUBPS_X_X_M32BCST, FSUB, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPS_Y_Y_YM256_EVEX, VSUBPS_Y_Y_M32BCST, FSUB, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPD_Z_Z_ZM512, VSUBPD_Z_Z_Z_ER, FSUB, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPD_X_X_XM128_EVEX, VSUBPD_X_X_M64BCST, FSUB, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPD_Y_Y_YM256_EVEX, VSUBPD_Y_Y_M64BCST, FSUB, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPS_Z_Z_ZM512, VMULPS_Z_Z_Z_ER, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPS_X_X_XM128_EVEX, VMULPS_X_X_M32BCST, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPS_Y_Y_YM256_EVEX, VMULPS_Y_Y_M32BCST, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPD_Z_Z_ZM512, VMULPD_Z_Z_Z_ER, FMUL, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPD_X_X_XM128_EVEX, VMULPD_X_X_M64BCST, FMUL, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPD_Y_Y_YM256_EVEX, VMULPD_Y_Y_M64BCST, FMUL, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPS_Z_Z_ZM512, VDIVPS_Z_Z_Z_ER, FDIV, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPS_X_X_XM128_EVEX, VDIVPS_X_X_M32BCST, FDIV, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPS_Y_Y_YM256_EVEX, VDIVPS_Y_Y_M32BCST, FDIV, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPD_Z_Z_ZM512, VDIVPD_Z_Z_Z_ER, FDIV, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPD_X_X_XM128_EVEX, VDIVPD_X_X_M64BCST, FDIV, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPD_Y_Y_YM256_EVEX, VDIVPD_Y_Y_M64BCST, FDIV, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFPS_Z_Z_ZM512, VSCALEFPS_Z_Z_Z_ER, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFPS_X_X_XM128, VSCALEFPS_X_X_M32BCST, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFPS_Y_Y_YM256, VSCALEFPS_Y_Y_M32BCST, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFPD_Z_Z_ZM512, VSCALEFPD_Z_Z_Z_ER, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFPD_X_X_XM128, VSCALEFPD_X_X_M64BCST, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFPD_Y_Y_YM256, VSCALEFPD_Y_Y_M64BCST, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPS_Z_Z_ZM512, VMINPS_Z_Z_Z_SAE, FMIN, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPS_X_X_XM128_EVEX, VMINPS_X_X_M32BCST, FMIN, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPS_Y_Y_YM256_EVEX, VMINPS_Y_Y_M32BCST, FMIN, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPS_Z_Z_ZM512, VMAXPS_Z_Z_Z_SAE, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPS_X_X_XM128_EVEX, VMAXPS_X_X_M32BCST, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPS_Y_Y_YM256_EVEX, VMAXPS_Y_Y_M32BCST, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPD_Z_Z_ZM512, VMINPD_Z_Z_Z_SAE, FMIN, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPD_X_X_XM128_EVEX, VMINPD_X_X_M64BCST, FMIN, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPD_Y_Y_YM256_EVEX, VMINPD_Y_Y_M64BCST, FMIN, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPD_Z_Z_ZM512, VMAXPD_Z_Z_Z_SAE, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPD_X_X_XM128_EVEX, VMAXPD_X_X_M64BCST, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPD_Y_Y_YM256_EVEX, VMAXPD_Y_Y_M64BCST, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSHUFPS_Z_Z_ZM512_IMM8, VSHUFPS_Z_Z_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFPS_X_X_XM128_IMM8_EVEX, VSHUFPS_X_X_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFPS_Y_Y_YM256_IMM8_EVEX, VSHUFPS_Y_Y_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFPD_Z_Z_ZM512_IMM8, VSHUFPD_Z_Z_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFPD_X_X_XM128_IMM8_EVEX, VSHUFPD_X_X_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFPD_Y_Y_YM256_IMM8_EVEX, VSHUFPD_Y_Y_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFF32X4_Z_Z_ZM512_IMM8, VSHUFF32X4_Z_Z_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFF32X4_Y_Y_YM256_IMM8, VSHUFF32X4_Y_Y_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFF64X2_Z_Z_ZM512_IMM8, VSHUFF64X2_Z_Z_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFF64X2_Y_Y_YM256_IMM8, VSHUFF64X2_Y_Y_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMILPS_Z_Z_ZM512, VPERMILPS_Z_Z_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMILPS_X_X_XM128_EVEX, VPERMILPS_X_X_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMILPS_Y_Y_YM256_EVEX, VPERMILPS_Y_Y_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMILPD_Z_Z_ZM512, VPERMILPD_Z_Z_M64BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMILPD_X_X_XM128_EVEX, VPERMILPD_X_X_M64BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMILPD_Y_Y_YM256_EVEX, VPERMILPD_Y_Y_M64BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMILPS_Z_ZM512_IMM8, VPERMILPS_Z_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMILPS_X_XM128_IMM8_EVEX, VPERMILPS_X_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMILPS_Y_YM256_IMM8_EVEX, VPERMILPS_Y_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMILPD_Z_ZM512_IMM8, VPERMILPD_Z_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMILPD_X_XM128_IMM8_EVEX, VPERMILPD_X_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMILPD_Y_YM256_IMM8_EVEX, VPERMILPD_Y_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMPS_Z_Z_ZM512, VPERMPS_Z_Z_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMPS_Y_Y_YM256_EVEX, VPERMPS_Y_Y_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMPD_Z_Z_ZM512, VPERMPD_Z_Z_M64BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMPD_Y_Y_YM256, VPERMPD_Y_Y_M64BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMPD_Z_ZM512_IMM8, VPERMPD_Z_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMPD_Y_YM256_IMM8_EVEX, VPERMPD_Y_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMT2PS_Z_Z_ZM512, VPERMT2PS_Z_Z_M32BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2PS_X_X_XM128, VPERMT2PS_X_X_M32BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2PS_Y_Y_YM256, VPERMT2PS_Y_Y_M32BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2PD_Z_Z_ZM512, VPERMT2PD_Z_Z_M64BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2PD_X_X_XM128, VPERMT2PD_X_X_M64BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2PD_Y_Y_YM256, VPERMT2PD_Y_Y_M64BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFMADDSUB213PS_Z_Z_ZM512, VFMADDSUB213PS_Z_Z_Z_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PD_Z_Z_ZM512, VFMADDSUB213PD_Z_Z_Z_ER, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PS_Z_Z_ZM512, VFMADDSUB231PS_Z_Z_Z_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PD_Z_Z_ZM512, VFMADDSUB231PD_Z_Z_Z_ER, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PS_X_X_XM128_EVEX, VFMADDSUB213PS_X_X_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PS_Y_Y_YM256_EVEX, VFMADDSUB213PS_Y_Y_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PD_X_X_XM128_EVEX, VFMADDSUB213PD_X_X_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PD_Y_Y_YM256_EVEX, VFMADDSUB213PD_Y_Y_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PS_X_X_XM128_EVEX, VFMADDSUB231PS_X_X_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PS_Y_Y_YM256_EVEX, VFMADDSUB231PS_Y_Y_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PD_X_X_XM128_EVEX, VFMADDSUB231PD_X_X_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PD_Y_Y_YM256_EVEX, VFMADDSUB231PD_Y_Y_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PS_Z_Z_ZM512, VFMSUBADD231PS_Z_Z_Z_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PD_Z_Z_ZM512, VFMSUBADD231PD_Z_Z_Z_ER, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PS_X_X_XM128_EVEX, VFMSUBADD231PS_X_X_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PS_Y_Y_YM256_EVEX, VFMSUBADD231PS_Y_Y_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PD_X_X_XM128_EVEX, VFMSUBADD231PD_X_X_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PD_Y_Y_YM256_EVEX, VFMSUBADD231PD_Y_Y_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132PS_Z_Z_ZM512, VFMADD132PS_Z_Z_Z_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PS_Z_Z_ZM512, VFMADD213PS_Z_Z_Z_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132PD_Z_Z_ZM512, VFMADD132PD_Z_Z_Z_ER, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PD_Z_Z_ZM512, VFMADD213PD_Z_Z_Z_ER, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PD_Z_Z_ZM512, VFMADD231PD_Z_Z_Z_ER, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PS_Z_Z_ZM512, VFMADD231PS_Z_Z_Z_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUB231PD_Z_Z_ZM512, VFMSUB231PD_Z_Z_Z_ER, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUB231PS_Z_Z_ZM512, VFMSUB231PS_Z_Z_Z_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132PS_X_X_XM128_EVEX, VFMADD132PS_X_X_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PS_X_X_XM128_EVEX, VFMADD213PS_X_X_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PS_X_X_XM128_EVEX, VFMADD231PS_X_X_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132PS_Y_Y_YM256_EVEX, VFMADD132PS_Y_Y_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PS_Y_Y_YM256_EVEX, VFMADD213PS_Y_Y_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PS_Y_Y_YM256_EVEX, VFMADD231PS_Y_Y_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132PD_X_X_XM128_EVEX, VFMADD132PD_X_X_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PD_X_X_XM128_EVEX, VFMADD213PD_X_X_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PD_X_X_XM128_EVEX, VFMADD231PD_X_X_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD132PD_Y_Y_YM256_EVEX, VFMADD132PD_Y_Y_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PD_Y_Y_YM256_EVEX, VFMADD213PD_Y_Y_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PD_Y_Y_YM256_EVEX, VFMADD231PD_Y_Y_M64BCST, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPS_Z_ZM512, VSQRTPS_Z_Z_ER, FSQRT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPS_X_XM128_EVEX, VSQRTPS_X_XM128_EVEX, FSQRT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPS_Y_YM256_EVEX, VSQRTPS_Y_YM256_EVEX, FSQRT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPS_X_M32BCST, VSQRTPS_X_M32BCST, FSQRT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPS_Y_M32BCST, VSQRTPS_Y_M32BCST, FSQRT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPD_Z_ZM512, VSQRTPD_Z_Z_ER, FSQRT, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPD_X_XM128_EVEX, VSQRTPD_X_XM128_EVEX, FSQRT, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPD_Y_YM256_EVEX, VSQRTPD_Y_YM256_EVEX, FSQRT, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPD_X_M64BCST, VSQRTPD_X_M64BCST, FSQRT, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPD_Y_M64BCST, VSQRTPD_Y_M64BCST, FSQRT, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRCP14PS_Z_ZM512, VRCP14PS_Z_M32BCST, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCP14PS_X_XM128, VRCP14PS_X_XM128, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCP14PS_Y_YM256, VRCP14PS_Y_YM256, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCP14PS_X_M32BCST, VRCP14PS_X_M32BCST, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCP14PS_Y_M32BCST, VRCP14PS_Y_M32BCST, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCP14PD_Z_ZM512, VRCP14PD_Z_M64BCST, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCP14PD_X_XM128, VRCP14PD_X_XM128, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCP14PD_Y_YM256, VRCP14PD_Y_YM256, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCP14PD_X_M64BCST, VRCP14PD_X_M64BCST, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCP14PD_Y_M64BCST, VRCP14PD_Y_M64BCST, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14PS_Z_ZM512, VRSQRT14PS_Z_M32BCST, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14PS_X_XM128, VRSQRT14PS_X_XM128, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14PS_Y_YM256, VRSQRT14PS_Y_YM256, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14PS_X_M32BCST, VRSQRT14PS_X_M32BCST, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14PS_Y_M32BCST, VRSQRT14PS_Y_M32BCST, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14PD_Z_ZM512, VRSQRT14PD_Z_M64BCST, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14PD_X_XM128, VRSQRT14PD_X_XM128, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14PD_Y_YM256, VRSQRT14PD_Y_YM256, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14PD_X_M64BCST, VRSQRT14PD_X_M64BCST, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14PD_Y_M64BCST, VRSQRT14PD_Y_M64BCST, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VGETEXPPS_Z_ZM512, VGETEXPPS_Z_Z_SAE, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPS_X_XM128, VGETEXPPS_X_XM128, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPS_Y_YM256, VGETEXPPS_Y_YM256, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPS_X_M32BCST, VGETEXPPS_X_M32BCST, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPS_Y_M32BCST, VGETEXPPS_Y_M32BCST, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPD_Z_ZM512, VGETEXPPD_Z_Z_SAE, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPD_X_XM128, VGETEXPPD_X_XM128, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPD_Y_YM256, VGETEXPPD_Y_YM256, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPD_X_M64BCST, VGETEXPPD_X_M64BCST, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPD_Y_M64BCST, VGETEXPPD_Y_M64BCST, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRNDSCALEPS_Z_ZM512_IMM8, VRNDSCALEPS_Z_Z_SAE_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRNDSCALEPS_X_XM128_IMM8, VRNDSCALEPS_X_M32BCST_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRNDSCALEPS_Y_YM256_IMM8, VRNDSCALEPS_Y_M32BCST_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRNDSCALEPD_Z_ZM512_IMM8, VRNDSCALEPD_Z_Z_SAE_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRNDSCALEPD_X_XM128_IMM8, VRNDSCALEPD_X_M64BCST_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRNDSCALEPD_Y_YM256_IMM8, VRNDSCALEPD_Y_M64BCST_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETMANTPS_Z_ZM512_IMM8, VGETMANTPS_Z_Z_SAE_IMM8, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETMANTPS_X_XM128_IMM8, VGETMANTPS_X_M32BCST_IMM8, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETMANTPS_Y_YM256_IMM8, VGETMANTPS_Y_M32BCST_IMM8, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETMANTPD_Z_ZM512_IMM8, VGETMANTPD_Z_Z_SAE_IMM8, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETMANTPD_X_XM128_IMM8, VGETMANTPD_X_M64BCST_IMM8, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETMANTPD_Y_YM256_IMM8, VGETMANTPD_Y_M64BCST_IMM8, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFIXUPIMMPS_Z_Z_ZM512_IMM8, VFIXUPIMMPS_Z_Z_Z_SAE_IMM8, FSCALE, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFIXUPIMMPS_X_X_XM128_IMM8, VFIXUPIMMPS_X_X_M32BCST_IMM8, FSCALE, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFIXUPIMMPS_Y_Y_YM256_IMM8, VFIXUPIMMPS_Y_Y_M32BCST_IMM8, FSCALE, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFIXUPIMMPD_Z_Z_ZM512_IMM8, VFIXUPIMMPD_Z_Z_Z_SAE_IMM8, FSCALE, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFIXUPIMMPD_X_X_XM128_IMM8, VFIXUPIMMPD_X_X_M64BCST_IMM8, FSCALE, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFIXUPIMMPD_Y_Y_YM256_IMM8, VFIXUPIMMPD_Y_Y_M64BCST_IMM8, FSCALE, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRANGEPS_Z_Z_ZM512_IMM8, VRANGEPS_Z_Z_Z_SAE_IMM8, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRANGEPS_X_X_XM128_IMM8, VRANGEPS_X_X_M32BCST_IMM8, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRANGEPS_Y_Y_YM256_IMM8, VRANGEPS_Y_Y_M32BCST_IMM8, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRANGEPD_Z_Z_ZM512_IMM8, VRANGEPD_Z_Z_Z_SAE_IMM8, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRANGEPD_X_X_XM128_IMM8, VRANGEPD_X_X_M64BCST_IMM8, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRANGEPD_Y_Y_YM256_IMM8, VRANGEPD_Y_Y_M64BCST_IMM8, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VREDUCEPS_Z_ZM512_IMM8, VREDUCEPS_Z_Z_SAE_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VREDUCEPS_X_XM128_IMM8, VREDUCEPS_X_M32BCST_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VREDUCEPS_Y_YM256_IMM8, VREDUCEPS_Y_M32BCST_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VREDUCEPD_Z_ZM512_IMM8, VREDUCEPD_Z_Z_SAE_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VREDUCEPD_X_XM128_IMM8, VREDUCEPD_X_M64BCST_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VREDUCEPD_Y_YM256_IMM8, VREDUCEPD_Y_M64BCST_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFPCLASSPS_K_XM128_IMM8, VFPCLASSPS_K_M32BCST16_IMM8, VECTOR_COMPARE, MOVE, 4, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VFPCLASSPD_K_XM128_IMM8, VFPCLASSPD_K_M64BCST8_IMM8, VECTOR_COMPARE, MOVE, 8, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VCVTDQ2PS_Z_ZM512, VCVTDQ2PS_Z_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PS_X_XM128_EVEX, VCVTDQ2PS_X_XM128_EVEX, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PS_Y_YM256_EVEX, VCVTDQ2PS_Y_YM256_EVEX, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PS_X_M32BCST, VCVTDQ2PS_X_M32BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PS_Y_M32BCST, VCVTDQ2PS_Y_M32BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2DQ_Z_ZM512, VCVTPS2DQ_Z_Z_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2DQ_X_XM128_EVEX, VCVTPS2DQ_X_XM128_EVEX, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2DQ_Y_YM256_EVEX, VCVTPS2DQ_Y_YM256_EVEX, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2DQ_X_M32BCST, VCVTPS2DQ_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2DQ_Y_M32BCST, VCVTPS2DQ_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQ_Z_ZM512, VCVTTPS2DQ_Z_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQ_X_XM128_EVEX, VCVTTPS2DQ_X_XM128_EVEX, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQ_Y_YM256_EVEX, VCVTTPS2DQ_Y_YM256_EVEX, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQ_X_M32BCST, VCVTTPS2DQ_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQ_Y_M32BCST, VCVTTPS2DQ_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUDQ2PS_Z_ZM512, VCVTUDQ2PS_Z_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUDQ2PS_X_XM128, VCVTUDQ2PS_X_XM128, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUDQ2PS_Y_YM256, VCVTUDQ2PS_Y_YM256, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUDQ2PS_X_M32BCST, VCVTUDQ2PS_X_M32BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUDQ2PS_Y_M32BCST, VCVTUDQ2PS_Y_M32BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2UDQ_Z_ZM512, VCVTPS2UDQ_Z_Z_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2UDQ_X_XM128, VCVTPS2UDQ_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2UDQ_Y_YM256, VCVTPS2UDQ_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2UDQ_X_M32BCST, VCVTPS2UDQ_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2UDQ_Y_M32BCST, VCVTPS2UDQ_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UDQ_Z_ZM512, VCVTTPS2UDQ_Z_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UDQ_X_XM128, VCVTTPS2UDQ_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UDQ_Y_YM256, VCVTTPS2UDQ_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UDQ_X_M32BCST, VCVTTPS2UDQ_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UDQ_Y_M32BCST, VCVTTPS2UDQ_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PD_Z_YM256, VCVTDQ2PD_Z_M32BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PD_X_XM64_EVEX, VCVTDQ2PD_X_M32BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PD_Y_XM128_EVEX, VCVTDQ2PD_Y_M32BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUDQ2PD_Z_YM256, VCVTUDQ2PD_Z_M32BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUDQ2PD_X_XM64, VCVTUDQ2PD_X_M32BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUDQ2PD_Y_XM128, VCVTUDQ2PD_Y_M32BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PD_Z_YM256, VCVTPS2PD_Z_Y_SAE, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PD_X_XM64_EVEX, VCVTPS2PD_X_M32BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PD_Y_XM128_EVEX, VCVTPS2PD_Y_M32BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2QQ_Z_YM256, VCVTPS2QQ_Z_Y_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2QQ_X_XM64, VCVTPS2QQ_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2QQ_Y_XM128, VCVTPS2QQ_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2UQQ_Z_YM256, VCVTPS2UQQ_Z_Y_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2UQQ_X_XM64, VCVTPS2UQQ_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2UQQ_Y_XM128, VCVTPS2UQQ_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2QQ_Z_YM256, VCVTTPS2QQ_Z_Y_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2QQ_X_XM64, VCVTTPS2QQ_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2QQ_Y_XM128, VCVTTPS2QQ_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UQQ_Z_YM256, VCVTTPS2UQQ_Z_Y_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UQQ_X_XM64, VCVTTPS2UQQ_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UQQ_Y_XM128, VCVTPD2DQ_Y_Z_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2DQ_X_XM128_EVEX, VCVTPD2DQ_X_M64BCST4, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2DQ_Y_ZM512, VCVTTPD2DQ_Y_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2DQ_X_XM128_EVEX, VCVTTPD2DQ_X_M64BCST4, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2UDQ_Y_ZM512, VCVTPD2UDQ_Y_Z_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2UDQ_X_XM128, VCVTPD2UDQ_X_M64BCST4, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UDQ_Y_ZM512, VCVTTPD2UDQ_Y_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UDQ_X_XM128, VCVTTPD2UDQ_X_M64BCST4, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2PS_Y_ZM512, VCVTPD2PS_Y_Z_ER, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2PS_X_XM128_EVEX, VCVTPD2PS_X_M64BCST4, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTQQ2PS_Y_ZM512, VCVTQQ2PS_Y_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTQQ2PS_X_XM128, VCVTQQ2PS_X_M64BCST4, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUQQ2PS_Y_ZM512, VCVTUQQ2PS_Y_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUQQ2PS_X_XM128, VCVTUQQ2PS_X_M64BCST4, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2QQ_Z_ZM512, VCVTPD2QQ_Z_Z_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2QQ_X_XM128, VCVTPD2QQ_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2QQ_Y_YM256, VCVTPD2QQ_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2QQ_X_M64BCST, VCVTPD2QQ_X_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2QQ_Y_M64BCST, VCVTPD2QQ_Y_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2UQQ_Z_ZM512, VCVTPD2UQQ_Z_Z_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2UQQ_X_XM128, VCVTPD2UQQ_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2UQQ_Y_YM256, VCVTPD2UQQ_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2UQQ_X_M64BCST, VCVTPD2UQQ_X_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPD2UQQ_Y_M64BCST, VCVTPD2UQQ_Y_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2QQ_Z_ZM512, VCVTTPD2QQ_Z_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2QQ_X_XM128, VCVTTPD2QQ_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2QQ_Y_YM256, VCVTTPD2QQ_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2QQ_X_M64BCST, VCVTTPD2QQ_X_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2QQ_Y_M64BCST, VCVTTPD2QQ_Y_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UQQ_Z_ZM512, VCVTTPD2UQQ_Z_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UQQ_X_XM128, VCVTTPD2UQQ_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UQQ_Y_YM256, VCVTTPD2UQQ_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UQQ_X_M64BCST, VCVTTPD2UQQ_X_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UQQ_Y_M64BCST, VCVTTPD2UQQ_Y_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTQQ2PD_Z_ZM512, VCVTQQ2PD_Z_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTQQ2PD_X_XM128, VCVTQQ2PD_X_XM128, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTQQ2PD_Y_YM256, VCVTQQ2PD_Y_YM256, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTQQ2PD_X_M64BCST, VCVTQQ2PD_X_M64BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTQQ2PD_Y_M64BCST, VCVTQQ2PD_Y_M64BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUQQ2PD_Z_ZM512, VCVTUQQ2PD_Z_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUQQ2PD_X_XM128, VCVTUQQ2PD_X_XM128, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUQQ2PD_Y_YM256, VCVTUQQ2PD_Y_YM256, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUQQ2PD_X_M64BCST, VCVTUQQ2PD_X_M64BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUQQ2PD_Y_M64BCST, VCVTUQQ2PD_Y_M64BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PS_Z_YM256, VCVTPH2PS_Z_Y_SAE, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PS_X_XM64_EVEX, VCVTPH2PS_X_XM64_EVEX, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PS_Y_XM128_EVEX, VCVTPH2PS_Y_XM128_EVEX, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PH_YM256_Z_IMM8, VCVTPS2PH_Y_Z_SAE_IMM8, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PH_XM64_X_IMM8_EVEX, VCVTPS2PH_XM64_X_IMM8_EVEX, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 8), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PH_XM128_Y_IMM8_EVEX, VCVTPS2PH_XM128_Y_IMM8_EVEX, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDSS_X_X_XM32_EVEX, VADDSS_X_X_X_ER, FADD, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDSD_X_X_XM64_EVEX, VADDSD_X_X_X_ER, FADD, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULSS_X_X_XM32_EVEX, VMULSS_X_X_X_ER, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULSD_X_X_XM64_EVEX, VMULSD_X_X_X_ER, FMUL, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBSS_X_X_XM32_EVEX, VSUBSS_X_X_X_ER, FSUB, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBSD_X_X_XM64_EVEX, VSUBSD_X_X_X_ER, FSUB, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVSS_X_X_XM32_EVEX, VDIVSS_X_X_X_ER, FDIV, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVSD_X_X_XM64_EVEX, VDIVSD_X_X_X_ER, FDIV, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTSS_X_X_XM32_EVEX, VSQRTSS_X_X_X_ER, FSQRT, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTSD_X_X_XM64_EVEX, VSQRTSD_X_X_X_ER, FSQRT, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINSS_X_X_XM32_EVEX, VMINSS_X_X_X_SAE, FMIN, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINSD_X_X_XM64_EVEX, VMINSD_X_X_X_SAE, FMIN, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXSS_X_X_XM32_EVEX, VMAXSS_X_X_X_SAE, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXSD_X_X_XM64_EVEX, VMAXSD_X_X_X_SAE, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213SS_X_X_XM32_EVEX, VFMADD213SS_X_X_X_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213SD_X_X_XM64_EVEX, VFMADD213SD_X_X_X_ER, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231SS_X_X_XM32_EVEX, VFMADD231SS_X_X_X_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231SD_X_X_XM64_EVEX, VFMADD231SD_X_X_X_ER, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUB231SS_X_X_XM32_EVEX, VFMSUB231SS_X_X_X_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUB231SD_X_X_XM64_EVEX, VFMSUB231SD_X_X_X_ER, FMA, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFSS_X_X_XM32, VSCALEFSS_X_X_X_ER, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFSD_X_X_XM64, VSCALEFSD_X_X_X_ER, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPSS_X_X_XM32, VGETEXPSS_X_X_X_SAE, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPSD_X_X_XM64, VGETEXPSD_X_X_X_SAE, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETMANTSS_X_X_XM32_IMM8, VGETMANTSS_X_X_X_SAE_IMM8, FSCALE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETMANTSD_X_X_XM64_IMM8, VGETMANTSD_X_X_X_SAE_IMM8, FSCALE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRNDSCALESS_X_X_XM32_IMM8, VRNDSCALESS_X_X_X_SAE_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRNDSCALESD_X_X_XM64_IMM8, VRNDSCALESD_X_X_X_SAE_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFIXUPIMMSS_X_X_XM32_IMM8, VFIXUPIMMSS_X_X_X_SAE_IMM8, FSCALE, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFIXUPIMMSD_X_X_XM64_IMM8, VFIXUPIMMSD_X_X_X_SAE_IMM8, FSCALE, MODIFY, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRANGESS_X_X_XM32_IMM8, VRANGESS_X_X_X_SAE_IMM8, FMAX, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRANGESD_X_X_XM64_IMM8, VRANGESD_X_X_X_SAE_IMM8, FMAX, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VREDUCESS_X_X_XM32_IMM8, VREDUCESS_X_X_X_SAE_IMM8, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VREDUCESD_X_X_XM64_IMM8, VREDUCESD_X_X_X_SAE_IMM8, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFPCLASSSS_K_XM32_IMM8, VFPCLASSSS_K_XM32_IMM8, VECTOR_COMPARE, MOVE, 4, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VFPCLASSSD_K_XM64_IMM8, VFPCLASSSD_K_XM64_IMM8, VECTOR_COMPARE, MOVE, 8, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VRCP14SS_X_X_XM32, VRCP14SS_X_X_XM32, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCP14SD_X_X_XM64, VRCP14SD_X_X_XM64, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14SS_X_X_XM32, VRSQRT14SS_X_X_XM32, FAPPROXIMATE, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRT14SD_X_X_XM64, VRSQRT14SD_X_X_XM64, FAPPROXIMATE, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VCVTSI2SS_X_X_RM32_EVEX, VCVTUSI2SD_X_X_R64_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTSS2SD_X_X_XM32_EVEX, VCVTSD2SS_X_X_X_ER, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTSS2SI_R32_XM32_EVEX, VCVTTSD2USI_R64_X_SAE, FLOAT_TO_INT, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCOMISS_X_XM32_EVEX, VCOMISS_X_X_SAE, FCOMPARE_SIGNALING, READ, 4, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCOMISD_X_XM64_EVEX, VCOMISD_X_X_SAE, FCOMPARE_SIGNALING, READ, 8, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VUCOMISS_X_XM32_EVEX, VUCOMISS_X_X_SAE, FCOMPARE, READ, 4, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VUCOMISD_X_XM64_EVEX, VUCOMISD_X_X_SAE, FCOMPARE, READ, 8, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCMPSS_K_X_XM32_IMM8, VCMPSS_K_X_X_SAE_IMM8, VECTOR_COMPARE, MOVE, 4, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCMPSD_K_X_XM64_IMM8, VCMPSD_K_X_X_SAE_IMM8, VECTOR_COMPARE, MOVE, 8, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCMPPS_K_Z_ZM512_IMM8, VCMPPS_K_Y_M32BCST_IMM8, VECTOR_COMPARE, MOVE, 4, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCMPPD_K_Z_ZM512_IMM8, VCMPPD_K_Y_M64BCST_IMM8, VECTOR_COMPARE, MOVE, 8, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VPADDB_Z_Z_ZM512, VPADDB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDB_X_X_XM128_EVEX, VPADDB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDB_Y_Y_YM256_EVEX, VPADDB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDW_Z_Z_ZM512, VPADDW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDW_X_X_XM128_EVEX, VPADDW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDW_Y_Y_YM256_EVEX, VPADDW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDSB_Z_Z_ZM512, VPADDSB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDSB_X_X_XM128_EVEX, VPADDSB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDSB_Y_Y_YM256_EVEX, VPADDSB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDSW_Z_Z_ZM512, VPADDSW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDSW_X_X_XM128_EVEX, VPADDSW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDSW_Y_Y_YM256_EVEX, VPADDSW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDUSB_Z_Z_ZM512, VPADDUSB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDUSB_X_X_XM128_EVEX, VPADDUSB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDUSB_Y_Y_YM256_EVEX, VPADDUSB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDUSW_Z_Z_ZM512, VPADDUSW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDUSW_X_X_XM128_EVEX, VPADDUSW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDUSW_Y_Y_YM256_EVEX, VPADDUSW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDD_Z_Z_ZM512, VPADDD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDD_X_X_XM128_EVEX, VPADDD_X_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDD_Y_Y_YM256_EVEX, VPADDD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDQ_Z_Z_ZM512, VPADDQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDQ_X_X_XM128_EVEX, VPADDQ_X_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPADDQ_Y_Y_YM256_EVEX, VPADDQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSUBB_Z_Z_ZM512, VPSUBB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBB_X_X_XM128_EVEX, VPSUBB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBB_Y_Y_YM256_EVEX, VPSUBB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBW_Z_Z_ZM512, VPSUBW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBW_X_X_XM128_EVEX, VPSUBW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBW_Y_Y_YM256_EVEX, VPSUBW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBSB_Z_Z_ZM512, VPSUBSB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBSB_X_X_XM128_EVEX, VPSUBSB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBSB_Y_Y_YM256_EVEX, VPSUBSB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBSW_Z_Z_ZM512, VPSUBSW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBSW_X_X_XM128_EVEX, VPSUBSW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBSW_Y_Y_YM256_EVEX, VPSUBSW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBUSB_Z_Z_ZM512, VPSUBUSB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBUSB_X_X_XM128_EVEX, VPSUBUSB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBUSB_Y_Y_YM256_EVEX, VPSUBUSB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBUSW_Z_Z_ZM512, VPSUBUSW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBUSW_X_X_XM128_EVEX, VPSUBUSW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBUSW_Y_Y_YM256_EVEX, VPSUBUSW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPAVGB_Z_Z_ZM512, VPAVGB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPAVGB_X_X_XM128_EVEX, VPAVGB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPAVGB_Y_Y_YM256_EVEX, VPAVGB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPAVGW_Z_Z_ZM512, VPAVGW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPAVGW_X_X_XM128_EVEX, VPAVGW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPAVGW_Y_Y_YM256_EVEX, VPAVGW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSUBD_Z_Z_ZM512, VPSUBD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBD_X_X_XM128_EVEX, VPSUBD_X_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBD_Y_Y_YM256_EVEX, VPSUBD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBQ_Z_Z_ZM512, VPSUBQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBQ_X_X_XM128_EVEX, VPSUBQ_X_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPSUBQ_Y_Y_YM256_EVEX, VPSUBQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPANDQ_Z_Z_ZM512, VPANDQ_Z_Z_M64BCST, VECTOR_AND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPANDQ_X_X_XM128, VPANDQ_X_X_M64BCST, VECTOR_AND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPANDQ_Y_Y_YM256, VPANDQ_Y_Y_M64BCST, VECTOR_AND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPORQ_Z_Z_ZM512, VPORQ_Z_Z_M64BCST, VECTOR_OR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPORQ_X_X_XM128, VPORQ_X_X_M64BCST, VECTOR_OR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPORQ_Y_Y_YM256, VPORQ_Y_Y_M64BCST, VECTOR_OR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPXORQ_Z_Z_ZM512, VPXORQ_Z_Z_M64BCST, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPXORQ_X_X_XM128, VPXORQ_X_X_M64BCST, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPXORQ_Y_Y_YM256, VPXORQ_Y_Y_M64BCST, VECTOR_XOR, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_ZERO_IDIOM) \
    X(VPMINUB_Z_Z_ZM512, VPMINUB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUB_X_X_XM128_EVEX, VPMINUB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUB_Y_Y_YM256_EVEX, VPMINUB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUB_Z_Z_ZM512, VPMAXUB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUB_X_X_XM128_EVEX, VPMAXUB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUB_Y_Y_YM256_EVEX, VPMAXUB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSB_Z_Z_ZM512, VPMINSB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSB_X_X_XM128_EVEX, VPMINSB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSB_Y_Y_YM256_EVEX, VPMINSB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSB_Z_Z_ZM512, VPMAXSB_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSB_X_X_XM128_EVEX, VPMAXSB_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSB_Y_Y_YM256_EVEX, VPMAXSB_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUW_Z_Z_ZM512, VPMINUW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUW_X_X_XM128_EVEX, VPMINUW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUW_Y_Y_YM256_EVEX, VPMINUW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUW_Z_Z_ZM512, VPMAXUW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUW_X_X_XM128_EVEX, VPMAXUW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUW_Y_Y_YM256_EVEX, VPMAXUW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSW_Z_Z_ZM512, VPMINSW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSW_X_X_XM128_EVEX, VPMINSW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSW_Y_Y_YM256_EVEX, VPMINSW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSW_Z_Z_ZM512, VPMAXSW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSW_X_X_XM128_EVEX, VPMAXSW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSW_Y_Y_YM256_EVEX, VPMAXSW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUD_Z_Z_ZM512, VPMINUD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUD_X_X_XM128_EVEX, VPMINUD_X_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUD_Y_Y_YM256_EVEX, VPMINUD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUD_Z_Z_ZM512, VPMAXUD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUD_X_X_XM128_EVEX, VPMAXUD_X_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUD_Y_Y_YM256_EVEX, VPMAXUD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSD_Z_Z_ZM512, VPMINSD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSD_X_X_XM128_EVEX, VPMINSD_X_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSD_Y_Y_YM256_EVEX, VPMINSD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSD_Z_Z_ZM512, VPMAXSD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSD_X_X_XM128_EVEX, VPMAXSD_X_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSD_Y_Y_YM256_EVEX, VPMAXSD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUQ_Z_Z_ZM512, VPMINUQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUQ_X_X_XM128, VPMINUQ_X_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINUQ_Y_Y_YM256, VPMINUQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUQ_Z_Z_ZM512, VPMAXUQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUQ_X_X_XM128, VPMAXUQ_X_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXUQ_Y_Y_YM256, VPMAXUQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSQ_Z_Z_ZM512, VPMINSQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSQ_X_X_XM128, VPMINSQ_X_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMINSQ_Y_Y_YM256, VPMINSQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSQ_Z_Z_ZM512, VPMAXSQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSQ_X_X_XM128, VPMAXSQ_X_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMAXSQ_Y_Y_YM256, VPMAXSQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLD_Z_Z_ZM512, VPMULLD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLD_X_X_XM128_EVEX, VPMULLD_X_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLD_Y_Y_YM256_EVEX, VPMULLD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLW_Z_Z_ZM512, VPMULLW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLW_X_X_XM128_EVEX, VPMULLW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLW_Y_Y_YM256_EVEX, VPMULLW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHW_Z_Z_ZM512, VPMULHW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHW_X_X_XM128_EVEX, VPMULHW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHW_Y_Y_YM256_EVEX, VPMULHW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHUW_Z_Z_ZM512, VPMULHUW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHUW_X_X_XM128_EVEX, VPMULHUW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHUW_Y_Y_YM256_EVEX, VPMULHUW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHRSW_Z_Z_ZM512, VPMULHRSW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHRSW_X_X_XM128_EVEX, VPMULHRSW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULHRSW_Y_Y_YM256_EVEX, VPMULHRSW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADDWD_Z_Z_ZM512, VPMADDWD_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADDWD_X_X_XM128_EVEX, VPMADDWD_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADDWD_Y_Y_YM256_EVEX, VPMADDWD_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADDUBSW_Z_Z_ZM512, VPMADDUBSW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADDUBSW_X_X_XM128_EVEX, VPMADDUBSW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADDUBSW_Y_Y_YM256_EVEX, VPMADDUBSW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLQ_Z_Z_ZM512, VPMULLQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLQ_X_X_XM128, VPMULLQ_X_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULLQ_Y_Y_YM256, VPMULLQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULUDQ_Z_Z_ZM512, VPMULUDQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULUDQ_X_X_XM128_EVEX, VPMULUDQ_X_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULUDQ_Y_Y_YM256_EVEX, VPMULUDQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULDQ_Z_Z_ZM512, VPMULDQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULDQ_X_X_XM128_EVEX, VPMULDQ_X_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULDQ_Y_Y_YM256_EVEX, VPMULDQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUSD_Z_Z_ZM512, VPDPBUSD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUSD_X_X_XM128_EVEX, VPDPBUSD_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUSD_Y_Y_YM256_EVEX, VPDPBUSD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUSDS_Z_Z_ZM512, VPDPBUSDS_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUSDS_X_X_XM128_EVEX, VPDPBUSDS_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUSDS_Y_Y_YM256_EVEX, VPDPBUSDS_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSSD_Z_Z_ZM512, VPDPWSSD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSSD_X_X_XM128_EVEX, VPDPWSSD_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSSD_Y_Y_YM256_EVEX, VPDPWSSD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSSDS_Z_Z_ZM512, VPDPWSSDS_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSSDS_X_X_XM128_EVEX, VPDPWSSDS_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSSDS_Y_Y_YM256_EVEX, VPDPWSSDS_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    /* AVX10.2's EVEX forms of AVX-VNNI-INT8's and AVX-VNNI-INT16's dot products, as AVX-512VNNI's. */ \
    X(VPDPBSSD_Z_Z_ZM512, VPDPBSSD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSSD_X_X_XM128_EVEX, VPDPBSSD_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSSD_Y_Y_YM256_EVEX, VPDPBSSD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSSDS_Z_Z_ZM512, VPDPBSSDS_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSSDS_X_X_XM128_EVEX, VPDPBSSDS_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSSDS_Y_Y_YM256_EVEX, VPDPBSSDS_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSUD_Z_Z_ZM512, VPDPBSUD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSUD_X_X_XM128_EVEX, VPDPBSUD_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSUD_Y_Y_YM256_EVEX, VPDPBSUD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSUDS_Z_Z_ZM512, VPDPBSUDS_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSUDS_X_X_XM128_EVEX, VPDPBSUDS_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBSUDS_Y_Y_YM256_EVEX, VPDPBSUDS_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUUD_Z_Z_ZM512, VPDPBUUD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUUD_X_X_XM128_EVEX, VPDPBUUD_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUUD_Y_Y_YM256_EVEX, VPDPBUUD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUUDS_Z_Z_ZM512, VPDPBUUDS_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUUDS_X_X_XM128_EVEX, VPDPBUUDS_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPBUUDS_Y_Y_YM256_EVEX, VPDPBUUDS_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSUD_Z_Z_ZM512, VPDPWSUD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSUD_X_X_XM128_EVEX, VPDPWSUD_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSUD_Y_Y_YM256_EVEX, VPDPWSUD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSUDS_Z_Z_ZM512, VPDPWSUDS_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSUDS_X_X_XM128_EVEX, VPDPWSUDS_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWSUDS_Y_Y_YM256_EVEX, VPDPWSUDS_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUSD_Z_Z_ZM512, VPDPWUSD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUSD_X_X_XM128_EVEX, VPDPWUSD_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUSD_Y_Y_YM256_EVEX, VPDPWUSD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUSDS_Z_Z_ZM512, VPDPWUSDS_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUSDS_X_X_XM128_EVEX, VPDPWUSDS_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUSDS_Y_Y_YM256_EVEX, VPDPWUSDS_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUUD_Z_Z_ZM512, VPDPWUUD_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUUD_X_X_XM128_EVEX, VPDPWUUD_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUUD_Y_Y_YM256_EVEX, VPDPWUUD_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUUDS_Z_Z_ZM512, VPDPWUUDS_Z_Z_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUUDS_X_X_XM128_EVEX, VPDPWUUDS_X_X_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPDPWUUDS_Y_Y_YM256_EVEX, VPDPWUUDS_Y_Y_M32BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    /* AVX10.2's saturating conversions with truncation, as the AVX-512 ones they saturate. */ \
    X(VCVTTPS2DQS_Z_ZM512, VCVTTPS2DQS_Z_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQS_X_XM128, VCVTTPS2DQS_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQS_Y_YM256, VCVTTPS2DQS_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQS_X_M32BCST, VCVTTPS2DQS_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2DQS_Y_M32BCST, VCVTTPS2DQS_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UDQS_Z_ZM512, VCVTTPS2UDQS_Z_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UDQS_X_XM128, VCVTTPS2UDQS_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UDQS_Y_YM256, VCVTTPS2UDQS_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UDQS_X_M32BCST, VCVTTPS2UDQS_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UDQS_Y_M32BCST, VCVTTPS2UDQS_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2QQS_Z_YM256, VCVTTPS2QQS_Z_Y_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2QQS_X_XM64, VCVTTPS2QQS_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2QQS_Y_XM128, VCVTTPS2QQS_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UQQS_Z_YM256, VCVTTPS2UQQS_Z_Y_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UQQS_X_XM64, VCVTTPS2UQQS_X_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPS2UQQS_Y_XM128, VCVTTPS2UQQS_Y_M32BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2DQS_Y_ZM512, VCVTTPD2DQS_Y_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2DQS_X_XM128, VCVTTPD2DQS_X_M64BCST4, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UDQS_Y_ZM512, VCVTTPD2UDQS_Y_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UDQS_X_XM128, VCVTTPD2UDQS_X_M64BCST4, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2QQS_Z_ZM512, VCVTTPD2QQS_Z_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2QQS_X_XM128, VCVTTPD2QQS_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2QQS_Y_YM256, VCVTTPD2QQS_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2QQS_X_M64BCST, VCVTTPD2QQS_X_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2QQS_Y_M64BCST, VCVTTPD2QQS_Y_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UQQS_Z_ZM512, VCVTTPD2UQQS_Z_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UQQS_X_XM128, VCVTTPD2UQQS_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UQQS_Y_YM256, VCVTTPD2UQQS_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UQQS_X_M64BCST, VCVTTPD2UQQS_X_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPD2UQQS_Y_M64BCST, VCVTTPD2UQQS_Y_M64BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    /* AVX10.2's bf16 operations, without MXCSR or exceptions, as VCVTNEPS2BF16's: scale, exponent, approximations, \
       maximum and minimum; and its scalar compare into the flags, as VCOMISS's. */ \
    X(VSCALEFBF16_Z_Z_ZM512, VSCALEFBF16_Z_Z_M16BCST, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSCALEFBF16_X_X_XM128, VSCALEFBF16_X_X_M16BCST, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSCALEFBF16_Y_Y_YM256, VSCALEFBF16_Y_Y_M16BCST, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGETEXPBF16_Z_ZM512, VGETEXPBF16_Z_M16BCST, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGETEXPBF16_X_XM128, VGETEXPBF16_X_XM128, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGETEXPBF16_Y_YM256, VGETEXPBF16_Y_YM256, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGETEXPBF16_X_M16BCST, VGETEXPBF16_X_M16BCST, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGETEXPBF16_Y_M16BCST, VGETEXPBF16_Y_M16BCST, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VRCPBF16_Z_ZM512, VRCPBF16_Z_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VRCPBF16_X_XM128, VRCPBF16_X_XM128, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VRCPBF16_Y_YM256, VRCPBF16_Y_YM256, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VRCPBF16_X_M16BCST, VRCPBF16_X_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VRCPBF16_Y_M16BCST, VRCPBF16_Y_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VRSQRTBF16_Z_ZM512, VRSQRTBF16_Z_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VRSQRTBF16_X_XM128, VRSQRTBF16_X_XM128, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VRSQRTBF16_Y_YM256, VRSQRTBF16_Y_YM256, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VRSQRTBF16_X_M16BCST, VRSQRTBF16_X_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VRSQRTBF16_Y_M16BCST, VRSQRTBF16_Y_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMAXBF16_Z_Z_ZM512, VMAXBF16_Z_Z_M16BCST, FMAX, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMAXBF16_X_X_XM128, VMAXBF16_X_X_M16BCST, FMAX, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMAXBF16_Y_Y_YM256, VMAXBF16_Y_Y_M16BCST, FMAX, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMINBF16_Z_Z_ZM512, VMINBF16_Z_Z_M16BCST, FMIN, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMINBF16_X_X_XM128, VMINBF16_X_X_M16BCST, FMIN, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMINBF16_Y_Y_YM256, VMINBF16_Y_Y_M16BCST, FMIN, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCOMISBF16_X_XM16, VCOMISBF16_X_XM16, FCOMPARE_SIGNALING, READ, 2, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, 0) \
    /* AVX10.2's bf16 arithmetic, square root and fused multiply-adds in the 213 order (clang's), without MXCSR or \
       exceptions too. */ \
    X(VADDBF16_Z_Z_ZM512, VADDBF16_Z_Z_M16BCST, FADD, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VADDBF16_X_X_XM128, VADDBF16_X_X_M16BCST, FADD, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VADDBF16_Y_Y_YM256, VADDBF16_Y_Y_M16BCST, FADD, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMULBF16_Z_Z_ZM512, VMULBF16_Z_Z_M16BCST, FMUL, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMULBF16_X_X_XM128, VMULBF16_X_X_M16BCST, FMUL, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMULBF16_Y_Y_YM256, VMULBF16_Y_Y_M16BCST, FMUL, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSUBBF16_Z_Z_ZM512, VSUBBF16_Z_Z_M16BCST, FSUB, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSUBBF16_X_X_XM128, VSUBBF16_X_X_M16BCST, FSUB, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSUBBF16_Y_Y_YM256, VSUBBF16_Y_Y_M16BCST, FSUB, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VDIVBF16_Z_Z_ZM512, VDIVBF16_Z_Z_M16BCST, FDIV, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VDIVBF16_X_X_XM128, VDIVBF16_X_X_M16BCST, FDIV, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VDIVBF16_Y_Y_YM256, VDIVBF16_Y_Y_M16BCST, FDIV, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSQRTBF16_Z_ZM512, VSQRTBF16_Z_M16BCST, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSQRTBF16_X_XM128, VSQRTBF16_X_XM128, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSQRTBF16_Y_YM256, VSQRTBF16_Y_YM256, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSQRTBF16_X_M16BCST, VSQRTBF16_X_M16BCST, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VSQRTBF16_Y_M16BCST, VSQRTBF16_Y_M16BCST, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFMADD213BF16_Z_Z_ZM512, VFMADD213BF16_Z_Z_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFMADD213BF16_X_X_XM128, VFMADD213BF16_X_X_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFMADD213BF16_Y_Y_YM256, VFMADD213BF16_Y_Y_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFMSUB213BF16_Z_Z_ZM512, VFMSUB213BF16_Z_Z_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFMSUB213BF16_X_X_XM128, VFMSUB213BF16_X_X_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFMSUB213BF16_Y_Y_YM256, VFMSUB213BF16_Y_Y_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFNMADD213BF16_Z_Z_ZM512, VFNMADD213BF16_Z_Z_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFNMADD213BF16_X_X_XM128, VFNMADD213BF16_X_X_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFNMADD213BF16_Y_Y_YM256, VFNMADD213BF16_Y_Y_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFNMSUB213BF16_Z_Z_ZM512, VFNMSUB213BF16_Z_Z_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFNMSUB213BF16_X_X_XM128, VFNMSUB213BF16_X_X_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VFNMSUB213BF16_Y_Y_YM256, VFNMSUB213BF16_Y_Y_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    /* AVX10.2's conversions to and from 8-bit floats (bf8 and hf8, saturating or not, with a bias or of two vectors), \
       without MXCSR or exceptions; its conversion of two vectors of floats to halves and its dot products of halves \
       into floats, which read MXCSR. */ \
    X(VCVTPH2BF8_Y_ZM512, VCVTPH2BF8_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTPH2BF8_X_XM128, VCVTPH2BF8_X_M16BCST16, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTPH2BF8S_Y_ZM512, VCVTPH2BF8S_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTPH2BF8S_X_XM128, VCVTPH2BF8S_X_M16BCST16, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTPH2HF8_Y_ZM512, VCVTPH2HF8_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTPH2HF8_X_XM128, VCVTPH2HF8_X_M16BCST16, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTPH2HF8S_Y_ZM512, VCVTPH2HF8S_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTPH2HF8S_X_XM128, VCVTPH2HF8S_X_M16BCST16, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTHF82PH_X_XM64, VCVTHF82PH_X_XM64, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTHF82PH_Y_XM128, VCVTHF82PH_Y_XM128, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTHF82PH_Z_YM256, VCVTHF82PH_Z_YM256, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTBIASPH2BF8_X_X_XM128, VCVTBIASPH2BF8_X_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTBIASPH2BF8_Y_Z_ZM512, VCVTBIASPH2BF8_Y_Z_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTBIASPH2BF8S_X_X_XM128, VCVTBIASPH2BF8S_X_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTBIASPH2BF8S_Y_Z_ZM512, VCVTBIASPH2BF8S_Y_Z_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTBIASPH2HF8_X_X_XM128, VCVTBIASPH2HF8_X_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTBIASPH2HF8_Y_Z_ZM512, VCVTBIASPH2HF8_Y_Z_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTBIASPH2HF8S_X_X_XM128, VCVTBIASPH2HF8S_X_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTBIASPH2HF8S_Y_Z_ZM512, VCVTBIASPH2HF8S_Y_Z_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2BF8_Z_Z_ZM512, VCVT2PH2BF8_Z_Z_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2BF8_X_X_XM128, VCVT2PH2BF8_X_X_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2BF8_Y_Y_YM256, VCVT2PH2BF8_Y_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2BF8S_Z_Z_ZM512, VCVT2PH2BF8S_Z_Z_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2BF8S_X_X_XM128, VCVT2PH2BF8S_X_X_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2BF8S_Y_Y_YM256, VCVT2PH2BF8S_Y_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2HF8_Z_Z_ZM512, VCVT2PH2HF8_Z_Z_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2HF8_X_X_XM128, VCVT2PH2HF8_X_X_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2HF8_Y_Y_YM256, VCVT2PH2HF8_Y_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2HF8S_Z_Z_ZM512, VCVT2PH2HF8S_Z_Z_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2HF8S_X_X_XM128, VCVT2PH2HF8S_X_X_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PH2HF8S_Y_Y_YM256, VCVT2PH2HF8S_Y_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVT2PS2PHX_Z_Z_ZM512, VCVT2PS2PHX_Z_Z_Z_ER, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVT2PS2PHX_X_X_XM128, VCVT2PS2PHX_X_X_M32BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVT2PS2PHX_Y_Y_YM256, VCVT2PS2PHX_Y_Y_M32BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDPPHPS_Z_Z_ZM512, VDPPHPS_Z_Z_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDPPHPS_X_X_XM128, VDPPHPS_X_X_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDPPHPS_Y_Y_YM256, VDPPHPS_Y_Y_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    /* MOVRS's vector loads (AVX10.2's), as VMOVDQU8's; AVX512-BMM's bit matrices' products into their accumulator. */ \
    X(VMOVRSB_X_M128, VMOVRSB_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSB_Y_M256, VMOVRSB_Y_M256, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSB_Z_M512, VMOVRSB_Z_M512, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSW_X_M128, VMOVRSW_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSW_Y_M256, VMOVRSW_Y_M256, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSW_Z_M512, VMOVRSW_Z_M512, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSD_X_M128, VMOVRSD_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSD_Y_M256, VMOVRSD_Y_M256, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSD_Z_M512, VMOVRSD_Z_M512, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSQ_X_M128, VMOVRSQ_X_M128, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSQ_Y_M256, VMOVRSQ_Y_M256, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVRSQ_Z_M512, VMOVRSQ_Z_M512, VECTOR_MOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBMACOR16X16X16_Y_Y_YM256, VBMACOR16X16X16_Y_Y_YM256, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBMACOR16X16X16_Z_Z_ZM512, VBMACOR16X16X16_Z_Z_ZM512, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBMACXOR16X16X16_Y_Y_YM256, VBMACXOR16X16X16_Y_Y_YM256, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBMACXOR16X16X16_Z_Z_ZM512, VBMACXOR16X16X16_Z_Z_ZM512, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBITREVB_X_XM128, VBITREVB_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBITREVB_Y_YM256, VBITREVB_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VBITREVB_Z_ZM512, VBITREVB_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(AADD_M32_R32, AADD_M64_R64, ADD, MODIFY, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    X(AAND_M32_R32, AAND_M64_R64, AND, MODIFY, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    X(AOR_M32_R32, AOR_M64_R64, OR, MODIFY, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    X(AXOR_M32_R32, AXOR_M64_R64, XOR, MODIFY, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_ATOMIC, NONE, NONE, 0) \
    X(CLDEMOTE_M8, CLDEMOTE_M8, PREFETCH, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(PREFETCHRST2_M8, PREFETCHRST2_M8, PREFETCH, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(SERIALIZE, SERIALIZE, FENCE, NONE, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_FENCE, NONE, NONE, 0) \
    X(CLUI, STUI, SYSTEM, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(TESTUI, TESTUI, SYSTEM, NONE, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(SENDUIPI_R64, SENDUIPI_R64, SYSTEM, READ, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(PTWRITE_RM32, PTWRITE_RM64, SYSTEM, READ, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(UMONITOR_R64, UMONITOR_R64, SYSTEM, READ, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(LLWPCB_R64, LLWPCB_R64, SYSTEM, READ, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(SLWPCB_R64, SLWPCB_R64, SYSTEM, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(MOVRS_R8_M8, MOVRS_R64_M64, MOV, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(XEND, XEND, SYSTEM, NONE, 0, 0, 0, 0, 0, 0, 0, BUSTER_X86_MEMORY_EFFECT_FENCE, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(XTEST, XTEST, SYSTEM, NONE, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, 0) \
    X(XSUSLDTRK, XRESLDTRK, SYSTEM, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(LDTILECFG_M512, LDTILECFG_M512, SYSTEM, READ, 64, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(STTILECFG_M512, STTILECFG_M512, SYSTEM, MOVE, 64, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(TILERELEASE, TILERELEASE, SYSTEM, NONE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(ENQCMD_R64_M512, ENQCMDS_R64_M512, SYSTEM, READ, 64, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(URDMSR_R64_R64, URDMSR_R64_R64, SYSTEM, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(UWRMSR_R64_R64, UWRMSR_R64_R64, SYSTEM, READ, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(AESENC128KL_X_M384, AESDEC128KL_X_M384, VECTOR_CRYPTO, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, \
      BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(AESENC256KL_X_M512, AESDEC256KL_X_M512, VECTOR_CRYPTO, MODIFY, 64, BUSTER_X86_VECTOR_WRITE(WHOLE, 16), 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, \
      BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(AESENCWIDE128KL_M384, AESDECWIDE128KL_M384, VECTOR_CRYPTO, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, \
      BUSTER_X86_EFFECT_IMPLICIT_VECTORS | BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(AESENCWIDE256KL_M512, AESDECWIDE256KL_M512, VECTOR_CRYPTO, READ, 64, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, \
      BUSTER_X86_EFFECT_IMPLICIT_VECTORS | BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(ENCODEKEY128_R32_R32, ENCODEKEY256_R32_R32, SYSTEM, MOVE, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, 0, 0, 0, NONE, NONE, \
      BUSTER_X86_EFFECT_FAULT | BUSTER_X86_EFFECT_IMPLICIT_VECTORS | BUSTER_X86_EFFECT_KEEP_UPPER) \
    X(LOADIWKEY_X_X, LOADIWKEY_X_X, SYSTEM, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, BUSTER_X86_GPR(RAX), 0, 0, NONE, NONE, \
      BUSTER_X86_EFFECT_FAULT | BUSTER_X86_EFFECT_IMPLICIT_VECTORS) \
    X(TPAUSE_R32, TPAUSE_R32, SYSTEM, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, BUSTER_X86_GPR(RAX) | BUSTER_X86_GPR(RDX), 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(UMWAIT_R32, UMWAIT_R32, SYSTEM, READ, 0, 0, 0, BUSTER_X86_FLAGS_STATUS, 0, BUSTER_X86_GPR(RAX) | BUSTER_X86_GPR(RDX), 0, 0, NONE, NONE, BUSTER_X86_EFFECT_FAULT) \
    X(XBEGIN_REL32, XBEGIN_REL32, SYSTEM, NONE, 4, 0, 0, 0, 0, BUSTER_X86_GPR(RAX), BUSTER_X86_GPR(RAX), BUSTER_X86_MEMORY_EFFECT_FENCE, NONE, BRANCH, \
      BUSTER_X86_EFFECT_CONDITIONAL) \
    X(VPMADD52LUQ_Z_Z_ZM512, VPMADD52LUQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADD52LUQ_X_X_XM128_EVEX, VPMADD52LUQ_X_X_M64BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADD52LUQ_Y_Y_YM256_EVEX, VPMADD52LUQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADD52HUQ_Z_Z_ZM512, VPMADD52HUQ_Z_Z_M64BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADD52HUQ_X_X_XM128_EVEX, VPMADD52HUQ_X_X_M64BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMADD52HUQ_Y_Y_YM256_EVEX, VPMADD52HUQ_Y_Y_M64BCST, VECTOR_ARITHMETIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNE2PS2BF16_Z_Z_ZM512, VCVTNE2PS2BF16_Z_Z_M32BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNE2PS2BF16_X_X_XM128, VCVTNE2PS2BF16_X_X_M32BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNE2PS2BF16_Y_Y_YM256, VCVTNEPS2BF16_Y_M32BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTNEPS2BF16_X_XM128_EVEX, VCVTNEPS2BF16_X_M32BCST8, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VDPBF16PS_Z_Z_ZM512, VDPBF16PS_Z_Z_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VDPBF16PS_X_X_XM128, VDPBF16PS_X_X_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VDPBF16PS_Y_Y_YM256, VDPBF16PS_Y_Y_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGF2P8AFFINEQB_Z_Z_ZM512_IMM8, VGF2P8AFFINEQB_Z_Z_M64BCST_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VGF2P8AFFINEQB_X_X_XM128_IMM8_EVEX, VGF2P8AFFINEQB_X_X_M64BCST_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VGF2P8AFFINEQB_Y_Y_YM256_IMM8_EVEX, VGF2P8AFFINEQB_Y_Y_M64BCST_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VGF2P8AFFINEINVQB_Z_Z_ZM512_IMM8, VGF2P8AFFINEINVQB_Z_Z_M64BCST_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VGF2P8AFFINEINVQB_X_X_XM128_IMM8_EVEX, VGF2P8AFFINEINVQB_X_X_M64BCST_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VGF2P8AFFINEINVQB_Y_Y_YM256_IMM8_EVEX, VGF2P8AFFINEINVQB_Y_Y_M64BCST_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPCLMULQDQ_X_X_XM128_IMM8, VPCLMULQDQ_X_X_XM128_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPCLMULQDQ_Y_Y_YM256_IMM8, VPCLMULQDQ_Y_Y_YM256_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPCLMULQDQ_Z_Z_ZM512_IMM8, VPCLMULQDQ_Z_Z_ZM512_IMM8, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPCLMULQDQ_X_X_XM128_IMM8_EVEX, VPCLMULQDQ_X_X_XM128_IMM8_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPCLMULQDQ_Y_Y_YM256_IMM8_EVEX, VPCLMULQDQ_Y_Y_YM256_IMM8_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VMPSADBW_X_X_XM128_IMM8, VMPSADBW_X_X_XM128_IMM8, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VMPSADBW_Y_Y_YM256_IMM8, VMPSADBW_Y_Y_YM256_IMM8, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VMPSADBW_Z_Z_ZM512_IMM8, VMPSADBW_Z_Z_ZM512_IMM8, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VDBPSADBW_Z_Z_ZM512_IMM8, VDBPSADBW_Z_Z_ZM512_IMM8, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VDBPSADBW_X_X_XM128_IMM8, VDBPSADBW_X_X_XM128_IMM8, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VDBPSADBW_Y_Y_YM256_IMM8, VDBPSADBW_Y_Y_YM256_IMM8, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VGF2P8MULB_Z_Z_ZM512, VGF2P8MULB_Z_Z_ZM512, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGF2P8MULB_X_X_XM128_EVEX, VGF2P8MULB_X_X_XM128_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VGF2P8MULB_Y_Y_YM256_EVEX, VGF2P8MULB_Y_Y_YM256_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESENC_Z_Z_ZM512, VAESENC_Z_Z_ZM512, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESENC_X_X_XM128_EVEX, VAESENC_X_X_XM128_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESENC_Y_Y_YM256_EVEX, VAESENC_Y_Y_YM256_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESENCLAST_Z_Z_ZM512, VAESENCLAST_Z_Z_ZM512, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESENCLAST_X_X_XM128_EVEX, VAESENCLAST_X_X_XM128_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESENCLAST_Y_Y_YM256_EVEX, VAESENCLAST_Y_Y_YM256_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESDEC_Z_Z_ZM512, VAESDEC_Z_Z_ZM512, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESDEC_X_X_XM128_EVEX, VAESDEC_X_X_XM128_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESDEC_Y_Y_YM256_EVEX, VAESDEC_Y_Y_YM256_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESDECLAST_Z_Z_ZM512, VAESDECLAST_Z_Z_ZM512, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESDECLAST_X_X_XM128_EVEX, VAESDECLAST_X_X_XM128_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VAESDECLAST_Y_Y_YM256_EVEX, VAESDECLAST_Y_Y_YM256_EVEX, VECTOR_CRYPTO, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VP2INTERSECTD_K_X_XM128, VP2INTERSECTQ_K_Z_M64BCST, VECTOR_COMPARE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHUFB_Z_Z_ZM512, VPSHUFB_Z_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHUFB_X_X_XM128_EVEX, VPSHUFB_X_X_XM128_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHUFB_Y_Y_YM256_EVEX, VPSHUFB_Y_Y_YM256_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMB_Z_Z_ZM512, VPERMB_Z_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMB_X_X_XM128, VPERMB_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMB_Y_Y_YM256, VPERMB_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMW_Z_Z_ZM512, VPERMW_Z_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMW_X_X_XM128, VPERMW_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMW_Y_Y_YM256, VPERMW_Y_Y_YM256, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMD_Z_Z_ZM512, VPERMD_Z_Z_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMD_Y_Y_YM256_EVEX, VPERMD_Y_Y_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMQ_Z_Z_ZM512, VPERMQ_Z_Z_M64BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMQ_Y_Y_YM256, VPERMQ_Y_Y_M64BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMQ_Z_ZM512_IMM8, VPERMQ_Z_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMQ_Y_YM256_IMM8_EVEX, VPERMQ_Y_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPERMT2D_Z_Z_ZM512, VPERMT2D_Z_Z_M32BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2D_X_X_XM128, VPERMT2D_X_X_M32BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2D_Y_Y_YM256, VPERMT2D_Y_Y_M32BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2Q_Z_Z_ZM512, VPERMT2Q_Z_Z_M64BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2Q_X_X_XM128, VPERMT2Q_X_X_M64BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2Q_Y_Y_YM256, VPERMT2Q_Y_Y_M64BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2B_Z_Z_ZM512, VPERMT2B_Z_Z_ZM512, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2B_X_X_XM128, VPERMT2B_X_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2B_Y_Y_YM256, VPERMT2B_Y_Y_YM256, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2W_Z_Z_ZM512, VPERMT2W_Z_Z_ZM512, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2W_X_X_XM128, VPERMT2W_X_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMT2W_Y_Y_YM256, VPERMT2W_Y_Y_YM256, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2D_Z_Z_ZM512, VPERMI2D_Z_Z_M32BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2D_X_X_XM128, VPERMI2D_X_X_M32BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2D_Y_Y_YM256, VPERMI2D_Y_Y_M32BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2Q_Z_Z_ZM512, VPERMI2Q_Z_Z_M64BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2Q_X_X_XM128, VPERMI2Q_X_X_M64BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2Q_Y_Y_YM256, VPERMI2Q_Y_Y_M64BCST, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2B_Z_Z_ZM512, VPERMI2B_Z_Z_ZM512, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2B_X_X_XM128, VPERMI2B_X_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2B_Y_Y_YM256, VPERMI2B_Y_Y_YM256, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2W_Z_Z_ZM512, VPERMI2W_Z_Z_ZM512, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2W_X_X_XM128, VPERMI2W_X_X_XM128, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPERMI2W_Y_Y_YM256, VPERMI2W_Y_Y_YM256, VECTOR_SHUFFLE, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULTISHIFTQB_Z_Z_ZM512, VPMULTISHIFTQB_Z_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULTISHIFTQB_X_X_XM128, VPMULTISHIFTQB_X_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMULTISHIFTQB_Y_Y_YM256, VPMULTISHIFTQB_Y_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVD_Z_Z_ZM512, VPSRLVD_Z_Z_M32BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVD_X_X_XM128_EVEX, VPSRLVD_X_X_M32BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVD_Y_Y_YM256_EVEX, VPSRLVD_Y_Y_M32BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVD_Z_Z_ZM512, VPSRAVD_Z_Z_M32BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVD_X_X_XM128_EVEX, VPSRAVD_X_X_M32BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVD_Y_Y_YM256_EVEX, VPSRAVD_Y_Y_M32BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVD_Z_Z_ZM512, VPSLLVD_Z_Z_M32BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVD_X_X_XM128_EVEX, VPSLLVD_X_X_M32BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVD_Y_Y_YM256_EVEX, VPSLLVD_Y_Y_M32BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVQ_Z_Z_ZM512, VPSRLVQ_Z_Z_M64BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVQ_X_X_XM128_EVEX, VPSRLVQ_X_X_M64BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVQ_Y_Y_YM256_EVEX, VPSRLVQ_Y_Y_M64BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVQ_Z_Z_ZM512, VPSRAVQ_Z_Z_M64BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVQ_X_X_XM128, VPSRAVQ_X_X_M64BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVQ_Y_Y_YM256, VPSRAVQ_Y_Y_M64BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVQ_Z_Z_ZM512, VPSLLVQ_Z_Z_M64BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVQ_X_X_XM128_EVEX, VPSLLVQ_X_X_M64BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVQ_Y_Y_YM256_EVEX, VPSLLVQ_Y_Y_M64BCST, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHLDD_Z_Z_ZM512_IMM8, VPSHLDD_Z_Z_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHLDD_X_X_XM128_IMM8, VPSHLDD_X_X_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHLDD_Y_Y_YM256_IMM8, VPSHLDD_Y_Y_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHLDQ_Z_Z_ZM512_IMM8, VPSHLDQ_Z_Z_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHLDQ_X_X_XM128_IMM8, VPSHLDQ_X_X_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHLDQ_Y_Y_YM256_IMM8, VPSHLDQ_Y_Y_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHLDW_Z_Z_ZM512_IMM8, VPSHLDW_Z_Z_ZM512_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHLDW_X_X_XM128_IMM8, VPSHLDW_X_X_XM128_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHLDW_Y_Y_YM256_IMM8, VPSHLDW_Y_Y_YM256_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHRDD_Z_Z_ZM512_IMM8, VPSHRDD_Z_Z_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHRDD_X_X_XM128_IMM8, VPSHRDD_X_X_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHRDD_Y_Y_YM256_IMM8, VPSHRDD_Y_Y_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHRDQ_Z_Z_ZM512_IMM8, VPSHRDQ_Z_Z_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHRDQ_X_X_XM128_IMM8, VPSHRDQ_X_X_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHRDQ_Y_Y_YM256_IMM8, VPSHRDQ_Y_Y_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHRDW_Z_Z_ZM512_IMM8, VPSHRDW_Z_Z_ZM512_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHRDW_X_X_XM128_IMM8, VPSHRDW_X_X_XM128_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHRDW_Y_Y_YM256_IMM8, VPSHRDW_Y_Y_YM256_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHLDVD_Z_Z_ZM512, VPSHLDVD_Z_Z_M32BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHLDVD_X_X_XM128, VPSHLDVD_X_X_M32BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHLDVD_Y_Y_YM256, VPSHLDVD_Y_Y_M32BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHLDVQ_Z_Z_ZM512, VPSHLDVQ_Z_Z_M64BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHLDVQ_X_X_XM128, VPSHLDVQ_X_X_M64BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHLDVQ_Y_Y_YM256, VPSHLDVQ_Y_Y_M64BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHLDVW_Z_Z_ZM512, VPSHLDVW_Z_Z_ZM512, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHLDVW_X_X_XM128, VPSHLDVW_X_X_XM128, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHLDVW_Y_Y_YM256, VPSHLDVW_Y_Y_YM256, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHRDVD_Z_Z_ZM512, VPSHRDVD_Z_Z_M32BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHRDVD_X_X_XM128, VPSHRDVD_X_X_M32BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHRDVD_Y_Y_YM256, VPSHRDVD_Y_Y_M32BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHRDVQ_Z_Z_ZM512, VPSHRDVQ_Z_Z_M64BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHRDVQ_X_X_XM128, VPSHRDVQ_X_X_M64BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHRDVQ_Y_Y_YM256, VPSHRDVQ_Y_Y_M64BCST, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHRDVW_Z_Z_ZM512, VPSHRDVW_Z_Z_ZM512, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHRDVW_X_X_XM128, VPSHRDVW_X_X_XM128, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHRDVW_Y_Y_YM256, VPSHRDVW_Y_Y_YM256, VECTOR_SHIFT, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMD_Z_Z_ZM512, VPBLENDMD_Z_Z_M32BCST, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMD_X_X_XM128, VPBLENDMD_X_X_M32BCST, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMD_Y_Y_YM256, VPBLENDMD_Y_Y_M32BCST, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMQ_Z_Z_ZM512, VPBLENDMQ_Z_Z_M64BCST, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMQ_X_X_XM128, VPBLENDMQ_X_X_M64BCST, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMQ_Y_Y_YM256, VPBLENDMQ_Y_Y_M64BCST, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMB_Z_Z_ZM512, VPBLENDMB_Z_Z_ZM512, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMB_X_X_XM128, VPBLENDMB_X_X_XM128, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMB_Y_Y_YM256, VPBLENDMB_Y_Y_YM256, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMW_Z_Z_ZM512, VPBLENDMW_Z_Z_ZM512, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMW_X_X_XM128, VPBLENDMW_X_X_XM128, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPBLENDMW_Y_Y_YM256, VPBLENDMW_Y_Y_YM256, VECTOR_BLEND, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVW_Z_Z_ZM512, VPSLLVW_Z_Z_ZM512, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVW_X_X_XM128, VPSLLVW_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLVW_Y_Y_YM256, VPSLLVW_Y_Y_YM256, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVW_Z_Z_ZM512, VPSRAVW_Z_Z_ZM512, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVW_X_X_XM128, VPSRAVW_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAVW_Y_Y_YM256, VPSRAVW_Y_Y_YM256, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVW_Z_Z_ZM512, VPSRLVW_Z_Z_ZM512, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVW_X_X_XM128, VPSRLVW_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLVW_Y_Y_YM256, VPSRLVW_Y_Y_YM256, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKUSWB_Z_Z_ZM512, VPACKUSWB_Z_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKUSWB_X_X_XM128_EVEX, VPACKUSWB_X_X_XM128_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKUSWB_Y_Y_YM256_EVEX, VPACKUSWB_Y_Y_YM256_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKSSWB_Z_Z_ZM512, VPACKSSWB_Z_Z_ZM512, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKSSWB_X_X_XM128_EVEX, VPACKSSWB_X_X_XM128_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKSSWB_Y_Y_YM256_EVEX, VPACKSSWB_Y_Y_YM256_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKSSDW_Z_Z_ZM512, VPACKSSDW_Z_Z_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKSSDW_X_X_XM128_EVEX, VPACKSSDW_X_X_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKSSDW_Y_Y_YM256_EVEX, VPACKSSDW_Y_Y_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKUSDW_Z_Z_ZM512, VPACKUSDW_Z_Z_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKUSDW_X_X_XM128_EVEX, VPACKUSDW_X_X_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPACKUSDW_Y_Y_YM256_EVEX, VPACKUSDW_Y_Y_M32BCST, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSADBW_Z_Z_ZM512, VPSADBW_Z_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSADBW_X_X_XM128_EVEX, VPSADBW_X_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSADBW_Y_Y_YM256_EVEX, VPSADBW_Y_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLD_Z_Z_XM128, VPSLLD_Z_Z_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLD_X_X_XM128_EVEX, VPSLLD_X_X_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLD_Y_Y_XM128_EVEX, VPSLLD_Y_Y_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLD_Z_Z_XM128, VPSRLD_Z_Z_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLD_X_X_XM128_EVEX, VPSRLD_X_X_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLD_Y_Y_XM128_EVEX, VPSRLD_Y_Y_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAD_Z_Z_XM128, VPSRAD_Z_Z_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAD_X_X_XM128_EVEX, VPSRAD_X_X_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAD_Y_Y_XM128_EVEX, VPSRAD_Y_Y_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLQ_Z_Z_XM128, VPSLLQ_Z_Z_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLQ_X_X_XM128_EVEX, VPSLLQ_X_X_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLQ_Y_Y_XM128_EVEX, VPSLLQ_Y_Y_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLQ_Z_Z_XM128, VPSRLQ_Z_Z_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLQ_X_X_XM128_EVEX, VPSRLQ_X_X_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLQ_Y_Y_XM128_EVEX, VPSRLQ_Y_Y_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAQ_Z_Z_XM128, VPSRAQ_Z_Z_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAQ_X_X_XM128, VPSRAQ_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAQ_Y_Y_XM128, VPSRAQ_Y_Y_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLW_Z_Z_XM128, VPSLLW_Z_Z_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLW_X_X_XM128_EVEX, VPSLLW_X_X_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSLLW_Y_Y_XM128_EVEX, VPSLLW_Y_Y_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLW_Z_Z_XM128, VPSRLW_Z_Z_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLW_X_X_XM128_EVEX, VPSRLW_X_X_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRLW_Y_Y_XM128_EVEX, VPSRLW_Y_Y_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAW_Z_Z_XM128, VPSRAW_Z_Z_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAW_X_X_XM128_EVEX, VPSRAW_X_X_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSRAW_Y_Y_XM128_EVEX, VPSRAW_Y_Y_XM128_EVEX, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTD_Z_ZM512, VPOPCNTD_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTD_X_XM128, VPOPCNTD_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTD_Y_YM256, VPOPCNTD_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTD_X_M32BCST, VPOPCNTD_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTD_Y_M32BCST, VPOPCNTD_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTQ_Z_ZM512, VPOPCNTQ_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTQ_X_XM128, VPOPCNTQ_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTQ_Y_YM256, VPOPCNTQ_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTQ_X_M64BCST, VPOPCNTQ_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTQ_Y_M64BCST, VPOPCNTQ_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTB_Z_ZM512, VPOPCNTB_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTB_X_XM128, VPOPCNTB_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTB_Y_YM256, VPOPCNTB_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTW_Z_ZM512, VPOPCNTW_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTW_X_XM128, VPOPCNTW_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPOPCNTW_Y_YM256, VPOPCNTW_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPLZCNTD_Z_ZM512, VPLZCNTD_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPLZCNTD_X_XM128, VPLZCNTD_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPLZCNTD_Y_YM256, VPLZCNTD_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPLZCNTD_X_M32BCST, VPLZCNTD_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPLZCNTD_Y_M32BCST, VPLZCNTD_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPLZCNTQ_Z_ZM512, VPLZCNTQ_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPLZCNTQ_X_XM128, VPLZCNTQ_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPLZCNTQ_Y_YM256, VPLZCNTQ_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPLZCNTQ_X_M64BCST, VPLZCNTQ_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPLZCNTQ_Y_M64BCST, VPLZCNTQ_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCONFLICTD_Z_ZM512, VPCONFLICTD_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCONFLICTD_X_XM128, VPCONFLICTD_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCONFLICTD_Y_YM256, VPCONFLICTD_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCONFLICTD_X_M32BCST, VPCONFLICTD_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCONFLICTD_Y_M32BCST, VPCONFLICTD_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCONFLICTQ_Z_ZM512, VPCONFLICTQ_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCONFLICTQ_X_XM128, VPCONFLICTQ_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCONFLICTQ_Y_YM256, VPCONFLICTQ_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCONFLICTQ_X_M64BCST, VPCONFLICTQ_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCONFLICTQ_Y_M64BCST, VPCONFLICTQ_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSD_Z_ZM512, VPABSD_Z_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSD_X_XM128_EVEX, VPABSD_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSD_Y_YM256_EVEX, VPABSD_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSD_X_M32BCST, VPABSD_X_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSD_Y_M32BCST, VPABSD_Y_M32BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSQ_Z_ZM512, VPABSQ_Z_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSQ_X_XM128, VPABSQ_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSQ_Y_YM256, VPABSQ_Y_YM256, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSQ_X_M64BCST, VPABSQ_X_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSQ_Y_M64BCST, VPABSQ_Y_M64BCST, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSB_Z_ZM512, VPABSB_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSB_X_XM128_EVEX, VPABSB_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSB_Y_YM256_EVEX, VPABSB_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSW_Z_ZM512, VPABSW_Z_ZM512, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSW_X_XM128_EVEX, VPABSW_X_XM128_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPABSW_Y_YM256_EVEX, VPABSW_Y_YM256_EVEX, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPTERNLOGD_Z_Z_ZM512_IMM8, VPTERNLOGD_Z_Z_M32BCST_IMM8, VECTOR_LOGIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPTERNLOGD_X_X_XM128_IMM8, VPTERNLOGD_X_X_M32BCST_IMM8, VECTOR_LOGIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPTERNLOGD_Y_Y_YM256_IMM8, VPTERNLOGD_Y_Y_M32BCST_IMM8, VECTOR_LOGIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPTERNLOGQ_Z_Z_ZM512_IMM8, VPTERNLOGQ_Z_Z_M64BCST_IMM8, VECTOR_LOGIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPTERNLOGQ_X_X_XM128_IMM8, VPTERNLOGQ_X_X_M64BCST_IMM8, VECTOR_LOGIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPTERNLOGQ_Y_Y_YM256_IMM8, VPTERNLOGQ_Y_Y_M64BCST_IMM8, VECTOR_LOGIC, MODIFY, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VALIGND_Z_Z_ZM512_IMM8, VALIGND_Z_Z_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VALIGND_X_X_XM128_IMM8, VALIGND_X_X_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VALIGND_Y_Y_YM256_IMM8, VALIGND_Y_Y_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VALIGNQ_Z_Z_ZM512_IMM8, VALIGNQ_Z_Z_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VALIGNQ_X_X_XM128_IMM8, VALIGNQ_X_X_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VALIGNQ_Y_Y_YM256_IMM8, VALIGNQ_Y_Y_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFI32X4_Z_Z_ZM512_IMM8, VSHUFI32X4_Z_Z_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFI32X4_Y_Y_YM256_IMM8, VSHUFI32X4_Y_Y_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFI64X2_Z_Z_ZM512_IMM8, VSHUFI64X2_Z_Z_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VSHUFI64X2_Y_Y_YM256_IMM8, VSHUFI64X2_Y_Y_M64BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPALIGNR_Z_Z_ZM512_IMM8, VPALIGNR_Z_Z_ZM512_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPALIGNR_X_X_XM128_IMM8_EVEX, VPALIGNR_X_X_XM128_IMM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPALIGNR_Y_Y_YM256_IMM8_EVEX, VPALIGNR_Y_Y_YM256_IMM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFD_Z_ZM512_IMM8, VPSHUFD_Z_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFD_X_XM128_IMM8_EVEX, VPSHUFD_X_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFD_Y_YM256_IMM8_EVEX, VPSHUFD_Y_M32BCST_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFHW_Z_ZM512_IMM8, VPSHUFHW_Z_ZM512_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFHW_X_XM128_IMM8_EVEX, VPSHUFHW_X_XM128_IMM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFHW_Y_YM256_IMM8_EVEX, VPSHUFHW_Y_YM256_IMM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFLW_Z_ZM512_IMM8, VPSHUFLW_Z_ZM512_IMM8, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFLW_X_XM128_IMM8_EVEX, VPSHUFLW_X_XM128_IMM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSHUFLW_Y_YM256_IMM8_EVEX, VPSHUFLW_Y_YM256_IMM8_EVEX, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLD_Z_ZM512_IMM8, VPSLLD_Z_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLD_X_XM128_IMM8, VPSLLD_X_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLD_Y_YM256_IMM8, VPSLLD_Y_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLD_Z_ZM512_IMM8, VPSRLD_Z_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLD_X_XM128_IMM8, VPSRLD_X_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLD_Y_YM256_IMM8, VPSRLD_Y_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAD_Z_ZM512_IMM8, VPSRAD_Z_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAD_X_XM128_IMM8, VPSRAD_X_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAD_Y_YM256_IMM8, VPSRAD_Y_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLQ_Z_ZM512_IMM8, VPSLLQ_Z_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLQ_X_XM128_IMM8, VPSLLQ_X_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLQ_Y_YM256_IMM8, VPSLLQ_Y_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLQ_Z_ZM512_IMM8, VPSRLQ_Z_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLQ_X_XM128_IMM8, VPSRLQ_X_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLQ_Y_YM256_IMM8, VPSRLQ_Y_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAQ_Z_ZM512_IMM8, VPSRAQ_Z_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAQ_X_XM128_IMM8, VPSRAQ_X_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAQ_Y_YM256_IMM8, VPSRAQ_Y_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPROLD_Z_ZM512_IMM8, VPROLD_Z_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPROLD_X_XM128_IMM8, VPROLD_X_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPROLD_Y_YM256_IMM8, VPROLD_Y_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPROLQ_Z_ZM512_IMM8, VPROLQ_Z_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPROLQ_X_XM128_IMM8, VPROLQ_X_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPROLQ_Y_YM256_IMM8, VPROLQ_Y_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPRORD_Z_ZM512_IMM8, VPRORD_Z_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPRORD_X_XM128_IMM8, VPRORD_X_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPRORD_Y_YM256_IMM8, VPRORD_Y_M32BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPRORQ_Z_ZM512_IMM8, VPRORQ_Z_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPRORQ_X_XM128_IMM8, VPRORQ_X_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPRORQ_Y_YM256_IMM8, VPRORQ_Y_M64BCST_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLW_Z_ZM512_IMM8, VPSLLW_Z_ZM512_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLW_X_XM128_IMM8, VPSLLW_X_XM128_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLW_Y_YM256_IMM8, VPSLLW_Y_YM256_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLW_Z_ZM512_IMM8, VPSRLW_Z_ZM512_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLW_X_XM128_IMM8, VPSRLW_X_XM128_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLW_Y_YM256_IMM8, VPSRLW_Y_YM256_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAW_Z_ZM512_IMM8, VPSRAW_Z_ZM512_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAW_X_XM128_IMM8, VPSRAW_X_XM128_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRAW_Y_YM256_IMM8, VPSRAW_Y_YM256_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLDQ_Z_ZM512_IMM8, VPSLLDQ_Z_ZM512_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLDQ_X_XM128_IMM8, VPSLLDQ_X_XM128_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSLLDQ_Y_YM256_IMM8, VPSLLDQ_Y_YM256_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLDQ_Z_ZM512_IMM8, VPSRLDQ_Z_ZM512_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLDQ_X_XM128_IMM8, VPSRLDQ_X_XM128_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPSRLDQ_Y_YM256_IMM8, VPSRLDQ_Y_YM256_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPCMPEQB_K_Z_ZM512, VPCMPGTQ_K_Y_M64BCST, VECTOR_COMPARE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPTESTNMD_K_Z_ZM512, VPTESTNMD_K_Y_M32BCST, VECTOR_COMPARE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPTESTNMQ_K_Z_ZM512, VPTESTNMQ_K_Y_M64BCST, VECTOR_COMPARE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPSHUFBITQMB_K_Z_ZM512, VPSHUFBITQMB_K_Y_YM256, VECTOR_TO_MASK, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPCMPD_K_Z_ZM512_IMM8, VPCMPW_K_Y_YM256_IMM8, VECTOR_COMPARE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VADDPH_Z_Z_ZM512, VADDPH_Z_Z_Z_ER, FADD, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDPH_X_X_XM128, VADDPH_X_X_M16BCST, FADD, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDPH_Y_Y_YM256, VADDPH_Y_Y_M16BCST, FADD, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPH_Z_Z_ZM512, VMULPH_Z_Z_Z_ER, FMUL, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPH_X_X_XM128, VMULPH_X_X_M16BCST, FMUL, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULPH_Y_Y_YM256, VMULPH_Y_Y_M16BCST, FMUL, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPH_Z_Z_ZM512, VSUBPH_Z_Z_Z_ER, FSUB, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPH_X_X_XM128, VSUBPH_X_X_M16BCST, FSUB, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSUBPH_Y_Y_YM256, VSUBPH_Y_Y_M16BCST, FSUB, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPH_Z_Z_ZM512, VDIVPH_Z_Z_Z_ER, FDIV, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPH_X_X_XM128, VDIVPH_X_X_M16BCST, FDIV, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VDIVPH_Y_Y_YM256, VDIVPH_Y_Y_M16BCST, FDIV, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPH_Z_Z_ZM512, VMINPH_Z_Z_Z_SAE, FMIN, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPH_X_X_XM128, VMINPH_X_X_M16BCST, FMIN, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINPH_Y_Y_YM256, VMINPH_Y_Y_M16BCST, FMIN, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPH_Z_Z_ZM512, VMAXPH_Z_Z_Z_SAE, FMAX, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPH_X_X_XM128, VMAXPH_X_X_M16BCST, FMAX, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXPH_Y_Y_YM256, VMAXPH_Y_Y_M16BCST, FMAX, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFPH_Z_Z_ZM512, VSCALEFPH_Z_Z_Z_ER, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFPH_X_X_XM128, VSCALEFPH_X_X_M16BCST, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFPH_Y_Y_YM256, VSCALEFPH_Y_Y_M16BCST, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPH_Z_ZM512, VSQRTPH_Z_Z_ER, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPH_X_XM128, VSQRTPH_X_XM128, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPH_Y_YM256, VSQRTPH_Y_YM256, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPH_X_M16BCST, VSQRTPH_X_M16BCST, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSQRTPH_Y_M16BCST, VSQRTPH_Y_M16BCST, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPH_Z_ZM512, VGETEXPPH_Z_Z_SAE, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPH_X_XM128, VGETEXPPH_X_XM128, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPH_Y_YM256, VGETEXPPH_Y_YM256, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPH_X_M16BCST, VGETEXPPH_X_M16BCST, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VGETEXPPH_Y_M16BCST, VGETEXPPH_Y_M16BCST, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRCPPH_Z_ZM512, VRCPPH_Z_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCPPH_X_XM128, VRCPPH_X_XM128, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCPPH_Y_YM256, VRCPPH_Y_YM256, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCPPH_X_M16BCST, VRCPPH_X_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRCPPH_Y_M16BCST, VRCPPH_Y_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRTPH_Z_ZM512, VRSQRTPH_Z_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRTPH_X_XM128, VRSQRTPH_X_XM128, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRTPH_Y_YM256, VRSQRTPH_Y_YM256, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRTPH_X_M16BCST, VRSQRTPH_X_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VRSQRTPH_Y_M16BCST, VRSQRTPH_Y_M16BCST, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VSQRTSH_X_X_XM16, VSQRTSH_X_X_X_ER, FSQRT, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VADDSH_X_X_XM16, VADDSH_X_X_X_ER, FADD, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMULSH_X_X_XM16, VMULSH_X_X_X_ER, FMUL, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMINSH_X_X_XM16, VMINSH_X_X_X_SAE, FMIN, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMAXSH_X_X_XM16, VMAXSH_X_X_X_SAE, FMAX, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VSCALEFSH_X_X_XM16, VGETEXPSH_X_X_X_SAE, FSCALE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VRCPSH_X_X_XM16, VRSQRTSH_X_X_XM16, FAPPROXIMATE, MOVE, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR) \
    X(VFMADD213PH_Z_Z_ZM512, VFMADD213PH_Z_Z_Z_ER, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PH_X_X_XM128, VFMADD213PH_X_X_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213PH_Y_Y_YM256, VFMADD213PH_Y_Y_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PH_Z_Z_ZM512, VFMADD231PH_Z_Z_Z_ER, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PH_X_X_XM128, VFMADD231PH_X_X_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD231PH_Y_Y_YM256, VFMADD231PH_Y_Y_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUB231PH_Z_Z_ZM512, VFMSUB231PH_Z_Z_Z_ER, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUB231PH_X_X_XM128, VFMSUB231PH_X_X_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUB231PH_Y_Y_YM256, VFMSUB231PH_Y_Y_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PH_Z_Z_ZM512, VFMADDSUB213PH_Z_Z_Z_ER, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PH_X_X_XM128, VFMADDSUB213PH_X_X_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB213PH_Y_Y_YM256, VFMADDSUB213PH_Y_Y_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PH_Z_Z_ZM512, VFMADDSUB231PH_Z_Z_Z_ER, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PH_X_X_XM128, VFMADDSUB231PH_X_X_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDSUB231PH_Y_Y_YM256, VFMADDSUB231PH_Y_Y_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PH_Z_Z_ZM512, VFMSUBADD231PH_Z_Z_Z_ER, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PH_X_X_XM128, VFMSUBADD231PH_X_X_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUBADD231PH_Y_Y_YM256, VFMSUBADD231PH_Y_Y_M16BCST, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADD213SH_X_X_XM16, VFMADD231SH_X_X_X_ER, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMSUB231SH_X_X_XM16, VFMSUB231SH_X_X_X_ER, FMA, MODIFY, 2, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDCPH_Z_Z_ZM512, VFMADDCPH_Z_Z_Z_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDCPH_X_X_XM128, VFMADDCPH_X_X_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDCPH_Y_Y_YM256, VFMADDCPH_Y_Y_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFCMADDCPH_Z_Z_ZM512, VFCMADDCPH_Z_Z_Z_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFCMADDCPH_X_X_XM128, VFCMADDCPH_X_X_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFCMADDCPH_Y_Y_YM256, VFCMADDCPH_Y_Y_M32BCST, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMULCPH_Z_Z_ZM512, VFMULCPH_Z_Z_Z_ER, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMULCPH_X_X_XM128, VFMULCPH_X_X_M32BCST, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMULCPH_Y_Y_YM256, VFMULCPH_Y_Y_M32BCST, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFCMULCPH_Z_Z_ZM512, VFCMULCPH_Z_Z_Z_ER, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFCMULCPH_X_X_XM128, VFCMULCPH_X_X_M32BCST, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFCMULCPH_Y_Y_YM256, VFCMULCPH_Y_Y_M32BCST, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMADDCSH_X_X_XM32, VFCMADDCSH_X_X_X_ER, FMA, MODIFY, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFMULCSH_X_X_XM32, VFCMULCSH_X_X_X_ER, FMUL, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCMPPH_K_Z_ZM512_IMM8, VCMPSH_K_X_X_SAE_IMM8, VECTOR_COMPARE, MOVE, 2, 0, 0, 0, 0, 0, 0, 0, CONTROL, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VMOVSH_X_M16, VMOVSH_X_M16, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 2), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSH_M16_X, VMOVSH_M16_X, FMOVE, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VMOVSH_X_X_X, VMOVSH_X_X_X, FMOVE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VCVTPH2UW_Z_ZM512, VCVTPH2UW_Z_Z_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2UW_X_XM128, VCVTPH2UW_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2UW_Y_YM256, VCVTPH2UW_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2UW_X_M16BCST, VCVTPH2UW_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2UW_Y_M16BCST, VCVTPH2UW_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2W_Z_ZM512, VCVTPH2W_Z_Z_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2W_X_XM128, VCVTPH2W_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2W_Y_YM256, VCVTPH2W_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2W_X_M16BCST, VCVTPH2W_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2W_Y_M16BCST, VCVTPH2W_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUW2PH_Z_ZM512, VCVTUW2PH_Z_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUW2PH_X_XM128, VCVTUW2PH_X_XM128, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUW2PH_Y_YM256, VCVTUW2PH_Y_YM256, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUW2PH_X_M16BCST, VCVTUW2PH_X_M16BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUW2PH_Y_M16BCST, VCVTUW2PH_Y_M16BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTW2PH_Z_ZM512, VCVTW2PH_Z_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTW2PH_X_XM128, VCVTW2PH_X_XM128, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTW2PH_Y_YM256, VCVTW2PH_Y_YM256, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTW2PH_X_M16BCST, VCVTW2PH_X_M16BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTW2PH_Y_M16BCST, VCVTW2PH_Y_M16BCST, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UW_Z_ZM512, VCVTTPH2UW_Z_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UW_X_XM128, VCVTTPH2UW_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UW_Y_YM256, VCVTTPH2UW_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UW_X_M16BCST, VCVTTPH2UW_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UW_Y_M16BCST, VCVTTPH2UW_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2W_Z_ZM512, VCVTTPH2W_Z_Z_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2W_X_XM128, VCVTTPH2W_X_XM128, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2W_Y_YM256, VCVTTPH2W_Y_YM256, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2W_X_M16BCST, VCVTTPH2W_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2W_Y_M16BCST, VCVTTPH2W_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2DQ_Z_YM256, VCVTPH2DQ_Z_Y_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2DQ_X_XM64, VCVTPH2DQ_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2DQ_Y_XM128, VCVTPH2DQ_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2UDQ_Z_YM256, VCVTPH2UDQ_Z_Y_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2UDQ_X_XM64, VCVTPH2UDQ_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2UDQ_Y_XM128, VCVTPH2UDQ_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PSX_Z_YM256, VCVTPH2PSX_Z_Y_SAE, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PSX_X_XM64, VCVTPH2PSX_X_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PSX_Y_XM128, VCVTPH2PSX_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2DQ_Z_YM256, VCVTTPH2DQ_Z_Y_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2DQ_X_XM64, VCVTTPH2DQ_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2DQ_Y_XM128, VCVTTPH2DQ_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UDQ_Z_YM256, VCVTTPH2UDQ_Z_Y_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UDQ_X_XM64, VCVTTPH2UDQ_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UDQ_Y_XM128, VCVTTPH2UDQ_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2QQ_Z_XM128, VCVTPH2QQ_Z_X_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2QQ_X_XM32, VCVTPH2QQ_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2QQ_Y_XM64, VCVTPH2QQ_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2UQQ_Z_XM128, VCVTPH2UQQ_Z_X_ER, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2UQQ_X_XM32, VCVTPH2UQQ_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2UQQ_Y_XM64, VCVTPH2UQQ_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PD_Z_XM128, VCVTPH2PD_Z_X_SAE, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PD_X_XM32, VCVTPH2PD_X_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPH2PD_Y_XM64, VCVTPH2PD_Y_M16BCST, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2QQ_Z_XM128, VCVTTPH2QQ_Z_X_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2QQ_X_XM32, VCVTTPH2QQ_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2QQ_Y_XM64, VCVTTPH2QQ_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UQQ_Z_XM128, VCVTTPH2UQQ_Z_X_SAE, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(WHOLE, 64), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UQQ_X_XM32, VCVTTPH2UQQ_X_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTTPH2UQQ_Y_XM64, VCVTTPH2UQQ_Y_M16BCST, FLOAT_TO_INT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PH_Y_ZM512, VCVTDQ2PH_Y_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTDQ2PH_X_XM128, VCVTDQ2PH_X_M32BCST8, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUDQ2PH_Y_ZM512, VCVTUDQ2PH_Y_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTUDQ2PH_X_XM128, VCVTUDQ2PH_X_M32BCST8, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PHX_Y_ZM512, VCVTPS2PHX_Y_Z_ER, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTPS2PHX_X_XM128, VCVTPD2PH_X_Z_ER, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTQQ2PH_X_XM128, VCVTUQQ2PH_X_Z_ER, INT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTSD2SH_X_X_XM64, VCVTSH2SS_X_X_X_SAE, FLOAT_TO_FLOAT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VCVTSH2SI_R32_XM16, VCVTTSH2USI_R64_X_SAE, FLOAT_TO_INT, MOVE, 0, 0, 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    /* AMD's XOP (#136): FRCZ's fraction of each element (a scalar one's zeroing the rest of the register), rotates and \
       shifts by a vector of counts and rotates by an immediate, horizontal sums and differences into wider elements, the \
       multiply-accumulates of the /is4 register, and VPPERM's selects of bytes. */ \
    X(VFRCZPS_X_XM128, VFRCZPS_X_XM128, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFRCZPS_Y_YM256, VFRCZPS_Y_YM256, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFRCZPD_X_XM128, VFRCZPD_X_XM128, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFRCZPD_Y_YM256, VFRCZPD_Y_YM256, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 32), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFRCZSS_X_XM32, VFRCZSS_X_XM32, FROUND, MOVE, 4, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VFRCZSD_X_XM64, VFRCZSD_X_XM64, FROUND, MOVE, 8, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION) \
    X(VPPERM_X_X_XM128_X, VPPERM_X_X_X_XM128, VECTOR_SHUFFLE, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPROTB_X_XM128_X, VPSHAQ_X_X_XM128, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPROTB_X_XM128_IMM8, VPROTQ_X_XM128_IMM8, VECTOR_SHIFT, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, CONTROL, NONE, 0) \
    X(VPHADDBW_X_XM128, VPHSUBDQ_X_XM128, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0) \
    X(VPMACSSWW_X_X_XM128_X, VPMADCSWD_X_X_XM128_X, VECTOR_ARITHMETIC, MOVE, 0, BUSTER_X86_VECTOR_WRITE(ZERO, 16), 0, 0, 0, 0, 0, 0, NONE, NONE, 0)

// An effects row, as the initialization reads it.
typedef struct X86EffectsRow X86EffectsRow;
struct X86EffectsRow
{
    uint16_t first;
    uint16_t last;
    uint16_t implicit_reads;
    uint16_t implicit_writes;
    uint16_t properties;
    uint16_t vector;
    uint8_t operation;
    uint8_t pattern;
    uint8_t width;
    uint8_t flags_read;
    uint8_t flags_written;
    uint8_t flags_undefined;
    uint8_t memory;
    uint8_t immediate;
    uint8_t control;
};

#define BUSTER_X86_EFFECT_ROW(first, last, operation, pattern, width, vector, read, written, undefined, implicit_reads, implicit_writes, memory, \
                              immediate, control, properties) \
    { X86_FORM_##first, X86_FORM_##last, implicit_reads, implicit_writes, properties, vector, X86_OPERATION_##operation, X86_PATTERN_##pattern, width, \
      read, written, undefined, memory, BUSTER_X86_IMMEDIATE_##immediate, BUSTER_X86_CONTROL_##control },
static const X86EffectsRow x86_effects_rows[] = { BUSTER_X86_EFFECT_ROWS(BUSTER_X86_EFFECT_ROW) };
#undef BUSTER_X86_EFFECT_ROW

// The covered forms' records, in the rows' order after the conservative record at 0, and each form's record
// (x86_semantics_initialize fills both; 0 for an uncovered form). x86_effects and the vector resolver look a record up by
// its form's number (the fixup flag masked off) in x86_effects_by_form, x86_effects_index three times over (a form's,
// its FS copy's at X86_FORM_COUNT and its GS copy's at twice that) and its first BUSTER_X86_FORM_SS_ROWS entries once
// more (the SS copies', at three times that, #1447), without x86_semantics_row's
// arithmetic, which took a quarter of the vector resolver's instructions.
// main.c's units share these, as they share the encoder's templates (x86_64_encoder.c's BUSTER_X86_SHARED): a command's
// code runs in more than one unit, as test-ir-source's emission initializes them in the checker's and its IR adapter's
// tier0_validate reads them in the backend's (#784). So do the form choice's tables and the shapes below.
#define BUSTER_X86_EFFECTS_CAPACITY 4608
BUSTER_X86_SHARED BUSTER_BAKED X86Effects x86_effects_records[BUSTER_X86_EFFECTS_CAPACITY] __attribute__((aligned(64)));
BUSTER_X86_SHARED BUSTER_BAKED uint16_t x86_effects_index[X86_FORM_COUNT] __attribute__((aligned(64)));
BUSTER_X86_SHARED BUSTER_BAKED uint16_t x86_effects_by_form[BUSTER_X86_FORM_NUMBER + 1] __attribute__((aligned(64)));
_Static_assert(BUSTER_X86_FORM_FS == X86_FORM_COUNT && BUSTER_X86_FORM_GS == 2 * X86_FORM_COUNT && BUSTER_X86_FORM_SS == 3 * X86_FORM_COUNT &&
                   BUSTER_X86_FORM_TEMPLATES == BUSTER_X86_FORM_NUMBER + 1,
               "x86_effects_by_form holds a form's record and its FS, GS and SS copies'");
// Each record's operands that no role names, for the rare records' terms (x86_effects_rare_records,
// BUSTER_X86_EFFECT_OPERAND_*): a VSIB memory operand, a VEX form (whose gather's mask is vvvv), an /is4 register and an
// opmask pair (in reg). A covered form has a record of its own, so a record's byte is its form's.
#define BUSTER_X86_EFFECT_OPERAND_VSIB 0x01
#define BUSTER_X86_EFFECT_OPERAND_VEX 0x02
#define BUSTER_X86_EFFECT_OPERAND_IS4 0x04
#define BUSTER_X86_EFFECT_OPERAND_PAIR 0x08
BUSTER_X86_SHARED BUSTER_BAKED uint8_t x86_effects_operands[BUSTER_X86_EFFECTS_CAPACITY] __attribute__((aligned(64)));
BUSTER_X86_SHARED BUSTER_BAKED uint32_t x86_effects_count;
// Whether x86_semantics_initialize has built the tables, for the consumers that build theirs from them on demand (the
// assembler's matcher, x86_match.c).
BUSTER_X86_SHARED BUSTER_BAKED bool x86_semantics_initialized;

// The record of an uncovered form: it may read and write every register, flag and byte of memory, fault, and go anywhere.
#define BUSTER_X86_UNKNOWN_ROLE (BUSTER_X86_ROLE_READ | BUSTER_X86_ROLE_WRITE | BUSTER_X86_REST_MERGE << BUSTER_X86_ROLE_REST_SHIFT)
static const X86Effects x86_effects_unknown = {
    .implicit_reads = 0xffff,
    .implicit_writes = 0xffff,
    .operands = BUSTER_X86_UNKNOWN_ROLE | BUSTER_X86_UNKNOWN_ROLE << BUSTER_X86_ROLE_BITS | BUSTER_X86_UNKNOWN_ROLE << (2 * BUSTER_X86_ROLE_BITS),
    .properties = BUSTER_X86_EFFECT_FAULT | BUSTER_X86_EFFECT_MXCSR | BUSTER_X86_EFFECT_FP_EXCEPTION | BUSTER_X86_EFFECT_CONDITIONAL,
    .flags_read = BUSTER_X86_FLAGS_ALL,
    .flags_written = 0,
    .flags_undefined = BUSTER_X86_FLAGS_ALL,
    .memory = BUSTER_X86_MEMORY_EFFECT_STACK_READ | BUSTER_X86_MEMORY_EFFECT_STACK_WRITE | BUSTER_X86_MEMORY_EFFECT_ATOMIC | BUSTER_X86_MEMORY_EFFECT_FENCE |
              BUSTER_X86_MEMORY_EFFECT_BIT_STRING,
    .operation = X86_OPERATION_NONE,
    .width = 0,
    .write_bytes = 0,
    .kinds = BUSTER_X86_IMMEDIATE_NONE | BUSTER_X86_CONTROL_UNKNOWN << 4,
};

// The form table's row of a record's form, without its segment override or fixup flag (form 0, uncovered, past the
// table).
static __attribute__((unused)) uint32_t x86_semantics_row(uint32_t form)
{
    uint32_t row = form & BUSTER_X86_FORM_NUMBER;
    row -= row >= BUSTER_X86_FORM_SS ? BUSTER_X86_FORM_SS : row >= BUSTER_X86_FORM_GS ? BUSTER_X86_FORM_GS : row >= BUSTER_X86_FORM_FS ? BUSTER_X86_FORM_FS : 0;
    return row < X86_FORM_COUNT ? row : 0;
}

// A form's effects (with or without a segment override or the fixup flag, which change none): the conservative record
// for an uncovered one. Requires x86_semantics_initialize.
static const X86Effects* x86_effects(uint32_t form)
{
    return &x86_effects_records[x86_effects_by_form[form & BUSTER_X86_FORM_NUMBER]];
}

// A role's BUSTER_X86_ROLE_BITS bits (BUSTER_X86_ROLE_READ and the rest).
static __attribute__((unused)) uint32_t x86_effects_role(const X86Effects* effects, uint32_t role)
{
    return (uint32_t)(effects->operands >> (role * BUSTER_X86_ROLE_BITS)) & ((1u << BUSTER_X86_ROLE_BITS) - 1);
}

static __attribute__((unused)) uint32_t x86_effects_immediate_kind(const X86Effects* effects)
{
    return effects->kinds & 0x0f;
}

static __attribute__((unused)) uint32_t x86_effects_control(const X86Effects* effects)
{
    return effects->kinds >> 4;
}

// Key Locker's implicit XMM0 to XMM7, with reads in the low byte and writes in the next. The seven rows fit in one
// register for the effects pass. The intrinsics trace uses the same sets before KEEP_UPPER adds reads of destinations.
#define BUSTER_X86_KEY_LOCKER(form, reads, writes) [X86_FORM_##form - X86_FORM_AESENCWIDE128KL_M384] = (reads) | ((writes) << 8)
static const uint64_t x86_implicit_vectors[8] = {
    BUSTER_X86_KEY_LOCKER(AESENCWIDE128KL_M384, 0xff, 0xff),
    BUSTER_X86_KEY_LOCKER(AESDECWIDE128KL_M384, 0xff, 0xff),
    BUSTER_X86_KEY_LOCKER(AESENCWIDE256KL_M512, 0xff, 0xff),
    BUSTER_X86_KEY_LOCKER(AESDECWIDE256KL_M512, 0xff, 0xff),
    BUSTER_X86_KEY_LOCKER(ENCODEKEY128_R32_R32, 0x01, 0x77),
    BUSTER_X86_KEY_LOCKER(ENCODEKEY256_R32_R32, 0x03, 0x7f),
    BUSTER_X86_KEY_LOCKER(LOADIWKEY_X_X, 0x01, 0x00),
};
#undef BUSTER_X86_KEY_LOCKER

// ---------------------------------------------------------------------------------------------------------------------
// The immediate's contract

// The bits of a width's patterns (all 64 for 8 bytes).
static uint64_t x86_width_mask(uint32_t width)
{
    return width >= 8 ? ~0ull : (1ull << (8 * width)) - 1;
}

// Whether `value` is a value of the width: a number that fits it signed or unsigned ([-2^(8w-1), 2^(8w) - 1]), whose
// pattern (value modulo 2^(8w)) is what the operation computes with. At 8 bytes, every int64 is.
static bool x86_value_fits_width(int64_t value, uint32_t width)
{
    const uint64_t bias = width >= 8 ? 0 : 1ull << (8 * width - 1);
    const uint64_t span = width >= 8 ? ~0ull : 3 * bias - 1;
    return (uint64_t)value + bias <= span;
}

// The largest count a form's masking keeps: 31, or 63 for a 64-bit operand.
static uint32_t x86_count_mask(uint32_t width)
{
    return width >= 8 ? 63 : 31;
}

// Whether the form's immediate can stand for `value`, the value the operation is asked to compute with:
//   - VALUE: a value of the form's width (x86_value_fits_width: at 32 bits, 0xffffffff and -1 are one value) whose
//     pattern the field's sign extension gives back: an imm8 in a 64-bit form takes -128 to 127, an imm32 there takes
//     -2^31 to 2^31 - 1, and a field as wide as the form takes any value of its width;
//   - COUNT: a count the masking keeps ([0, 31], or [0, 63] for a 64-bit operand), so that a count past it is refused
//     rather than masked;
//   - BIT: a bit index below the width's bits;
//   - CONTROL: the field's unsigned range.
// A form without an immediate takes none.
static __attribute__((unused)) bool x86_immediate_encodes(uint32_t form, int64_t value)
{
    const X86Effects* effects = x86_effects(form);
    const uint32_t bytes = x86_form_description(form)->immediate_bytes;
    const uint32_t width = effects->width;
    bool result = false;
    switch (x86_effects_immediate_kind(effects))
    {
    case BUSTER_X86_IMMEDIATE_VALUE:
    {
        const uint64_t pattern = (uint64_t)value & x86_width_mask(width);
        const uint32_t shift = 64 - 8 * bytes;
        const uint64_t extended = (uint64_t)((int64_t)(pattern << shift) >> shift) & x86_width_mask(width);
        result = bytes != 0 && bytes <= width && x86_value_fits_width(value, width) && extended == pattern;
    }
    break;
    case BUSTER_X86_IMMEDIATE_COUNT:
        result = (uint64_t)value <= x86_count_mask(width);
        break;
    case BUSTER_X86_IMMEDIATE_BIT:
        result = (uint64_t)value < 8ull * width;
        break;
    case BUSTER_X86_IMMEDIATE_CONTROL:
        result = (uint64_t)value <= x86_width_mask(bytes);
        break;
    default:
        break;
    }
    return result;
}

// The field's bits for `value` (one x86_immediate_encodes accepts), as X86Instruction holds them: `immediate`, signed as
// wide as the field (an imm8's in [-128, 127]), and for a 64-bit immediate `high`, the displacement's.
static __attribute__((unused)) void x86_immediate_field(uint32_t form, int64_t value, int32_t* immediate, int32_t* high)
{
    const uint32_t bytes = x86_form_description(form)->immediate_bytes;
    const uint64_t pattern = (uint64_t)value;
    const uint32_t shift = bytes >= 4 ? 32 : 64 - 8 * bytes;
    *immediate = bytes == 0 ? 0 : (int32_t)((int64_t)(pattern << shift) >> shift);
    *high = bytes == 8 ? (int32_t)(pattern >> 32) : 0;
}

// The value a form's immediate field stands for, as a pattern of the form's width: the field's bits (`immediate`, and for
// a 64-bit immediate `high`) extended or masked as its kind says. For VALUE, x86_immediate_value(form, field) == value
// modulo 2^(8 * width) exactly when x86_immediate_encodes(form, value).
static __attribute__((unused)) uint64_t x86_immediate_value(uint32_t form, int32_t immediate, int32_t high)
{
    const X86Effects* effects = x86_effects(form);
    const uint32_t bytes = x86_form_description(form)->immediate_bytes;
    const uint32_t width = effects->width;
    const uint64_t raw = (uint64_t)(uint32_t)immediate | (bytes == 8 ? (uint64_t)(uint32_t)high << 32 : 0);
    const uint64_t field = raw & x86_width_mask(bytes);
    uint64_t result = 0;
    switch (x86_effects_immediate_kind(effects))
    {
    case BUSTER_X86_IMMEDIATE_VALUE:
    {
        const uint32_t shift = 64 - 8 * bytes;
        result = bytes == 0 ? 0 : (uint64_t)((int64_t)(field << shift) >> shift) & x86_width_mask(width);
    }
    break;
    case BUSTER_X86_IMMEDIATE_COUNT:
        result = field & x86_count_mask(width);
        break;
    case BUSTER_X86_IMMEDIATE_BIT:
        result = field & (8ull * width - 1);
        break;
    case BUSTER_X86_IMMEDIATE_CONTROL:
        result = field;
        break;
    default:
        break;
    }
    return result;
}

// The flags a record reads, defines and changes to undefined values: x86_effects's, refined by a shift's immediate count
// (masked as the processor masks it). With a count of zero the instruction touches no flag; with another it reads none
// and defines CF, and for a shift PF, ZF and SF, and OF only for a count of 1 (undefined otherwise), and leaves AF
// undefined; and an 8- or 16-bit SHL or SHR by its width or more leaves CF undefined (the SDM's exception, which isn't
// SAR's: its CF is the last bit shifted out, the sign bit by then).
static __attribute__((unused)) void x86_instruction_flags(const X86Instruction* instruction, uint8_t* read, uint8_t* written, uint8_t* undefined)
{
    const X86Effects* effects = x86_effects(instruction->form);
    uint8_t flags_read = effects->flags_read;
    uint8_t flags_written = effects->flags_written;
    uint8_t flags_undefined = effects->flags_undefined;
    if ((effects->properties & BUSTER_X86_EFFECT_COUNT) && x86_effects_immediate_kind(effects) == BUSTER_X86_IMMEDIATE_COUNT)
    {
        const uint32_t count = (uint32_t)instruction->immediate & x86_count_mask(effects->width);
        const bool rotate = effects->operation == X86_OPERATION_ROL || effects->operation == X86_OPERATION_ROR;
        const uint8_t overflow = count == 1 ? BUSTER_X86_FLAG_OF : 0;
        flags_read &= ~BUSTER_X86_FLAGS_STATUS;
        flags_written = rotate ? BUSTER_X86_FLAG_CF | overflow : (BUSTER_X86_FLAGS_LOGICAL & ~BUSTER_X86_FLAG_OF) | overflow;
        flags_undefined = (rotate ? 0 : BUSTER_X86_FLAG_AF) | (BUSTER_X86_FLAG_OF & ~overflow);
        const bool logical = effects->operation == X86_OPERATION_SHL || effects->operation == X86_OPERATION_SHR;
        if (logical && count >= 8 * effects->width)
        {
            flags_written &= ~BUSTER_X86_FLAG_CF;
            flags_undefined |= BUSTER_X86_FLAG_CF;
        }
        if (count == 0)
        {
            flags_written = 0;
            flags_undefined = 0;
        }
    }
    *read = flags_read;
    *written = flags_written;
    *undefined = flags_undefined;
}

// The status flags a form or a record changes, as x86_flags_substitutable compares them: those it defines, those it
// leaves undefined, and among those the ones it may keep instead, as its count says (a counted shift's or rotate's whose
// count isn't known: a count of zero keeps them all).
typedef struct X86FlagEffects X86FlagEffects;
struct X86FlagEffects
{
    uint8_t written;
    uint8_t undefined;
    uint8_t counted;
    bool known;
};

// The rule of x86_flags_substitutable and x86_instruction_flags_substitutable.
static bool x86_flag_effects_substitutable(X86FlagEffects original, X86FlagEffects substitute, uint8_t same, uint8_t live)
{
    const uint8_t kept = (uint8_t)~(original.written | original.undefined | substitute.written | substitute.undefined);
    const uint8_t alike = original.written & substitute.written & same;
    // A counted flag is kept or changed as the count says, so only a substitute counted alike stands for it (another
    // encoding of the same shift), and it isn't one nothing may rely on.
    const uint8_t counted_alike = original.counted & substitute.counted & same;
    const uint8_t allowed = kept | alike | counted_alike | (original.undefined & ~original.counted);
    // An uncovered form's may-clobber mask proves no flag undefined or alike, in either direction.
    const uint8_t proven = original.known && substitute.known ? allowed : 0;
    return (live & BUSTER_X86_FLAGS_STATUS & ~proven) == 0;
}

// A form's flags for x86_flag_effects_substitutable: a counted form's undefined ones are counted.
static X86FlagEffects x86_effects_flag_effects(const X86Effects* effects)
{
    const bool counted = (effects->properties & BUSTER_X86_EFFECT_COUNT) != 0;
    return (X86FlagEffects){
        .written = effects->flags_written,
        .undefined = effects->flags_undefined,
        .counted = counted ? effects->flags_undefined : 0,
        .known = effects->operation != X86_OPERATION_NONE,
    };
}

// Whether `substitute` can stand for `original`, two forms that compute the same result, when the status flags in `live`
// are read after them: each live flag must be one both keep, one both define with the same value (`same`: a fact about
// the pair, which the caller knows from what they compute: inc and add 1 define all but CF alike), one the original
// leaves undefined, which nothing may rely on, or for a counted form one it may keep or change as its count says, which
// only a substitute counted alike does (another encoding of the same shift: `same` says so). shl r/m32, imm8 doesn't
// take or r/m32, imm8 with CF live: shl by 0 keeps CF, and or clears it. For two records with their counts,
// x86_instruction_flags_substitutable. With any status flag live, both forms must have covered effects: an uncovered
// form's conservative may-clobber mask doesn't prove its outputs undefined.
static __attribute__((unused)) bool x86_flags_substitutable(const X86Effects* original, const X86Effects* substitute, uint8_t same, uint8_t live)
{
    return x86_flag_effects_substitutable(x86_effects_flag_effects(original), x86_effects_flag_effects(substitute), same, live);
}

// x86_flags_substitutable for two records: an immediate count resolves a shift's flags (x86_instruction_flags), so shl
// by 1 stands for shl r/m32, imm8 of 1 whatever is live, and nothing that changes a live flag stands for one of 0. A count
// in CL leaves the flags counted.
static __attribute__((unused)) bool x86_instruction_flags_substitutable(const X86Instruction* original, const X86Instruction* substitute, uint8_t same, uint8_t live)
{
    X86FlagEffects effects[2] = { 0 };
    const X86Instruction* records[2] = { original, substitute };
    for (uint32_t i = 0; i < 2; i += 1)
    {
        const X86Effects* form = x86_effects(records[i]->form);
        uint8_t read = 0;
        x86_instruction_flags(records[i], &read, &effects[i].written, &effects[i].undefined);
        const bool counted = (form->properties & BUSTER_X86_EFFECT_COUNT) && x86_effects_immediate_kind(form) != BUSTER_X86_IMMEDIATE_COUNT;
        effects[i].counted = counted ? effects[i].undefined : 0;
        effects[i].known = form->operation != X86_OPERATION_NONE;
    }
    return x86_flag_effects_substitutable(effects[0], effects[1], same, live);
}

// ---------------------------------------------------------------------------------------------------------------------
// Operand-resolved effects

// The resources a record reads or writes, as one 64-bit set: the general registers (RAX = bit 0 ... R15 = bit 15), the
// vector registers (each the whole register, ZMM0 to ZMM31 with their XMM and YMM parts: bit 16 ... bit 47; a legacy SSE
// write keeps bits 511 to 128, so it reads its register too), the flags (BUSTER_X86_FLAG_*'s bits from bit 48: CF
// to OF, then DF), MXCSR's controls (read), memory (any byte: alias analysis is the consumer's), and in the write set,
// control (the record can leave the block: a branch, call, return or trap) and a call (whose callee clobbers what the
// calling convention says, #137); and the x87's state (its registers, the stack's top and tags, and its status word)
// and its control word, which an x87 form reads, and fldcw writes. An uncovered form reads and writes every resource.
#define BUSTER_X86_RESOURCE_GPR(number) (1ull << (number))
#define BUSTER_X86_RESOURCE_GPRS 0xffffull
#define BUSTER_X86_RESOURCE_VECTOR_SHIFT 16
#define BUSTER_X86_RESOURCE_VECTOR(number) (1ull << (BUSTER_X86_RESOURCE_VECTOR_SHIFT + (number)))
#define BUSTER_X86_RESOURCE_VECTORS (0xffffffffull << BUSTER_X86_RESOURCE_VECTOR_SHIFT)
#define BUSTER_X86_RESOURCE_FLAGS_SHIFT 48
#define BUSTER_X86_RESOURCE_FLAGS ((uint64_t)BUSTER_X86_FLAGS_ALL << BUSTER_X86_RESOURCE_FLAGS_SHIFT)
#define BUSTER_X86_RESOURCE_STATUS ((uint64_t)BUSTER_X86_FLAGS_STATUS << BUSTER_X86_RESOURCE_FLAGS_SHIFT)
#define BUSTER_X86_RESOURCE_MXCSR (1ull << 55)
#define BUSTER_X86_RESOURCE_MEMORY (1ull << 56)
#define BUSTER_X86_RESOURCE_CONTROL (1ull << 57)
#define BUSTER_X86_RESOURCE_CALL (1ull << 58)
#define BUSTER_X86_RESOURCE_X87 (1ull << 59)
#define BUSTER_X86_RESOURCE_X87_CONTROL (1ull << 60)
// What vzeroupper reads and writes: ZMM0 to ZMM15.
#define BUSTER_X86_RESOURCE_LOWER_VECTORS (0xffffull << BUSTER_X86_RESOURCE_VECTOR_SHIFT)
#define BUSTER_X86_RESOURCE_ALL (~0ull)

// The resources the x87's and vzeroupper's properties add, by the properties' bits 8 to 10 (X87, X87_CONTROL and
// ZERO_UPPER): X87 reads the x87's state and control word and writes the state, X87_CONTROL writes the control word too,
// and ZERO_UPPER reads and writes ZMM0 to ZMM15. A lookup rather than a test per property: on the 9700X the scalar twin
// took 11 instructions and 2% of its cycles per record fewer so.
_Static_assert(BUSTER_X86_EFFECT_X87 == 0x0100 && BUSTER_X86_EFFECT_X87_CONTROL == 0x0200 && BUSTER_X86_EFFECT_ZERO_UPPER == 0x0400,
               "the x87's and vzeroupper's properties are bits 8 to 10");
#define BUSTER_X86_RARE_READS(bits) \
    (((bits) & 1 ? BUSTER_X86_RESOURCE_X87 | BUSTER_X86_RESOURCE_X87_CONTROL : 0) | ((bits) & 4 ? BUSTER_X86_RESOURCE_LOWER_VECTORS : 0))
#define BUSTER_X86_RARE_WRITES(bits) \
    (((bits) & 1 ? BUSTER_X86_RESOURCE_X87 : 0) | ((bits) & 2 ? BUSTER_X86_RESOURCE_X87_CONTROL : 0) | ((bits) & 4 ? BUSTER_X86_RESOURCE_LOWER_VECTORS : 0))
static const uint64_t x86_rare_reads[8] = {
    BUSTER_X86_RARE_READS(0), BUSTER_X86_RARE_READS(1), BUSTER_X86_RARE_READS(2), BUSTER_X86_RARE_READS(3),
    BUSTER_X86_RARE_READS(4), BUSTER_X86_RARE_READS(5), BUSTER_X86_RARE_READS(6), BUSTER_X86_RARE_READS(7),
};
static const uint64_t x86_rare_writes[8] = {
    BUSTER_X86_RARE_WRITES(0), BUSTER_X86_RARE_WRITES(1), BUSTER_X86_RARE_WRITES(2), BUSTER_X86_RARE_WRITES(3),
    BUSTER_X86_RARE_WRITES(4), BUSTER_X86_RARE_WRITES(5), BUSTER_X86_RARE_WRITES(6), BUSTER_X86_RARE_WRITES(7),
};
#undef BUSTER_X86_RARE_READS
#undef BUSTER_X86_RARE_WRITES

// A register operand's resource: a general register (AH to BH are RAX to RBX's) or a vector one. The covered forms take
// general registers 0 to 15, as x86_encode does. The effects compute it 8 lanes at a time; tests use it.
static __attribute__((unused)) uint64_t x86_register_resource(uint8_t value, bool vector)
{
    const uint32_t general = (value & BUSTER_X86_REGISTER_HIGH_BYTE) ? (value & 3) : (value & 15);
    return vector ? BUSTER_X86_RESOURCE_VECTOR(value & 31) : BUSTER_X86_RESOURCE_GPR(general);
}

// The rare records, whose effects x86_effects_rare_records completes: a covered form's (with opmasks, or without one that
// touches an opmask register) with an x87 property, vzeroupper's, RARE's operands or IMPLICIT_VECTORS' registers.
// BUSTER_X86_EFFECTS_RARE is the test on the effects record's first 8 bytes (its properties in the upper quarter).
#define BUSTER_X86_EFFECTS_RARE_PROPERTIES \
    (BUSTER_X86_EFFECT_X87 | BUSTER_X86_EFFECT_X87_CONTROL | BUSTER_X86_EFFECT_ZERO_UPPER | BUSTER_X86_EFFECT_RARE | BUSTER_X86_EFFECT_IMPLICIT_VECTORS)
#define BUSTER_X86_EFFECTS_RARE ((uint64_t)BUSTER_X86_EFFECTS_RARE_PROPERTIES << 48)

// The rare records of a call that x86_instructions_effects_lanes has stored (it found one), completed in place, 8 at a
// time: the terms the common block leaves out. A block whose lanes' forms have no rare property (their records'
// properties alone) is passed over; another's lanes' effects records and operand bytes are read again (a lane's qwords
// broadcast into it under its mask, no array in memory), its rare lanes found as the common block finds them, and those
// lanes completed:
//   - the x87's state and control word, and vzeroupper's ZMM0 to ZMM15 (properties' bits 8 to 10, a register lookup):
//     the common rare records', which need nothing else;
//   - RARE's and IMPLICIT_VECTORS' records' operands, where a block has one:
//     - an /is4 register (the immediate's bits 7 to 4, XMM0 to XMM15);
//     - a VEX gather's mask, vvvv, which it reads and clears, and its destination, which keeps what the mask leaves;
//     - a VSIB operand's index, a vector register, where the common block took a general one: a VSIB form reads no
//       general register but its base, so the index's is dropped and the base's kept;
//     - Key Locker's vector registers that no role names (x86_implicit_vectors);
//     - with `opmasks`, vp2intersect's opmask pair (an even register and the next) and a gather's or a scatter's record
//       opmask, which it clears.
// A KEEP_UPPER form reads every vector register these add to its writes, as the common block's do. Apart from the
// common loop, after it, so that the loop keeps its constants in registers and pays nothing for the rare records.
static __attribute__((noinline)) void x86_effects_rare_records(const X86Instruction* instructions, uint64_t count, uint64_t* reads, uint64_t* writes, uint16_t* opmasks)
{
    const __m512i zero = _mm512_setzero_si512();
    const __m512i one = _mm512_set1_epi64(1);
    const __m512i bytes = _mm512_set1_epi64(0xff);
    const __m512i fifteen = _mm512_set1_epi64(15);
    const __m512i vector_shift = _mm512_set1_epi64(BUSTER_X86_RESOURCE_VECTOR_SHIFT);
    for (uint64_t first = 0; first < count; first += 8)
    {
        const uint64_t left = count - first;
        const uint32_t lanes = left >= 8 ? 8 : (uint32_t)left;
        // Whether any lane's form has a rare property, its properties alone (2 bytes of its record): most blocks of a
        // long call have none.
        uint32_t candidates = 0;
        for (uint32_t lane = 0; lane < lanes; lane += 1)
        {
            const X86Effects* effects = &x86_effects_records[x86_effects_by_form[instructions[first + lane].form & BUSTER_X86_FORM_NUMBER]];
            candidates |= (effects->properties & BUSTER_X86_EFFECTS_RARE_PROPERTIES) != 0 ? 1u : 0u;
        }
        if (candidates == 0)
        {
            continue;
        }
        __m512i facts = zero;
        __m512i details = zero;
        uint64_t packed = 0;
        for (uint32_t lane = 0; lane < lanes; lane += 1)
        {
            const uint32_t index = x86_effects_by_form[instructions[first + lane].form & BUSTER_X86_FORM_NUMBER];
            uint64_t record[2];
            memcpy(record, &x86_effects_records[index], sizeof(record));
            facts = _mm512_mask_set1_epi64(facts, (__mmask8)(1u << lane), (long long)record[0]);
            details = _mm512_mask_set1_epi64(details, (__mmask8)(1u << lane), (long long)record[1]);
            packed |= (uint64_t)x86_effects_operands[index] << (8 * lane);
        }
        // The records' halves, as the common block reads them: (immediate, displacement) and (reg, rm, index, mode, form,
        // vvvv, decorations); and its rare lanes: a covered form's (without `opmasks`, one that touches no opmask
        // register) with BUSTER_X86_EFFECTS_RARE's properties.
        const uint32_t qwords = (1u << (2 * lanes)) - 1;
        const __m512i head = _mm512_maskz_loadu_epi64((__mmask8)qwords, instructions + first);
        const __m512i tail = _mm512_maskz_loadu_epi64((__mmask8)(qwords >> 8), instructions + first + 4);
        const __m512i high = _mm512_permutex2var_epi64(head, _mm512_setr_epi64(1, 3, 5, 7, 9, 11, 13, 15), tail);
        const __m512i mask_number = _mm512_and_si512(_mm512_srli_epi64(high, 56), _mm512_set1_epi64(BUSTER_X86_DECORATION_MASK));
        const __mmask8 masked = _mm512_test_epi64_mask(mask_number, mask_number);
        const __mmask8 covered = _mm512_test_epi64_mask(details, _mm512_set1_epi64(0xffull << 32));
        const __mmask8 known = opmasks != 0 ? covered : covered & ~masked & _mm512_testn_epi64_mask(facts, _mm512_set1_epi64((int64_t)BUSTER_X86_EFFECT_OPMASKS << 48));
        const __mmask8 rare = _mm512_mask_test_epi64_mask(known, facts, _mm512_set1_epi64((int64_t)BUSTER_X86_EFFECTS_RARE));
        if (rare == 0)
        {
            continue;
        }
        __m512i read = zero;
        __m512i write = zero;
        uint32_t rare_lanes = rare;
        while (rare_lanes != 0)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(rare_lanes);
            read = _mm512_mask_set1_epi64(read, (__mmask8)(1u << lane), (long long)reads[first + lane]);
            write = _mm512_mask_set1_epi64(write, (__mmask8)(1u << lane), (long long)writes[first + lane]);
            rare_lanes &= rare_lanes - 1;
        }
        const __m512i properties = _mm512_srli_epi64(facts, 48);
        // The x87's and vzeroupper's sets.
        const __m512i rare_index = _mm512_and_si512(_mm512_srli_epi64(properties, 8), _mm512_set1_epi64(7));
        __m512i added_read = _mm512_permutexvar_epi64(rare_index, _mm512_loadu_si512(x86_rare_reads));
        __m512i added_write = _mm512_permutexvar_epi64(rare_index, _mm512_loadu_si512(x86_rare_writes));
        const __mmask8 implicit = rare & _mm512_test_epi64_mask(properties, _mm512_set1_epi64(BUSTER_X86_EFFECT_IMPLICIT_VECTORS));
        const __mmask8 operands = rare & _mm512_test_epi64_mask(properties, _mm512_set1_epi64(BUSTER_X86_EFFECT_RARE));
        if (implicit != 0)
        {
            // Reduce each form to its row as in x86_semantics_row. GS is two table lengths and FS is one, so the two
            // subtractions also remove SS (three lengths). Only Key Locker lanes contribute to the lookup.
            const __m512i number = _mm512_and_si512(_mm512_srli_epi64(high, 32), _mm512_set1_epi64(BUSTER_X86_FORM_NUMBER));
            const __m512i gs = _mm512_set1_epi64(BUSTER_X86_FORM_GS);
            const __m512i fs = _mm512_set1_epi64(BUSTER_X86_FORM_FS);
            __m512i row = _mm512_mask_sub_epi64(number, _mm512_cmpge_epu64_mask(number, gs), number, gs);
            row = _mm512_mask_sub_epi64(row, _mm512_cmpge_epu64_mask(row, fs), row, fs);
            const __m512i slot = _mm512_sub_epi64(row, _mm512_set1_epi64(X86_FORM_AESENCWIDE128KL_M384));
            const __m512i vectors = _mm512_maskz_permutexvar_epi64(implicit, slot, _mm512_loadu_si512(x86_implicit_vectors));
            added_read = _mm512_or_si512(added_read, _mm512_slli_epi64(_mm512_and_si512(vectors, bytes), BUSTER_X86_RESOURCE_VECTOR_SHIFT));
            added_write = _mm512_or_si512(added_write, _mm512_slli_epi64(_mm512_srli_epi64(vectors, 8), BUSTER_X86_RESOURCE_VECTOR_SHIFT));
        }
        if (operands != 0)
        {
            const __mmask8 vsib = operands & (__mmask8)_pext_u64(packed, 0x0101010101010101ull * BUSTER_X86_EFFECT_OPERAND_VSIB);
            const __mmask8 vex_gather = vsib & (__mmask8)_pext_u64(packed, 0x0101010101010101ull * BUSTER_X86_EFFECT_OPERAND_VEX);
            const __mmask8 is4 = operands & (__mmask8)_pext_u64(packed, 0x0101010101010101ull * BUSTER_X86_EFFECT_OPERAND_IS4);
            const __mmask8 pair = operands & (__mmask8)_pext_u64(packed, 0x0101010101010101ull * BUSTER_X86_EFFECT_OPERAND_PAIR);
            const __m512i low = _mm512_permutex2var_epi64(head, _mm512_setr_epi64(0, 2, 4, 6, 8, 10, 12, 14), tail);
            const __m512i reg = _mm512_and_si512(high, bytes);
            const __m512i rm = _mm512_and_si512(_mm512_srli_epi64(high, 8), bytes);
            const __m512i index = _mm512_and_si512(_mm512_srli_epi64(high, 16), bytes);
            const __m512i mode = _mm512_and_si512(_mm512_srli_epi64(high, 24), bytes);
            const __m512i vvvv = _mm512_and_si512(_mm512_srli_epi64(high, 48), bytes);
            // An /is4 register.
            added_read = _mm512_mask_or_epi64(added_read, is4, added_read,
                                              _mm512_sllv_epi64(one, _mm512_add_epi64(_mm512_and_si512(_mm512_srli_epi64(low, 4), fifteen), vector_shift)));
            // A VEX gather's mask and destination.
            const __m512i mask_vector = _mm512_sllv_epi64(one, _mm512_add_epi64(_mm512_and_si512(vvvv, fifteen), vector_shift));
            const __m512i destination = _mm512_sllv_epi64(one, _mm512_add_epi64(_mm512_and_si512(reg, fifteen), vector_shift));
            added_read = _mm512_mask_or_epi64(added_read, vex_gather, added_read, _mm512_or_si512(mask_vector, destination));
            added_write = _mm512_mask_or_epi64(added_write, vex_gather, added_write, mask_vector);
            // A VSIB operand's index: its vector register for the general one, the base's general register kept, where the
            // common block took them (a memory operand it accesses or whose address it takes).
            const __m512i role_rm = _mm512_srli_epi64(facts, 32 + BUSTER_X86_ROLE_BITS);
            const __mmask8 accessed = _mm512_test_epi64_mask(mode, _mm512_set1_epi64(BUSTER_X86_MODE_MEMORY)) &
                                      (_mm512_test_epi64_mask(role_rm, _mm512_set1_epi64(BUSTER_X86_ROLE_READ | BUSTER_X86_ROLE_WRITE)) |
                                       _mm512_test_epi64_mask(details, _mm512_set1_epi64((int64_t)BUSTER_X86_MEMORY_EFFECT_ADDRESS << 24)));
            const __mmask8 indexed = vsib & accessed & _mm512_test_epi64_mask(mode, _mm512_set1_epi64(BUSTER_X86_MODE_INDEX));
            const __m512i base = _mm512_maskz_sllv_epi64(_mm512_test_epi64_mask(mode, _mm512_set1_epi64(BUSTER_X86_MODE_BASE)), one, _mm512_and_si512(rm, fifteen));
            const __m512i general_index = _mm512_sllv_epi64(one, _mm512_and_si512(index, fifteen));
            const __m512i vector_index = _mm512_sllv_epi64(one, _mm512_add_epi64(_mm512_and_si512(index, _mm512_set1_epi64(31)), vector_shift));
            read = _mm512_mask_or_epi64(read, indexed, _mm512_andnot_si512(general_index, read), _mm512_or_si512(base, vector_index));
            if (opmasks != 0)
            {
                // vp2intersect's pair (an opmask role in reg, which writes), and a gather's or a scatter's record opmask.
                const __m512i role_reg = _mm512_and_si512(_mm512_srli_epi64(facts, 32), _mm512_set1_epi64((1u << BUSTER_X86_ROLE_BITS) - 1));
                const __mmask8 opmask_reg = _mm512_test_epi64_mask(properties, _mm512_set1_epi64(BUSTER_X86_EFFECT_OPMASK_REG)) & pair;
                const __m512i pair_registers = _mm512_sllv_epi64(_mm512_set1_epi64(3), _mm512_and_si512(reg, _mm512_set1_epi64(6)));
                __m512i opmask = _mm512_cvtepu16_epi64(_mm_maskz_loadu_epi16(rare, opmasks + first));
                opmask = _mm512_mask_or_epi64(opmask, opmask_reg & _mm512_test_epi64_mask(role_reg, _mm512_set1_epi64(BUSTER_X86_ROLE_WRITE)), opmask,
                                              _mm512_slli_epi64(pair_registers, 8));
                opmask = _mm512_mask_or_epi64(opmask, masked & vsib, opmask, _mm512_slli_epi64(_mm512_sllv_epi64(one, mask_number), 8));
                _mm512_mask_cvtepi64_storeu_epi16(opmasks + first, rare, opmask);
            }
        }
        // A KEEP_UPPER form reads the vector registers it writes (the record's top bit spread over the lane).
        added_read = _mm512_ternarylogic_epi64(added_read, _mm512_and_si512(added_write, _mm512_srai_epi64(facts, 63)),
                                               _mm512_set1_epi64((int64_t)BUSTER_X86_RESOURCE_VECTORS), 0xf8);
        _mm512_mask_storeu_epi64(reads + first, rare, _mm512_or_si512(read, added_read));
        _mm512_mask_storeu_epi64(writes + first, rare, _mm512_or_si512(write, added_write));
    }
}

// The same 8 records at a time (one per 64-bit lane), the records and the outputs read and written with masked loads and
// stores (so nothing past either array is touched). Each record's form gives its effects record by a scalar lookup (its
// number's entry in x86_effects_by_form, then its 16 bytes into a quarter of a ZMM register: Zen 5's gathers cost more
// than these loads), and then every lane computes its resolved effects with masks for its branches: reg, rm and vvvv, an
// opmask role's register in `opmasks`' lane (or, without `opmasks`, a record that reads or writes an opmask register an
// uncovered one). The records of the forms code generators emit rarely (BUSTER_X86_EFFECTS_RARE: an x87 form's,
// vzeroupper's, RARE's and IMPLICIT_VECTORS') are completed by x86_effects_rare_records after the loop: each block ORs
// its rare lanes' facts into a register, and one test of it after the loop (whose vector constants a call inside it
// would make it reload: every ZMM register is caller-saved) says whether the call has any, so that the common block pays
// the OR alone. Inlined into its two callers, it is compiled with `opmasks` null and not, and the first has none of the
// opmasks' instructions.
static __attribute__((always_inline)) inline void x86_instructions_effects_lanes(const X86Instruction* instructions, uint64_t count, uint64_t* reads, uint64_t* writes,
                                                                               uint16_t* opmasks)
{
    const bool with_opmasks = opmasks != 0;
    const __m512i even = _mm512_setr_epi64(0, 2, 4, 6, 8, 10, 12, 14);
    const __m512i odd = _mm512_setr_epi64(1, 3, 5, 7, 9, 11, 13, 15);
    const __m512i bytes = _mm512_set1_epi64(0xff);
    const __m512i words = _mm512_set1_epi64(0xffff);
    const __m512i one = _mm512_set1_epi64(1);
    const __m512i zero = _mm512_setzero_si512();
    // The rare lanes' facts, ORed in a register: a general register's count would take one the lanes' lookups need.
    __m512i rare = zero;
    for (uint64_t first = 0; first < count; first += 8)
    {
        const uint64_t left = count - first;
        const uint32_t lanes = left >= 8 ? 8 : (uint32_t)left;
        const uint32_t qwords = (1u << (2 * lanes)) - 1;
        const __mmask8 live = (__mmask8)((1u << lanes) - 1);
        // The records' halves: (immediate, displacement) and (reg, rm, index, mode, form, vvvv, decorations).
        const __m512i head = _mm512_maskz_loadu_epi64((__mmask8)qwords, instructions + first);
        const __m512i tail = _mm512_maskz_loadu_epi64((__mmask8)(qwords >> 8), instructions + first + 4);
        const __m512i low = _mm512_permutex2var_epi64(head, even, tail);
        const __m512i high = _mm512_permutex2var_epi64(head, odd, tail);
        // Each lane's effects record: (implicit reads and writes, operands, properties) and (flags, memory, operation,
        // width, write_bytes, kinds). A lane past the count gets form 0's, the conservative record, and stores nothing.
        __m128i records[8];
        for (uint32_t lane = 0; lane < 8; lane += 1)
        {
            const uint32_t number = lane < lanes ? instructions[first + lane].form & BUSTER_X86_FORM_NUMBER : 0;
            records[lane] = _mm_load_si128((const __m128i*)&x86_effects_records[x86_effects_by_form[number]]);
        }
        __m512i effects_head = _mm512_castsi128_si512(records[0]);
        __m512i effects_tail = _mm512_castsi128_si512(records[4]);
        effects_head = _mm512_inserti32x4(effects_head, records[1], 1);
        effects_head = _mm512_inserti32x4(effects_head, records[2], 2);
        effects_head = _mm512_inserti32x4(effects_head, records[3], 3);
        effects_tail = _mm512_inserti32x4(effects_tail, records[5], 1);
        effects_tail = _mm512_inserti32x4(effects_tail, records[6], 2);
        effects_tail = _mm512_inserti32x4(effects_tail, records[7], 3);
        const __m512i facts = _mm512_permutex2var_epi64(effects_head, even, effects_tail);
        const __m512i details = _mm512_permutex2var_epi64(effects_head, odd, effects_tail);

        const __m512i operands = _mm512_and_si512(_mm512_srli_epi64(facts, 32), words);
        const __m512i properties = _mm512_srli_epi64(facts, 48);
        const __m512i memory_effects = _mm512_and_si512(_mm512_srli_epi64(details, 24), bytes);
        const __m512i width = _mm512_and_si512(_mm512_srli_epi64(details, 40), bytes);
        const __m512i kinds = _mm512_srli_epi64(details, 56);
        // A covered form's (its operation's byte); without `opmasks`, one that touches no opmask register: an opmask
        // role's (the facts' properties) or the record's opmask (its last byte). The rare lanes are those of the facts'
        // upper quarter's BUSTER_X86_EFFECTS_RARE bits.
        const __m512i mask_number = _mm512_and_si512(_mm512_srli_epi64(high, 56), _mm512_set1_epi64(BUSTER_X86_DECORATION_MASK));
        const __mmask8 masked = _mm512_test_epi64_mask(mask_number, mask_number);
        const __mmask8 covered = _mm512_test_epi64_mask(details, _mm512_set1_epi64(0xffull << 32));
        const __mmask8 known = with_opmasks ? covered : covered & ~masked & _mm512_testn_epi64_mask(facts, _mm512_set1_epi64((int64_t)BUSTER_X86_EFFECT_OPMASKS << 48));
        const __m512i reg = _mm512_and_si512(high, bytes);
        const __m512i rm = _mm512_and_si512(_mm512_srli_epi64(high, 8), bytes);
        const __m512i index = _mm512_and_si512(_mm512_srli_epi64(high, 16), bytes);
        const __m512i mode = _mm512_and_si512(_mm512_srli_epi64(high, 24), bytes);
        const __m512i vvvv = _mm512_and_si512(_mm512_srli_epi64(high, 48), bytes);
        const __mmask8 memory = _mm512_test_epi64_mask(mode, _mm512_set1_epi64(BUSTER_X86_MODE_MEMORY));

        // The flags, with a shift's immediate count: none read with a known count, and none written with a zero one.
        __m512i flags_read = _mm512_and_si512(details, bytes);
        __m512i flags_changed = _mm512_and_si512(_mm512_or_si512(_mm512_srli_epi64(details, 8), _mm512_srli_epi64(details, 16)), bytes);
        const __mmask8 counted = _mm512_test_epi64_mask(properties, _mm512_set1_epi64(BUSTER_X86_EFFECT_COUNT)) &
                                 _mm512_cmpeq_epi64_mask(_mm512_and_si512(kinds, _mm512_set1_epi64(0x0f)), _mm512_set1_epi64(BUSTER_X86_IMMEDIATE_COUNT));
        const __m512i count_mask = _mm512_mask_blend_epi64(_mm512_cmpge_epu64_mask(width, _mm512_set1_epi64(8)), _mm512_set1_epi64(31), _mm512_set1_epi64(63));
        const __mmask8 zero_count = _mm512_testn_epi64_mask(_mm512_and_si512(low, count_mask), count_mask);
        flags_read = _mm512_mask_andnot_epi64(flags_read, counted, _mm512_set1_epi64(BUSTER_X86_FLAGS_STATUS), flags_read);
        flags_changed = _mm512_mask_mov_epi64(flags_changed, counted & zero_count, zero);
        __m512i read = _mm512_or_si512(_mm512_and_si512(facts, words), _mm512_slli_epi64(flags_read, BUSTER_X86_RESOURCE_FLAGS_SHIFT));
        __m512i write = _mm512_or_si512(_mm512_and_si512(_mm512_srli_epi64(facts, 16), words), _mm512_slli_epi64(flags_changed, BUSTER_X86_RESOURCE_FLAGS_SHIFT));
        read = _mm512_mask_or_epi64(read, _mm512_test_epi64_mask(properties, _mm512_set1_epi64(BUSTER_X86_EFFECT_MXCSR)), read,
                                    _mm512_set1_epi64((int64_t)BUSTER_X86_RESOURCE_MXCSR));

        // The registers of reg, rm and vvvv (a general register's number, AH to BH as RAX to RBX, or a vector register's;
        // vvvv's are never AH to BH).
        const __m512i role_bits = _mm512_set1_epi64((1u << BUSTER_X86_ROLE_BITS) - 1);
        const __m512i role_reg = _mm512_and_si512(operands, role_bits);
        const __m512i role_rm = _mm512_and_si512(_mm512_srli_epi64(operands, BUSTER_X86_ROLE_BITS), role_bits);
        const __m512i role_vvvv = _mm512_and_si512(_mm512_srli_epi64(operands, 2 * BUSTER_X86_ROLE_BITS), role_bits);
        const __m512i vector_shift = _mm512_set1_epi64(BUSTER_X86_RESOURCE_VECTOR_SHIFT);
        const __m512i high_byte = _mm512_set1_epi64(BUSTER_X86_REGISTER_HIGH_BYTE);
        const __m512i reg_general = _mm512_mask_and_epi64(_mm512_and_si512(reg, _mm512_set1_epi64(15)), _mm512_test_epi64_mask(reg, high_byte), reg,
                                                          _mm512_set1_epi64(3));
        const __m512i rm_general = _mm512_mask_and_epi64(_mm512_and_si512(rm, _mm512_set1_epi64(15)), _mm512_test_epi64_mask(rm, high_byte), rm,
                                                         _mm512_set1_epi64(3));
        const __m512i vector_bit = _mm512_set1_epi64(BUSTER_X86_ROLE_VECTOR);
        const __mmask8 reg_vector = _mm512_test_epi64_mask(role_reg, vector_bit);
        const __mmask8 rm_vector = _mm512_test_epi64_mask(role_rm, vector_bit);
        const __mmask8 vvvv_vector = _mm512_test_epi64_mask(role_vvvv, vector_bit);
        const __m512i reg_shift = _mm512_mask_add_epi64(reg_general, reg_vector, _mm512_and_si512(reg, _mm512_set1_epi64(31)), vector_shift);
        const __m512i rm_shift = _mm512_mask_add_epi64(rm_general, rm_vector, _mm512_and_si512(rm, _mm512_set1_epi64(31)), vector_shift);
        const __m512i vvvv_shift = _mm512_mask_add_epi64(_mm512_and_si512(vvvv, _mm512_set1_epi64(15)), vvvv_vector, _mm512_and_si512(vvvv, _mm512_set1_epi64(31)),
                                                         vector_shift);
        const __m512i reg_resource = _mm512_sllv_epi64(one, reg_shift);
        const __m512i rm_resource = _mm512_sllv_epi64(one, rm_shift);
        const __m512i vvvv_resource = _mm512_sllv_epi64(one, vvvv_shift);

        // A register role reads its register when it reads the operand or writes part of it, and writes it when it writes.
        const __m512i read_bit = _mm512_set1_epi64(BUSTER_X86_ROLE_READ);
        const __m512i write_bit = _mm512_set1_epi64(BUSTER_X86_ROLE_WRITE);
        const __m512i merge_bit = _mm512_set1_epi64(BUSTER_X86_REST_MERGE << BUSTER_X86_ROLE_REST_SHIFT);
        const __m512i rest_bits = _mm512_set1_epi64(BUSTER_X86_ROLE_REST);
        // movss's and movsd's loads (MERGE_IF_REGISTER) merge from a register source only.
        const __mmask8 reg_loads = memory & _mm512_cmpeq_epi64_mask(_mm512_and_si512(role_reg, rest_bits), rest_bits);
        const __mmask8 reg_reads = _mm512_test_epi64_mask(role_reg, read_bit) |
                                   (_mm512_test_epi64_mask(role_reg, write_bit) & _mm512_test_epi64_mask(role_reg, merge_bit) & ~reg_loads);
        const __mmask8 rm_reads = _mm512_test_epi64_mask(role_rm, read_bit) |
                                  (_mm512_test_epi64_mask(role_rm, write_bit) & _mm512_test_epi64_mask(role_rm, merge_bit));
        const __mmask8 vvvv_reads = _mm512_test_epi64_mask(role_vvvv, read_bit);
        const __mmask8 reg_writes = _mm512_test_epi64_mask(role_reg, write_bit);
        const __mmask8 rm_writes = _mm512_test_epi64_mask(role_rm, write_bit);
        const __mmask8 vvvv_writes = _mm512_test_epi64_mask(role_vvvv, write_bit);
        // An opmask role's register is in `opmasks`, not the sets.
        const __mmask8 reg_opmask = with_opmasks ? _mm512_test_epi64_mask(properties, _mm512_set1_epi64(BUSTER_X86_EFFECT_OPMASK_REG)) : 0;
        const __mmask8 rm_opmask = with_opmasks ? _mm512_test_epi64_mask(properties, _mm512_set1_epi64(BUSTER_X86_EFFECT_OPMASK_RM)) & ~memory : 0;
        const __mmask8 vvvv_opmask = with_opmasks ? _mm512_test_epi64_mask(properties, _mm512_set1_epi64(BUSTER_X86_EFFECT_OPMASK_VVVV)) : 0;
        // A zero idiom's sources (reg and rm, or vvvv and rm) are one register, which it doesn't read.
        const __m512i source = _mm512_mask_mov_epi64(reg, vvvv_reads, vvvv);
        const __mmask8 idiom = _mm512_test_epi64_mask(properties, _mm512_set1_epi64(BUSTER_X86_EFFECT_ZERO_IDIOM)) & ~memory & _mm512_cmpeq_epi64_mask(source, rm);
        read = _mm512_mask_or_epi64(read, reg_reads & ~idiom & ~reg_opmask, read, reg_resource);
        write = _mm512_mask_or_epi64(write, reg_writes & ~reg_opmask, write, reg_resource);
        read = _mm512_mask_or_epi64(read, rm_reads & ~memory & ~idiom & ~rm_opmask, read, rm_resource);
        write = _mm512_mask_or_epi64(write, rm_writes & ~memory & ~rm_opmask, write, rm_resource);
        read = _mm512_mask_or_epi64(read, vvvv_reads & ~idiom & ~vvvv_opmask, read, vvvv_resource);
        write = _mm512_mask_or_epi64(write, vvvv_writes & ~vvvv_opmask, write, vvvv_resource);
        // A legacy SSE form reads every vector register it writes (which keeps its bits above 127), a zero idiom's too:
        // write & vectors in the lanes of KEEP_UPPER, the record's top bit, spread over the lane by an arithmetic shift
        // (0x80, all three). A mask register from vptestmq measured slower on the 9700X. It joins the reads at the end.
        const __m512i kept = _mm512_ternarylogic_epi64(write, _mm512_srai_epi64(facts, 63), _mm512_set1_epi64((int64_t)BUSTER_X86_RESOURCE_VECTORS), 0x80);

        // A memory operand: its base and index when it's accessed or its address taken, and the memory read or written.
        const __mmask8 address = _mm512_test_epi64_mask(memory_effects, _mm512_set1_epi64(BUSTER_X86_MEMORY_EFFECT_ADDRESS));
        const __mmask8 accessed = memory & (_mm512_test_epi64_mask(role_rm, _mm512_set1_epi64(BUSTER_X86_ROLE_READ | BUSTER_X86_ROLE_WRITE)) | address);
        const __m512i base_resource = _mm512_maskz_sllv_epi64(_mm512_test_epi64_mask(mode, _mm512_set1_epi64(BUSTER_X86_MODE_BASE)), one,
                                                              _mm512_and_si512(rm, _mm512_set1_epi64(15)));
        const __m512i index_resource = _mm512_maskz_sllv_epi64(_mm512_test_epi64_mask(mode, _mm512_set1_epi64(BUSTER_X86_MODE_INDEX)), one,
                                                               _mm512_and_si512(index, _mm512_set1_epi64(15)));
        read = _mm512_mask_or_epi64(read, accessed, read, _mm512_or_si512(base_resource, index_resource));
        const __m512i memory_resource = _mm512_set1_epi64((int64_t)BUSTER_X86_RESOURCE_MEMORY);
        read = _mm512_mask_or_epi64(read, memory & _mm512_test_epi64_mask(role_rm, read_bit) & ~address, read, memory_resource);
        write = _mm512_mask_or_epi64(write, memory & rm_writes, write, memory_resource);
        read = _mm512_mask_or_epi64(read, _mm512_test_epi64_mask(memory_effects, _mm512_set1_epi64(BUSTER_X86_MEMORY_EFFECT_STACK_READ | BUSTER_X86_MEMORY_EFFECT_FENCE)), read,
                                    memory_resource);
        write = _mm512_mask_or_epi64(write, _mm512_test_epi64_mask(memory_effects, _mm512_set1_epi64(BUSTER_X86_MEMORY_EFFECT_STACK_WRITE | BUSTER_X86_MEMORY_EFFECT_FENCE)), write,
                                     memory_resource);

        // Control, and an uncovered form's everything.
        const __m512i control = _mm512_srli_epi64(kinds, 4);
        write = _mm512_mask_or_epi64(write, _mm512_test_epi64_mask(control, control), write, _mm512_set1_epi64((int64_t)BUSTER_X86_RESOURCE_CONTROL));
        write = _mm512_mask_or_epi64(write, _mm512_cmpeq_epi64_mask(control, _mm512_set1_epi64(BUSTER_X86_CONTROL_CALL)), write,
                                     _mm512_set1_epi64((int64_t)BUSTER_X86_RESOURCE_CALL));
        if (with_opmasks)
        {
            // The record's opmask, read; a vector destination of it (reg, rm's register or vvvv) merges into its old
            // elements, but with zeroing (the decorations' top bit).
            const __mmask8 merging = masked & _mm512_testn_epi64_mask(high, _mm512_set1_epi64((int64_t)BUSTER_X86_DECORATION_ZEROING << 56));
            read = _mm512_mask_or_epi64(read, merging & reg_writes & reg_vector, read, reg_resource);
            read = _mm512_mask_or_epi64(read, merging & rm_writes & rm_vector & ~memory, read, rm_resource);
            read = _mm512_mask_or_epi64(read, merging & vvvv_writes & vvvv_vector, read, vvvv_resource);
            const __m512i seven = _mm512_set1_epi64(7);
            __m512i opmask_read = _mm512_maskz_sllv_epi64(masked, one, mask_number);
            opmask_read = _mm512_mask_or_epi64(opmask_read, reg_opmask & reg_reads, opmask_read, _mm512_sllv_epi64(one, _mm512_and_si512(reg, seven)));
            opmask_read = _mm512_mask_or_epi64(opmask_read, rm_opmask & rm_reads, opmask_read, _mm512_sllv_epi64(one, _mm512_and_si512(rm, seven)));
            opmask_read = _mm512_mask_or_epi64(opmask_read, vvvv_opmask & vvvv_reads, opmask_read, _mm512_sllv_epi64(one, _mm512_and_si512(vvvv, seven)));
            __m512i opmask_write = _mm512_maskz_sllv_epi64(reg_opmask & reg_writes, one, _mm512_and_si512(reg, seven));
            opmask_write = _mm512_mask_or_epi64(opmask_write, rm_opmask & rm_writes, opmask_write, _mm512_sllv_epi64(one, _mm512_and_si512(rm, seven)));
            opmask_write = _mm512_mask_or_epi64(opmask_write, vvvv_opmask & vvvv_writes, opmask_write, _mm512_sllv_epi64(one, _mm512_and_si512(vvvv, seven)));
            const __m512i opmask = _mm512_or_si512(opmask_read, _mm512_slli_epi64(opmask_write, 8));
            _mm512_mask_cvtepi64_storeu_epi16(opmasks + first, live, _mm512_mask_mov_epi64(words, known, opmask));
        }
        read = _mm512_mask_or_epi64(_mm512_set1_epi64(-1), known, read, kept);
        write = _mm512_mask_mov_epi64(_mm512_set1_epi64(-1), known, write);
        _mm512_mask_storeu_epi64(reads + first, live, read);
        _mm512_mask_storeu_epi64(writes + first, live, write);
        rare = _mm512_mask_ternarylogic_epi64(rare, known, facts, _mm512_set1_epi64((int64_t)BUSTER_X86_EFFECTS_RARE), 0xf8);
    }
    if (_mm512_test_epi64_mask(rare, rare) != 0)
    {
        x86_effects_rare_records(instructions, count, reads, writes, opmasks);
    }
}

static __attribute__((unused)) void x86_instructions_effects(const X86Instruction* instructions, uint64_t count, uint64_t* reads, uint64_t* writes)
{
    x86_instructions_effects_lanes(instructions, count, reads, writes, 0);
}

// x86_instructions_effects with each record's opmask registers in `opmasks` (bits 0 to 7 read, 8 to 15 written).
static __attribute__((unused)) void x86_instructions_effects_opmasks(const X86Instruction* instructions, uint64_t count, uint64_t* reads, uint64_t* writes,
                                                                     uint16_t* opmasks)
{
    x86_instructions_effects_lanes(instructions, count, reads, writes, opmasks);
}

// ---------------------------------------------------------------------------------------------------------------------
// Form choice

// A request's classes and context, which a candidate's conditions name. The value's classes, of its pattern at the row's
// width (value modulo 2^(8 * width)):
//   - SIGNED8 and SIGNED32: an imm8's or imm32's sign extension gives the pattern back;
//   - UNSIGNED32: so does its zero extension (a 32-bit register write's: mov r32, imm32 for a 64-bit value);
//   - NONNEGATIVE: the width's sign bit is clear;
//   - ZERO, ONE and MINUS_ONE (every bit set);
//   - VALID: the value is one of the width (x86_value_fits_width; a count row's: a count below the masking's limit).
//     Every candidate needs it, so a value that fits no width gets no form.
// The context, which the caller gives (BUSTER_X86_CONTEXT_*):
//   - REGISTER: the destination is a register (rm's, with mode 0), not memory;
//   - ACCUMULATOR: and it's RAX (EAX, AX or AL; not AH);
//   - INC_DEC: inc and dec may stand for add and sub of 1 and -1: smaller, but whether they're faster is the target's
//     (#181), so they're the caller's choice;
//   - CF_DEAD, AF_DEAD, SF_DEAD and FLAGS_DEAD: CF, AF, SF, or every status flag, isn't live after the instruction (from
//     BUSTER_X86_CONTEXT_LIVE_FLAGS: the flags something reads before they're written again).
#define BUSTER_X86_CHOICE_SIGNED8 0x0001
#define BUSTER_X86_CHOICE_SIGNED32 0x0002
#define BUSTER_X86_CHOICE_UNSIGNED32 0x0004
#define BUSTER_X86_CHOICE_NONNEGATIVE 0x0008
#define BUSTER_X86_CHOICE_ZERO 0x0010
#define BUSTER_X86_CHOICE_ONE 0x0020
#define BUSTER_X86_CHOICE_MINUS_ONE 0x0040
#define BUSTER_X86_CHOICE_VALID 0x0080
#define BUSTER_X86_CHOICE_REGISTER 0x0100
#define BUSTER_X86_CHOICE_ACCUMULATOR 0x0200
#define BUSTER_X86_CHOICE_INC_DEC 0x0400
#define BUSTER_X86_CHOICE_CF_DEAD 0x0800
#define BUSTER_X86_CHOICE_AF_DEAD 0x1000
#define BUSTER_X86_CHOICE_SF_DEAD 0x2000
#define BUSTER_X86_CHOICE_FLAGS_DEAD 0x4000
// No request has it: an empty candidate.
#define BUSTER_X86_CHOICE_NEVER 0x8000

// A request's context (a 16-bit word per request): the status flags live after the instruction (BUSTER_X86_FLAG_*'s
// bits; all of them is the conservative answer), and REGISTER, ACCUMULATOR and INC_DEC as above.
#define BUSTER_X86_CONTEXT_LIVE_FLAGS BUSTER_X86_FLAGS_STATUS
#define BUSTER_X86_CONTEXT_REGISTER BUSTER_X86_CHOICE_REGISTER
#define BUSTER_X86_CONTEXT_ACCUMULATOR BUSTER_X86_CHOICE_ACCUMULATOR
#define BUSTER_X86_CONTEXT_INC_DEC BUSTER_X86_CHOICE_INC_DEC
#define BUSTER_X86_CONTEXT_GIVEN (BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_ACCUMULATOR | BUSTER_X86_CHOICE_INC_DEC)

// A row's candidates (each a form and its conditions), at most this many.
#define BUSTER_X86_CHOICE_CANDIDATES 8
// The vector path looks rows up in registers (vpermi2w over two ZMM registers of 32 words each).
#define BUSTER_X86_CHOICE_ROWS_MAX 64
#define BUSTER_X86_CHOICE_NO_ROW 0xffff

typedef struct X86ChoiceCandidate X86ChoiceCandidate;
struct X86ChoiceCandidate
{
    uint16_t form;
    uint16_t conditions;
    // The status flags the candidate defines as the row's operation would (for x86_flags_substitutable against the row's
    // original form); BUSTER_X86_FLAGS_STATUS for another encoding of the same instruction.
    uint8_t same;
};

// A row as written: the operation, its width and kind (VALUE, or COUNT for a shift), the form whose flags the
// candidates must keep (the operation's own), and its candidates in order of preference.
typedef struct X86ChoiceSource X86ChoiceSource;
struct X86ChoiceSource
{
    uint8_t operation;
    uint8_t width;
    uint8_t kind;
    uint16_t original;
    X86ChoiceCandidate candidates[BUSTER_X86_CHOICE_CANDIDATES];
};

#define BUSTER_X86_SOURCE(operation, width, kind, original, ...) \
    { X86_OPERATION_##operation, width, BUSTER_X86_IMMEDIATE_##kind, X86_FORM_##original, { __VA_ARGS__ } },
#define BUSTER_X86_CANDIDATE(form, conditions, same) { X86_FORM_##form, conditions, same }
// What a candidate of another instruction defines alike: inc for add 1 and dec for sub 1 all but CF, dec for add -1 and
// inc for sub -1 all but CF and AF (whose carry out of bit 3 differs), test r, r for cmp r, 0 all but AF (cmp's 0,
// test's undefined), and a test narrowed to 32 bits of a value with bit 31 set all but SF.
#define BUSTER_X86_SAME_ALL BUSTER_X86_FLAGS_STATUS
#define BUSTER_X86_SAME_STEP BUSTER_X86_FLAGS_STEP
#define BUSTER_X86_SAME_REVERSE_STEP (BUSTER_X86_FLAGS_STEP & ~BUSTER_X86_FLAG_AF)
#define BUSTER_X86_SAME_TEST BUSTER_X86_FLAGS_LOGICAL
#define BUSTER_X86_SAME_NARROW_TEST (BUSTER_X86_FLAGS_LOGICAL & ~BUSTER_X86_FLAG_SF)
#define BUSTER_X86_REG_ACC (BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_ACCUMULATOR)

// The arithmetic group with an immediate at each width: the sign-extended imm8, the accumulator's form (a byte shorter
// than the imm32's) and the imm32 (at 64 bits only a sign-extended one: past it, the value needs a register).
#define BUSTER_X86_ARITHMETIC_CHOICES(N) \
    BUSTER_X86_SOURCE(N, 1, VALUE, N##_RM8_IMM8, BUSTER_X86_CANDIDATE(N##_AL_IMM8, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_RM8_IMM8, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(N, 2, VALUE, N##_RM16_IMM16, BUSTER_X86_CANDIDATE(N##_RM16_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_AX_IMM16, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(N##_RM16_IMM16, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(N, 4, VALUE, N##_RM32_IMM32, BUSTER_X86_CANDIDATE(N##_RM32_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_EAX_IMM32, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(N##_RM32_IMM32, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(N, 8, VALUE, N##_RM64_IMM32, BUSTER_X86_CANDIDATE(N##_RM64_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_RAX_IMM32, BUSTER_X86_REG_ACC | BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_RM64_IMM32, BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL))

// add and sub, with inc and dec first for 1 and -1 (UP is the instruction for 1: inc for add, dec for sub).
#define BUSTER_X86_STEP_CHOICES(N, UP, DOWN) \
    BUSTER_X86_SOURCE(N, 1, VALUE, N##_RM8_IMM8, BUSTER_X86_CANDIDATE(UP##_RM8, BUSTER_X86_CHOICE_ONE | BUSTER_X86_CHOICE_INC_DEC, BUSTER_X86_SAME_STEP), \
                      BUSTER_X86_CANDIDATE(DOWN##_RM8, BUSTER_X86_CHOICE_MINUS_ONE | BUSTER_X86_CHOICE_INC_DEC, BUSTER_X86_SAME_REVERSE_STEP), \
                      BUSTER_X86_CANDIDATE(N##_AL_IMM8, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(N##_RM8_IMM8, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(N, 2, VALUE, N##_RM16_IMM16, BUSTER_X86_CANDIDATE(UP##_RM16, BUSTER_X86_CHOICE_ONE | BUSTER_X86_CHOICE_INC_DEC, BUSTER_X86_SAME_STEP), \
                      BUSTER_X86_CANDIDATE(DOWN##_RM16, BUSTER_X86_CHOICE_MINUS_ONE | BUSTER_X86_CHOICE_INC_DEC, BUSTER_X86_SAME_REVERSE_STEP), \
                      BUSTER_X86_CANDIDATE(N##_RM16_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_AX_IMM16, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(N##_RM16_IMM16, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(N, 4, VALUE, N##_RM32_IMM32, BUSTER_X86_CANDIDATE(UP##_RM32, BUSTER_X86_CHOICE_ONE | BUSTER_X86_CHOICE_INC_DEC, BUSTER_X86_SAME_STEP), \
                      BUSTER_X86_CANDIDATE(DOWN##_RM32, BUSTER_X86_CHOICE_MINUS_ONE | BUSTER_X86_CHOICE_INC_DEC, BUSTER_X86_SAME_REVERSE_STEP), \
                      BUSTER_X86_CANDIDATE(N##_RM32_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_EAX_IMM32, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(N##_RM32_IMM32, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(N, 8, VALUE, N##_RM64_IMM32, BUSTER_X86_CANDIDATE(UP##_RM64, BUSTER_X86_CHOICE_ONE | BUSTER_X86_CHOICE_INC_DEC, BUSTER_X86_SAME_STEP), \
                      BUSTER_X86_CANDIDATE(DOWN##_RM64, BUSTER_X86_CHOICE_MINUS_ONE | BUSTER_X86_CHOICE_INC_DEC, BUSTER_X86_SAME_REVERSE_STEP), \
                      BUSTER_X86_CANDIDATE(N##_RM64_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_RAX_IMM32, BUSTER_X86_REG_ACC | BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_RM64_IMM32, BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL))

// cmp, with test r, r first for a register against 0.
#define BUSTER_X86_COMPARE_CHOICES \
    BUSTER_X86_SOURCE(CMP, 1, VALUE, CMP_RM8_IMM8, BUSTER_X86_CANDIDATE(TEST_RM8_R8, BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_ZERO, BUSTER_X86_SAME_TEST), \
                      BUSTER_X86_CANDIDATE(CMP_AL_IMM8, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(CMP_RM8_IMM8, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(CMP, 2, VALUE, CMP_RM16_IMM16, BUSTER_X86_CANDIDATE(TEST_RM16_R16, BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_ZERO, BUSTER_X86_SAME_TEST), \
                      BUSTER_X86_CANDIDATE(CMP_RM16_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(CMP_AX_IMM16, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(CMP_RM16_IMM16, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(CMP, 4, VALUE, CMP_RM32_IMM32, BUSTER_X86_CANDIDATE(TEST_RM32_R32, BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_ZERO, BUSTER_X86_SAME_TEST), \
                      BUSTER_X86_CANDIDATE(CMP_RM32_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(CMP_EAX_IMM32, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(CMP_RM32_IMM32, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(CMP, 8, VALUE, CMP_RM64_IMM32, BUSTER_X86_CANDIDATE(TEST_RM64_R64, BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_ZERO, BUSTER_X86_SAME_TEST), \
                      BUSTER_X86_CANDIDATE(CMP_RM64_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(CMP_RAX_IMM32, BUSTER_X86_REG_ACC | BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(CMP_RM64_IMM32, BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL))

// test, narrowed on a register where the flags come out the same: to its low byte for a value in [0, 127], and at 64 bits
// to its low 32 bits for one in [0, 2^31), or with SF dead [0, 2^32). (Not to 16 bits: 66 with an imm16 stalls Intel's
// decoders. And not in memory: the narrower access is another access.)
#define BUSTER_X86_NARROW_BYTE (BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_SIGNED8 | BUSTER_X86_CHOICE_NONNEGATIVE)
#define BUSTER_X86_TEST_CHOICES \
    BUSTER_X86_SOURCE(TEST, 1, VALUE, TEST_RM8_IMM8, BUSTER_X86_CANDIDATE(TEST_AL_IMM8, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(TEST_RM8_IMM8, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(TEST, 2, VALUE, TEST_RM16_IMM16, BUSTER_X86_CANDIDATE(TEST_AL_IMM8, BUSTER_X86_NARROW_BYTE | BUSTER_X86_CHOICE_ACCUMULATOR, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(TEST_RM8_IMM8, BUSTER_X86_NARROW_BYTE, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(TEST_AX_IMM16, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(TEST_RM16_IMM16, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(TEST, 4, VALUE, TEST_RM32_IMM32, BUSTER_X86_CANDIDATE(TEST_AL_IMM8, BUSTER_X86_NARROW_BYTE | BUSTER_X86_CHOICE_ACCUMULATOR, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(TEST_RM8_IMM8, BUSTER_X86_NARROW_BYTE, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(TEST_EAX_IMM32, BUSTER_X86_REG_ACC, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(TEST_RM32_IMM32, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(TEST, 8, VALUE, TEST_RM64_IMM32, BUSTER_X86_CANDIDATE(TEST_AL_IMM8, BUSTER_X86_NARROW_BYTE | BUSTER_X86_CHOICE_ACCUMULATOR, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(TEST_RM8_IMM8, BUSTER_X86_NARROW_BYTE, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(TEST_EAX_IMM32, BUSTER_X86_REG_ACC | BUSTER_X86_CHOICE_SIGNED32 | BUSTER_X86_CHOICE_NONNEGATIVE, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(TEST_RM32_IMM32, BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_SIGNED32 | BUSTER_X86_CHOICE_NONNEGATIVE, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(TEST_EAX_IMM32, BUSTER_X86_REG_ACC | BUSTER_X86_CHOICE_UNSIGNED32, BUSTER_X86_SAME_NARROW_TEST), \
                      BUSTER_X86_CANDIDATE(TEST_RM32_IMM32, BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_UNSIGNED32, BUSTER_X86_SAME_NARROW_TEST), \
                      BUSTER_X86_CANDIDATE(TEST_RAX_IMM32, BUSTER_X86_REG_ACC | BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(TEST_RM64_IMM32, BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL))

// mov of a constant: into a register, xor r32, r32 for 0 (flags dead), then the +r forms (a 32-bit write zero-extends:
// mov r32, imm32 for a 64-bit value below 2^32), the sign-extended imm32 and movabs; into memory, the imm forms.
#define BUSTER_X86_MOVE_CHOICES \
    BUSTER_X86_SOURCE(MOV, 1, VALUE, MOV_RM8_IMM8, BUSTER_X86_CANDIDATE(MOV_R8_IMM8, BUSTER_X86_CHOICE_REGISTER, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(MOV_RM8_IMM8, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(MOV, 2, VALUE, MOV_RM16_IMM16, BUSTER_X86_CANDIDATE(MOV_R16_IMM16, BUSTER_X86_CHOICE_REGISTER, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(MOV_RM16_IMM16, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(MOV, 4, VALUE, MOV_RM32_IMM32, BUSTER_X86_CANDIDATE(XOR_RM32_R32, BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_ZERO, 0), \
                      BUSTER_X86_CANDIDATE(MOV_R32_IMM32, BUSTER_X86_CHOICE_REGISTER, BUSTER_X86_SAME_ALL), BUSTER_X86_CANDIDATE(MOV_RM32_IMM32, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(MOV, 8, VALUE, MOV_RM64_IMM32, BUSTER_X86_CANDIDATE(XOR_RM32_R32, BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_ZERO, 0), \
                      BUSTER_X86_CANDIDATE(MOV_R32_IMM32, BUSTER_X86_CHOICE_REGISTER | BUSTER_X86_CHOICE_UNSIGNED32, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(MOV_RM64_IMM32, BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(MOV_R64_IMM64, BUSTER_X86_CHOICE_REGISTER, BUSTER_X86_SAME_ALL))

// A shift or rotate by an immediate count: by 1, the form without one.
#define BUSTER_X86_SHIFT_CHOICES(N) \
    BUSTER_X86_SOURCE(N, 1, COUNT, N##_RM8_IMM8, BUSTER_X86_CANDIDATE(N##_RM8_1, BUSTER_X86_CHOICE_ONE, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_RM8_IMM8, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(N, 2, COUNT, N##_RM16_IMM8, BUSTER_X86_CANDIDATE(N##_RM16_1, BUSTER_X86_CHOICE_ONE, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_RM16_IMM8, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(N, 4, COUNT, N##_RM32_IMM8, BUSTER_X86_CANDIDATE(N##_RM32_1, BUSTER_X86_CHOICE_ONE, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_RM32_IMM8, 0, BUSTER_X86_SAME_ALL)) \
    BUSTER_X86_SOURCE(N, 8, COUNT, N##_RM64_IMM8, BUSTER_X86_CANDIDATE(N##_RM64_1, BUSTER_X86_CHOICE_ONE, BUSTER_X86_SAME_ALL), \
                      BUSTER_X86_CANDIDATE(N##_RM64_IMM8, 0, BUSTER_X86_SAME_ALL))

// The rows: the operations a selector gives an immediate.
static const X86ChoiceSource x86_choice_sources[] = {
    BUSTER_X86_STEP_CHOICES(ADD, INC, DEC)
    BUSTER_X86_ARITHMETIC_CHOICES(OR)
    BUSTER_X86_ARITHMETIC_CHOICES(ADC)
    BUSTER_X86_ARITHMETIC_CHOICES(SBB)
    BUSTER_X86_ARITHMETIC_CHOICES(AND)
    BUSTER_X86_STEP_CHOICES(SUB, DEC, INC)
    BUSTER_X86_ARITHMETIC_CHOICES(XOR)
    BUSTER_X86_COMPARE_CHOICES
    BUSTER_X86_TEST_CHOICES
    BUSTER_X86_MOVE_CHOICES
    // imul r, r/m, imm.
    BUSTER_X86_SOURCE(IMUL, 2, VALUE, IMUL_R16_RM16_IMM16, BUSTER_X86_CANDIDATE(IMUL_R16_RM16_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL),
                      BUSTER_X86_CANDIDATE(IMUL_R16_RM16_IMM16, 0, BUSTER_X86_SAME_ALL))
    BUSTER_X86_SOURCE(IMUL, 4, VALUE, IMUL_R32_RM32_IMM32, BUSTER_X86_CANDIDATE(IMUL_R32_RM32_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL),
                      BUSTER_X86_CANDIDATE(IMUL_R32_RM32_IMM32, 0, BUSTER_X86_SAME_ALL))
    BUSTER_X86_SOURCE(IMUL, 8, VALUE, IMUL_R64_RM64_IMM32, BUSTER_X86_CANDIDATE(IMUL_R64_RM64_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL),
                      BUSTER_X86_CANDIDATE(IMUL_R64_RM64_IMM32, BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL))
    BUSTER_X86_SHIFT_CHOICES(ROL)
    BUSTER_X86_SHIFT_CHOICES(ROR)
    BUSTER_X86_SHIFT_CHOICES(SHL)
    BUSTER_X86_SHIFT_CHOICES(SHR)
    BUSTER_X86_SHIFT_CHOICES(SAR)
    // push imm: 8 bytes on the stack, sign-extended.
    BUSTER_X86_SOURCE(PUSH, 8, VALUE, PUSH_IMM32, BUSTER_X86_CANDIDATE(PUSH_IMM8, BUSTER_X86_CHOICE_SIGNED8, BUSTER_X86_SAME_ALL),
                      BUSTER_X86_CANDIDATE(PUSH_IMM32, BUSTER_X86_CHOICE_SIGNED32, BUSTER_X86_SAME_ALL))
};
#undef BUSTER_X86_SOURCE
#undef BUSTER_X86_CANDIDATE
_Static_assert(BUSTER_ARRAY_LENGTH(x86_choice_sources) <= BUSTER_X86_CHOICE_ROWS_MAX, "the vector path's tables have room for the rows");

// A row as the paths use it: its candidates' forms and conditions (VALID and the flags they need dead added), for the
// scalar twin; and the same transposed, a word per row and candidate, for the vector path's in-register lookups.
typedef struct X86ChoiceRow X86ChoiceRow;
struct X86ChoiceRow
{
    uint16_t forms[BUSTER_X86_CHOICE_CANDIDATES];
    uint16_t conditions[BUSTER_X86_CHOICE_CANDIDATES];
    uint8_t operation;
    uint8_t width;
    uint8_t kind;
};

BUSTER_X86_SHARED BUSTER_BAKED X86ChoiceRow x86_choice_rows[BUSTER_X86_CHOICE_ROWS_MAX];
BUSTER_X86_SHARED BUSTER_BAKED uint32_t x86_choice_row_count;
// The row of each operation at each width (log2 of its bytes), or BUSTER_X86_CHOICE_NO_ROW.
BUSTER_X86_SHARED BUSTER_BAKED uint16_t x86_choice_row_index[X86_OPERATION_COUNT][4];
BUSTER_X86_SHARED BUSTER_BAKED uint16_t x86_choice_forms_by_candidate[BUSTER_X86_CHOICE_CANDIDATES][BUSTER_X86_CHOICE_ROWS_MAX] __attribute__((aligned(64)));
BUSTER_X86_SHARED BUSTER_BAKED uint16_t x86_choice_conditions_by_candidate[BUSTER_X86_CHOICE_CANDIDATES][BUSTER_X86_CHOICE_ROWS_MAX] __attribute__((aligned(64)));
// Per row: log2 of its width in bits 0-1, and a count row's bit 2.
BUSTER_X86_SHARED BUSTER_BAKED uint16_t x86_choice_row_info[BUSTER_X86_CHOICE_ROWS_MAX] __attribute__((aligned(64)));
#define BUSTER_X86_CHOICE_INFO_COUNT 4

// The row of an operation with an immediate at a width (1, 2, 4 or 8 bytes), for a request's row: BUSTER_X86_CHOICE_NO_ROW
// for one the rows don't have.
static __attribute__((unused)) uint32_t x86_choice_row(X86Operation operation, uint32_t width)
{
    const uint32_t log2 = width == 1 ? 0 : width == 2 ? 1 : width == 4 ? 2 : 3;
    const bool known = operation < X86_OPERATION_COUNT && (width == 1 || width == 2 || width == 4 || width == 8);
    return known ? x86_choice_row_index[operation][log2] : BUSTER_X86_CHOICE_NO_ROW;
}

// The value classes of 8 requests (BUSTER_X86_CHOICE_*, without the context) in 64-bit lanes, from their values and their
// rows' info (log2 of the width, and the count bit).
static __m512i x86_choice_classes(__m512i value, __m512i info)
{
    const __m512i log2 = _mm512_and_si512(info, _mm512_set1_epi64(3));
    const __m512i mask = _mm512_permutexvar_epi64(log2, _mm512_setr_epi64(0xff, 0xffff, 0xffffffff, -1, 0, 0, 0, 0));
    const __m512i bias = _mm512_permutexvar_epi64(log2, _mm512_setr_epi64(0x80, 0x8000, 0x80000000, 0, 0, 0, 0, 0));
    const __m512i span = _mm512_permutexvar_epi64(log2, _mm512_setr_epi64(0x17f, 0x17fff, 0x17fffffffll, -1, 0, 0, 0, 0));
    const __m512i count_limit = _mm512_permutexvar_epi64(log2, _mm512_setr_epi64(31, 31, 31, 63, 0, 0, 0, 0));
    const __m512i sign = _mm512_permutexvar_epi64(log2, _mm512_setr_epi64(7, 15, 31, 63, 0, 0, 0, 0));
    const __m512i pattern = _mm512_and_si512(value, mask);
    const __mmask8 count = _mm512_test_epi64_mask(info, _mm512_set1_epi64(BUSTER_X86_CHOICE_INFO_COUNT));
    const __mmask8 valid = (_mm512_mask_cmple_epu64_mask((__mmask8)~count, _mm512_add_epi64(value, bias), span)) |
                           (_mm512_mask_cmple_epu64_mask(count, value, count_limit));
    const __m512i signed8 = _mm512_and_si512(_mm512_srai_epi64(_mm512_slli_epi64(pattern, 56), 56), mask);
    const __m512i signed32 = _mm512_and_si512(_mm512_srai_epi64(_mm512_slli_epi64(pattern, 32), 32), mask);
    __m512i classes = _mm512_maskz_mov_epi64(_mm512_cmpeq_epi64_mask(signed8, pattern), _mm512_set1_epi64(BUSTER_X86_CHOICE_SIGNED8));
    classes = _mm512_mask_or_epi64(classes, _mm512_cmpeq_epi64_mask(signed32, pattern), classes, _mm512_set1_epi64(BUSTER_X86_CHOICE_SIGNED32));
    classes = _mm512_mask_or_epi64(classes, _mm512_cmple_epu64_mask(pattern, _mm512_set1_epi64(UINT32_MAX)), classes, _mm512_set1_epi64(BUSTER_X86_CHOICE_UNSIGNED32));
    classes = _mm512_mask_or_epi64(classes, _mm512_testn_epi64_mask(_mm512_srlv_epi64(pattern, sign), _mm512_set1_epi64(1)), classes,
                                   _mm512_set1_epi64(BUSTER_X86_CHOICE_NONNEGATIVE));
    classes = _mm512_mask_or_epi64(classes, _mm512_testn_epi64_mask(pattern, pattern), classes, _mm512_set1_epi64(BUSTER_X86_CHOICE_ZERO));
    classes = _mm512_mask_or_epi64(classes, _mm512_cmpeq_epi64_mask(pattern, _mm512_set1_epi64(1)), classes, _mm512_set1_epi64(BUSTER_X86_CHOICE_ONE));
    classes = _mm512_mask_or_epi64(classes, _mm512_cmpeq_epi64_mask(pattern, mask), classes, _mm512_set1_epi64(BUSTER_X86_CHOICE_MINUS_ONE));
    classes = _mm512_mask_or_epi64(classes, valid, classes, _mm512_set1_epi64(BUSTER_X86_CHOICE_VALID));
    return classes;
}

// Each request's form, the first candidate of its row whose conditions it has, or 0 (X86_FORM_NONE) when none does (the
// value fits no immediate of the row, so it needs a register, or not the width at all), 32 requests at a time: the rows' info, the candidates' forms and
// conditions are looked up in registers (vpermi2w over a row's 64 words); the values are classified 8 at a time
// (x86_choice_classes) and narrowed to the requests' words; the context's flags become the dead-flag bits; and each
// candidate in turn takes the requests it fits that no earlier one took. The columns are read, and the forms written,
// with masked loads and stores, so nothing past them is touched. Requires x86_semantics_initialize.
static __attribute__((unused)) void x86_choose_forms(const uint16_t* rows, const int64_t* values, const uint16_t* contexts, uint64_t count, uint16_t* forms)
{
    const __m512i info_low = _mm512_load_si512(x86_choice_row_info);
    const __m512i info_high = _mm512_load_si512(x86_choice_row_info + 32);
    const __m512i flags = _mm512_set1_epi16(BUSTER_X86_CONTEXT_LIVE_FLAGS);
    for (uint64_t first = 0; first < count; first += 32)
    {
        const uint64_t left = count - first;
        const __mmask32 lanes = left >= 32 ? 0xffffffffu : (__mmask32)((1u << left) - 1);
        const __m512i row = _mm512_maskz_loadu_epi16(lanes, rows + first);
        const __m512i context = _mm512_maskz_loadu_epi16(lanes, contexts + first);
        const __m512i info = _mm512_permutex2var_epi16(info_low, row, info_high);
        const __m512i value0 = _mm512_maskz_loadu_epi64((__mmask8)lanes, values + first);
        const __m512i value1 = _mm512_maskz_loadu_epi64((__mmask8)(lanes >> 8), values + first + 8);
        const __m512i value2 = _mm512_maskz_loadu_epi64((__mmask8)(lanes >> 16), values + first + 16);
        const __m512i value3 = _mm512_maskz_loadu_epi64((__mmask8)(lanes >> 24), values + first + 24);
        const __m128i narrowed0 = _mm512_cvtepi64_epi16(x86_choice_classes(value0, _mm512_cvtepu16_epi64(_mm512_extracti32x4_epi32(info, 0))));
        __m128i narrowed1 = _mm_setzero_si128();
        __m128i narrowed2 = _mm_setzero_si128();
        __m128i narrowed3 = _mm_setzero_si128();
        // The quarters with no live request aren't classified: their lanes' forms aren't stored.
        if (left > 8)
        {
            narrowed1 = _mm512_cvtepi64_epi16(x86_choice_classes(value1, _mm512_cvtepu16_epi64(_mm512_extracti32x4_epi32(info, 1))));
            if (left > 16)
            {
                narrowed2 = _mm512_cvtepi64_epi16(x86_choice_classes(value2, _mm512_cvtepu16_epi64(_mm512_extracti32x4_epi32(info, 2))));
                narrowed3 = _mm512_cvtepi64_epi16(x86_choice_classes(value3, _mm512_cvtepu16_epi64(_mm512_extracti32x4_epi32(info, 3))));
            }
        }
        const __m256i half_low = _mm256_inserti128_si256(_mm256_castsi128_si256(narrowed0), narrowed1, 1);
        const __m256i half_high = _mm256_inserti128_si256(_mm256_castsi128_si256(narrowed2), narrowed3, 1);
        __m512i have = _mm512_inserti64x4(_mm512_castsi256_si512(half_low), half_high, 1);
        have = _mm512_or_si512(have, _mm512_and_si512(context, _mm512_set1_epi16(BUSTER_X86_CONTEXT_GIVEN)));
        const __m512i live = _mm512_and_si512(context, flags);
        // AVX-512 has no masked OR of words: OR in a zero-masked move.
        have = _mm512_or_si512(have, _mm512_maskz_mov_epi16(_mm512_testn_epi16_mask(live, _mm512_set1_epi16(BUSTER_X86_FLAG_CF)), _mm512_set1_epi16(BUSTER_X86_CHOICE_CF_DEAD)));
        have = _mm512_or_si512(have, _mm512_maskz_mov_epi16(_mm512_testn_epi16_mask(live, _mm512_set1_epi16(BUSTER_X86_FLAG_AF)), _mm512_set1_epi16(BUSTER_X86_CHOICE_AF_DEAD)));
        have = _mm512_or_si512(have, _mm512_maskz_mov_epi16(_mm512_testn_epi16_mask(live, _mm512_set1_epi16(BUSTER_X86_FLAG_SF)), _mm512_set1_epi16(BUSTER_X86_CHOICE_SF_DEAD)));
        have = _mm512_or_si512(have, _mm512_maskz_mov_epi16(_mm512_testn_epi16_mask(live, flags), _mm512_set1_epi16(BUSTER_X86_CHOICE_FLAGS_DEAD)));
        const __m512i missing = _mm512_xor_si512(have, _mm512_set1_epi16(-1));
        __m512i result = _mm512_setzero_si512();
        __mmask32 taken = 0;
        // Rolled: unrolled, clang hoists all eight candidates' tables out of the requests' loop and spills them, 2 KB that a
        // call with a few requests pays in full; left once every live request has its form.
        #pragma clang loop unroll(disable)
        for (uint32_t candidate = 0; candidate < BUSTER_X86_CHOICE_CANDIDATES && (taken & lanes) != lanes; candidate += 1)
        {
            const uint16_t* conditions = x86_choice_conditions_by_candidate[candidate];
            const uint16_t* candidate_forms = x86_choice_forms_by_candidate[candidate];
            const __m512i needed = _mm512_permutex2var_epi16(_mm512_load_si512(conditions), row, _mm512_load_si512(conditions + 32));
            const __m512i form = _mm512_permutex2var_epi16(_mm512_load_si512(candidate_forms), row, _mm512_load_si512(candidate_forms + 32));
            const __mmask32 fits = _mm512_testn_epi16_mask(needed, missing) & ~taken;
            result = _mm512_mask_mov_epi16(result, fits, form);
            taken |= fits;
        }
        _mm512_mask_storeu_epi16(forms + first, lanes, result);
    }
}

// The record for a chosen form: `destination` holds the destination operand as the row's operation takes it (a register
// in rm with mode 0, or a memory operand's rm, index, mode and displacement; for imul's three operands, reg the
// destination and rm the source), and `value` the request's value. The accumulator's forms and push's take no rm (the
// form's operands it doesn't have are zero); a zero idiom or test r, r takes the destination twice; and the immediate
// is the field's bits (x86_immediate_field). The caller adds a segment override or the fixup flag.
static __attribute__((unused)) X86Instruction x86_choice_instruction(uint32_t form, X86Instruction destination, int64_t value)
{
    const X86FormDescription* description = x86_form_description(form);
    X86Instruction result = destination;
    result.form = (uint16_t)form;
    if (description->syntax == X86_SYNTAX_ACC_IMM || description->syntax == X86_SYNTAX_IMM)
    {
        result.reg = 0;
        result.rm = 0;
        result.index = 0;
        result.mode = 0;
        result.displacement = 0;
    }
    if (description->syntax == X86_SYNTAX_RM_REG)
    {
        result.reg = result.rm;
    }
    int32_t high = 0;
    x86_immediate_field(form, value, &result.immediate, &high);
    if (description->immediate_bytes == 8)
    {
        result.displacement = high;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Initialization

// The form's operands in its syntax's order (BUSTER_X86_SLOT_*), into `slots`: their count, or UINT32_MAX for a syntax
// the covered forms don't have.
#define BUSTER_X86_SLOT_REG 0
#define BUSTER_X86_SLOT_RM 1
#define BUSTER_X86_SLOT_VVVV 2
#define BUSTER_X86_SLOT_ACC 3
#define BUSTER_X86_SLOT_CL 4
// An immediate, the 1 of a shift by one, or a branch's displacement.
#define BUSTER_X86_SLOT_OTHER 5
static uint32_t x86_effects_slots(uint8_t syntax, uint8_t* slots)
{
    uint32_t count = UINT32_MAX;
    switch (syntax)
    {
    case X86_SYNTAX_NONE:
        count = 0;
        break;
    case X86_SYNTAX_RM:
        slots[0] = BUSTER_X86_SLOT_RM;
        count = 1;
        break;
    case X86_SYNTAX_IMM:
    case X86_SYNTAX_REL:
        slots[0] = BUSTER_X86_SLOT_OTHER;
        count = 1;
        break;
    case X86_SYNTAX_RM_REG:
        slots[0] = BUSTER_X86_SLOT_RM;
        slots[1] = BUSTER_X86_SLOT_REG;
        count = 2;
        break;
    case X86_SYNTAX_REG_RM:
        slots[0] = BUSTER_X86_SLOT_REG;
        slots[1] = BUSTER_X86_SLOT_RM;
        count = 2;
        break;
    case X86_SYNTAX_RM_IMM:
    case X86_SYNTAX_RM_ONE:
        slots[0] = BUSTER_X86_SLOT_RM;
        slots[1] = BUSTER_X86_SLOT_OTHER;
        count = 2;
        break;
    case X86_SYNTAX_RM_CL:
        slots[0] = BUSTER_X86_SLOT_RM;
        slots[1] = BUSTER_X86_SLOT_CL;
        count = 2;
        break;
    case X86_SYNTAX_ACC_IMM:
        slots[0] = BUSTER_X86_SLOT_ACC;
        slots[1] = BUSTER_X86_SLOT_OTHER;
        count = 2;
        break;
    case X86_SYNTAX_REG_RM_IMM:
        slots[0] = BUSTER_X86_SLOT_REG;
        slots[1] = BUSTER_X86_SLOT_RM;
        slots[2] = BUSTER_X86_SLOT_OTHER;
        count = 3;
        break;
    case X86_SYNTAX_RM_REG_IMM:
        slots[0] = BUSTER_X86_SLOT_RM;
        slots[1] = BUSTER_X86_SLOT_REG;
        slots[2] = BUSTER_X86_SLOT_OTHER;
        count = 3;
        break;
    case X86_SYNTAX_RM_REG_CL:
        slots[0] = BUSTER_X86_SLOT_RM;
        slots[1] = BUSTER_X86_SLOT_REG;
        slots[2] = BUSTER_X86_SLOT_CL;
        count = 3;
        break;
    case X86_SYNTAX_REG_VVVV_RM:
        slots[0] = BUSTER_X86_SLOT_REG;
        slots[1] = BUSTER_X86_SLOT_VVVV;
        slots[2] = BUSTER_X86_SLOT_RM;
        count = 3;
        break;
    // The /is4 register (in the immediate's bits 7 to 4) is no role: x86_effects_rare_records reads it (RARE).
    case X86_SYNTAX_REG_VVVV_RM_IMM:
    case X86_SYNTAX_REG_VVVV_RM_IS4:
        slots[0] = BUSTER_X86_SLOT_REG;
        slots[1] = BUSTER_X86_SLOT_VVVV;
        slots[2] = BUSTER_X86_SLOT_RM;
        slots[3] = BUSTER_X86_SLOT_OTHER;
        count = 4;
        break;
    // XOP's VPPERM with its selector in rm (W1): the /is4 register is its second source.
    case X86_SYNTAX_REG_VVVV_IS4_RM:
        slots[0] = BUSTER_X86_SLOT_REG;
        slots[1] = BUSTER_X86_SLOT_VVVV;
        slots[2] = BUSTER_X86_SLOT_OTHER;
        slots[3] = BUSTER_X86_SLOT_RM;
        count = 4;
        break;
    case X86_SYNTAX_REG_RM_VVVV:
        slots[0] = BUSTER_X86_SLOT_REG;
        slots[1] = BUSTER_X86_SLOT_RM;
        slots[2] = BUSTER_X86_SLOT_VVVV;
        count = 3;
        break;
    // VEX's masked stores (vmaskmovps, vpmaskmovd): rm's memory, by vvvv's mask, from reg.
    case X86_SYNTAX_RM_VVVV_REG:
        slots[0] = BUSTER_X86_SLOT_RM;
        slots[1] = BUSTER_X86_SLOT_VVVV;
        slots[2] = BUSTER_X86_SLOT_REG;
        count = 3;
        break;
    // A VEX or EVEX shift or rotate by an immediate writes vvvv.
    case X86_SYNTAX_VVVV_RM_IMM:
        slots[0] = BUSTER_X86_SLOT_VVVV;
        slots[1] = BUSTER_X86_SLOT_RM;
        slots[2] = BUSTER_X86_SLOT_OTHER;
        count = 3;
        break;
    // The x87's two register operands, ST(0) implicit in the encoding.
    case X86_SYNTAX_ST_RM:
        slots[0] = BUSTER_X86_SLOT_OTHER;
        slots[1] = BUSTER_X86_SLOT_RM;
        count = 2;
        break;
    case X86_SYNTAX_RM_ST:
        slots[0] = BUSTER_X86_SLOT_RM;
        slots[1] = BUSTER_X86_SLOT_OTHER;
        count = 2;
        break;
    default:
        break;
    }
    return count;
}

// What a form's operands decide of its record (x86_effects_shape's), with the inputs that decide it: the row's
// pattern, vector write and x87 property, and the form's syntax and operands (`key` and `key_row`, the slot empty
// while `key` is 0). x86_effects_build keeps the shapes it made in x86_effects_shapes, by a hash of those inputs: the
// rows' 3,148 forms have 328 shapes, and remaking each form's took most of the initialization's time (#760).
typedef struct X86EffectsShape X86EffectsShape;
struct X86EffectsShape
{
    uint64_t key;
    uint32_t key_row;
    // The roles' bits (BUSTER_X86_ROLE_BITS per role), and the opmask roles' and RARE's properties.
    uint16_t operands;
    uint16_t properties;
    // The accumulator's and CL's registers (the syntax's ACC and CL).
    uint16_t implicit_reads;
    uint16_t implicit_writes;
    // A destination's write: its bytes and rest, and a general destination's size (0 without one).
    uint8_t write_bytes;
    uint8_t rest;
    uint8_t size;
    // BUSTER_X86_SHAPE_*.
    uint8_t facts;
};
// The shape fits its form; the zero idiom's sources (vvvv and rm, or reg and rm) are registers; and the syntax's /is4
// register takes the immediate.
#define BUSTER_X86_SHAPE_VALID 0x01
#define BUSTER_X86_SHAPE_SOURCES 0x02
#define BUSTER_X86_SHAPE_IS4 0x04
#define BUSTER_X86_SHAPES 512
BUSTER_X86_SHARED BUSTER_BAKED X86EffectsShape x86_effects_shapes[BUSTER_X86_SHAPES];

// A form's shape from its row and the form table: the pattern's accesses by role (the syntax's ACC and CL as RAX and
// RCX; an x87 row's ST(i), part of the x87's state, none), each register role's class (vector or general) and, for a
// destination, what its write does to the rest (a general register's by its size; a vector one's from the row).
// Not VALID for a row that doesn't fit its form (an access to an operand the form lacks, a register of another class,
// an x87 register outside an x87 row, a vector destination without the row's write, a syntax the slots don't know).
static void x86_effects_shape(X86EffectsShape* shape, const X86FormDescription* description, const X86EffectsRow* row)
{
    uint8_t slots[4] = { 0 };
    const uint32_t slot_count = x86_effects_slots(description->syntax, slots);
    bool valid = slot_count <= 4;
    uint32_t access[BUSTER_X86_ROLES] = { 0 };
    uint32_t implicit_reads = 0;
    uint32_t implicit_writes = 0;
    for (uint32_t slot = 0; valid && slot < slot_count; slot += 1)
    {
        uint32_t bits = 0;
        switch (row->pattern)
        {
        case X86_PATTERN_MODIFY:
            bits = slot == 0 ? BUSTER_X86_ROLE_READ | BUSTER_X86_ROLE_WRITE : BUSTER_X86_ROLE_READ;
            break;
        case X86_PATTERN_READ:
            bits = BUSTER_X86_ROLE_READ;
            break;
        case X86_PATTERN_MOVE:
            bits = slot == 0 ? BUSTER_X86_ROLE_WRITE : BUSTER_X86_ROLE_READ;
            break;
        case X86_PATTERN_SWAP:
            bits = BUSTER_X86_ROLE_READ | BUSTER_X86_ROLE_WRITE;
            break;
        default:
            break;
        }
        switch (slots[slot])
        {
        case BUSTER_X86_SLOT_REG:
            access[BUSTER_X86_ROLE_REG] |= bits;
            break;
        case BUSTER_X86_SLOT_RM:
            access[BUSTER_X86_ROLE_RM] |= bits;
            break;
        case BUSTER_X86_SLOT_VVVV:
            access[BUSTER_X86_ROLE_VVVV] |= bits;
            break;
        case BUSTER_X86_SLOT_ACC:
            implicit_reads |= (bits & BUSTER_X86_ROLE_READ) ? BUSTER_X86_GPR(RAX) : 0;
            implicit_writes |= (bits & BUSTER_X86_ROLE_WRITE) ? BUSTER_X86_GPR(RAX) : 0;
            break;
        case BUSTER_X86_SLOT_CL:
            implicit_reads |= BUSTER_X86_GPR(RCX);
            break;
        default:
            break;
        }
    }
    const uint16_t descriptors[BUSTER_X86_ROLES] = { description->reg, description->rm, description->vvvv };
    uint32_t write_bytes = 0;
    uint32_t size = 0;
    uint32_t destination_rest = BUSTER_X86_REST_WHOLE;
    uint32_t operands = 0;
    uint32_t opmasks = 0;
    for (uint32_t role = 0; role < BUSTER_X86_ROLES; role += 1)
    {
        uint32_t bits = access[role];
        const uint16_t descriptor = descriptors[role];
        const uint32_t class = descriptor & BUSTER_X86_OPERAND_CLASS;
        const bool registers = (descriptor & BUSTER_X86_OPERAND_REGISTER) != 0;
        const bool general = registers && class >= BUSTER_X86_CLASS_GPR8 && class <= BUSTER_X86_CLASS_GPR64;
        const bool vector = registers && class >= BUSTER_X86_CLASS_XMM && class <= BUSTER_X86_CLASS_ZMM;
        const bool opmask = registers && class == BUSTER_X86_CLASS_OPMASK;
        bits = registers && class == BUSTER_X86_CLASS_ST && (row->properties & BUSTER_X86_EFFECT_X87) ? 0 : bits;
        valid &= bits == 0 || descriptor != BUSTER_X86_OPERAND_NONE;
        valid &= bits == 0 || !registers || general || vector || opmask;
        opmasks |= opmask && bits != 0 ? BUSTER_X86_EFFECT_OPMASK(role) : 0;
        bits |= vector ? BUSTER_X86_ROLE_VECTOR : 0;
        if ((bits & BUSTER_X86_ROLE_WRITE) && general)
        {
            size = 1u << (class - BUSTER_X86_CLASS_GPR8);
            destination_rest = size < 4 ? BUSTER_X86_REST_MERGE : size == 4 ? BUSTER_X86_REST_ZERO : BUSTER_X86_REST_WHOLE;
            write_bytes = size;
            bits |= destination_rest << BUSTER_X86_ROLE_REST_SHIFT;
        }
        else if ((bits & BUSTER_X86_ROLE_WRITE) && vector)
        {
            valid &= row->vector != 0;
            destination_rest = row->vector >> 8;
            write_bytes = row->vector & 0xff;
            bits |= destination_rest << BUSTER_X86_ROLE_REST_SHIFT;
        }
        operands |= bits << (role * BUSTER_X86_ROLE_BITS);
    }
    // The operands the roles don't place: an /is4 register, a VSIB index and an opmask pair.
    const bool is4 = description->syntax == X86_SYNTAX_REG_VVVV_RM_IS4 || description->syntax == X86_SYNTAX_REG_VVVV_IS4_RM ||
                     description->syntax == X86_SYNTAX_REG_VVVV_RM_IS4_IMM || description->syntax == X86_SYNTAX_REG_VVVV_IS4_RM_IMM;
    const bool rare = is4 || (description->rm & BUSTER_X86_OPERAND_VSIB) || ((description->reg & BUSTER_X86_OPERAND_PAIR) && (opmasks & BUSTER_X86_EFFECT_OPMASK_REG));
    // A zero idiom's sources: reg and rm, or a VEX or EVEX form's vvvv and rm.
    const uint16_t first_source = (access[BUSTER_X86_ROLE_VVVV] & BUSTER_X86_ROLE_READ) ? description->vvvv : description->reg;
    const bool both_registers = (first_source & BUSTER_X86_OPERAND_REGISTER) && (description->rm & BUSTER_X86_OPERAND_REGISTER);
    shape->operands = (uint16_t)operands;
    shape->properties = (uint16_t)(opmasks | (rare ? BUSTER_X86_EFFECT_RARE : 0));
    shape->implicit_reads = (uint16_t)implicit_reads;
    shape->implicit_writes = (uint16_t)implicit_writes;
    shape->write_bytes = (uint8_t)write_bytes;
    shape->rest = (uint8_t)destination_rest;
    shape->size = (uint8_t)size;
    shape->facts = (uint8_t)((valid ? BUSTER_X86_SHAPE_VALID : 0) | (both_registers ? BUSTER_X86_SHAPE_SOURCES : 0) | (is4 ? BUSTER_X86_SHAPE_IS4 : 0));
}

// A form's record from its row and its shape (x86_effects_shape's, made again only where x86_effects_shapes doesn't
// hold it): the width, and the row's flags, memory, immediate, control and properties. Returns false for a row that
// doesn't fit its form (an invalid shape, an immediate the row gives no kind).
static bool x86_effects_build(uint32_t form, const X86EffectsRow* row, X86Effects* effects)
{
    const X86FormDescription* description = &x86_form_descriptions[form];
    const uint64_t key = UINT64_C(1) << 63 | (uint64_t)row->pattern | (uint64_t)description->syntax << 8 | (uint64_t)description->reg << 16 |
                         (uint64_t)description->rm << 32 | (uint64_t)description->vvvv << 48;
    const uint32_t key_row = row->vector | ((row->properties & BUSTER_X86_EFFECT_X87) ? 1u << 16 : 0);
    // The key's 64 bits, and the row's, folded into the table's index.
    uint64_t hash = (key ^ ((uint64_t)key_row << 7)) * UINT64_C(0x9E3779B97F4A7C15);
    X86EffectsShape* shape = &x86_effects_shapes[(hash >> 32) % BUSTER_X86_SHAPES];
    if (shape->key != key || shape->key_row != key_row)
    {
        x86_effects_shape(shape, description, row);
        shape->key = key;
        shape->key_row = key_row;
    }
    uint32_t width = row->width != 0 ? row->width : shape->size != 0 ? shape->size : description->operand_bytes;
    const uint32_t implicit_writes = row->implicit_writes | shape->implicit_writes;
    // An implicit write narrower than 4 bytes keeps the rest of the register: it reads the register too.
    const uint32_t implicit_reads = row->implicit_reads | shape->implicit_reads | (width != 0 && width < 4 ? implicit_writes : 0);
    uint32_t properties = row->properties | shape->properties;
    if (!(shape->facts & BUSTER_X86_SHAPE_SOURCES) || shape->rest == BUSTER_X86_REST_MERGE)
    {
        properties &= ~BUSTER_X86_EFFECT_ZERO_IDIOM;
    }
    const uint32_t immediate = description->immediate_bytes != 0 ? row->immediate : BUSTER_X86_IMMEDIATE_NONE;
    const bool valid = (shape->facts & BUSTER_X86_SHAPE_VALID) &&
                       (description->immediate_bytes == 0 || (shape->facts & BUSTER_X86_SHAPE_IS4) || immediate != BUSTER_X86_IMMEDIATE_NONE);
    *effects = (X86Effects){
        .implicit_reads = (uint16_t)implicit_reads,
        .implicit_writes = (uint16_t)implicit_writes,
        .operands = shape->operands,
        .properties = (uint16_t)properties,
        .flags_read = row->flags_read,
        .flags_written = row->flags_written,
        .flags_undefined = row->flags_undefined,
        .memory = row->memory,
        .operation = row->operation,
        .width = (uint8_t)width,
        .write_bytes = shape->write_bytes,
        .kinds = (uint8_t)(immediate | row->control << 4),
    };
    return valid;
}

// The choice tables from x86_choice_sources: each candidate's conditions with VALID and, for another instruction, the
// flags that must be dead for it to stand for the row's original form (x86_flags_substitutable, with every single
// status flag live in turn: CF, AF and SF have their own bits, and a set past those needs every flag dead). Returns
// false for a row whose candidates don't fit it.
static bool x86_choice_build(void)
{
    bool valid = BUSTER_ARRAY_LENGTH(x86_choice_sources) <= BUSTER_X86_CHOICE_ROWS_MAX;
    for (uint32_t operation = 0; operation < X86_OPERATION_COUNT; operation += 1)
    {
        for (uint32_t log2 = 0; log2 < 4; log2 += 1)
        {
            x86_choice_row_index[operation][log2] = BUSTER_X86_CHOICE_NO_ROW;
        }
    }
    memset(x86_choice_rows, 0, sizeof(x86_choice_rows));
    memset(x86_choice_row_info, 0, sizeof(x86_choice_row_info));
    for (uint32_t candidate = 0; candidate < BUSTER_X86_CHOICE_CANDIDATES; candidate += 1)
    {
        for (uint32_t row = 0; row < BUSTER_X86_CHOICE_ROWS_MAX; row += 1)
        {
            x86_choice_forms_by_candidate[candidate][row] = X86_FORM_NONE;
            x86_choice_conditions_by_candidate[candidate][row] = BUSTER_X86_CHOICE_NEVER;
        }
    }
    x86_choice_row_count = 0;
    for (uint32_t source_index = 0; valid && source_index < BUSTER_ARRAY_LENGTH(x86_choice_sources); source_index += 1)
    {
        const X86ChoiceSource* source = &x86_choice_sources[source_index];
        const uint32_t row = x86_choice_row_count;
        const uint32_t log2 = source->width == 1 ? 0 : source->width == 2 ? 1 : source->width == 4 ? 2 : 3;
        valid &= x86_choice_row_index[source->operation][log2] == BUSTER_X86_CHOICE_NO_ROW && (1u << log2) == source->width;
        x86_choice_row_index[source->operation][log2] = (uint16_t)row;
        X86ChoiceRow* choice = &x86_choice_rows[row];
        choice->operation = source->operation;
        choice->width = source->width;
        choice->kind = source->kind;
        x86_choice_row_info[row] = (uint16_t)(log2 | (source->kind == BUSTER_X86_IMMEDIATE_COUNT ? BUSTER_X86_CHOICE_INFO_COUNT : 0));
        const X86Effects* original = x86_effects(source->original);
        valid &= original->operation == source->operation && original->width == source->width;
        for (uint32_t candidate = 0; candidate < BUSTER_X86_CHOICE_CANDIDATES; candidate += 1)
        {
            const X86ChoiceCandidate* entry = &source->candidates[candidate];
            uint32_t conditions = BUSTER_X86_CHOICE_NEVER;
            if (entry->form != X86_FORM_NONE)
            {
                const X86Effects* substitute = x86_effects(entry->form);
                // A shift's candidate for the value 1 stands for the original shifting by 1, whose flags that count resolves
                // (x86_instruction_flags_substitutable); any other stands for the original at every count.
                const bool by_one = source->kind == BUSTER_X86_IMMEDIATE_COUNT && (entry->conditions & BUSTER_X86_CHOICE_ONE);
                const X86Instruction original_by_one = {
                    .form = source->original,
                    .immediate = 1,
                };
                const X86Instruction substitute_by_one = {
                    .form = entry->form,
                    .immediate = 1,
                };
                uint32_t dead = 0;
                for (uint32_t flag = 1; flag <= BUSTER_X86_FLAG_OF; flag <<= 1)
                {
                    const bool substitutable = by_one ? x86_instruction_flags_substitutable(&original_by_one, &substitute_by_one, entry->same, (uint8_t)flag)
                                                      : x86_flags_substitutable(original, substitute, entry->same, (uint8_t)flag);
                    dead |= substitutable ? 0 : flag;
                }
                conditions = entry->conditions | BUSTER_X86_CHOICE_VALID;
                conditions |= (dead & BUSTER_X86_FLAG_CF) ? BUSTER_X86_CHOICE_CF_DEAD : 0;
                conditions |= (dead & BUSTER_X86_FLAG_AF) ? BUSTER_X86_CHOICE_AF_DEAD : 0;
                conditions |= (dead & BUSTER_X86_FLAG_SF) ? BUSTER_X86_CHOICE_SF_DEAD : 0;
                conditions |= (dead & ~(BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_AF | BUSTER_X86_FLAG_SF)) ? BUSTER_X86_CHOICE_FLAGS_DEAD : 0;
                // A candidate is covered, has the row's kind of immediate or none, and isn't wider than the row.
                const uint32_t kind = x86_effects_immediate_kind(substitute);
                valid &= substitute->operation != X86_OPERATION_NONE && (kind == BUSTER_X86_IMMEDIATE_NONE || kind == source->kind) &&
                         substitute->width <= source->width;
            }
            choice->forms[candidate] = entry->form;
            choice->conditions[candidate] = (uint16_t)conditions;
            x86_choice_forms_by_candidate[candidate][row] = entry->form;
            x86_choice_conditions_by_candidate[candidate][row] = (uint16_t)conditions;
        }
        x86_choice_row_count += 1;
    }
    return valid;
}

// Builds the effects of every covered form and the form choice's tables. Returns false if a row doesn't fit its forms,
// rows overlap, or there are more covered forms than BUSTER_X86_EFFECTS_CAPACITY (a broken table): the test catches it.
// A covered form's x86_effects_operands byte, from its description, as x86_effects_shape's RARE says.
static uint8_t x86_effects_operand_bits(uint32_t form)
{
    const X86FormDescription* description = x86_form_description(form);
    const uint8_t syntax = description->syntax;
    const bool is4 = syntax == X86_SYNTAX_REG_VVVV_RM_IS4 || syntax == X86_SYNTAX_REG_VVVV_IS4_RM || syntax == X86_SYNTAX_REG_VVVV_RM_IS4_IMM ||
                     syntax == X86_SYNTAX_REG_VVVV_IS4_RM_IMM;
    const uint32_t vsib = (description->rm & BUSTER_X86_OPERAND_VSIB) != 0 ? BUSTER_X86_EFFECT_OPERAND_VSIB : 0;
    const uint32_t vex = description->family == BUSTER_X86_FAMILY_VEX ? BUSTER_X86_EFFECT_OPERAND_VEX : 0;
    const uint32_t pair = (description->reg & BUSTER_X86_OPERAND_PAIR) != 0 ? BUSTER_X86_EFFECT_OPERAND_PAIR : 0;
    return (uint8_t)(vsib | vex | (is4 ? BUSTER_X86_EFFECT_OPERAND_IS4 : 0) | pair);
}

static bool x86_semantics_initialize(void)
{
    memset(x86_effects_index, 0, sizeof(x86_effects_index));
    memset(x86_effects_operands, 0, sizeof(x86_effects_operands));
    memset(x86_effects_shapes, 0, sizeof(x86_effects_shapes));
    x86_effects_records[0] = x86_effects_unknown;
    // The count in a local: the records' stores would make the global's every read a reload (#760: 6 times the time).
    uint32_t count = 1;
    bool valid = true;
    for (uint32_t row = 0; row < BUSTER_ARRAY_LENGTH(x86_effects_rows); row += 1)
    {
        const X86EffectsRow* effects_row = &x86_effects_rows[row];
        valid &= effects_row->first <= effects_row->last;
        for (uint32_t form = effects_row->first; valid && form <= effects_row->last; form += 1)
        {
            valid &= x86_effects_index[form] == 0 && count < BUSTER_X86_EFFECTS_CAPACITY;
            if (valid)
            {
                valid = x86_effects_build(form, effects_row, &x86_effects_records[count]);
                x86_effects_operands[count] = x86_effects_operand_bits(form);
                x86_effects_index[form] = (uint16_t)count;
                count += 1;
            }
        }
    }
    x86_effects_count = count;
    for (uint32_t copy = 0; copy < 3; copy += 1)
    {
        memcpy(x86_effects_by_form + copy * X86_FORM_COUNT, x86_effects_index, sizeof(x86_effects_index));
    }
    memcpy(x86_effects_by_form + BUSTER_X86_FORM_SS, x86_effects_index, BUSTER_X86_FORM_SS_ROWS * sizeof(x86_effects_index[0]));
    valid = valid && x86_choice_build();
    x86_semantics_initialized = valid;
    return valid;
}
