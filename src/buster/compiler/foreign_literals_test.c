// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Black-box checks of --merge-strings (foreign_literals.c). Each fixture is a program that compares, with a copy that
// nothing merges, the string that each of its references is to, so that a reference moved to a wrong one fails its run;
// it is linked without the option, then with it on each count of lanes, which must write the same bytes. How often a text
// is in .rodata says whether the strings were merged, and whether a section that can't be kept its own. Include after
// foreign_driver_dedup_test.c.

// The fixtures' macros. `is` compares the string at %rdi; the entry's object has what it calls.
static const char foreign_literals_test_macros[] =
    ".macro begin name\n.text\n.globl \\name\n.type \\name,@function\n\\name:\n.endm\n.macro is text\n.pushsection .data.wanted,\"aw\",@progbits\n"
    ".Lwanted\\@:\n.asciz \"\\text\"\n.popsection\nlea .Lwanted\\@(%rip),%rsi\ncall same\njne failed\n.endm\n.macro strings\n"
    ".section .rodata.str1.1,\"aMS\",@progbits,1\n.endm\n.macro finish\nmov $42,%edi\nmov $60,%eax\nsyscall\n.globl failed\nfailed:\nmov $101,%edi\n"
    "mov $60,%eax\nsyscall\n.globl same\nsame:\nmov (%rdi),%al\ncmp (%rsi),%al\njne 1f\ninc %rdi\ninc %rsi\ntest %al,%al\njne same\n1:\nret\n.endm\n"
    ".section .note.GNU-stack,\"\",@progbits\n";

static const char foreign_literals_test_references_a[] =
    "strings\nown_a:\n.asciz \"alpha\"\n.globl named_a\n.type named_a,@object\nnamed_a:\n.ascii \"sh\"\ninside_a:\n.asciz \"ared\"\n.size named_a,7\n"
    ".asciz \"omega\"\n.data\n.balign 8\npointers_a:\n.quad .rodata.str1.1+6\n.quad .rodata.str1.1+7\n.quad named_a\n.quad named_a+1\nnarrow_a:\n"
    ".long .rodata.str1.1+13-.\nwide_a:\n.quad .rodata.str1.1+6-.\nbegin check_a\nlea own_a(%rip),%rdi\nis \"alpha\"\nlea own_a+1(%rip),%rdi\nis \"lpha\"\n"
    "lea named_a(%rip),%rdi\nis \"shared\"\nlea inside_a(%rip),%rdi\nis \"ared\"\nmov named_a@GOTPCREL(%rip),%rdi\nis \"shared\"\n"
    "push .rodata.str1.1@GOTPCREL(%rip)\npop %rdi\nis \"alpha\"\nmov pointers_a(%rip),%rdi\nis \"shared\"\nmov pointers_a+8(%rip),%rdi\nis \"hared\"\n"
    "mov pointers_a+16(%rip),%rdi\nis \"shared\"\nmov pointers_a+24(%rip),%rdi\nis \"hared\"\nlea narrow_a(%rip),%rdi\nmovslq (%rdi),%rax\nadd %rax,%rdi\n"
    "is \"omega\"\nlea wide_a(%rip),%rdi\nadd (%rdi),%rdi\nis \"shared\"\nret\n";

static const char foreign_literals_test_references_b[] =
    "strings\nown_b:\n.asciz \"omega\"\n.globl named_b\n.type named_b,@object\nnamed_b:\n.ascii \"al\"\ninside_b:\n.asciz \"pha\"\n.size named_b,6\n"
    ".asciz \"shared\"\n.data\n.balign 8\npointers_b:\n.quad .rodata.str1.1+6\n.quad .rodata.str1.1+7\n.quad named_b\n.quad named_b+1\nnarrow_b:\n"
    ".long .rodata.str1.1+12-.\nwide_b:\n.quad .rodata.str1.1+6-.\nbegin check_b\nlea own_b(%rip),%rdi\nis \"omega\"\nlea own_b+1(%rip),%rdi\nis \"mega\"\n"
    "lea named_b(%rip),%rdi\nis \"alpha\"\nlea inside_b(%rip),%rdi\nis \"pha\"\nmov named_b@GOTPCREL(%rip),%rdi\nis \"alpha\"\n"
    "push .rodata.str1.1@GOTPCREL(%rip)\npop %rdi\nis \"omega\"\nmov pointers_b(%rip),%rdi\nis \"alpha\"\nmov pointers_b+8(%rip),%rdi\nis \"lpha\"\n"
    "mov pointers_b+16(%rip),%rdi\nis \"alpha\"\nmov pointers_b+24(%rip),%rdi\nis \"lpha\"\nlea narrow_b(%rip),%rdi\nmovslq (%rdi),%rax\nadd %rax,%rdi\n"
    "is \"shared\"\nlea wide_b(%rip),%rdi\nadd (%rdi),%rdi\nis \"alpha\"\nret\n";

static const char foreign_literals_test_references_c[] =
    "strings\nown_c:\n.asciz \"gamma9\"\n.globl named_c\n.type named_c,@object\nnamed_c:\n.ascii \"om\"\ninside_c:\n.asciz \"ega\"\n.size named_c,6\n"
    ".asciz \"alpha\"\n.data\n.balign 8\npointers_c:\n.quad .rodata.str1.1+7\n.quad .rodata.str1.1+8\n.quad named_c\n.quad named_c+1\nnarrow_c:\n"
    ".long .rodata.str1.1+13-.\nwide_c:\n.quad .rodata.str1.1+7-.\nbegin check_c\nlea own_c(%rip),%rdi\nis \"gamma9\"\nlea own_c+1(%rip),%rdi\n"
    "is \"amma9\"\nlea named_c(%rip),%rdi\nis \"omega\"\nlea inside_c(%rip),%rdi\nis \"ega\"\nmov named_c@GOTPCREL(%rip),%rdi\nis \"omega\"\n"
    "push .rodata.str1.1@GOTPCREL(%rip)\npop %rdi\nis \"gamma9\"\nmov pointers_c(%rip),%rdi\nis \"omega\"\nmov pointers_c+8(%rip),%rdi\nis \"mega\"\n"
    "mov pointers_c+16(%rip),%rdi\nis \"omega\"\nmov pointers_c+24(%rip),%rdi\nis \"mega\"\nlea narrow_c(%rip),%rdi\nmovslq (%rdi),%rax\nadd %rax,%rdi\n"
    "is \"alpha\"\nlea wide_c(%rip),%rdi\nadd (%rdi),%rdi\nis \"omega\"\nret\n";

static const char foreign_literals_test_entry[] =
    "begin _start\ncall check_a\ncall check_b\ncall check_c\nfinish\n";

typedef struct ForeignLiteralsTestText ForeignLiteralsTestText;
struct ForeignLiteralsTestText
{
    const char* text;
    // How many strings of .rodata it is, with the option.
    uint32_t count;
};

typedef struct ForeignLiteralsTestCase ForeignLiteralsTestCase;
struct ForeignLiteralsTestCase
{
    const char* name;
    const char* sources[5];
    const char* options[4];
    ForeignLiteralsTestText texts[4];
    // The output's type: 0 for ET_EXEC.
    uint16_t type;
    // Its .debug_info is addresses of the first text's string (foreign_literals_test_addresses).
    bool debug;
    // It is linked by foreign_literals_test_script.
    bool script;
};

static const ForeignLiteralsTestCase foreign_literals_test_cases[] = {
    {
        // Every reference a position-independent object makes, by the strings' own symbols and through their section's, in three
        // orders of the same strings.
        .name = "references",
        .sources = {
            foreign_literals_test_entry,
            foreign_literals_test_references_c,
            foreign_literals_test_references_b,
            foreign_literals_test_references_a,
        },
        .options = { "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" },
        .texts = {
            {
                .text = "alpha",
                .count = 1,
            },
            {
                .text = "shared",
                .count = 1,
            },
            {
                .text = "omega",
                .count = 1,
            },
            {
                .text = "gamma9",
                .count = 1,
            },
        },
        .type = ET_DYN,
    },
    {
        // The same after section GC, in a position-dependent output.
        .name = "collected",
        .sources = {
            foreign_literals_test_entry,
            foreign_literals_test_references_c,
            foreign_literals_test_references_b,
            foreign_literals_test_references_a,
        },
        .options = { "--gc-sections" },
        .texts = {
            {
                .text = "alpha",
                .count = 1,
            },
            {
                .text = "shared",
                .count = 1,
            },
            {
                .text = "omega",
                .count = 1,
            },
            {
                .text = "gamma9",
                .count = 1,
            },
        },
    },
    {
        // Absolute addresses in code, of 32 and 64 bits.
        .name = "absolute",
        .sources = {
            "strings\n.asciz \"second\"\n.asciz \"first\"\nbegin _start\ncall check_a\nmov $.rodata.str1.1+7,%rdi\nis \"first\"\nmov $.rodata.str1.1,%edi\n"
            "is \"second\"\nfinish\n",
            "strings\n.asciz \"first\"\nown_a:\n.asciz \"second\"\nbegin check_a\nmov $own_a,%edi\nis \"second\"\nmov $.rodata.str1.1+6,%edi\nis \"second\"\n"
            "mov $.rodata.str1.1+8,%edi\nis \"cond\"\nmovabs $.rodata.str1.1+6,%rdi\nis \"second\"\nmov $.rodata.str1.1,%rdi\nis \"first\"\nret\n",
        },
        .texts = {
            {
                .text = "first",
                .count = 1,
            },
            {
                .text = "second",
                .count = 1,
            },
        },
    },
    {
        // An instruction's PC-relative reference through the section's symbol, whose addend is 4 less than its string's place:
        // the place before the section, the one inside a string, and the last. The section's bytes are kept beside the merged.
        .name = "biased",
        .sources = {
            "strings\nown_b:\n.asciz \"biased\"\n.asciz \"z\"\n.asciz \"abcdef\"\n.data\npointer_b:\n.quad .rodata.str1.1+9\nbegin _start\ncall check_a\n"
            "lea own_b(%rip),%rdi\nis \"biased\"\nmov pointer_b(%rip),%rdi\nis \"abcdef\"\nfinish\n",
            "strings\n.asciz \"abcdef\"\n.asciz \"biased\"\n.asciz \"z\"\nbegin check_a\nlea .rodata.str1.1(%rip),%rdi\nis \"abcdef\"\n"
            "lea .rodata.str1.1+7(%rip),%rdi\nis \"biased\"\nlea .rodata.str1.1+14(%rip),%rdi\nis \"z\"\nmov .rodata.str1.1@GOTPCREL(%rip),%rdi\nis \"abcdef\"\n"
            "ret\n",
        },
        .options = { "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" },
        .texts = {
            {
                .text = "abcdef",
                .count = 2,
            },
            {
                .text = "biased",
                .count = 2,
            },
        },
        .type = ET_DYN,
    },
    {
        // A symbol of two strings, and one at the section's end, which keep the section's bytes; a symbol of the bytes of one.
        .name = "spans",
        .sources = {
            "strings\n.asciz \"two\"\n.asciz \"one\"\n.asciz \"three\"\n.data\npointers_b:\n.quad .rodata.str1.1,.rodata.str1.1+4,.rodata.str1.1+8\nbegin _start\n"
            "call check_a\nmov pointers_b(%rip),%rdi\nis \"two\"\nmov pointers_b+8(%rip),%rdi\nis \"one\"\nmov pointers_b+16(%rip),%rdi\nis \"three\"\nfinish\n",
            "strings\n.asciz \"before\"\n.globl pair\n.type pair,@object\npair:\n.asciz \"one\"\n.asciz \"two\"\n.size pair,8\n.globl single\n"
            ".type single,@object\nsingle:\n.asciz \"three\"\n.size single,6\nend_a:\nbegin check_a\nlea pair(%rip),%rdi\nis \"one\"\nlea pair+4(%rip),%rdi\n"
            "is \"two\"\nlea single(%rip),%rdi\nis \"three\"\nlea end_a(%rip),%rdi\nsub $6,%rdi\nis \"three\"\nlea end_a(%rip),%rdi\nsub $10,%rdi\nis \"two\"\n"
            "ret\n",
        },
        .options = { "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" },
        .texts = {
            {
                .text = "three",
                .count = 2,
            },
            {
                .text = "one",
                .count = 2,
            },
            {
                .text = "before",
                .count = 2,
            },
        },
        .type = ET_DYN,
    },
    {
        // A section with a relocation, one whose last byte isn't a NUL, and one of a __start_ group: as they are.
        .name = "kept",
        .sources = {
            ".data\n.globl target_b\ntarget_b:\n.asciz \"target\"\nstrings\nown_b:\n.asciz \"kept\"\n.section group,\"aMS\",@progbits,1\n.asciz \"kept\"\n"
            "begin _start\ncall check_a\nlea own_b(%rip),%rdi\nis \"kept\"\nlea __start_group(%rip),%rdi\nis \"kept\"\nlea __start_group+5(%rip),%rdi\n"
            "is \"kept\"\nlea __stop_group(%rip),%rax\nlea __start_group(%rip),%rdi\nsub %rdi,%rax\ncmp $10,%rax\njne failed\nfinish\n",
            "strings\n.asciz \"kept\"\n.section .rodata.str1.1.related,\"aMS\",@progbits,1\nrelated:\n.asciz \"kept\"\n.long target_b-.\n.byte 0\n"
            ".section .rodata.str1.1.open,\"aMS\",@progbits,1\nopen:\n.asciz \"kept\"\n.ascii \"tail\"\n.section group,\"aMS\",@progbits,1\n.asciz \"kept\"\n"
            "begin check_a\nlea related(%rip),%rdi\nis \"kept\"\nlea related+5(%rip),%rdi\nmovslq (%rdi),%rax\nadd %rax,%rdi\nis \"target\"\nlea open(%rip),%rdi\n"
            "is \"kept\"\ncmpl $0x6c696174,open+5(%rip)\njne failed\nret\n",
        },
        .options = { "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" },
        .texts = {
            {
                .text = "kept",
                .count = 5,
            },
        },
        .type = ET_DYN,
    },
    {
        // More strings in a map's bucket than one compare reads, empty ones among them, and a string over several buckets.
        .name = "crowded",
        .sources = {
            "strings\n.asciz \"z\"\n.asciz \"w\"\n.asciz \"\"\n.data\npointers_b:\n.quad .rodata.str1.1,.rodata.str1.1+2,.rodata.str1.1+4\nbegin _start\n"
            "call check_a\nmov pointers_b(%rip),%rdi\nis \"z\"\nmov pointers_b+8(%rip),%rdi\nis \"w\"\nmov pointers_b+16(%rip),%rdi\nis \"\"\nfinish\n",
            "strings\n.irpc letter,abcdefghijklmnopqrstuvwxyz\n.asciz \"\\letter\"\n.endr\n.asciz \"\"\n.asciz \"\"\nlong_a:\n.rept 40\n.ascii \"0123456789\"\n"
            ".endr\n.asciz \"!\"\n.data\npointers_a:\n.quad .rodata.str1.1+44,.rodata.str1.1+50,.rodata.str1.1+53,.rodata.str1.1+54+395\nown_a:\n.quad long_a+390\n"
            "begin check_a\nmov pointers_a(%rip),%rdi\nis \"w\"\nmov pointers_a+8(%rip),%rdi\nis \"z\"\nmov pointers_a+16(%rip),%rdi\nis \"\"\n"
            "mov pointers_a+24(%rip),%rdi\nis \"56789!\"\nmov own_a(%rip),%rdi\nis \"0123456789!\"\nret\n",
        },
        .options = { "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" },
        .texts = {
            {
                .text = "z",
                .count = 1,
            },
            {
                .text = "w",
                .count = 1,
            },
            {
                .text = "a",
                .count = 1,
            },
        },
        .type = ET_DYN,
    },
    {
        // Strings of two alignments: a pool for each, and in the aligned one each string at its alignment.
        .name = "aligned",
        .sources = {
            ".section .rodata.str1.16,\"aMS\",@progbits,1\n.balign 16\n.asciz \"aligned\"\n.balign 16\n.asciz \"odd\"\n.data\npointers_b:\n"
            ".quad .rodata.str1.16,.rodata.str1.16+16\nbegin _start\ncall check_a\nmov pointers_b(%rip),%rdi\ntest $15,%edi\njne failed\nis \"aligned\"\n"
            "mov pointers_b+8(%rip),%rdi\ntest $15,%edi\njne failed\nis \"odd\"\nfinish\n",
            ".section .rodata.str1.16,\"aMS\",@progbits,1\n.balign 16\n.asciz \"odd\"\n.balign 16\nown_a:\n.asciz \"aligned\"\n.balign 16\nlast_a:\n"
            ".asciz \"last\"\nstrings\n.asciz \"x\"\nplain_a:\n.asciz \"aligned\"\nbegin check_a\nlea own_a(%rip),%rdi\ntest $15,%edi\njne failed\nis \"aligned\"\n"
            "lea last_a(%rip),%rdi\ntest $15,%edi\njne failed\nis \"last\"\nlea plain_a(%rip),%rdi\nis \"aligned\"\nret\n",
        },
        .options = { "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" },
        .texts = {
            {
                .text = "aligned",
                .count = 2,
            },
            {
                .text = "odd",
                .count = 1,
            },
            {
                .text = "last",
                .count = 1,
            },
        },
        .type = ET_DYN,
    },
    {
        // Debug information's references to literals, through the section's symbol and by one of their own (#5875).
        .name = "debug",
        .sources = {
            "strings\n.asciz \"debugged\"\n.asciz \"other\"\n.section .debug_info,\"\",@progbits\n.quad .rodata.str1.1,.rodata.str1.1,.rodata.str1.1+2\n.rept 40\n"
            ".quad .rodata.str1.1\n.endr\nbegin _start\ncall check_a\nfinish\n",
            "strings\n.asciz \"other\"\nown_a:\n.asciz \"debugged\"\n.section .debug_info,\"\",@progbits\n.quad .rodata.str1.1+6,own_a,.rodata.str1.1+8\n.rept 40\n"
            ".quad .rodata.str1.1+6\n.endr\nbegin check_a\nlea own_a(%rip),%rdi\nis \"debugged\"\nret\n",
        },
        .options = { "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" },
        .texts = {
            {
                .text = "debugged",
                .count = 1,
            },
            {
                .text = "other",
                .count = 1,
            },
        },
        .type = ET_DYN,
        .debug = true,
    },
    {
        // The same in a position-dependent output, by 4-byte references, enough in a row for the writer's kernel of runs.
        .name = "debug_narrow",
        .sources = {
            "strings\n.asciz \"debugged\"\n.asciz \"other\"\n.section .debug_info,\"\",@progbits\n.long .rodata.str1.1,.rodata.str1.1,.rodata.str1.1+2\n"
            "begin _start\ncall check_a\nfinish\n",
            "strings\n.asciz \"other\"\nown_a:\n.asciz \"debugged\"\n.section .debug_info,\"\",@progbits\n.long .rodata.str1.1+6,own_a,.rodata.str1.1+8\n.rept 80\n"
            ".long .rodata.str1.1+6\n.endr\nbegin check_a\nlea own_a(%rip),%rdi\nis \"debugged\"\nret\n",
        },
        .texts = {
            {
                .text = "debugged",
                .count = 1,
            },
            {
                .text = "other",
                .count = 1,
            },
        },
        .debug = true,
    },
    {
        // A SECTIONS script's layout merges by itself, with the option or without (#6001).
        .name = "scripted",
        .sources = {
            "strings\n.asciz \"alpha one\"\n.asciz \"beta two\"\n.asciz \"gamma three\"\n.section .rodata,\"a\",@progbits\npointers_a:\n"
            ".quad .rodata.str1.1,.rodata.str1.1+10,.rodata.str1.1+19\nbegin check_a\nmov pointers_a(%rip),%rdi\nis \"alpha one\"\nmov pointers_a+8(%rip),%rdi\n"
            "is \"beta two\"\nmov pointers_a+16(%rip),%rdi\nis \"gamma three\"\nret\n",
            "strings\n.asciz \"delta four\"\n.asciz \"beta two\"\n.asciz \"epsilon five\"\n.section .rodata,\"a\",@progbits\npointers_b:\n"
            ".quad .rodata.str1.1,.rodata.str1.1+11,.rodata.str1.1+20\nbegin _start\ncall check_a\nmov pointers_b(%rip),%rdi\nis \"delta four\"\n"
            "mov pointers_b+8(%rip),%rdi\nis \"beta two\"\nmov pointers_b+16(%rip),%rdi\nis \"epsilon five\"\nfinish\n",
        },
        .texts = {
            {
                .text = "beta two",
                .count = 1,
            },
            {
                .text = "alpha one",
                .count = 1,
            },
            {
                .text = "epsilon five",
                .count = 1,
            },
        },
        .script = true,
    },
    {
        // A script's layout keeps a section's strings apart where a reference is to a place before it, whatever the later ones are.
        .name = "scripted_biased",
        .sources = {
            "strings\n.asciz \"first\"\n.asciz \"second\"\n.section .rodata,\"a\",@progbits\npointers_a:\n.quad .rodata.str1.1+6\nbegin check_a\n"
            "lea .rodata.str1.1(%rip),%rdi\nis \"first\"\nmov pointers_a(%rip),%rdi\nis \"second\"\nret\n",
            "strings\n.asciz \"second\"\n.asciz \"first\"\n.section .rodata,\"a\",@progbits\npointers_b:\n.quad .rodata.str1.1,.rodata.str1.1+7\nbegin _start\n"
            "call check_a\nmov pointers_b(%rip),%rdi\nis \"second\"\nmov pointers_b+8(%rip),%rdi\nis \"first\"\nfinish\n",
        },
        .texts = {
            {
                .text = "first",
                .count = 2,
            },
            {
                .text = "second",
                .count = 2,
            },
        },
        .script = true,
    },
    {
        // Enough strings that the lanes share a pool, whose table then grows.
        .name = "many",
        .sources = {
            ".section .rodata.str1.1,\"aMS\",@progbits,1\n.altmacro\n.macro literal number\n.balign 1\n.Lliteral_\\number:\n.asciz \"literal \\number of many\"\n"
            ".pushsection .data.table,\"aw\",@progbits\n.quad .Lliteral_\\number\n.popsection\n.pushsection .data.copies,\"aw\",@progbits\n"
            ".asciz \"literal \\number of many\"\n.popsection\n.endm\n.section .data.table,\"aw\",@progbits\n.balign 8\ntable_a:\n"
            ".section .data.copies,\"aw\",@progbits\ncopies_a:\n.section .rodata.str1.1,\"aMS\",@progbits,1\n.set number,0\n.rept 9000\nliteral %number\n"
            ".set number,number+1\n.endr\n.noaltmacro\nbegin check_a\npush %rbx\npush %rbp\npush %r12\nlea table_a(%rip),%rbx\nlea copies_a(%rip),%r12\n"
            "mov $9000,%ebp\n2:\nmov (%rbx),%rdi\ntest $0,%edi\njne failed\nmov %r12,%rsi\ncall same\njne failed\nmov %rsi,%r12\nadd $8,%rbx\ndec %ebp\njne 2b\n"
            "pop %r12\npop %rbp\npop %rbx\nret\n",
            ".section .rodata.str1.1,\"aMS\",@progbits,1\n.altmacro\n.macro literal number\n.balign 1\n.Lliteral_\\number:\n.asciz \"literal \\number of many\"\n"
            ".pushsection .data.table,\"aw\",@progbits\n.quad .Lliteral_\\number\n.popsection\n.pushsection .data.copies,\"aw\",@progbits\n"
            ".asciz \"literal \\number of many\"\n.popsection\n.endm\n.section .data.table,\"aw\",@progbits\n.balign 8\ntable_b:\n"
            ".section .data.copies,\"aw\",@progbits\ncopies_b:\n.section .rodata.str1.1,\"aMS\",@progbits,1\n.set number,1000\n.rept 9000\nliteral %number\n"
            ".set number,number+1\n.endr\n.noaltmacro\nbegin check_b\npush %rbx\npush %rbp\npush %r12\nlea table_b(%rip),%rbx\nlea copies_b(%rip),%r12\n"
            "mov $9000,%ebp\n2:\nmov (%rbx),%rdi\ntest $0,%edi\njne failed\nmov %r12,%rsi\ncall same\njne failed\nmov %rsi,%r12\nadd $8,%rbx\ndec %ebp\njne 2b\n"
            "pop %r12\npop %rbp\npop %rbx\nret\n",
            ".section .rodata.str1.1,\"aMS\",@progbits,1\n.altmacro\n.macro literal number\n.balign 1\n.Lliteral_\\number:\n.asciz \"literal \\number of many\"\n"
            ".pushsection .data.table,\"aw\",@progbits\n.quad .Lliteral_\\number\n.popsection\n.pushsection .data.copies,\"aw\",@progbits\n"
            ".asciz \"literal \\number of many\"\n.popsection\n.endm\n.section .data.table,\"aw\",@progbits\n.balign 8\ntable_c:\n"
            ".section .data.copies,\"aw\",@progbits\ncopies_c:\n.section .rodata.str1.1,\"aMS\",@progbits,1\n.set number,0\n.rept 5000\nliteral %number\n"
            ".set number,number+1\n.endr\n.noaltmacro\nbegin check_c\npush %rbx\npush %rbp\npush %r12\nlea table_c(%rip),%rbx\nlea copies_c(%rip),%r12\n"
            "mov $5000,%ebp\n2:\nmov (%rbx),%rdi\ntest $0,%edi\njne failed\nmov %r12,%rsi\ncall same\njne failed\nmov %rsi,%r12\nadd $8,%rbx\ndec %ebp\njne 2b\n"
            "pop %r12\npop %rbp\npop %rbx\nret\n",
            foreign_literals_test_entry,
        },
        .options = { "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" },
        .texts = {
            {
                .text = "literal 4321 of many",
                .count = 1,
            },
            {
                .text = "literal 9999 of many",
                .count = 1,
            },
        },
        .type = ET_DYN,
    },
    {
        // The same, each string at 16 bytes.
        .name = "many_aligned",
        .sources = {
            ".section .rodata.str1.16,\"aMS\",@progbits,1\n.altmacro\n.macro literal number\n.balign 16\n.Lliteral_\\number:\n.asciz \"literal \\number of many\"\n"
            ".pushsection .data.table,\"aw\",@progbits\n.quad .Lliteral_\\number\n.popsection\n.pushsection .data.copies,\"aw\",@progbits\n"
            ".asciz \"literal \\number of many\"\n.popsection\n.endm\n.section .data.table,\"aw\",@progbits\n.balign 8\ntable_a:\n"
            ".section .data.copies,\"aw\",@progbits\ncopies_a:\n.section .rodata.str1.16,\"aMS\",@progbits,1\n.set number,0\n.rept 9000\nliteral %number\n"
            ".set number,number+1\n.endr\n.noaltmacro\nbegin check_a\npush %rbx\npush %rbp\npush %r12\nlea table_a(%rip),%rbx\nlea copies_a(%rip),%r12\n"
            "mov $9000,%ebp\n2:\nmov (%rbx),%rdi\ntest $15,%edi\njne failed\nmov %r12,%rsi\ncall same\njne failed\nmov %rsi,%r12\nadd $8,%rbx\ndec %ebp\njne 2b\n"
            "pop %r12\npop %rbp\npop %rbx\nret\n",
            ".section .rodata.str1.16,\"aMS\",@progbits,1\n.altmacro\n.macro literal number\n.balign 16\n.Lliteral_\\number:\n.asciz \"literal \\number of many\"\n"
            ".pushsection .data.table,\"aw\",@progbits\n.quad .Lliteral_\\number\n.popsection\n.pushsection .data.copies,\"aw\",@progbits\n"
            ".asciz \"literal \\number of many\"\n.popsection\n.endm\n.section .data.table,\"aw\",@progbits\n.balign 8\ntable_b:\n"
            ".section .data.copies,\"aw\",@progbits\ncopies_b:\n.section .rodata.str1.16,\"aMS\",@progbits,1\n.set number,1000\n.rept 9000\nliteral %number\n"
            ".set number,number+1\n.endr\n.noaltmacro\nbegin check_b\npush %rbx\npush %rbp\npush %r12\nlea table_b(%rip),%rbx\nlea copies_b(%rip),%r12\n"
            "mov $9000,%ebp\n2:\nmov (%rbx),%rdi\ntest $15,%edi\njne failed\nmov %r12,%rsi\ncall same\njne failed\nmov %rsi,%r12\nadd $8,%rbx\ndec %ebp\njne 2b\n"
            "pop %r12\npop %rbp\npop %rbx\nret\n",
            ".section .rodata.str1.16,\"aMS\",@progbits,1\n.altmacro\n.macro literal number\n.balign 16\n.Lliteral_\\number:\n.asciz \"literal \\number of many\"\n"
            ".pushsection .data.table,\"aw\",@progbits\n.quad .Lliteral_\\number\n.popsection\n.pushsection .data.copies,\"aw\",@progbits\n"
            ".asciz \"literal \\number of many\"\n.popsection\n.endm\n.section .data.table,\"aw\",@progbits\n.balign 8\ntable_c:\n"
            ".section .data.copies,\"aw\",@progbits\ncopies_c:\n.section .rodata.str1.16,\"aMS\",@progbits,1\n.set number,0\n.rept 5000\nliteral %number\n"
            ".set number,number+1\n.endr\n.noaltmacro\nbegin check_c\npush %rbx\npush %rbp\npush %r12\nlea table_c(%rip),%rbx\nlea copies_c(%rip),%r12\n"
            "mov $5000,%ebp\n2:\nmov (%rbx),%rdi\ntest $15,%edi\njne failed\nmov %r12,%rsi\ncall same\njne failed\nmov %rsi,%r12\nadd $8,%rbx\ndec %ebp\njne 2b\n"
            "pop %r12\npop %rbp\npop %rbx\nret\n",
            foreign_literals_test_entry,
        },
        .options = { "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" },
        .texts = {
            {
                .text = "literal 4321 of many",
                .count = 1,
            },
            {
                .text = "literal 9999 of many",
                .count = 1,
            },
        },
        .type = ET_DYN,
    },
};

static const char foreign_literals_test_script[] = "ENTRY(_start)\nSECTIONS\n{\n  . = 0x400000 + SIZEOF_HEADERS;\n  .text : { *(.text .text.*) }\n"
                                                   "  . = ALIGN(4096);\n  .rodata : { *(.rodata) *(.rodata.*) }\n  . = ALIGN(4096);\n"
                                                   "  .data : { *(.data .data.*) }\n}\n";

// How many of a section's strings are `text`: the bytes of it that a NUL follows, and one, or the section's start,
// precedes.
static uint32_t foreign_literals_test_count(String8 file, const Elf64_Shdr* section, const char* text)
{
    const uint64_t length = strlen(text) + 1;
    uint32_t count = 0;
    for (uint64_t at = 0; section != 0 && at + length <= section->sh_size; at += 1)
    {
        const char* bytes = file.pointer + section->sh_offset + at;
        count += memcmp(bytes, text, length) == 0 && (at == 0 || bytes[-1] == 0) ? 1 : 0;
    }
    return count;
}

// Whether each address in .debug_info, 8 bytes in a PIE and 4 in a position-dependent output, is the first text's string,
// but two that are its third byte.
static bool foreign_literals_test_addresses(String8 file, const ExecutableTestImage* image, const ForeignLiteralsTestText* texts)
{
    const Elf64_Shdr* debug = executable_test_section(image, ".debug_info");
    const Elf64_Shdr* strings = executable_test_section(image, ".rodata");
    bool valid = debug != 0 && strings != 0 && debug->sh_size != 0;
    const uint64_t width = valid && image->header->e_type == ET_DYN ? 8 : 4;
    uint32_t starts = 0;
    for (uint64_t at = 0; valid && at + width <= debug->sh_size; at += width)
    {
        uint64_t address = 0;
        memcpy(&address, file.pointer + debug->sh_offset + at, width);
        const uint64_t place = address - strings->sh_addr;
        const char* bytes = file.pointer + strings->sh_offset + place;
        valid = place < strings->sh_size && (strcmp(bytes, texts[0].text) == 0 || strcmp(bytes, texts[0].text + 2) == 0);
        starts += valid && strcmp(bytes, texts[0].text) == 0 ? 1 : 0;
    }
    return valid && starts == debug->sh_size / width - 2;
}

static void foreign_literals_test_rules(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    ForeignTestPath script;
    snprintf(script, sizeof(script), "%s/literals.ld", directory);
    foreign_test_expect(tally, foreign_test_write(script, foreign_literals_test_script, sizeof(foreign_literals_test_script) - 1), "write a linker script", 0);
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(foreign_literals_test_cases); c += 1)
    {
        const ForeignLiteralsTestCase* fixture = &foreign_literals_test_cases[c];
        const uint64_t saved = arena->length;
        const uint16_t type = fixture->type != 0 ? fixture->type : ET_EXEC;
        char* arguments[16];
        uint32_t count = 0;
        bool ready = true;
        for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(fixture->sources) && fixture->sources[s] != 0; s += 1)
        {
            char name[64];
            snprintf(name, sizeof(name), "literals_%s_%u", fixture->name, s);
            arguments[count] = foreign_driver_dedup_compile(tally, directory, name, foreign_literals_test_macros, fixture->sources[s], "s", BUSTER_TEST_CC, arena);
            ready = ready && arguments[count] != 0;
            count += 1;
        }
        for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(fixture->options) && fixture->options[o] != 0; o += 1)
        {
            arguments[count] = (char*)fixture->options[o];
            count += 1;
        }
        if (fixture->script)
        {
            arguments[count] = (char*)"-T";
            arguments[count + 1] = script;
            count += 2;
        }
        char name[80];
        snprintf(name, sizeof(name), "literals_%s_plain", fixture->name);
        const String8 plain = ready ? foreign_driver_test_invoke(tally, directory, name, "-o", arguments, count, true, 42, arena) : (String8){ 0 };
        const ExecutableTestImage before = executable_test_image_of(plain, type);
        foreign_test_expect(tally, !fixture->debug || foreign_literals_test_addresses(plain, &before, fixture->texts), "debug information has its literals' addresses", name);
        String8 first = { 0 };
        String8 first_map = { 0 };
        ForeignTestPath map;
        snprintf(map, sizeof(map), "%s/literals_%s.map", directory, fixture->name);
        for (uint32_t l = 0; ready && l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
        {
            char lanes[16];
            snprintf(lanes, sizeof(lanes), "%u", foreign_test_lanes[l]);
            snprintf(name, sizeof(name), "literals_%s_lanes%u", fixture->name, foreign_test_lanes[l]);
            arguments[count] = (char*)"--merge-strings";
            arguments[count + 1] = (char*)"--lanes";
            arguments[count + 2] = lanes;
            arguments[count + 3] = (char*)"-Map";
            arguments[count + 4] = map;
            const String8 merged = foreign_driver_test_invoke(tally, directory, name, "-o", arguments, count + 5, true, 42, arena);
            const String8 listed = foreign_test_read(arena, map);
            if (l == 0)
            {
                first = merged;
                first_map = listed;
                const ExecutableTestImage image = executable_test_image_of(merged, type);
                const Elf64_Shdr* strings = executable_test_section(&image, ".rodata");
                for (uint32_t t = 0; t < BUSTER_ARRAY_LENGTH(fixture->texts) && fixture->texts[t].text != 0; t += 1)
                {
                    foreign_test_expect(tally, foreign_literals_test_count(merged, strings, fixture->texts[t].text) == fixture->texts[t].count,
                                        "a literal is kept as often as it must be", fixture->texts[t].text);
                }
                foreign_test_expect(tally, !fixture->debug || foreign_literals_test_addresses(merged, &image, fixture->texts), "debug information has its merged literals' addresses", name);
                foreign_test_expect(tally, fixture->script || (listed.pointer != 0 && strstr(listed.pointer, "\n <internal>(.rodata.str1.") != 0), "the map lists the merged strings", name);
                foreign_test_expect(tally, fixture->script == foreign_driver_test_same(plain, merged), "the option merges what a script's layout doesn't", name);
            }
            else
            {
                foreign_test_expect(tally, foreign_driver_test_same(first, merged), "every lane count merges the same bytes", name);
                foreign_test_expect(tally, fixture->script || foreign_driver_test_same(first_map, listed), "every lane count writes the same map", name);
            }
        }
        arena_pop_to(arena, saved);
    }
}

// A shared library whose literals its executable reads, in both of them, and across the two.
static const char* const foreign_literals_test_shared_sources[] = {
    "static const char* const names[] = { \"library one\", \"common\", \"library two\" };\n"
    "const char* literals_name(int i) { return names[i]; }\nconst char* literals_direct(void) { return \"common\"; }\n",
    "static const char* const names[] = { \"library two\", \"library three\", \"common\" };\nconst char* literals_other(int i) { return names[i]; }\n",
    "extern const char* literals_name(int); extern const char* literals_other(int); extern const char* literals_direct(void);\n"
    "static int same(const char* a, const char* b) { while (*a && *a == *b) { a += 1; b += 1; } return *a == *b; }\n"
    "void _start(void)\n{\n    static const char* const wanted[] = { \"library one\", \"common\", \"library two\", \"library two\", \"library three\", \"common\" };\n"
    "    long ok = same(literals_direct(), \"common\") && literals_direct() == literals_name(1) && literals_name(2) == literals_other(0);\n"
    "    for (int i = 0; i < 6; i += 1) { ok = ok && same(i < 3 ? literals_name(i) : literals_other(i - 3), wanted[i]); }\n"
    "    __asm__ volatile(\"syscall\" : : \"a\"(60L), \"D\"(ok ? 42L : 101L));\n}\n",
};

static void foreign_literals_test_shared(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    char* objects[BUSTER_ARRAY_LENGTH(foreign_literals_test_shared_sources)] = { 0 };
    bool ready = true;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(objects); i += 1)
    {
        char name[32];
        snprintf(name, sizeof(name), "literals_shared_%u", i);
        objects[i] = foreign_driver_dedup_compile(tally, directory, name, "", foreign_literals_test_shared_sources[i], "c", BUSTER_TEST_CC, arena);
        ready = ready && objects[i] != 0;
    }
    ForeignTestPath library;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(library, sizeof(library), "%s/libliterals.so", directory);
    snprintf(output, sizeof(output), "%s.out", library);
    snprintf(errors, sizeof(errors), "%s.err", library);
    char* build[] = {
        (char*)"/proc/self/exe",
        (char*)"link-foreign",
        (char*)"-shared",
        (char*)"-soname",
        (char*)"libliterals.so",
        (char*)"--merge-strings",
        (char*)"-o",
        library,
        objects[0],
        objects[1],
        0,
    };
    ready = ready && test_run(build, output, errors) == 0;
    foreign_test_expect(tally, ready, "link a shared library with merged literals", 0);
    if (ready)
    {
        const String8 file = foreign_test_read(arena, library);
        const ExecutableTestImage image = executable_test_image_of(file, ET_DYN);
        const Elf64_Shdr* strings = executable_test_section(&image, ".rodata");
        foreign_test_expect(tally, foreign_literals_test_count(file, strings, "common") == 1 && foreign_literals_test_count(file, strings, "library two") == 1,
                            "a shared library's literals are merged", 0);
        char* arguments[] = {
            (char*)"-pie",
            (char*)"--dynamic-linker",
            (char*)"/lib64/ld-linux-x86-64.so.2",
            (char*)"-rpath",
            (char*)"$ORIGIN",
            (char*)"--merge-strings",
            objects[2],
            library,
        };
        foreign_driver_test_invoke(tally, directory, "literals_shared", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
}

static bool foreign_literals_test(const char* directory, Arena* arena)
{
    const uint64_t saved = arena->length;
    ForeignTestTally tally = { .check = "foreign command string literals" };
    foreign_literals_test_rules(&tally, directory, arena);
    foreign_literals_test_shared(&tally, directory, arena);
    arena_pop_to(arena, saved);
    return foreign_test_report(&tally);
}
