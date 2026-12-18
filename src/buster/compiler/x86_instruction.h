// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The x86-64 instructions the linker's code-generator interface reads (link_add_code_fixups in link.c): an instruction
// as a code generator hands it over (X86Instruction), the forms it names and what each form's fields are
// (X86FormDescription), and which of an instruction's fields a fixup patches (X86FixupField). #5396 deleted the encoder
// these came from; this keeps only the forms that link.c, the generated programs (link_program.c) and their tests
// name, and nothing that encodes them. The generated programs are printed as assembly that clang assembles.
//
// Layout: the registers and addressing modes, X86Instruction, the forms (X86Form) and their flags, X86FixupField, and
// the form table with x86_form_description.
#ifndef BUSTER_X86_INSTRUCTION_INCLUDED
#define BUSTER_X86_INSTRUCTION_INCLUDED

#include <stdint.h>

// A general register's number: RAX = 0 ... R15 = 15.
typedef enum X86Register
{
    X86_REGISTER_RAX,
    X86_REGISTER_RCX,
    X86_REGISTER_RDX,
    X86_REGISTER_RBX,
    X86_REGISTER_RSP,
    X86_REGISTER_RBP,
    X86_REGISTER_RSI,
    X86_REGISTER_RDI,
    X86_REGISTER_R8,
    X86_REGISTER_R9,
    X86_REGISTER_R10,
    X86_REGISTER_R11,
    X86_REGISTER_R12,
    X86_REGISTER_R13,
    X86_REGISTER_R14,
    X86_REGISTER_R15,
} X86Register;

// X86Instruction.mode: how ModRM.rm is addressed. 0 is the register `rm`; a memory operand has
// BUSTER_X86_MODE_MEMORY and the parts it's made of, and the scale of its index (log2, 0 to 3) in the low bits.
#define BUSTER_X86_MODE_SCALE 0x03
#define BUSTER_X86_MODE_MEMORY 0x04
#define BUSTER_X86_MODE_BASE 0x08
#define BUSTER_X86_MODE_INDEX 0x10
#define BUSTER_X86_MODE_RIP 0x20
// Keep a four-byte displacement after a base even when zero or a scaled disp8 would fit ({disp32}).
#define BUSTER_X86_MODE_DISP32 0x80
// The addressing modes:
#define BUSTER_X86_REGISTER_DIRECT 0
// [rm + displacement]
#define BUSTER_X86_MEMORY_BASE (BUSTER_X86_MODE_MEMORY | BUSTER_X86_MODE_BASE)
// [rm + index * 2^scale + displacement]
#define BUSTER_X86_MEMORY_BASE_INDEX(scale) (BUSTER_X86_MODE_MEMORY | BUSTER_X86_MODE_BASE | BUSTER_X86_MODE_INDEX | (scale))
// [index * 2^scale + displacement], with a 32-bit displacement
#define BUSTER_X86_MEMORY_INDEX(scale) (BUSTER_X86_MODE_MEMORY | BUSTER_X86_MODE_INDEX | (scale))
// [displacement]: a 32-bit absolute address
#define BUSTER_X86_MEMORY_ABSOLUTE BUSTER_X86_MODE_MEMORY
// [rip + displacement], from the end of the instruction
#define BUSTER_X86_MEMORY_RIP (BUSTER_X86_MODE_MEMORY | BUSTER_X86_MODE_RIP)

// One instruction: 16 bytes. Operands the form doesn't have are zero.
typedef struct X86Instruction X86Instruction;
struct X86Instruction
{
    // The immediate (an imm8 or imm32; a 64-bit immediate is immediate | displacement << 32).
    int32_t immediate;
    // The memory operand's displacement, or a relative branch's displacement from the end of the instruction.
    int32_t displacement;
    // The register in ModRM.reg.
    uint8_t reg;
    // The register in ModRM.rm (or added to the opcode, for a +r form), or a memory operand's base.
    uint8_t rm;
    // A memory operand's index register.
    uint8_t index;
    // BUSTER_X86_REGISTER_DIRECT or a BUSTER_X86_MEMORY_* addressing mode.
    uint8_t mode;
    // An X86Form, plus BUSTER_X86_FORM_FS for FS's segment override, and BUSTER_X86_FORM_FIXUP for an instruction with a
    // symbolic operand.
    uint16_t form;
    // A VEX or EVEX form's register in VEX.vvvv.
    uint8_t vvvv;
    uint8_t decorations;
};
_Static_assert(sizeof(X86Instruction) == 16, "an instruction is 16 bytes");

// The forms, by Intel's operand roles: R64 a 64-bit register in ModRM.reg (or +r), RM64 a register or memory in
// ModRM.rm, M memory only, IMM8 and IMM32 an immediate, REL8 and REL32 a branch's displacement, Z and ZM512 a ZMM register
// or memory. The order is the table's below.
#define BUSTER_X86_FORMS(X) \
    X(ADD_R64_RM64, "add", R, 0, 0, 8, GQ, EQ, REG_RM, 1) \
    X(ADD_RM64_IMM32, "add", D0, 4, 0, 8, NONE, EQ, RM_IMM, 1) \
    X(ADD_RM64_IMM8, "add", D0, 1, 0, 8, NONE, EQ, RM_IMM, 1) \
    X(ADD_RM64_R64, "add", R, 0, 0, 8, GQ, EQ, RM_REG, 1) \
    X(AND_R64_RM64, "and", R, 0, 0, 8, GQ, EQ, REG_RM, 1) \
    X(AND_RM64_IMM8, "and", D4, 1, 0, 8, NONE, EQ, RM_IMM, 1) \
    X(CALL_REL32, "call", NO, 0, 4, 0, NONE, NONE, RELATIVE, 1) \
    X(CALL_RM64, "call", D2, 0, 0, 8, NONE, EQ, RM, 1) \
    X(CMOVE_R64_RM64, "cmove", R, 0, 0, 8, GQ, EQ, REG_RM, 1) \
    X(CMP_R64_RM64, "cmp", R, 0, 0, 8, GQ, EQ, REG_RM, 1) \
    X(CMP_RM32_IMM8, "cmp", D7, 1, 0, 4, NONE, ED, RM_IMM, 1) \
    X(CMP_RM64_IMM32, "cmp", D7, 4, 0, 8, NONE, EQ, RM_IMM, 1) \
    X(CMP_RM64_IMM8, "cmp", D7, 1, 0, 8, NONE, EQ, RM_IMM, 1) \
    X(CMP_RM8_IMM8, "cmp", D7, 1, 0, 1, NONE, EB, RM_IMM, 1) \
    X(IMUL_R64_RM64_IMM32, "imul", R, 4, 0, 8, GQ, EQ, REG_RM_IMM, 1) \
    X(JAE_REL32, "jae", NO, 0, 4, 0, NONE, NONE, RELATIVE, 1) \
    X(JE_REL32, "je", NO, 0, 4, 0, NONE, NONE, RELATIVE, 1) \
    X(JMP_REL32, "jmp", NO, 0, 4, 0, NONE, NONE, RELATIVE, 1) \
    X(JMP_REL8, "jmp", NO, 0, 1, 0, NONE, NONE, RELATIVE, 1) \
    X(JMP_RM64, "jmp", D4, 0, 0, 8, NONE, EQ, RM, 1) \
    X(JNE_REL32, "jne", NO, 0, 4, 0, NONE, NONE, RELATIVE, 1) \
    X(LEA_R64_M, "lea", R, 0, 0, 8, GQ, M, REG_RM, 1) \
    X(MOVZX_R32_RM8, "movzb", R, 0, 0, 4, GD, EB, REG_RM, 1) \
    X(MOV_R32_IMM32, "mov", O, 4, 0, 4, NONE, GD, RM_IMM, 1) \
    X(MOV_R32_RM32, "mov", R, 0, 0, 4, GD, ED, REG_RM, 1) \
    X(MOV_R64_IMM64, "movabs", O, 8, 0, 8, NONE, GQ, RM_IMM, 1) \
    X(MOV_R64_RM64, "mov", R, 0, 0, 8, GQ, EQ, REG_RM, 1) \
    X(MOV_R8_RM8, "mov", R, 0, 0, 1, GB, EB, REG_RM, 1) \
    X(MOV_RM32_IMM32, "mov", D0, 4, 0, 4, NONE, ED, RM_IMM, 1) \
    X(MOV_RM64_IMM32, "mov", D0, 4, 0, 8, NONE, EQ, RM_IMM, 1) \
    X(MOV_RM64_R64, "mov", R, 0, 0, 8, GQ, EQ, RM_REG, 1) \
    X(MOV_RM8_IMM8, "mov", D0, 1, 0, 1, NONE, EB, RM_IMM, 1) \
    X(MOV_RM8_R8, "mov", R, 0, 0, 1, GB, EB, RM_REG, 1) \
    X(NEG_RM64, "neg", D3, 0, 0, 8, NONE, EQ, RM, 1) \
    X(NOP, "nop", NO, 0, 0, 0, NONE, NONE, NONE, 1) \
    X(POP_R64, "pop", O, 0, 0, 8, NONE, GQ, RM, 1) \
    X(PUSH_R64, "push", O, 0, 0, 8, NONE, GQ, RM, 1) \
    X(PUSH_RM64, "push", D6, 0, 0, 8, NONE, EQ, RM, 1) \
    X(RET, "ret", NO, 0, 0, 0, NONE, NONE, NONE, 1) \
    X(ROL_RM64_IMM8, "rol", D0, 1, 0, 8, NONE, EQ, RM_IMM, 1) \
    X(SHL_RM64_IMM8, "shl", D4, 1, 0, 8, NONE, EQ, RM_IMM, 1) \
    X(SHR_RM64_IMM8, "shr", D5, 1, 0, 8, NONE, EQ, RM_IMM, 1) \
    X(SUB_R64_RM64, "sub", R, 0, 0, 8, GQ, EQ, REG_RM, 1) \
    X(SUB_RM32_IMM8, "sub", D5, 1, 0, 4, NONE, ED, RM_IMM, 1) \
    X(SUB_RM64_IMM8, "sub", D5, 1, 0, 8, NONE, EQ, RM_IMM, 1) \
    X(SYSCALL, "syscall", NO, 0, 0, 0, NONE, NONE, NONE, 1) \
    X(TEST_RM32_R32, "test", R, 0, 0, 4, GD, ED, RM_REG, 1) \
    X(TEST_RM64_R64, "test", R, 0, 0, 8, GQ, EQ, RM_REG, 1) \
    X(UD2, "ud2", NO, 0, 0, 0, NONE, NONE, NONE, 1) \
    X(VPADDD_Z_Z_ZM512, "vpaddd", R, 0, 0, 64, Z, ZM, VECTOR, 64) \
    X(XOR_R32_RM32, "xor", R, 0, 0, 4, GD, ED, REG_RM, 1) \
    X(XOR_R64_RM64, "xor", R, 0, 0, 8, GQ, EQ, REG_RM, 1) \
    X(XOR_RM64_IMM32, "xor", D6, 4, 0, 8, NONE, EQ, RM_IMM, 1)

#define BUSTER_X86_FORM_ENUM(name, ...) X86_FORM_##name,
typedef enum X86Form
{
    BUSTER_X86_FORMS(BUSTER_X86_FORM_ENUM) X86_FORM_COUNT,
} X86Form;
#undef BUSTER_X86_FORM_ENUM

// FS's segment override on a form's memory operand (local-exec and initial-exec TLS): the form plus this.
#define BUSTER_X86_FORM_FS X86_FORM_COUNT
// A marked instruction: one with a symbolic operand, a field that the code generator can't fill in before layout.
#define BUSTER_X86_FORM_FIXUP 0x8000
// The bits of X86Instruction.form below the flag: the form and its segment override.
#define BUSTER_X86_FORM_NUMBER (BUSTER_X86_FORM_FIXUP - 1)

// The fields of a marked instruction that a fixup patches: the displacement (a memory operand's, or a relative
// branch's) and the immediate (an imm32, or a 64-bit immediate).
typedef enum X86FixupField
{
    X86_FIXUP_DISPLACEMENT,
    X86_FIXUP_IMMEDIATE,
} X86FixupField;

// The form table's operand roles: a register class, and for ModRM.rm whether it can be a register, memory or both.
#define BUSTER_X86_OPERAND_CLASS 0x0f
#define BUSTER_X86_OPERAND_REGISTER 0x10
#define BUSTER_X86_OPERAND_MEMORY 0x20
#define BUSTER_X86_CLASS_GPR8 1
#define BUSTER_X86_CLASS_GPR32 3
#define BUSTER_X86_CLASS_GPR64 4
#define BUSTER_X86_CLASS_ZMM 7
#define BUSTER_X86_OPERAND_NONE 0
#define BUSTER_X86_OPERAND_GB (BUSTER_X86_CLASS_GPR8 | BUSTER_X86_OPERAND_REGISTER)
#define BUSTER_X86_OPERAND_GD (BUSTER_X86_CLASS_GPR32 | BUSTER_X86_OPERAND_REGISTER)
#define BUSTER_X86_OPERAND_GQ (BUSTER_X86_CLASS_GPR64 | BUSTER_X86_OPERAND_REGISTER)
#define BUSTER_X86_OPERAND_Z (BUSTER_X86_CLASS_ZMM | BUSTER_X86_OPERAND_REGISTER)
#define BUSTER_X86_OPERAND_EB (BUSTER_X86_OPERAND_GB | BUSTER_X86_OPERAND_MEMORY)
#define BUSTER_X86_OPERAND_ED (BUSTER_X86_OPERAND_GD | BUSTER_X86_OPERAND_MEMORY)
#define BUSTER_X86_OPERAND_EQ (BUSTER_X86_OPERAND_GQ | BUSTER_X86_OPERAND_MEMORY)
#define BUSTER_X86_OPERAND_ZM (BUSTER_X86_OPERAND_Z | BUSTER_X86_OPERAND_MEMORY)
#define BUSTER_X86_OPERAND_M BUSTER_X86_OPERAND_MEMORY

// How a form is encoded: without ModRM (NO), with ModRM.reg a register (R), with the register added to the opcode (O),
// or with ModRM.reg an opcode extension (D0 to D7).
#define BUSTER_X86_ENCODING_NO 0x00
#define BUSTER_X86_ENCODING_R 0x01
#define BUSTER_X86_ENCODING_O 0x02
#define BUSTER_X86_ENCODING_DIGIT 0x08
#define BUSTER_X86_ENCODING_D0 (BUSTER_X86_ENCODING_DIGIT | 0)
#define BUSTER_X86_ENCODING_D2 (BUSTER_X86_ENCODING_DIGIT | 2)
#define BUSTER_X86_ENCODING_D3 (BUSTER_X86_ENCODING_DIGIT | 3)
#define BUSTER_X86_ENCODING_D4 (BUSTER_X86_ENCODING_DIGIT | 4)
#define BUSTER_X86_ENCODING_D5 (BUSTER_X86_ENCODING_DIGIT | 5)
#define BUSTER_X86_ENCODING_D6 (BUSTER_X86_ENCODING_DIGIT | 6)
#define BUSTER_X86_ENCODING_D7 (BUSTER_X86_ENCODING_DIGIT | 7)

// The order of a form's operands, as Intel writes them (the destination first): none, the rm operand alone, rm then
// reg, reg then rm, rm then the immediate, reg, rm and the immediate, a branch's target, and reg, vvvv and rm.
typedef enum X86Syntax
{
    X86_SYNTAX_NONE,
    X86_SYNTAX_RM,
    X86_SYNTAX_RM_REG,
    X86_SYNTAX_REG_RM,
    X86_SYNTAX_RM_IMM,
    X86_SYNTAX_REG_RM_IMM,
    X86_SYNTAX_RELATIVE,
    X86_SYNTAX_VECTOR,
} X86Syntax;

typedef struct X86FormDescription X86FormDescription;
struct X86FormDescription
{
    // GNU as's mnemonic, without its operand size suffix.
    const char* mnemonic;
    uint8_t encoding;
    uint8_t immediate_bytes;
    uint8_t relative_bytes;
    // The rm operand's size in bytes, which GNU as's suffix names (0 for none).
    uint8_t operand_bytes;
    uint8_t reg;
    uint8_t rm;
    uint8_t syntax;
    // EVEX's N: a disp8's scale.
    uint8_t disp8_scale;
};

#define BUSTER_X86_FORM_DESCRIPTION(name, mnemonic, encoding, immediate, relative, operand_bytes, reg, rm, syntax, scale) \
    {                                                                                                                       \
        mnemonic,                                                                                                           \
        BUSTER_X86_ENCODING_##encoding,                                                                                     \
        immediate,                                                                                                          \
        relative,                                                                                                           \
        operand_bytes,                                                                                                      \
        BUSTER_X86_OPERAND_##reg,                                                                                           \
        BUSTER_X86_OPERAND_##rm,                                                                                            \
        X86_SYNTAX_##syntax,                                                                                                \
        scale,                                                                                                              \
    },
static const X86FormDescription x86_form_descriptions[X86_FORM_COUNT] = { BUSTER_X86_FORMS(BUSTER_X86_FORM_DESCRIPTION) };
#undef BUSTER_X86_FORM_DESCRIPTION

// The form table's row of a form, with or without FS's override (and with or without the fixup flag).
static inline __attribute__((unused)) const X86FormDescription* x86_form_description(uint32_t form)
{
    uint32_t row = form & BUSTER_X86_FORM_NUMBER;
    row -= row >= BUSTER_X86_FORM_FS ? BUSTER_X86_FORM_FS : 0;
    return &x86_form_descriptions[row];
}

#endif
