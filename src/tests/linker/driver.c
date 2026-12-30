// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Raw link-foreign command tests. tests/linker/resolve.c includes this after the dynamic test helpers. Every link
// starts a fresh /proc/self/exe; only the guarded selection-kernel checks call driver internals. Original assembly
// supplies its own entry and syscall exit, except the main-only fixture that checks explicitly supplied system CRT
// inputs. The output starts as a sentinel, so both successful replacement and failure preservation are observable.
// Archive winners, scoped input options, GC, string pooling and dynamic dependencies are checked in the resulting
// programs.

// foreign_driver_test_link_traced's, which stops a link at its exit.
#include <sys/ptrace.h>

// Whether this executable is linked statically (BUSTER_HOST_STATIC, cmake/BusterSettings.cmake): then nothing is
// preloaded into it, and the tests that count its threads read the lanes' own count alone (lane_threads_report).
#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
#define BUSTER_HOST_STATIC_EXECUTABLE 1
#else
#define BUSTER_HOST_STATIC_EXECUTABLE 0
#endif

#define BUSTER_FOREIGN_DRIVER_TEST_ARGUMENTS 64

#define BUSTER_FOREIGN_DRIVER_TEST_LONG_NAME "driver_long_0123456789012345678901234567890123456789012345678901234567"
_Static_assert(sizeof(BUSTER_FOREIGN_DRIVER_TEST_LONG_NAME) == 71, "a base of 70 bytes");

typedef enum ForeignDriverTestFixture
{
    FOREIGN_DRIVER_TEST_START,
    FOREIGN_DRIVER_TEST_ENTRY,
    FOREIGN_DRIVER_TEST_DEAD,
    FOREIGN_DRIVER_TEST_CALL,
    FOREIGN_DRIVER_TEST_SCOPED_CALL,
    FOREIGN_DRIVER_TEST_FIRST,
    FOREIGN_DRIVER_TEST_SECOND,
    FOREIGN_DRIVER_TEST_POISON,
    FOREIGN_DRIVER_TEST_UNUSED,
    FOREIGN_DRIVER_TEST_STRINGS,
    FOREIGN_DRIVER_TEST_STRINGS_PC,
    FOREIGN_DRIVER_TEST_MAIN,
    FOREIGN_DRIVER_TEST_OPTION_NAMES,
    FOREIGN_DRIVER_TEST_ABSOLUTE,
    FOREIGN_DRIVER_TEST_IFUNC,
    FOREIGN_DRIVER_TEST_IFUNC_INERT,
    FOREIGN_DRIVER_TEST_IFUNC_INERT_DYNAMIC,
    FOREIGN_DRIVER_TEST_IFUNC_APPLIED,
    FOREIGN_DRIVER_TEST_IFUNC_PIE_APPLIED,
    FOREIGN_DRIVER_TEST_IFUNC_MAIN,
    FOREIGN_DRIVER_TEST_INERT_START,
    FOREIGN_DRIVER_TEST_INERT_START_PIE,
    FOREIGN_DRIVER_TEST_OWN_LIBC_START,
    FOREIGN_DRIVER_TEST_OWN_RELOCATOR,
    FOREIGN_DRIVER_TEST_LTO,
    FOREIGN_DRIVER_TEST_LTO_LLVM,
    FOREIGN_DRIVER_TEST_LTO_FUNCTION,
    FOREIGN_DRIVER_TEST_LTO_CALL,
    FOREIGN_DRIVER_TEST_LTO_FAT,
    FOREIGN_DRIVER_TEST_LTO_FAT_FUNCTION,
    FOREIGN_DRIVER_TEST_SCRIPT_SORT,
    FOREIGN_DRIVER_TEST_COVFUN,
    FOREIGN_DRIVER_TEST_SCRIPT_CONST,
    FOREIGN_DRIVER_TEST_SCRIPT_EXT,
    FOREIGN_DRIVER_TEST_SCRIPT_EXPORTS,
    FOREIGN_DRIVER_TEST_TAB_BEGIN,
    FOREIGN_DRIVER_TEST_TAB_MID,
    FOREIGN_DRIVER_TEST_TAB_END,
    FOREIGN_DRIVER_TEST_TAB_MAIN,
    FOREIGN_DRIVER_TEST_DOT_TAB_BEGIN,
    FOREIGN_DRIVER_TEST_DOT_TAB_MID,
    FOREIGN_DRIVER_TEST_DOT_TAB_END,
    FOREIGN_DRIVER_TEST_DATA_A,
    FOREIGN_DRIVER_TEST_DATA_B,
    FOREIGN_DRIVER_TEST_DATA_MAIN,
    FOREIGN_DRIVER_TEST_PROPERTY_CET,
    FOREIGN_DRIVER_TEST_BIGALIGN,
    FOREIGN_DRIVER_TEST_SYMVER_DEF,
    FOREIGN_DRIVER_TEST_SYMVER_LONG,
    FOREIGN_DRIVER_TEST_AWX,
    FOREIGN_DRIVER_TEST_AT_LMA,
    FOREIGN_DRIVER_TEST_NOTE,
    FOREIGN_DRIVER_TEST_PREINIT,
    FOREIGN_DRIVER_TEST_DEFSYM_MAIN,
    FOREIGN_DRIVER_TEST_DEFSYM_LIB,
    FOREIGN_DRIVER_TEST_TLSDEF,
    FOREIGN_DRIVER_TEST_TLSREF_PLAIN,
    FOREIGN_DRIVER_TEST_PLAINDEF,
    FOREIGN_DRIVER_TEST_TLSREF,
    FOREIGN_DRIVER_TEST_COMDAT_ONE,
    FOREIGN_DRIVER_TEST_COMDAT_TWO,
    FOREIGN_DRIVER_TEST_TEXTREL,
    FOREIGN_DRIVER_TEST_IFUNC_LIB,
    FOREIGN_DRIVER_TEST_IFUNC_LIB_MAIN,
    FOREIGN_DRIVER_TEST_WARNING,
    FOREIGN_DRIVER_TEST_WARNING_CALLER,
    FOREIGN_DRIVER_TEST_EXECSTACK,
    FOREIGN_DRIVER_TEST_EXECSTACK_PLAIN,
    FOREIGN_DRIVER_TEST_WRAP_MAIN,
    FOREIGN_DRIVER_TEST_WRAP_LIB,
    FOREIGN_DRIVER_TEST_GROUP_PLAIN_A,
    FOREIGN_DRIVER_TEST_GROUP_PLAIN_B,
    FOREIGN_DRIVER_TEST_GROUP_CHECK,
    FOREIGN_DRIVER_TEST_GROUP_GC,
    FOREIGN_DRIVER_TEST_CTORS,
    FOREIGN_DRIVER_TEST_INIT_PRIORITIES,
    FOREIGN_DRIVER_TEST_SMALLRELOC,
    FOREIGN_DRIVER_TEST_SMALLRELOC_END,
    FOREIGN_DRIVER_TEST_SMALLRELOC_OVERFLOW,
    FOREIGN_DRIVER_TEST_SMALLRELOC_MOVABLE,
    FOREIGN_DRIVER_TEST_ABI_TAG,
    FOREIGN_DRIVER_TEST_NOTEPKG,
    FOREIGN_DRIVER_TEST_NOTES_START,
    FOREIGN_DRIVER_TEST_NOTES_WORDS,
    FOREIGN_DRIVER_TEST_NOTES_ALIGNED,
    FOREIGN_DRIVER_TEST_NOTES_PROPERTY,
    FOREIGN_DRIVER_TEST_EMPTY_ORPHAN,
    FOREIGN_DRIVER_TEST_SCRIPT_UNWIND,
    FOREIGN_DRIVER_TEST_FIXTURES,
} ForeignDriverTestFixture;

typedef struct ForeignDriverTestSource ForeignDriverTestSource;
struct ForeignDriverTestSource
{
    const char* name;
    const char* text;
};

static const ForeignDriverTestSource foreign_driver_test_sources[FOREIGN_DRIVER_TEST_FIXTURES] = {
    [FOREIGN_DRIVER_TEST_START] = {
        .name = "fdriver_start",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                ".cfi_startproc\nmov $42,%edi\nmov $60,%eax\nsyscall\n.cfi_endproc\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_ENTRY] = {
        .name = "fdriver_entry",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $19,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .text.alternate,\"ax\",@progbits\n.globl driver_alternate\n.type driver_alternate,@function\ndriver_alternate:\n"
                "mov $42,%edi\nmov $60,%eax\nsyscall\n.size driver_alternate,.-driver_alternate\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // Two equally aligned input sections in item order .hot.b then .hot.a, for the SORT_BY_ALIGNMENT tie test.
    [FOREIGN_DRIVER_TEST_SCRIPT_SORT] = {
        .name = "fdriver_script_sort",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .hot.b,\"aw\",@progbits\n.p2align 3\n.globl hot_b\nhot_b:\n.quad 1\n"
                ".section .hot.a,\"aw\",@progbits\n.p2align 3\n.globl hot_a\nhot_a:\n.quad 2\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A coverage-style non-alloc section (#5069): __covrec_mainx defined weak in __llvm_covfun, which no
    // segment loads (#5199), so _start only exits 42; the test reads the section from the file.
    [FOREIGN_DRIVER_TEST_COVFUN] = {
        .name = "fdriver_covfun",
        .text = ".section __llvm_covfun,\"\",@progbits\n.weak __covrec_mainx\n.type __covrec_mainx,@object\n__covrec_mainx:\n.quad 0x1122334455667788\n.size __covrec_mainx,8\n"
                ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // An implicit script's constants (#5036): _start exits with the script-assigned absolutes' values
    // (10 + 20 + 5) plus script_ext's 7 from an archive member: 42 when every directive lands.
    [FOREIGN_DRIVER_TEST_SCRIPT_CONST] = {
        .name = "fdriver_script_const",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $script_const,%eax\nadd $script_prov,%eax\nadd $script_hidden,%eax\n"
                "mov script_ext(%rip),%ecx\nadd %ecx,%eax\nmov %eax,%edi\nmov $60,%eax\nsyscall\n"
                ".size _start,.-_start\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_SCRIPT_EXT] = {
        .name = "fdriver_script_ext",
        .text = ".data\n.globl script_ext\n.type script_ext,@object\nscript_ext:\n.quad 7\n.size script_ext,8\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // Three data globals for a script VERSION's global/local patterns (#5036).
    [FOREIGN_DRIVER_TEST_SCRIPT_EXPORTS] = {
        .name = "fdriver_script_exports",
        .text = ".data\n.globl exported_one\n.type exported_one,@object\nexported_one:\n.quad 1\n.size exported_one,8\n"
                ".globl hidden_two\n.type hidden_two,@object\nhidden_two:\n.quad 2\n.size hidden_two,8\n"
                ".globl other_three\n.type other_three,@object\nother_three:\n.quad 3\n.size other_three,8\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A begin/end-marker table in a custom section (#5049): link order must keep the markers bracketing
    // the middle object's entries, or the iteration in TAB_MAIN sees an empty or partial table.
    [FOREIGN_DRIVER_TEST_TAB_BEGIN] = {
        .name = "fdriver_tab_begin",
        .text = ".section mytab,\"aw\",@progbits\n.globl tab_begin\ntab_begin:\n",
    },
    [FOREIGN_DRIVER_TEST_TAB_MID] = {
        .name = "fdriver_tab_mid",
        .text = ".section mytab,\"aw\",@progbits\n.quad 20\n.quad 22\n",
    },
    [FOREIGN_DRIVER_TEST_TAB_END] = {
        .name = "fdriver_tab_end",
        .text = ".section mytab,\"aw\",@progbits\n.globl tab_end\ntab_end:\n",
    },
    [FOREIGN_DRIVER_TEST_TAB_MAIN] = {
        .name = "fdriver_tab_main",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "lea tab_begin(%rip),%rsi\nlea tab_end(%rip),%rdi\nxor %ecx,%ecx\nxor %edx,%edx\n"
                "1:\ncmp %rdi,%rsi\njae 2f\nadd (%rsi),%rdx\nadd $8,%rsi\ninc %ecx\njmp 1b\n"
                "2:\ncmp $2,%ecx\njne 3f\ncmp $42,%rdx\njne 3f\nmov $42,%edi\njmp 4f\n"
                "3:\nmov $19,%edi\n4:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // The same table in a section whose name the import drops, as every name with a dot (#5843): --incremental must not
    // take it for .data and put slack before tab_end.
    [FOREIGN_DRIVER_TEST_DOT_TAB_BEGIN] = {
        .name = "fdriver_dot_tab_begin",
        .text = ".section .mytab,\"aw\",@progbits\n.globl tab_begin\ntab_begin:\n",
    },
    [FOREIGN_DRIVER_TEST_DOT_TAB_MID] = {
        .name = "fdriver_dot_tab_mid",
        .text = ".section .mytab,\"aw\",@progbits\n.quad 20\n.quad 22\n",
    },
    [FOREIGN_DRIVER_TEST_DOT_TAB_END] = {
        .name = "fdriver_dot_tab_end",
        .text = ".section .mytab,\"aw\",@progbits\n.globl tab_end\ntab_end:\n",
    },
    // A standard section's end label (#5049): DATA_A's one byte ends at lab_a_end, DATA_B's section is
    // 64-aligned at lab_b_start; link order must keep lab_a_end below lab_b_start, or DATA_MAIN exits 19.
    [FOREIGN_DRIVER_TEST_DATA_A] = {
        .name = "fdriver_data_a",
        .text = ".data\n.byte 1\n.globl lab_a_end\nlab_a_end:\n",
    },
    [FOREIGN_DRIVER_TEST_DATA_B] = {
        .name = "fdriver_data_b",
        .text = ".data\n.p2align 6\n.globl lab_b_start\nlab_b_start:\n.quad 7\n",
    },
    [FOREIGN_DRIVER_TEST_DATA_MAIN] = {
        .name = "fdriver_data_main",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "lea lab_a_end(%rip),%rax\nlea lab_b_start(%rip),%rbx\ncmp %rbx,%rax\njae 1f\n"
                "mov %rbx,%rcx\nand $63,%rcx\ntest %rcx,%rcx\njne 1f\nmov $42,%edi\njmp 2f\n"
                "1:\nmov $19,%edi\n2:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A CET property note (#5024): FEATURE_1_AND (IBT|SHSTK), ISA_1_NEEDED (all levels), FEATURE_1_USED.
    [FOREIGN_DRIVER_TEST_PROPERTY_CET] = {
        .name = "fdriver_property_cet",
        .text = ".section .note.gnu.property,\"a\",@note\n.long 4\n.long 48\n.long 5\n.ascii \"GNU\\0\"\n"
                ".long 0xc0000002\n.long 4\n.long 3\n.long 0\n"
                ".long 0xc0008002\n.long 4\n.long 15\n.long 0\n"
                ".long 0xc0010001\n.long 4\n.long 1\n.long 0\n.p2align 3\n"
                ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // Sections aligned past a page (#5029): _start exits 42 iff big_data is 64 KiB-aligned and big_bss
    // 2 MiB-aligned in the output, 19 otherwise.
    [FOREIGN_DRIVER_TEST_BIGALIGN] = {
        .name = "fdriver_bigalign",
        .text = ".data\n.p2align 16\n.globl big_data\n.type big_data,@object\nbig_data:\n.quad 0\n.size big_data,8\n"
                ".bss\n.p2align 21\n.globl big_bss\nbig_bss:\n.zero 8\n"
                ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "lea big_data(%rip),%rax\nmov %rax,%rcx\nshr $16,%rcx\nshl $16,%rcx\ncmp %rcx,%rax\njne 1f\n"
                "lea big_bss(%rip),%rax\nmov %rax,%rcx\nshr $21,%rcx\nshl $21,%rcx\ncmp %rcx,%rax\njne 1f\n"
                "mov $42,%edi\njmp 2f\n1:\nmov $19,%edi\n2:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A .symver definition (#5025): driver_pick@VER_1 (hidden) aliases driver_pick_old's body.
    [FOREIGN_DRIVER_TEST_SYMVER_DEF] = {
        .name = "fdriver_symver_def",
        .text = ".text\n.globl driver_pick_old\n.type driver_pick_old,@function\ndriver_pick_old:\nmov $10,%eax\nret\n"
                ".size driver_pick_old,.-driver_pick_old\n.symver driver_pick_old,driver_pick@VER_1\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // The same with a base of 70 bytes, its '@' past the first 64 the symbols pass reads (#5955), alone in its object
    // but for .covrec_dot, an unallocated section kept by its symbol alone (#5069): a name with a dot keeps none.
    [FOREIGN_DRIVER_TEST_SYMVER_LONG] = {
        .name = "fdriver_symver_long",
        .text = ".text\n.globl driver_long_old\n.type driver_long_old,@function\ndriver_long_old:\nmov $10,%eax\nret\n"
                ".size driver_long_old,.-driver_long_old\n.symver driver_long_old," BUSTER_FOREIGN_DRIVER_TEST_LONG_NAME "@VER_1\n"
                ".section .covrec_dot,\"\",@progbits\n.globl covrec_dot\n.type covrec_dot,@object\ncovrec_dot:\n.quad 1\n.size covrec_dot,8\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A writable+executable section (#5022): refused by name rather than placed read-only.
    [FOREIGN_DRIVER_TEST_AWX] = {
        .name = "fdriver_awx",
        .text = ".section .wxsec,\"awx\",@progbits\n.globl wx_fn\nwx_fn:\n.long 0\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // A script AT(LMA) probe (#5054): _start exits 42 iff its data byte is 65 and its bss byte 0.
    [FOREIGN_DRIVER_TEST_AT_LMA] = {
        .name = "fdriver_at_lma",
        .text = ".data\n.globl at_data\nat_data:\n.byte 65\n.bss\n.globl at_bss\nat_bss:\n.zero 1\n"
                ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "cmpb $65,at_data(%rip)\njne 1f\ncmpb $0,at_bss(%rip)\njne 1f\nmov $42,%edi\njmp 2f\n"
                "1:\nmov $19,%edi\n2:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // An allocated note's defined global (#4993): _start exits 42 iff its address resolves and reads back.
    // An executable-stack request (SHF_EXECINSTR .note.GNU-stack, #5031) whose _start runs code written on the
    // stack, as a nested function's trampoline does: exits 43 only with an executable stack.
    [FOREIGN_DRIVER_TEST_EXECSTACK] = {
        .name = "fdriver_execstack",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "sub $64,%rsp\nmov %rsp,%rax\nmovb $0xb8,(%rax)\nmovl $43,1(%rax)\nmovb $0xc3,5(%rax)\ncall *%rsp\n"
                "mov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"x\",@progbits\n",
    },
    // The same request over a plain exit, for the -z spellings that link without running stack code.
    [FOREIGN_DRIVER_TEST_EXECSTACK_PLAIN] = {
        .name = "fdriver_execstack_plain",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $44,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"x\",@progbits\n",
    },
    // An allocated note's defined global (#4993): _start exits 42 iff its address resolves and reads back.
    // A .preinit_array entry (buster#5027): _start walks __preinit_array_start..end itself (proving the bounds in
    // every kind, with no startup to do it), then exits 42 only if the entry ran and set the variable. In a dynamic
    // executable the loader runs it first (DT_PREINIT_ARRAY); running it again is harmless.
    [FOREIGN_DRIVER_TEST_PREINIT] = {
        .name = "fdriver_preinit",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "lea __preinit_array_start(%rip),%rbx\nlea __preinit_array_end(%rip),%rcx\n"
                "1:\ncmp %rcx,%rbx\njae 2f\ncall *(%rbx)\nadd $8,%rbx\njmp 1b\n"
                "2:\ncmpq $1,pre_var(%rip)\njne 3f\nmov $42,%edi\njmp 4f\n"
                "3:\nmov $1,%edi\n4:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .text.pre_fn,\"ax\",@progbits\n.globl pre_fn\n.type pre_fn,@function\npre_fn:\n"
                "movq $1,pre_var(%rip)\nret\n.size pre_fn,.-pre_fn\n"
                ".section .preinit_array,\"aw\",@preinit_array\n.quad pre_fn\n"
                ".data\n.globl pre_var\npre_var:\n.quad 0\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A shared library whose entry calls a local and a hidden IFUNC (#5026): each resolver returns its real
    // function (21), so lib_entry returns 42 through the IRELATIVE slots.
    [FOREIGN_DRIVER_TEST_IFUNC_LIB] = {
        .name = "fdriver_ifunc_lib",
        .text = ".text\n.globl lib_entry\n.type lib_entry,@function\nlib_entry:\n"
                "call local_ifunc\nmov %eax,%ecx\ncall hidden_ifunc\nadd %ecx,%eax\nret\n.size lib_entry,.-lib_entry\n"
                ".type local_ifunc,@gnu_indirect_function\nlocal_ifunc:\nlea real1(%rip),%rax\nret\n"
                "real1:\nmov $21,%eax\nret\n"
                ".hidden hidden_ifunc\n.type hidden_ifunc,@gnu_indirect_function\nhidden_ifunc:\nlea real2(%rip),%rax\nret\n"
                "real2:\nmov $21,%eax\nret\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A caller of the library's entry.
    [FOREIGN_DRIVER_TEST_IFUNC_LIB_MAIN] = {
        .name = "fdriver_ifunc_lib_main",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call lib_entry\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A .gnu.warning.myfn tied warning and a plain .gnu.warning (#5035), beside the symbol it warns about.
    [FOREIGN_DRIVER_TEST_WARNING] = {
        .name = "fdriver_warning",
        .text = ".section .gnu.warning.myfn,\"\",@progbits\n.string \"myfn is deprecated, use myfn2\"\n"
                ".section .gnu.warning,\"\",@progbits\n.string \"plain warning text\"\n"
                ".text\n.globl myfn\n.type myfn,@function\nmyfn:\nret\n.size myfn,.-myfn\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A caller of the warned symbol.
    [FOREIGN_DRIVER_TEST_WARNING_CALLER] = {
        .name = "fdriver_warning_caller",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call myfn\nmov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A group without GRP_COMDAT (buster#5048): the same signature in both objects below, so only its COMDAT-ness
    // (absent) can keep two such groups from being deduplicated against each other.
    [FOREIGN_DRIVER_TEST_GROUP_PLAIN_A] = {
        .name = "fdriver_group_plain_a",
        .text = ".section .data.ng_a,\"awG\",@progbits,ng_sig\n.globl ng_a\n.type ng_a,@object\n"
                "ng_a:\n.quad 111\n.size ng_a,.-ng_a\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_GROUP_PLAIN_B] = {
        .name = "fdriver_group_plain_b",
        .text = ".section .data.ng_b,\"awG\",@progbits,ng_sig\n.globl ng_b\n.type ng_b,@object\n"
                "ng_b:\n.quad 222\n.size ng_b,.-ng_b\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // Exits 42 only when both plain groups' sections reached the output with their values.
    [FOREIGN_DRIVER_TEST_GROUP_CHECK] = {
        .name = "fdriver_group_check",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov ng_a(%rip),%rax\ncmp $111,%rax\njne 1f\nmov ng_b(%rip),%rax\ncmp $222,%rax\njne 1f\nmov $42,%edi\njmp 2f\n"
                "1:\nmov $1,%edi\n2:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A plain group whose code _start calls and whose data nothing references: under --gc-sections the data
    // survives only as its group mate (buster#5048).
    [FOREIGN_DRIVER_TEST_GROUP_GC] = {
        .name = "fdriver_group_gc",
        .text = ".section .text.ng_fn,\"axG\",@progbits,ng_gc_sig\n.globl ng_fn\n.type ng_fn,@function\n"
                "ng_fn:\nmov $43,%eax\nret\n.size ng_fn,.-ng_fn\n"
                ".section .data.ng_mate,\"awG\",@progbits,ng_gc_sig\n.ascii \"NGMATE42\"\n"
                ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call ng_fn\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // Legacy .ctors/.dtors (#5028): _start walks both arrays (crt-free, as the preinit fixture does) and exits 42
    // only for GNU ld's order: .ctors.65535 first, then .init_array.00099, then the plain .ctors entries reversed
    // ("PIBA"), and the .dtors entries reversed after them ("yx").
    [FOREIGN_DRIVER_TEST_CTORS] = {
        .name = "fdriver_ctors",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "lea __init_array_start(%rip),%rbx\nlea __init_array_end(%rip),%rcx\n"
                "1:\ncmp %rcx,%rbx\njae 2f\ncall *(%rbx)\nadd $8,%rbx\njmp 1b\n"
                "2:\nlea __fini_array_start(%rip),%rbx\nlea __fini_array_end(%rip),%rcx\n"
                "3:\ncmp %rcx,%rbx\njae 4f\ncall *(%rbx)\nadd $8,%rbx\njmp 3b\n"
                "4:\nlea buf(%rip),%rsi\nlea expect(%rip),%rdi\nmov $6,%ecx\n"
                "5:\ntest %ecx,%ecx\njz 6f\nmov (%rsi),%al\ncmp %al,(%rdi)\njne 7f\ninc %rsi\ninc %rdi\ndec %ecx\njmp 5b\n"
                "6:\nmov $42,%edi\njmp 8f\n"
                "7:\nmov $1,%edi\n"
                "8:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .text.ctors_fns,\"ax\",@progbits\n"
                "fnP:\nmovb $80,%al\njmp fn_out\n"
                "fnI:\nmovb $73,%al\njmp fn_out\n"
                "fnA:\nmovb $65,%al\njmp fn_out\n"
                "fnB:\nmovb $66,%al\njmp fn_out\n"
                "fnX:\nmovb $120,%al\njmp fn_out\n"
                "fnY:\nmovb $121,%al\n"
                "fn_out:\nlea buf(%rip),%r8\nmov pos(%rip),%r9\nmov %al,(%r8,%r9)\nincq pos(%rip)\nret\n"
                ".section .ctors.65535,\"aw\",@progbits\n.quad fnP\n"
                ".section .init_array.00099,\"aw\",@init_array\n.quad fnI\n"
                ".section .ctors,\"aw\",@progbits\n.quad fnA\n.quad fnB\n"
                ".section .dtors,\"aw\",@progbits\n.quad fnX\n.quad fnY\n"
                ".data\nbuf:\n.space 8\npos:\n.quad 0\nexpect:\n.ascii \"PIBAyx\"\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // .init_array and .fini_array priorities of any decimal value (#5580): _start walks both arrays and exits 42
    // only in numeric order, leading zeros ignored and the unnumbered arrays last ("ABCDEFGHabcde"); 9 before 10 and
    // 100 before 65535 distinguish numeric from lexicographic order.
    [FOREIGN_DRIVER_TEST_INIT_PRIORITIES] = {
        .name = "fdriver_init_priorities",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "lea __init_array_start(%rip),%rbx\nlea __init_array_end(%rip),%rcx\n"
                "1:\ncmp %rcx,%rbx\njae 2f\ncall *(%rbx)\nadd $8,%rbx\njmp 1b\n"
                "2:\nlea __fini_array_start(%rip),%rbx\nlea __fini_array_end(%rip),%rcx\n"
                "3:\ncmp %rcx,%rbx\njae 4f\ncall *(%rbx)\nadd $8,%rbx\njmp 3b\n"
                "4:\nlea buf(%rip),%rsi\nlea expect(%rip),%rdi\nmov $13,%ecx\n"
                "5:\ntest %ecx,%ecx\njz 6f\nmov (%rsi),%al\ncmp %al,(%rdi)\njne 7f\ninc %rsi\ninc %rdi\ndec %ecx\njmp 5b\n"
                "6:\nmov $42,%edi\njmp 8f\n"
                "7:\nmov $1,%edi\n"
                "8:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .text.init_priorities_fns,\"ax\",@progbits\n"
                "fnA:\nmovb $65,%al\njmp fn_out\n"
                "fnB:\nmovb $66,%al\njmp fn_out\n"
                "fnC:\nmovb $67,%al\njmp fn_out\n"
                "fnD:\nmovb $68,%al\njmp fn_out\n"
                "fnE:\nmovb $69,%al\njmp fn_out\n"
                "fnF:\nmovb $70,%al\njmp fn_out\n"
                "fnG:\nmovb $71,%al\njmp fn_out\n"
                "fnH:\nmovb $72,%al\njmp fn_out\n"
                "fna:\nmovb $97,%al\njmp fn_out\n"
                "fnb:\nmovb $98,%al\njmp fn_out\n"
                "fnc:\nmovb $99,%al\njmp fn_out\n"
                "fnd:\nmovb $100,%al\njmp fn_out\n"
                "fne:\nmovb $101,%al\n"
                "fn_out:\nlea buf(%rip),%r8\nmov pos(%rip),%r9\nmov %al,(%r8,%r9)\nincq pos(%rip)\nret\n"
                ".section .init_array.9,\"aw\",@init_array\n.quad fnA\n"
                ".section .init_array.10,\"aw\",@init_array\n.quad fnB\n"
                ".section .init_array.000000000000000000000100,\"aw\",@init_array\n.quad fnC\n"
                ".section .init_array.65535,\"aw\",@init_array\n.quad fnD\n"
                ".section .init_array.65537,\"aw\",@init_array\n.quad fnE\n"
                ".section .init_array.70000,\"aw\",@init_array\n.quad fnF\n"
                ".section .init_array.999999999999999999999999999999999999,\"aw\",@init_array\n.quad fnG\n"
                ".section .init_array,\"aw\",@init_array\n.quad fnH\n"
                ".section .fini_array.9,\"aw\",@fini_array\n.quad fna\n"
                ".section .fini_array.10,\"aw\",@fini_array\n.quad fnb\n"
                ".section .fini_array.65537,\"aw\",@fini_array\n.quad fnc\n"
                ".section .fini_array.70000,\"aw\",@fini_array\n.quad fnd\n"
                ".section .fini_array,\"aw\",@fini_array\n.quad fne\n"
                ".data\nbuf:\n.space 16\npos:\n.quad 0\nexpect:\n.ascii \"ABCDEFGHabcde\"\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // The small-field and GOT32 relocations (#5030): _start exits 42 only if every field holds its value.
    [FOREIGN_DRIVER_TEST_SMALLRELOC] = {
        .name = "fdriver_smallreloc",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "cmpb $127,b8(%rip)\njne 1f\ncmpw $127,w16(%rip)\njne 1f\n"
                "mov gotbase(%rip),%rbx\nmovq tgt@GOT(%rbx),%rax\nmov (%rax),%rcx\nlea tgt(%rip),%rdx\ncmp %rdx,%rcx\nje 3f\ncmp %rdx,%rax\njne 1f\n3:\n"
                "lea tgt(%rip),%rax\nlea pc8field(%rip),%rcx\nsub %rcx,%rax\ncmp %al,pc8field(%rip)\njne 1f\n"
                "lea tgt(%rip),%rax\nlea pc16field(%rip),%rcx\nsub %rcx,%rax\ncmp %ax,pc16field(%rip)\njne 1f\n"
                "mov $42,%edi\njmp 2f\n"
                "1:\nmov $1,%edi\n"
                "2:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .data.got,\"aw\",@progbits\n"
                ".data\nb8:\n.byte small\nw16:\n.word small\npc8field:\n.byte tgt - .\npc16field:\n.word tgt - .\n"
                "tgt:\n.quad 1\ngotbase:\n.quad _GLOBAL_OFFSET_TABLE_\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // The absolute constants and movable target the small fields read.
    [FOREIGN_DRIVER_TEST_SMALLRELOC_END] = {
        .name = "fdriver_smallreloc_end",
        .text = ".globl small\n.set small,0x7f\n.globl smallreloc_big\n.set smallreloc_big,0x1234\n"
                ".data\n.globl smallreloc_tgt\nsmallreloc_tgt:\n.quad 0\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // An ABS8 field against a movable symbol: refused in a PIE (#5030).
    [FOREIGN_DRIVER_TEST_SMALLRELOC_MOVABLE] = {
        .name = "fdriver_smallreloc_movable",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $1,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".data\n.byte smallreloc_tgt\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // An ABS8 field against a too-large absolute value from another object (#5030 overflow).
    [FOREIGN_DRIVER_TEST_SMALLRELOC_OVERFLOW] = {
        .name = "fdriver_smallreloc_overflow",
        .text = ".data\n.byte smallreloc_big\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // One .note.ABI-tag input section (#5052): the writer repeats it in its own section, so the input's must not
    // also reach the output.
    [FOREIGN_DRIVER_TEST_ABI_TAG] = {
        .name = "fdriver_abi_tag",
        .text = ".section .note.ABI-tag,\"a\",@note\n.long 4\n.long 16\n.long 1\n.asciz \"GNU\"\n.long 0\n.long 2\n.long 0\n.long 0\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A package note section (#5033): -dT's INSERT AFTER .note.gnu.build-id places it after the build ID.
    [FOREIGN_DRIVER_TEST_NOTEPKG] = {
        .name = "fdriver_notepkg",
        .text = ".section .note.package,\"a\",@note\n.p2align 3\n.ascii \"pkg1234\\0\"\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A program with notes (#5848), by the sections beside .note.package's one note of 4-byte alignment: none, one of 4, one
    // of 8, and one of 8 before a .note.package of 8 with a property note.
    [FOREIGN_DRIVER_TEST_NOTES_START] = {
        .name = "fdriver_notes_start",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\nmov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.package,\"a\",@note\n.p2align 2\n.long 4\n.long 4\n.long 1\n.asciz \"GNU\"\n.long 7\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_NOTES_WORDS] = {
        .name = "fdriver_notes_words",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\nmov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.package,\"a\",@note\n.p2align 2\n.long 4\n.long 4\n.long 1\n.asciz \"GNU\"\n.long 7\n"
                ".section .note.words,\"a\",@note\n.p2align 2\n.long 4\n.long 4\n.long 1\n.asciz \"GNU\"\n.long 7\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_NOTES_ALIGNED] = {
        .name = "fdriver_notes_aligned",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\nmov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.package,\"a\",@note\n.p2align 2\n.long 4\n.long 4\n.long 1\n.asciz \"GNU\"\n.long 7\n"
                ".section .note.aligned,\"a\",@note\n.p2align 3\n.long 4\n.long 8\n.long 1\n.asciz \"GNU\"\n.long 7\n.long 7\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_NOTES_PROPERTY] = {
        .name = "fdriver_notes_property",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\nmov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.package,\"a\",@note\n.p2align 3\n.long 4\n.long 8\n.long 1\n.asciz \"GNU\"\n.long 7\n.long 7\n"
                ".section .note.aligned,\"a\",@note\n.p2align 3\n.long 4\n.long 8\n.long 1\n.asciz \"GNU\"\n.long 7\n.long 7\n"
                ".section .note.gnu.property,\"a\",@note\n.p2align 3\n.long 4\n.long 16\n.long 5\n.asciz \"GNU\"\n.long 0xc0000002\n.long 4\n.long 3\n.long 0\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A global in an empty orphan section (#5198), as crtbegin's __TMC_END__ in .tm_clone_table: a script that
    // places only .text drops the section, and _start exits 42 iff the symbol's address follows its data.
    // Two functions with FDEs, _start's first in .eh_frame, for the scripted .eh_frame_hdr tests (#5201): a script that
    // places .text.helper first puts helper below _start, so the header's table is sorted out of .eh_frame's order.
    [FOREIGN_DRIVER_TEST_SCRIPT_UNWIND] = {
        .name = "fdriver_script_unwind",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                ".cfi_startproc\ncall helper\nmov $42,%edi\nmov $60,%eax\nsyscall\n.cfi_endproc\n.size _start,.-_start\n"
                ".section .text.helper,\"ax\",@progbits\n.globl helper\n.type helper,@function\nhelper:\n"
                ".cfi_startproc\nnop\nret\n.cfi_endproc\n.size helper,.-helper\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_EMPTY_ORPHAN] = {
        .name = "fdriver_empty_orphan",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "lea orphan_data(%rip),%rax\nlea orphan_end(%rip),%rcx\nmov $19,%edi\nmov $42,%edx\ncmp %rax,%rcx\ncmovae %edx,%edi\n"
                "mov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".data\n.globl orphan_data\norphan_data:\n.quad 7\n"
                ".section .tm_clone_table,\"aw\",@progbits\n.globl orphan_end\norphan_end:\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_NOTE] = {
        .name = "fdriver_note",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $1,%edi\nlea driver_note(%rip),%rax\ntest %rax,%rax\nje 1f\nmov 4(%rax),%edi\n1:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.fdriver,\"a\",@note\n.globl driver_note\ndriver_note:\n.long 1\n.long 42\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // --defsym's pair (#5034): _start exits with the (absolute) symbol's low byte.
    [FOREIGN_DRIVER_TEST_DEFSYM_MAIN] = {
        .name = "fdriver_defsym_main",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $driver_defsymmed,%edi\nmov $60,%eax\nsyscall\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_DEFSYM_LIB] = {
        .name = "fdriver_defsym_lib",
        .text = ".section .data\n.globl driver_defsymmed\n.type driver_defsymmed,@object\ndriver_defsymmed:\n.byte 1\n"
                ".size driver_defsymmed,1\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // The TLS mismatch and discarded-COMDAT pairs (#5037): a TLS definition and its plain reference, a plain
    // definition and its TLS reference, and a COMDAT group whose second copy a kept section references.
    [FOREIGN_DRIVER_TEST_TLSDEF] = {
        .name = "fdriver_tlsdef",
        .text = ".section .tbss,\"awT\",@nobits\n.globl driver_tlsvar\ndriver_tlsvar:\n.zero 4\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_TLSREF_PLAIN] = {
        .name = "fdriver_tlsref_plain",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "movl driver_tlsvar(%rip),%eax\nmov $60,%eax\nxor %edi,%edi\nsyscall\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_PLAINDEF] = {
        .name = "fdriver_plaindef",
        .text = ".section .data\n.globl driver_plainvar\ndriver_plainvar:\n.long 0\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_TLSREF] = {
        .name = "fdriver_tlsref",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "movq driver_plainvar@gottpoff(%rip),%rax\nmov $60,%eax\nxor %edi,%edi\nsyscall\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_COMDAT_ONE] = {
        .name = "fdriver_comdat_one",
        .text = ".section .text.driver_dup,\"axG\",@progbits,driver_dup,comdat\n.globl driver_dup\ndriver_dup:\nret\n"
                ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\ncall driver_dup\nmov $60,%eax\nxor %edi,%edi\nsyscall\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_COMDAT_TWO] = {
        .name = "fdriver_comdat_two",
        .text = ".section .text.driver_dup,\"axG\",@progbits,driver_dup,comdat\n.globl driver_dup\ndriver_dup:\nret\ndriver_helper:\nret\n"
                ".section .text,\"ax\",@progbits\n.globl driver_use_helper\n.type driver_use_helper,@function\ndriver_use_helper:\ncall driver_helper\nret\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // An ABS64 fixup in .text to its own data (#5034): refused in a shared link until -z notext takes it.
    [FOREIGN_DRIVER_TEST_TEXTREL] = {
        .name = "fdriver_textrel",
        .text = ".text\n.globl driver_textrel\n.type driver_textrel,@function\ndriver_textrel:\n.quad driver_textdata\n"
                ".section .data\n.globl driver_textdata\ndriver_textdata:\n.quad 5\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // --wrap's pair (#5034): _start exits with wrap(value) + value, the wrapper adding 100 to the real one.
    [FOREIGN_DRIVER_TEST_WRAP_MAIN] = {
        .name = "fdriver_wrap_main",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call driver_wrapped\nmov %eax,%ebx\ncall __real_driver_wrapped\nadd %ebx,%eax\nmov %eax,%edi\nmov $60,%eax\nsyscall\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_WRAP_LIB] = {
        .name = "fdriver_wrap_lib",
        .text = ".text\n.globl driver_wrapped\n.type driver_wrapped,@function\ndriver_wrapped:\nmov $10,%eax\nret\n"
                ".globl __wrap_driver_wrapped\n.type __wrap_driver_wrapped,@function\n__wrap_driver_wrapped:\n"
                "push %rbx\ncall __real_driver_wrapped\nadd $100,%eax\npop %rbx\nret\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_DEAD] = {
        .name = "fdriver_dead",
        .text = ".section .text.dead,\"ax\",@progbits\n.globl driver_dead\n.type driver_dead,@function\ndriver_dead:\n"
                ".cfi_startproc\ncall driver_missing\nret\n.cfi_endproc\n.size driver_dead,.-driver_dead\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_CALL] = {
        .name = "fdriver_call",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                ".cfi_startproc\ncall driver_pick@PLT\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.cfi_endproc\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // Both calls must resolve: pick comes from the scoped archive, unused from its DSO with no archive substitute.
    [FOREIGN_DRIVER_TEST_SCOPED_CALL] = {
        .name = "fdriver_scoped_call",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call driver_pick@PLT\nmov %eax,%ebx\ncall driver_unused@PLT\nadd %ebx,%eax\n"
                "mov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_FIRST] = {
        .name = "fdriver_first",
        .text = ".text\n.globl driver_pick\n.type driver_pick,@function\ndriver_pick:\nmov $42,%eax\nret\n.size driver_pick,.-driver_pick\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_SECOND] = {
        .name = "fdriver_second",
        .text = ".text\n.globl driver_pick\n.type driver_pick,@function\ndriver_pick:\nmov $19,%eax\nret\n.size driver_pick,.-driver_pick\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_POISON] = {
        .name = "fdriver_poison",
        .text = ".text\n.globl driver_poison\n.type driver_poison,@function\ndriver_poison:\ncall driver_missing\nret\n.size driver_poison,.-driver_poison\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_UNUSED] = {
        .name = "fdriver_unused",
        .text = ".text\n.globl driver_unused\n.type driver_unused,@function\ndriver_unused:\nmov $7,%eax\nret\n.size driver_unused,.-driver_unused\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_STRINGS] = {
        .name = "fdriver_strings",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $1,%edi\nmov driver_string_a@GOTPCREL(%rip),%rax\nmov driver_string_b@GOTPCREL(%rip),%rcx\n"
                "lea driver_string_pointers(%rip),%r8\ncmp (%r8),%rax\njne 1f\ncmp 8(%r8),%rcx\njne 1f\n"
                "cmpb $100,(%rax)\njne 1f\ncmpb $100,(%rcx)\njne 1f\nmov $42,%edi\n1: mov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .rodata.driver,\"aMS\",@progbits,1\n.globl driver_string_a\n.type driver_string_a,@object\ndriver_string_a:\n"
                ".asciz \"driver duplicate string\"\n.size driver_string_a,.-driver_string_a\n"
                ".globl driver_string_b\n.type driver_string_b,@object\ndriver_string_b:\n"
                ".asciz \"driver duplicate string\"\n.size driver_string_b,.-driver_string_b\n"
                ".data\n.balign 8\ndriver_string_pointers:\n.quad driver_string_a,driver_string_b\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_STRINGS_PC] = {
        .name = "fdriver_strings_pc",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $1,%edi\nlea driver_string_a(%rip),%rax\nlea driver_string_b(%rip),%rcx\n"
                "lea driver_string_pointers(%rip),%r8\ncmp (%r8),%rax\njne 1f\ncmp 8(%r8),%rcx\njne 1f\n"
                "cmpb $100,(%rax)\njne 1f\ncmpb $100,(%rcx)\njne 1f\nmov $42,%edi\n1: mov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .rodata.driver,\"aMS\",@progbits,1\n.globl driver_string_a\n.type driver_string_a,@object\ndriver_string_a:\n"
                ".asciz \"driver duplicate string\"\n.size driver_string_a,.-driver_string_a\n"
                ".globl driver_string_b\n.type driver_string_b,@object\ndriver_string_b:\n"
                ".asciz \"driver duplicate string\"\n.size driver_string_b,.-driver_string_b\n"
                ".data\n.balign 8\ndriver_string_pointers:\n.quad driver_string_a,driver_string_b\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_MAIN] = {
        .name = "fdriver_main",
        .text = ".text\n.globl main\n.type main,@function\nmain:\nmov $42,%eax\nret\n.size main,.-main\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_OPTION_NAMES] = {
        .name = "fdriver_option_names",
        .text = ".section .text.option_a,\"ax\",@progbits\n.globl \"--gc-sections\"\n.type \"--gc-sections\",@function\n\"--gc-sections\":\nmov $0x13ab47e1,%eax\nret\n"
                ".section .text.option_b,\"ax\",@progbits\n.globl \"--scalar\"\n.type \"--scalar\",@function\n\"--scalar\":\nmov $0x35cd68f2,%eax\nret\n"
                ".section .text.option_c,\"ax\",@progbits\n.globl \"-s\"\n.type \"-s\",@function\n\"-s\":\nmov $11,%eax\nret\n"
                ".section .text.option_d,\"ax\",@progbits\n.globl \"--strip-all\"\n.type \"--strip-all\",@function\n\"--strip-all\":\nmov $13,%eax\nret\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    [FOREIGN_DRIVER_TEST_ABSOLUTE] = {
        .name = "fdriver_absolute",
        .text = ".globl driver_pick\n.set driver_pick,0x7fff000000000000\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // A program without libc whose _start calls an IFUNC, which returns 42, through its stub: nothing applies the
    // stub's IRELATIVE relocation, and a static link refuses it (the next five too, but where they say otherwise).
    [FOREIGN_DRIVER_TEST_IFUNC] = {
        .name = "fdriver_ifunc",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call driver_ifunc\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".text\n.type driver_ifunc_one,@function\ndriver_ifunc_one:\nmov $42,%eax\nret\n.size driver_ifunc_one,.-driver_ifunc_one\n"
                ".globl driver_ifunc\n.type driver_ifunc,@gnu_indirect_function\ndriver_ifunc:\nlea driver_ifunc_one(%rip),%rax\nret\n"
                ".size driver_ifunc,.-driver_ifunc\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // The same with a pointer to __rela_iplt_start that nothing reads (#405's review): the name's mention isn't startup.
    [FOREIGN_DRIVER_TEST_IFUNC_INERT] = {
        .name = "fdriver_ifunc_inert",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call driver_ifunc\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".data\n.quad __rela_iplt_start\n"
                ".text\n.type driver_ifunc_one,@function\ndriver_ifunc_one:\nmov $42,%eax\nret\n.size driver_ifunc_one,.-driver_ifunc_one\n"
                ".globl driver_ifunc\n.type driver_ifunc,@gnu_indirect_function\ndriver_ifunc:\nlea driver_ifunc_one(%rip),%rax\nret\n"
                ".size driver_ifunc,.-driver_ifunc\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // ... and with one to _DYNAMIC, for a static PIE.
    [FOREIGN_DRIVER_TEST_IFUNC_INERT_DYNAMIC] = {
        .name = "fdriver_ifunc_inert_dynamic",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call driver_ifunc\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".data\n.quad _DYNAMIC\n"
                ".text\n.type driver_ifunc_one,@function\ndriver_ifunc_one:\nmov $42,%eax\nret\n.size driver_ifunc_one,.-driver_ifunc_one\n"
                ".globl driver_ifunc\n.type driver_ifunc,@gnu_indirect_function\ndriver_ifunc:\nlea driver_ifunc_one(%rip),%rax\nret\n"
                ".size driver_ifunc,.-driver_ifunc\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // The same, whose _start first applies the IRELATIVE relocations between __rela_iplt_start and __rela_iplt_end
    // (each slot at its r_offset gets what the resolver at its r_addend returns), as libc.a's startup applies them: a
    // static executable takes it with --startup-applies-irelative, and refuses it without.
    [FOREIGN_DRIVER_TEST_IFUNC_APPLIED] = {
        .name = "fdriver_ifunc_applied",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "lea __rela_iplt_start(%rip),%rbx\nlea __rela_iplt_end(%rip),%r12\n1: cmp %r12,%rbx\njae 2f\n"
                "mov 16(%rbx),%rax\ncall *%rax\nmov (%rbx),%rcx\nmov %rax,(%rcx)\nadd $24,%rbx\njmp 1b\n"
                "2: call driver_ifunc\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".text\n.type driver_ifunc_one,@function\ndriver_ifunc_one:\nmov $42,%eax\nret\n.size driver_ifunc_one,.-driver_ifunc_one\n"
                ".globl driver_ifunc\n.type driver_ifunc,@gnu_indirect_function\ndriver_ifunc:\nlea driver_ifunc_one(%rip),%rax\nret\n"
                ".size driver_ifunc,.-driver_ifunc\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // A static PIE's: its _start finds .rela.dyn through _DYNAMIC (DT_RELA and DT_RELASZ) and applies each RELATIVE
    // relocation (the place gets the base plus the addend) and each IRELATIVE one (what the resolver at the base plus
    // the addend returns), the base being the ELF header's address, as libc.a's _dl_relocate_static_pie does; a static
    // PIE takes it with --startup-applies-irelative.
    [FOREIGN_DRIVER_TEST_IFUNC_PIE_APPLIED] = {
        .name = "fdriver_ifunc_pie_applied",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "lea __ehdr_start(%rip),%r15\nlea _DYNAMIC(%rip),%rbx\nxor %r12d,%r12d\nxor %r13d,%r13d\n"
                "1: mov (%rbx),%rax\ntest %rax,%rax\nje 3f\ncmp $7,%rax\njne 2f\nmov 8(%rbx),%r12\n"
                "2: cmp $8,%rax\njne 4f\nmov 8(%rbx),%r13\n4: add $16,%rbx\njmp 1b\n"
                "3: add %r15,%r12\nlea (%r12,%r13),%r13\n"
                "5: cmp %r13,%r12\njae 7f\nmov 8(%r12),%eax\nmov (%r12),%rdi\nadd %r15,%rdi\nmov 16(%r12),%rsi\nadd %r15,%rsi\n"
                "cmp $8,%eax\njne 6f\nmov %rsi,(%rdi)\njmp 8f\n"
                "6: cmp $37,%eax\njne 8f\nmov %rdi,%r14\ncall *%rsi\nmov %rax,(%r14)\n"
                "8: add $24,%r12\njmp 5b\n"
                "7: call driver_ifunc\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".text\n.type driver_ifunc_one,@function\ndriver_ifunc_one:\nmov $42,%eax\nret\n.size driver_ifunc_one,.-driver_ifunc_one\n"
                ".globl driver_ifunc\n.type driver_ifunc,@gnu_indirect_function\ndriver_ifunc:\nlea driver_ifunc_one(%rip),%rax\nret\n"
                ".size driver_ifunc,.-driver_ifunc\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // main, which glibc's startup calls, returning what an IFUNC returns (42) through its stub
    // (foreign_driver_test_startup).
    [FOREIGN_DRIVER_TEST_IFUNC_MAIN] = {
        .name = "fdriver_ifunc_main",
        .text = ".text\n.globl main\n.type main,@function\nmain:\nsub $8,%rsp\ncall driver_ifunc\nadd $8,%rsp\nret\n.size main,.-main\n"
                ".text\n.type driver_ifunc_one,@function\ndriver_ifunc_one:\nmov $42,%eax\nret\n.size driver_ifunc_one,.-driver_ifunc_one\n"
                ".globl driver_ifunc\n.type driver_ifunc,@gnu_indirect_function\ndriver_ifunc:\nlea driver_ifunc_one(%rip),%rax\nret\n"
                ".size driver_ifunc,.-driver_ifunc\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // A _start of its own in crt1.o's place, which calls an IFUNC with nothing applying its relocation and mentions
    // __libc_start_main only in data (#405's second review), with crt1.o's empty _dl_relocate_static_pie and
    // _dl_relocate_static_pie_ifunc: libc.a's __libc_start_main joins and refers to __rela_iplt_start, but never runs.
    [FOREIGN_DRIVER_TEST_INERT_START] = {
        .name = "fdriver_inert_start",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call driver_ifunc\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".globl _dl_relocate_static_pie\n.type _dl_relocate_static_pie,@function\n_dl_relocate_static_pie:\nret\n"
                ".size _dl_relocate_static_pie,.-_dl_relocate_static_pie\n"
                ".globl _dl_relocate_static_pie_ifunc\n.type _dl_relocate_static_pie_ifunc,@function\n_dl_relocate_static_pie_ifunc:\nret\n"
                ".size _dl_relocate_static_pie_ifunc,.-_dl_relocate_static_pie_ifunc\n"
                ".data\n.balign 8\n.quad __libc_start_main\n"
                ".text\n.type driver_ifunc_one,@function\ndriver_ifunc_one:\nmov $42,%eax\nret\n.size driver_ifunc_one,.-driver_ifunc_one\n"
                ".globl driver_ifunc\n.type driver_ifunc,@gnu_indirect_function\ndriver_ifunc:\nlea driver_ifunc_one(%rip),%rax\nret\n"
                ".size driver_ifunc,.-driver_ifunc\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // ... and in rcrt1.o's place, without them, as rcrt1.o has none: libc.a's _dl_relocate_static_pie joins too, and
    // refers to _DYNAMIC.
    [FOREIGN_DRIVER_TEST_INERT_START_PIE] = {
        .name = "fdriver_inert_start_pie",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call driver_ifunc\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".data\n.balign 8\n.quad __libc_start_main\n"
                ".text\n.type driver_ifunc_one,@function\ndriver_ifunc_one:\nmov $42,%eax\nret\n.size driver_ifunc_one,.-driver_ifunc_one\n"
                ".globl driver_ifunc\n.type driver_ifunc,@gnu_indirect_function\ndriver_ifunc:\nlea driver_ifunc_one(%rip),%rax\nret\n"
                ".size driver_ifunc,.-driver_ifunc\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // A __libc_start_main of its own, which calls main and exits with its result, applying nothing, and mentions the
    // names libc.a's refers to.
    [FOREIGN_DRIVER_TEST_OWN_LIBC_START] = {
        .name = "fdriver_own_libc_start",
        .text = ".text\n.globl __libc_start_main\n.type __libc_start_main,@function\n__libc_start_main:\n"
                "call *%rdi\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size __libc_start_main,.-__libc_start_main\n"
                ".weak __rela_iplt_start\n.weak __rela_iplt_end\n"
                ".data\n.balign 8\n.quad __rela_iplt_start,__rela_iplt_end,_dl_relocate_static_pie\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A static PIE's _dl_relocate_static_pie and _dl_relocate_static_pie_ifunc of its own, which mention _DYNAMIC and
    // apply nothing: with them, a static PIE needs nothing of libc.a's (whose libc-start.o, which libc.a's relocator
    // needs, defines __libc_start_main too).
    [FOREIGN_DRIVER_TEST_OWN_RELOCATOR] = {
        .name = "fdriver_own_relocator",
        .text = ".text\n.globl _dl_relocate_static_pie\n.type _dl_relocate_static_pie,@function\n_dl_relocate_static_pie:\nret\n"
                ".size _dl_relocate_static_pie,.-_dl_relocate_static_pie\n"
                ".globl _dl_relocate_static_pie_ifunc\n.type _dl_relocate_static_pie_ifunc,@function\n_dl_relocate_static_pie_ifunc:\nret\n"
                ".size _dl_relocate_static_pie_ifunc,.-_dl_relocate_static_pie_ifunc\n"
                ".data\n.balign 8\n.quad _DYNAMIC\n.section .note.GNU-stack,\"\",@progbits\n",
    },
    // A slim GCC LTO object: .gnu.lto_* sections only its plugin can link, marked by the common symbol GCC defines
    // only where the ordinary sections carry no code (buster#5032).
    [FOREIGN_DRIVER_TEST_LTO] = {
        .name = "fdriver_lto",
        .text = ".section .gnu.lto_.opts,\"\",@progbits\n.byte 1\n"
                ".section .llvm.lto,\"\",@progbits\n.byte 2\n"
                ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".comm __gnu_lto_slim,1\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // The first plugin section wins even when another producer's marker follows it in the same batch.
    [FOREIGN_DRIVER_TEST_LTO_LLVM] = {
        .name = "fdriver_lto_llvm",
        .text = ".section .llvm.lto,\"\",@progbits\n.byte 1\n"
                ".section .gnu.lto_.opts,\"\",@progbits\n.byte 2\n"
                ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".comm __gnu_lto_slim,1\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A slim .gnu.lto_* member of an archive, which defines the function the call below needs.
    [FOREIGN_DRIVER_TEST_LTO_FUNCTION] = {
        .name = "fdriver_lto_function",
        .text = ".section .gnu.lto_.opts,\"\",@progbits\n.byte 1\n"
                ".text\n.globl driver_lto\n.type driver_lto,@function\ndriver_lto:\nmov $42,%eax\nret\n.size driver_lto,.-driver_lto\n"
                ".comm __gnu_lto_slim,1\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A fat LTO object: SHF_EXCLUDE .gnu.lto_* and .llvm.lto sections beside ordinary code and no slim marker, so it
    // links from the ordinary sections (buster#5032).
    [FOREIGN_DRIVER_TEST_LTO_FAT] = {
        .name = "fdriver_lto_fat",
        .text = ".section .gnu.lto_.opts,\"e\",@progbits\n.byte 1\n"
                ".section .llvm.lto,\"e\",@progbits\n.byte 2\n"
                ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "mov $42,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A fat .gnu.lto_* member of an archive, defining the function the call above needs.
    [FOREIGN_DRIVER_TEST_LTO_FAT_FUNCTION] = {
        .name = "fdriver_lto_fat_function",
        .text = ".section .gnu.lto_.opts,\"e\",@progbits\n.byte 1\n"
                ".text\n.globl driver_lto\n.type driver_lto,@function\ndriver_lto:\nmov $42,%eax\nret\n.size driver_lto,.-driver_lto\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    // A caller that makes the archive load that member.
    [FOREIGN_DRIVER_TEST_LTO_CALL] = {
        .name = "fdriver_lto_call",
        .text = ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                "call driver_lto\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
};

typedef struct ForeignDriverTestFiles ForeignDriverTestFiles;
struct ForeignDriverTestFiles
{
    ForeignTestPath objects[FOREIGN_DRIVER_TEST_FIXTURES];
    char* first;
    char* second;
    char* poison;
    char* entry;
    char* alternate;
    char* options;
    char* choice;
    ForeignTestPath needed;
    ForeignTestPath unused;
    ForeignTestPath choice_library;
    // Two libraries by one soname, libfdriver_clash.so, each in a directory of its own (#4194): the first exports
    // driver_unused, the second driver_pick.
    ForeignTestPath clash[2];
    // An object of _start and twice BUSTER_FOREIGN_DRIVER_LANE_BYTES of data, whose bytes pay for lanes by default (#594).
    ForeignTestPath large;
};

static bool foreign_driver_test_compile(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    bool ready = true;
    for (uint32_t f = 0; f < FOREIGN_DRIVER_TEST_FIXTURES; f += 1)
    {
        const ForeignDriverTestSource* fixture = &foreign_driver_test_sources[f];
        ForeignTestPath source;
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(source, sizeof(source), "%s/%s.S", directory, fixture->name);
        snprintf(files->objects[f], sizeof(files->objects[f]), "%s/%s.o", directory, fixture->name);
        snprintf(output, sizeof(output), "%s/%s_compile.out", directory, fixture->name);
        snprintf(errors, sizeof(errors), "%s/%s_compile.err", directory, fixture->name);
        char* arguments[] = {
            (char*)BUSTER_TEST_CC,
            (char*)"-c",
            (char*)"-fPIC",
            source,
            (char*)"-o",
            files->objects[f],
            0,
        };
        const bool made = foreign_test_write(source, fixture->text, strlen(fixture->text)) && test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, made, "assemble original driver fixture", fixture->name);
        ready = ready && made;
    }
    if (ready)
    {
        const char* first[] = {
            "fdriver_first.o",
        };
        const char* second[] = {
            "fdriver_second.o",
        };
        const char* poison[] = {
            "fdriver_poison.o",
        };
        const char* entry[] = {
            "fdriver_start.o",
        };
        const char* alternate[] = {
            "fdriver_entry.o",
        };
        const char* options[] = {
            "fdriver_option_names.o",
        };
        files->first = foreign_test_archive(directory, "libfdriver_pick.a", first, BUSTER_ARRAY_LENGTH(first), false, arena);
        files->second = foreign_test_archive(directory, "libfdriver_second.a", second, BUSTER_ARRAY_LENGTH(second), false, arena);
        files->poison = foreign_test_archive(directory, "libfdriver_poison.a", poison, BUSTER_ARRAY_LENGTH(poison), false, arena);
        files->entry = foreign_test_archive(directory, "libfdriver_entry.a", entry, BUSTER_ARRAY_LENGTH(entry), false, arena);
        files->alternate = foreign_test_archive(directory, "libfdriver_alternate.a", alternate, BUSTER_ARRAY_LENGTH(alternate), false, arena);
        files->options = foreign_test_archive(directory, "libfdriver_options.a", options, BUSTER_ARRAY_LENGTH(options), false, arena);
        files->choice = foreign_test_archive(directory, "libfdriver_choice.a", second, BUSTER_ARRAY_LENGTH(second), false, arena);
        ready = files->first != 0 && files->second != 0 && files->poison != 0 && files->entry != 0 && files->alternate != 0 && files->options != 0 && files->choice != 0;
        foreign_test_expect(tally, ready, "write original driver archives", 0);
    }
    for (uint32_t d = 0; ready && d < 3; d += 1)
    {
        ForeignTestPath output;
        ForeignTestPath errors;
        char* library = d == 0 ? files->needed : d == 1 ? files->unused : files->choice_library;
        const char* basename = d == 0 ? "pick" : d == 1 ? "unused" : "choice";
        char soname[64];
        snprintf(library, BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/libfdriver_%s.so", directory, basename);
        snprintf(soname, sizeof(soname), "-Wl,-soname,libfdriver_%s.so", basename);
        snprintf(output, sizeof(output), "%s/fdriver_dso_%u.out", directory, d);
        snprintf(errors, sizeof(errors), "%s/fdriver_dso_%u.err", directory, d);
        char* arguments[] = {
            (char*)BUSTER_TEST_CC,
            (char*)"-shared",
            (char*)"-nostdlib",
            soname,
            files->objects[d == 1 ? FOREIGN_DRIVER_TEST_UNUSED : FOREIGN_DRIVER_TEST_FIRST],
            (char*)"-o",
            library,
            0,
        };
        ready = test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, ready, "link original driver DSO", library);
    }
    for (uint32_t k = 0; ready && k < 2; k += 1)
    {
        ForeignTestPath library_directory;
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(library_directory, sizeof(library_directory), "%s/fdriver_clash_%c", directory, k == 0 ? 'a' : 'b');
        snprintf(files->clash[k], sizeof(files->clash[k]), "%s/libfdriver_clash.so", library_directory);
        snprintf(output, sizeof(output), "%s/fdriver_clash_%u.out", directory, k);
        snprintf(errors, sizeof(errors), "%s/fdriver_clash_%u.err", directory, k);
        char* arguments[] = {
            (char*)BUSTER_TEST_CC,
            (char*)"-shared",
            (char*)"-nostdlib",
            (char*)"-Wl,-soname,libfdriver_clash.so",
            files->objects[k == 0 ? FOREIGN_DRIVER_TEST_UNUSED : FOREIGN_DRIVER_TEST_FIRST],
            (char*)"-o",
            files->clash[k],
            0,
        };
        ready = (mkdir(library_directory, 0755) == 0 || errno == EEXIST) && test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, ready, "link a driver DSO by another's soname", files->clash[k]);
    }
    // A script that names libfdriver_pick.so by a link whose name has spaces, in double quotes (#4199).
    if (ready)
    {
        ForeignTestPath spaced;
        ForeignTestPath script;
        static const char text[] = "/* the name is one word */ INPUT ( \"libfdriver pick spaced.so\" )\n";
        snprintf(spaced, sizeof(spaced), "%s/libfdriver pick spaced.so", directory);
        snprintf(script, sizeof(script), "%s/libfdriver_quoted.so", directory);
        ready = (symlink("libfdriver_pick.so", spaced) == 0 || errno == EEXIST) && foreign_test_write(script, text, sizeof(text) - 1);
        foreign_test_expect(tally, ready, "write a script that quotes a name with spaces", script);
    }
    return ready;
}

static bool foreign_driver_test_same(String8 left, String8 right)
{
    return left.pointer != 0 && right.pointer != 0 && left.length == right.length && memcmp(left.pointer, right.pointer, left.length) == 0;
}

// Execute the output path directly: env would parse a path containing '=' as another assignment. Borrow every
// inherited entry except LD_LIBRARY_PATH, replacing all its occurrences without changing the process environment.
// Returns the exit status, or -1, as test_run_status does, with how the run ended in `run`.
static int foreign_driver_test_run_status(const char* directory, const char* executable, const char* output, const char* errors, Arena* arena, TestRun* run)
{
    const uint64_t saved = arena->length;
    char library_path[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
    const int length = snprintf(library_path, sizeof(library_path), "LD_LIBRARY_PATH=%s", directory);
    uint64_t count = 0;
    for (char** entry = environ; entry != 0 && *entry != 0; entry += 1)
    {
        count += 1;
    }
    char** environment = length >= 0 && (uint64_t)length < sizeof(library_path) ? BUSTER_ARENA_PUSH_ARRAY(arena, char*, count + 2) : 0;
    int result = -1;
    if (environment != 0)
    {
        uint64_t used = 0;
        for (uint64_t i = 0; i < count; i += 1)
        {
            if (strncmp(environ[i], "LD_LIBRARY_PATH=", sizeof("LD_LIBRARY_PATH=") - 1) != 0)
            {
                environment[used] = environ[i];
                used += 1;
            }
        }
        environment[used] = library_path;
        environment[used + 1] = 0;
        char* arguments[] = { (char*)executable, 0 };
        result = test_run_status(arguments, output, errors, environment, run);
    }
    else
    {
        *run = (TestRun){
            .spawn_error = ENOMEM,
        };
    }
    arena_pop_to(arena, saved);
    return result;
}

static int foreign_driver_test_run(const char* directory, const char* executable, const char* output, const char* errors, Arena* arena)
{
    TestRun run;
    return foreign_driver_test_run_status(directory, executable, output, errors, arena, &run);
}

// How `run` ended, into `text`: the spawn's error, waitpid's, the timeout, the signal or the exit status, and then the
// first line of what the program wrote to the file at `errors`, read from `arena` (and popped), if it wrote any.
static void foreign_driver_test_describe(const TestRun* run, const char* errors, Arena* arena, char* text, uint64_t capacity)
{
    int length = 0;
    if (run->spawn_error != 0)
    {
        length = snprintf(text, capacity, "spawn error %d (%s)", run->spawn_error, strerror(run->spawn_error));
    }
    else if (run->wait_error != 0)
    {
        length = snprintf(text, capacity, "waitpid error %d (%s)", run->wait_error, strerror(run->wait_error));
    }
    else if (run->timed_out)
    {
        length = snprintf(text, capacity, "still running after %u s, killed", (unsigned)BUSTER_TEST_RUN_SECONDS);
    }
    else if (WIFSIGNALED(run->status))
    {
        length = snprintf(text, capacity, "killed by signal %d (%s)", WTERMSIG(run->status), strsignal(WTERMSIG(run->status)));
    }
    else
    {
        length = snprintf(text, capacity, "exit status %d", WIFEXITED(run->status) ? WEXITSTATUS(run->status) : -1);
    }
    const uint64_t saved = arena->length;
    const String8 printed = foreign_test_read(arena, errors);
    const uint64_t used = length > 0 && (uint64_t)length < capacity ? (uint64_t)length : capacity - 1;
    if (run->spawn_error == 0 && printed.pointer != 0 && printed.length != 0)
    {
        const int line = (int)strcspn(printed.pointer, "\n");
        snprintf(text + used, capacity - used, ", stderr: %.*s", line < 160 ? line : 160, printed.pointer);
    }
    arena_pop_to(arena, saved);
}

// Where `ready`, runs the program at `executable` (foreign_driver_test_run, with its stdout and stderr in the files
// at `output` and `errors`) and expects it to exit with 42. A failed run's detail is `name` and how the run ended
// (foreign_driver_test_describe), so that a failure seen once, in a merge queue's candidate, says which way it failed.
static void foreign_driver_test_expect_runs(ForeignTestTally* tally, bool ready, const char* what, const char* name, const char* directory, const char* executable, const char* output, const char* errors, Arena* arena)
{
    TestRun run = { 0 };
    const int status = ready ? foreign_driver_test_run_status(directory, executable, output, errors, arena, &run) : -1;
    char detail[BUSTER_FOREIGN_TEST_PATH_BYTES + 512];
    char how[384];
    if (!ready)
    {
        snprintf(how, sizeof(how), "not run: what it needs failed before it");
    }
    else
    {
        foreign_driver_test_describe(&run, errors, arena, how, sizeof(how));
    }
    snprintf(detail, sizeof(detail), "%s: %s", name, how);
    foreign_test_expect(tally, status == 42, what, detail);
}

// Runs link-foreign's command line `arguments` (from /proc/self/exe) with stdout and stderr in the files at `output` and
// `errors` and the null-terminated `environment`, for up to BUSTER_TEST_RUN_SECONDS, as
// test_run_environment does, but traced: stopped at the start of its exit (PTRACE_O_TRACEEXIT), before its
// address space goes, it waits while the program at `executable` runs (foreign_driver_test_run_status, with its stdout
// and stderr in the files at `exit_output` and `exit_errors`) into `run`, and then ends. Returns the command's exit
// status, or -1 if it couldn't start, was killed by a signal or ran out of time; `run` holds ECHILD as its spawn's error
// if the command never stopped at its exit (as where the kernel refuses to trace it). That run finds the output closed
// only if the command closed it before its exit: a run after the command's end finds it closed whenever nothing else
// holds the command's address space as it exits, which is nearly always (#5055).
static int foreign_driver_test_link_traced(char* const* arguments, const char* output, const char* errors, char* const* environment, const char* directory, const char* executable, const char* exit_output, const char* exit_errors, Arena* arena, TestRun* run)
{
    *run = (TestRun){
        .spawn_error = ECHILD,
    };
    int result = -1;
    const pid_t child = fork();
    if (child == 0)
    {
        // Only what a child of a process with other threads may call before its exec.
        const int out = open(output, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        const int err = open(errors, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (out >= 0 && err >= 0 && dup2(out, 1) == 1 && dup2(err, 2) == 2 && ptrace(PTRACE_TRACEME, 0, 0, 0) == 0)
        {
            execve(arguments[0], arguments, environment);
        }
        _exit(127);
    }
    // The exec's stop, then the exit's, and the end; any other stop is a signal, which goes on to the command.
    int status = 0;
    const bool stopped = child > 0 && waitpid(child, &status, 0) == child && WIFSTOPPED(status);
    bool traced = stopped && ptrace(PTRACE_SETOPTIONS, child, 0, (void*)(intptr_t)(PTRACE_O_TRACEEXIT | PTRACE_O_EXITKILL)) == 0;
    int forwarded = 0;
    bool ended = false;
    uint64_t milliseconds = 0;
    const struct timespec pause = {
        .tv_sec = 0,
        .tv_nsec = 1000000,
    };
    while (traced && !ended && milliseconds < 1000ull * BUSTER_TEST_RUN_SECONDS)
    {
        traced = ptrace(PTRACE_CONT, child, 0, (void*)(intptr_t)forwarded) == 0;
        forwarded = 0;
        pid_t waited = 0;
        while (traced && waited == 0 && milliseconds < 1000ull * BUSTER_TEST_RUN_SECONDS)
        {
            waited = waitpid(child, &status, WNOHANG);
            if (waited < 0 && errno == EINTR)
            {
                waited = 0;
            }
            if (waited == 0)
            {
                nanosleep(&pause, 0);
                milliseconds += 1;
            }
        }
        traced = traced && waited == child;
        ended = traced && (WIFEXITED(status) || WIFSIGNALED(status));
        if (ended)
        {
            result = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        }
        else if (traced && status >> 8 == (SIGTRAP | (PTRACE_EVENT_EXIT << 8)))
        {
            foreign_driver_test_run_status(directory, executable, exit_output, exit_errors, arena, run);
        }
        else if (traced)
        {
            forwarded = WSTOPSIG(status) == SIGTRAP ? 0 : WSTOPSIG(status);
        }
    }
    // A command that stopped but didn't end in time, or that the trace lost, is ended here; one that never stopped (its
    // exec or its trace failed) has gone.
    if (stopped && !ended)
    {
        kill(child, SIGKILL);
        waitpid(child, &status, 0);
    }
    return result;
}

// A failed invocation must exit normally, issue a diagnostic, and preserve the old output byte for byte. A signal,
// timeout or spawn failure is reported as -1 by test_run and must never pass as an expected refusal.
// output_option uses the literal placeholders -oFILE and --output=FILE for the two joined spellings.
// A scripted image's .eh_frame_hdr (#5201): 4-aligned under a PT_GNU_EH_FRAME of its own extent, version 1 with GNU ld's
// encodings, pointing at .eh_frame, and indexing `count` FDEs whose initial locations are `locations` (ascending): each
// entry names an FDE inside .eh_frame whose own pc_begin (pc-relative sdata4, as gas writes it) is the entry's location.
static bool foreign_driver_test_eh_frame_hdr(String8 bytes, const uint64_t* locations, uint32_t count)
{
    const ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
    const Elf64_Shdr* header = image.valid ? executable_test_section(&image, ".eh_frame_hdr") : 0;
    const Elf64_Shdr* frames = image.valid ? executable_test_section(&image, ".eh_frame") : 0;
    const Elf64_Phdr* segment = image.valid ? executable_test_segment(&image, PT_GNU_EH_FRAME) : 0;
    bool result = header != 0 && frames != 0 && segment != 0 && header->sh_type == SHT_PROGBITS && header->sh_addralign >= 4 && header->sh_addr % 4 == 0 &&
                  header->sh_size >= 12 + 8 * (uint64_t)count && header->sh_offset + header->sh_size <= bytes.length &&
                  frames->sh_offset + frames->sh_size <= bytes.length && segment->p_vaddr == header->sh_addr && segment->p_offset == header->sh_offset &&
                  segment->p_filesz == header->sh_size && segment->p_memsz == header->sh_size;
    const uint8_t* table = result ? (const uint8_t*)bytes.pointer + header->sh_offset : 0;
    int32_t pointer = 0;
    uint32_t entries = 0;
    if (result)
    {
        memcpy(&pointer, table + 4, sizeof(pointer));
        memcpy(&entries, table + 8, sizeof(entries));
        result = table[0] == 1 && table[1] == 0x1b && table[2] == 0x03 && table[3] == 0x3b && header->sh_addr + 4 + (uint64_t)(int64_t)pointer == frames->sh_addr &&
                 entries == count;
    }
    for (uint32_t i = 0; result && i < count; i += 1)
    {
        int32_t location = 0;
        int32_t fde = 0;
        memcpy(&location, table + 12 + 8 * (uint64_t)i, sizeof(location));
        memcpy(&fde, table + 16 + 8 * (uint64_t)i, sizeof(fde));
        const uint64_t fde_address = header->sh_addr + (uint64_t)(int64_t)fde;
        result = header->sh_addr + (uint64_t)(int64_t)location == locations[i] && fde_address >= frames->sh_addr &&
                 fde_address + 12 <= frames->sh_addr + frames->sh_size;
        if (result)
        {
            const uint8_t* record = (const uint8_t*)bytes.pointer + frames->sh_offset + (fde_address - frames->sh_addr);
            uint32_t length = 0;
            uint32_t cie = 0;
            int32_t begin = 0;
            memcpy(&length, record, sizeof(length));
            memcpy(&cie, record + 4, sizeof(cie));
            memcpy(&begin, record + 8, sizeof(begin));
            result = length != 0 && cie != 0 && fde_address + 8 + (uint64_t)(int64_t)begin == locations[i];
        }
    }
    return result;
}

static String8 foreign_driver_test_invoke(ForeignTestTally* tally, const char* directory, const char* name, const char* output_option, char* const* inputs, uint32_t count, bool success, int exit_status, Arena* arena)
{
    static const char sentinel[] = "existing driver output\000must survive failed link\377";
    ForeignTestPath executable;
    ForeignTestPath output;
    ForeignTestPath errors;
    char output_argument[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    snprintf(executable, sizeof(executable), "%s/fdriver_%s", directory, name);
    snprintf(output, sizeof(output), "%s/fdriver_%s.out", directory, name);
    snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
    char* arguments[BUSTER_FOREIGN_DRIVER_TEST_ARGUMENTS];
    const bool prepared = count + 5 <= BUSTER_ARRAY_LENGTH(arguments) && foreign_test_write(executable, sentinel, sizeof(sentinel));
    foreign_test_expect(tally, prepared, "prepare driver output sentinel", name);
    String8 result = { 0 };
    if (prepared)
    {
        arguments[0] = (char*)"/proc/self/exe";
        arguments[1] = (char*)"link-foreign";
        uint32_t first = 2;
        if (strcmp(output_option, "-oFILE") == 0 || strcmp(output_option, "--output=FILE") == 0)
        {
            snprintf(output_argument, sizeof(output_argument), "%s%s", output_option[1] == 'o' ? "-o" : "--output=", executable);
            arguments[first++] = output_argument;
        }
        else
        {
            arguments[first++] = (char*)output_option;
            arguments[first++] = executable;
        }
        memcpy(arguments + first, inputs, count * sizeof(char*));
        arguments[count + first] = 0;
        const int status = test_run(arguments, output, errors);
        foreign_test_expect(tally, success ? status == 0 : status > 0, success ? "driver links fixture" : "driver refuses fixture normally", name);
        const String8 bytes = foreign_test_read(arena, executable);
        if (success && status == 0)
        {
            const int ran = foreign_driver_test_run(directory, executable, output, errors, arena);
            foreign_test_expect(tally, ran == exit_status, "driver executable returns expected status", name);
            const String8 printed = foreign_test_read(arena, output);
            foreign_test_expect(tally, printed.pointer != 0 && printed.length == 0, "driver executable has no unexpected output", name);
            result = bytes;
        }
        else if (!success)
        {
            const String8 expected = {
                .pointer = (char*)sentinel,
                .length = sizeof(sentinel),
            };
            const String8 diagnostic = foreign_test_read(arena, errors);
            foreign_test_expect(tally, foreign_driver_test_same(bytes, expected), "failed driver leaves existing output unchanged", name);
            foreign_test_expect(tally, diagnostic.pointer != 0 && diagnostic.length != 0, "failed driver explains refusal", name);
        }
    }
    return result;
}

static void foreign_driver_test_structure(ForeignTestTally* tally, String8 bytes, uint16_t type, String8 interpreter, const char* name)
{
    Elf64_Ehdr header = { 0 };
    const bool header_inside = bytes.pointer != 0 && bytes.length >= sizeof(header);
    if (header_inside)
    {
        memcpy(&header, bytes.pointer, sizeof(header));
    }
    const bool valid = header_inside && memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_type == type &&
                       header.e_machine == EM_X86_64 && header.e_entry != 0 && header.e_phoff <= bytes.length &&
                       (uint64_t)header.e_phnum * sizeof(Elf64_Phdr) <= bytes.length - header.e_phoff;
    foreign_test_expect(tally, valid, "driver output has expected ELF type and entry", name);
    uint32_t interpreters = 0;
    for (uint32_t p = 0; valid && p < header.e_phnum; p += 1)
    {
        Elf64_Phdr segment;
        memcpy(&segment, bytes.pointer + header.e_phoff + p * sizeof(segment), sizeof(segment));
        if (segment.p_type == PT_INTERP)
        {
            interpreters += 1;
            const bool inside = segment.p_offset <= bytes.length && segment.p_filesz <= bytes.length - segment.p_offset;
            const bool same = inside && interpreter.pointer != 0 && segment.p_filesz == interpreter.length + 1 &&
                              memcmp(bytes.pointer + segment.p_offset, interpreter.pointer, interpreter.length) == 0 && bytes.pointer[segment.p_offset + interpreter.length] == 0;
            foreign_test_expect(tally, same, "driver preserves explicit interpreter", name);
        }
    }
    foreign_test_expect(tally, interpreters == (interpreter.length != 0 ? 1u : 0u), "driver emits expected interpreter count", name);
}

#include <tests/linker/driver_symbols.c>

// A position-dependent dynamic executable's (-no-pie) image: every PT_LOAD at BUSTER_EXECUTABLE_BASE or above, at its
// file offset's place from it, a PT_DYNAMIC, and no DF_1_PIE, DT_RELR or RELATIVE relocation, as GNU ld writes one.
static void foreign_driver_test_position_dependent(ForeignTestTally* tally, String8 bytes, const char* name)
{
    Elf64_Ehdr header = { 0 };
    const bool valid = bytes.pointer != 0 && bytes.length >= sizeof(header);
    if (valid)
    {
        memcpy(&header, bytes.pointer, sizeof(header));
    }
    const bool programs = valid && header.e_phoff <= bytes.length && (uint64_t)header.e_phnum * sizeof(Elf64_Phdr) <= bytes.length - header.e_phoff;
    const bool sections = valid && header.e_shoff <= bytes.length && (uint64_t)header.e_shnum * sizeof(Elf64_Shdr) <= bytes.length - header.e_shoff;
    bool placed = programs;
    bool dynamic = false;
    uint64_t dynamic_offset = 0;
    uint64_t dynamic_size = 0;
    for (uint32_t p = 0; programs && p < header.e_phnum; p += 1)
    {
        Elf64_Phdr segment;
        memcpy(&segment, bytes.pointer + header.e_phoff + p * sizeof(segment), sizeof(segment));
        placed = placed && (segment.p_type != PT_LOAD || (segment.p_vaddr >= BUSTER_EXECUTABLE_BASE && segment.p_vaddr - BUSTER_EXECUTABLE_BASE == segment.p_offset));
        dynamic = dynamic || segment.p_type == PT_DYNAMIC;
        dynamic_offset = segment.p_type == PT_DYNAMIC ? segment.p_offset : dynamic_offset;
        dynamic_size = segment.p_type == PT_DYNAMIC ? segment.p_filesz : dynamic_size;
    }
    foreign_test_expect(tally, placed && dynamic && header.e_entry >= BUSTER_EXECUTABLE_BASE, "-no-pie's image at the fixed base, with .dynamic", name);
    bool position_independent = false;
    const bool inside = dynamic && dynamic_offset <= bytes.length && dynamic_size <= bytes.length - dynamic_offset;
    for (uint64_t at = 0; inside && at + sizeof(Elf64_Dyn) <= dynamic_size; at += sizeof(Elf64_Dyn))
    {
        Elf64_Dyn entry;
        memcpy(&entry, bytes.pointer + dynamic_offset + at, sizeof(entry));
        position_independent = position_independent || (entry.d_tag == DT_FLAGS_1 && (entry.d_un.d_val & DF_1_PIE) != 0) || entry.d_tag == DT_RELR ||
                               entry.d_tag == DT_RELACOUNT;
    }
    uint64_t relative = 0;
    for (uint32_t index = 0; sections && index < header.e_shnum; index += 1)
    {
        Elf64_Shdr section;
        memcpy(&section, bytes.pointer + header.e_shoff + index * sizeof(section), sizeof(section));
        const bool rela = section.sh_type == SHT_RELA && section.sh_offset <= bytes.length && section.sh_size <= bytes.length - section.sh_offset;
        for (uint64_t at = 0; rela && at + sizeof(Elf64_Rela) <= section.sh_size; at += sizeof(Elf64_Rela))
        {
            Elf64_Rela relocation;
            memcpy(&relocation, bytes.pointer + section.sh_offset + at, sizeof(relocation));
            relative += ELF64_R_TYPE(relocation.r_info) == R_X86_64_RELATIVE ? 1 : 0;
        }
    }
    foreign_test_expect(tally, inside && sections && !position_independent && relative == 0, "-no-pie has no DF_1_PIE, RELR or RELATIVE relocation", name);
}

// Each fixture by both paths and every lane count, into the same bytes, which run: a static executable, one after GC, a
// dynamic PIE, a position-dependent dynamic executable (-no-pie, #1503: the last of -pie and -no-pie counts), and a
// dynamic PIE again with -pie after -no-pie.
static void foreign_driver_test_paths(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena, String8 interpreter)
{
    uint64_t baseline_text_size = UINT64_MAX;
    for (uint32_t fixture = 0; fixture < 5; fixture += 1)
    {
        String8 reference = { 0 };
        for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
        {
            char name[64];
            char lanes[16];
            char* arguments[16];
            uint32_t count = 0;
            snprintf(name, sizeof(name), "paths_%u_%u", fixture, foreign_test_lanes[l]);
            snprintf(lanes, sizeof(lanes), "%u", foreign_test_lanes[l]);
            const bool dynamic = fixture >= 2;
            const bool position_dependent = fixture == 3;
            arguments[count++] = files->objects[dynamic ? FOREIGN_DRIVER_TEST_CALL : FOREIGN_DRIVER_TEST_START];
            arguments[count++] = (char*)"--lanes";
            arguments[count++] = lanes;
            if (fixture == 1)
            {
                arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_DEAD];
                arguments[count++] = (char*)"--gc-sections";
            }
            else if (dynamic)
            {
                arguments[count++] = (char*)(fixture == 4 ? "-no-pie" : "-pie");
                if (fixture >= 3)
                {
                    arguments[count++] = (char*)(fixture == 3 ? (l % 2 == 0 ? "-no-pie" : "--no-pie") : "-pie");
                }
                arguments[count++] = (char*)(l % 2 == 0 ? "-dynamic-linker" : "--dynamic-linker");
                arguments[count++] = interpreter.pointer;
                arguments[count++] = files->needed;
            }
            const String8 bytes = foreign_driver_test_invoke(tally, directory, name, l % 2 == 0 ? "-o" : "--output", arguments, count, true, 42, arena);
            foreign_driver_test_structure(tally, bytes, dynamic && !position_dependent ? ET_DYN : ET_EXEC, dynamic ? interpreter : (String8){ 0 }, name);
            if (position_dependent && l == 0)
            {
                foreign_driver_test_position_dependent(tally, bytes, name);
            }
            if (l == 0)
            {
                reference = bytes;
            }
            else
            {
                foreign_test_expect(tally, foreign_driver_test_same(reference, bytes), "driver output is identical across lane counts", name);
            }
            if (fixture == 1)
            {
                const ExecutableTestImage image = executable_test_image(bytes);
                const Elf64_Shdr* text = executable_test_section(&image, ".text");
                foreign_test_expect(tally, text != 0 && text->sh_size == baseline_text_size, "GC output has only the baseline entry's code", name);
                const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
                Elf64_Sym symbol;
                foreign_test_expect(tally, table.valid && foreign_driver_symbols_find(&table, "driver_dead", &symbol) == 0 &&
                                          foreign_driver_symbols_find(&table, "driver_missing", &symbol) == 0,
                                    "GC dead definitions and references are omitted, never fake undefined rows", name);
            }
            else if (fixture == 0 && l == 0)
            {
                const ExecutableTestImage image = executable_test_image(bytes);
                const Elf64_Shdr* text = executable_test_section(&image, ".text");
                baseline_text_size = text != 0 ? text->sh_size : UINT64_MAX;
            }
        }
    }
}

typedef struct ForeignDriverTestCase ForeignDriverTestCase;
struct ForeignDriverTestCase
{
    const char* name;
    char* arguments[16];
    bool success;
    int status;
};

static void foreign_driver_test_cases(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    ForeignDriverTestCase cases[] = {
        {
            .name = "default_static",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "short_entry",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_ENTRY],
                (char*)"-e",
                (char*)"driver_alternate",
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "long_entry",
            .arguments = {
                (char*)"--entry",
                (char*)"driver_alternate",
                files->objects[FOREIGN_DRIVER_TEST_ENTRY],
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "archive_entry",
            .arguments = {
                files->entry,
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "joined_entry_and_lanes",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_ENTRY],
                (char*)"--entry=driver_alternate",
                (char*)"--lanes=2",
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "archive_alternate_entry",
            .arguments = {
                files->alternate,
                (char*)"--entry",
                (char*)"driver_alternate",
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "archive_first_wins",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                files->first,
                files->second,
                (char*)"--lanes",
                (char*)"2",
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "archive_second_wins",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                files->second,
                (char*)"--lanes",
                (char*)"3",
                files->first,
            },
            .success = true,
            .status = 19,
        },
        {
            .name = "whole_scope",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                (char*)"--whole-archive",
                files->first,
                (char*)"--no-whole-archive",
                files->poison,
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "whole_poison",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--whole-archive",
                (char*)"--lanes",
                (char*)"2",
                files->poison,
                (char*)"--no-whole-archive",
            },
        },
        {
            .name = "library_search",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                (char*)"-L",
                (char*)directory,
                (char*)"-Bstatic",
                (char*)"--lanes",
                (char*)"3",
                (char*)"-l",
                (char*)"fdriver_pick",
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "option_named_symbols",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--gc-sections",
                (char*)"-u",
                (char*)"--gc-sections",
                (char*)"-u",
                (char*)"--scalar",
                files->options,
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "strip_option_named_symbols",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--gc-sections",
                (char*)"-u",
                (char*)"-s",
                (char*)"-u",
                (char*)"--strip-all",
                files->options,
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "strip_reject_value",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--strip-all=false",
            },
        },
        {
            .name = "strip_reject_joined",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"-sfoo",
            },
        },
        {
            .name = "stripped_undefined",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"-s",
                files->objects[FOREIGN_DRIVER_TEST_DEAD],
            },
        },
        {
            // -static's search picks the same-name archive (19) over the shared library (42); without it the
            // .so's presence makes the line dynamic (#5050, default_shared_input below).
            .name = "explicit_static_search",
            .arguments = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                (char*)"-L",
                (char*)directory,
                (char*)"-lfdriver_choice",
            },
            .success = true,
            .status = 19,
        },
        {
            // -pie with -static is a static PIE, as GNU ld and lld read them; this one needs no relocation.
            .name = "static_pie_from_pie_and_static",
            .arguments = {
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                (char*)"-L",
                (char*)directory,
                (char*)"-static",
                (char*)"-lfdriver_choice",
            },
            .success = true,
            .status = 19,
        },
        {
            .name = "static_explicit_dso",
            .arguments = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                files->needed,
            },
        },
        {
            .name = "static_dynamic_search_override",
            .arguments = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                (char*)"-L",
                (char*)directory,
                (char*)"-Bdynamic",
                (char*)"-lfdriver_choice",
            },
        },
        {
            .name = "eager_undefined",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_DEAD],
            },
        },
        {
            // The conversion on lanes (linker/convert_lanes.c) refuses the same name with the same diagnostic.
            .name = "eager_undefined_lanes",
            .arguments = {
                (char*)"--lanes=8",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_DEAD],
            },
        },
        {
            .name = "gc_disabled_last",
            .arguments = {
                (char*)"--gc-sections",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_DEAD],
                (char*)"--no-gc-sections",
            },
        },
        {
            .name = "gc_enabled_last",
            .arguments = {
                (char*)"--no-gc-sections",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_DEAD],
                (char*)"--gc-sections",
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "gc_live_undefined",
            .arguments = {
                (char*)"--gc-sections",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_DEAD],
                (char*)"-e",
                (char*)"driver_dead",
            },
        },
        {
            // The dead function refers to it, which GNU ld and lld forgive as well (tests/linker/options.c).
            .name = "gc_forced_undefined",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_DEAD],
                (char*)"--gc-sections",
                (char*)"-u",
                (char*)"driver_missing",
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "gc_forced_dead_function",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_DEAD],
                (char*)"--gc-sections",
                (char*)"--undefined=driver_dead",
            },
        },
        {
            .name = "no_implicit_crt",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_MAIN],
            },
        },
        {
            .name = "no_implicit_crt_lanes",
            .arguments = {
                (char*)"--lanes=3",
                files->objects[FOREIGN_DRIVER_TEST_MAIN],
            },
        },
        {
            .name = "missing_entry",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--entry",
                (char*)"driver_absent",
            },
        },
        {
            // A call to a far absolute is refused (#5021): its PC32 field cannot hold the distance.
            .name = "call_out_of_range",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                files->objects[FOREIGN_DRIVER_TEST_ABSOLUTE],
            },
        },
        {
            .name = "no_inputs",
        },
        {
            .name = "unknown_option",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--not-a-link-foreign-option",
            },
        },
        {
            .name = "missing_entry_value",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--entry",
            },
        },
        {
            .name = "missing_output_value",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"-o",
            },
        },
        {
            .name = "missing_loader_value",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"-pie",
                (char*)"--dynamic-linker",
            },
        },
        {
            .name = "missing_lanes_value",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--lanes",
            },
        },
        {
            .name = "zero_lanes",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--lanes",
                (char*)"0",
            },
        },
        {
            .name = "negative_lanes",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--lanes",
                (char*)"-1",
            },
        },
        {
            .name = "invalid_lanes",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--lanes",
                (char*)"2x",
            },
        },
        {
            .name = "overflow_lanes",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--lanes",
                (char*)"4294967296",
            },
        },
        {
            .name = "empty_joined_output",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--output=",
            },
        },
        {
            .name = "empty_joined_entry",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--entry=",
            },
        },
        {
            .name = "static_ifunc_unapplied",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_IFUNC],
            },
        },
        {
            .name = "static_pie_ifunc_unapplied",
            .arguments = {
                (char*)"-static",
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_IFUNC],
            },
        },
        {
            .name = "static_ifunc_inert",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_IFUNC_INERT],
            },
        },
        {
            .name = "static_pie_ifunc_inert",
            .arguments = {
                (char*)"-static",
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_IFUNC_INERT_DYNAMIC],
            },
        },
        // #405's second review's chain without libc: a _start that mentions __libc_start_main only in data, and a
        // __libc_start_main of its own that mentions what libc.a's refers to (and a static PIE's relocator, _DYNAMIC).
        {
            .name = "static_ifunc_inert_chain",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_INERT_START],
                files->objects[FOREIGN_DRIVER_TEST_OWN_LIBC_START],
            },
        },
        {
            .name = "static_pie_ifunc_inert_chain",
            .arguments = {
                (char*)"-static",
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_INERT_START_PIE],
                files->objects[FOREIGN_DRIVER_TEST_OWN_LIBC_START],
                files->objects[FOREIGN_DRIVER_TEST_OWN_RELOCATOR],
            },
        },
        {
            .name = "static_ifunc_unflagged",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_IFUNC_APPLIED],
            },
        },
        {
            .name = "static_ifunc_applied",
            .arguments = {
                (char*)"--startup-applies-irelative",
                files->objects[FOREIGN_DRIVER_TEST_IFUNC_APPLIED],
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "static_pie_ifunc_applied",
            .arguments = {
                (char*)"-static",
                (char*)"-pie",
                (char*)"--startup-applies-irelative",
                files->objects[FOREIGN_DRIVER_TEST_IFUNC_PIE_APPLIED],
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "shared_with_static",
            .arguments = {
                (char*)"-shared",
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
            },
        },
        {
            // -pie --no-dynamic-linker is a static PIE (the spelling the kernel's compressed link uses).
            .name = "no_dynamic_linker_with_pie",
            .arguments = {
                (char*)"-pie",
                (char*)"--no-dynamic-linker",
                files->objects[FOREIGN_DRIVER_TEST_START],
            },
            .success = true,
            .status = 42,
        },
        {
            .name = "missing_soname_value",
            .arguments = {
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"-shared",
                (char*)"-soname",
            },
        },
    };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        ForeignDriverTestCase* test = &cases[c];
        uint32_t count = 0;
        while (count < BUSTER_ARRAY_LENGTH(test->arguments) && test->arguments[count] != 0)
        {
            count += 1;
        }
        const String8 bytes = foreign_driver_test_invoke(tally, directory, test->name, c % 2 == 0 ? "-o" : "--output", test->arguments, count, test->success, test->status, arena);
        if (c == 0)
        {
            foreign_driver_test_structure(tally, bytes, ET_EXEC, (String8){ 0 }, test->name);
        }
        else if (strcmp(test->name, "static_pie_from_pie_and_static") == 0)
        {
            foreign_driver_test_structure(tally, bytes, ET_DYN, (String8){ 0 }, test->name);
        }
        else if (strcmp(test->name, "option_named_symbols") == 0)
        {
            static const uint8_t first[] = { 0xb8, 0xe1, 0x47, 0xab, 0x13, 0xc3 };
            static const uint8_t second[] = { 0xb8, 0xf2, 0x68, 0xcd, 0x35, 0xc3 };
            const ExecutableTestImage image = executable_test_image(bytes);
            const Elf64_Shdr* section = executable_test_section(&image, ".text");
            bool found_first = false;
            bool found_second = false;
            const bool inside = section != 0 && section->sh_offset <= bytes.length && section->sh_size <= bytes.length - section->sh_offset;
            for (uint64_t offset = 0; inside && offset + sizeof(first) <= section->sh_size; offset += 1)
            {
                const char* code = bytes.pointer + section->sh_offset + offset;
                found_first = found_first || memcmp(code, first, sizeof(first)) == 0;
                found_second = found_second || memcmp(code, second, sizeof(second)) == 0;
            }
            foreign_test_expect(tally, found_first && found_second, "both option-looking forced roots retain their distinct code through GC", test->name);
        }
        else if (strcmp(test->name, "strip_option_named_symbols") == 0)
        {
            const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
            Elf64_Sym short_name = { 0 };
            Elf64_Sym long_name = { 0 };
            foreign_test_expect(tally, foreign_driver_symbols_find(&table, "-s", &short_name) == 1 && foreign_driver_symbols_find(&table, "--strip-all", &long_name) == 1 &&
                                      short_name.st_shndx != SHN_UNDEF && long_name.st_shndx != SHN_UNDEF,
                                "strip-looking undefined values remain named GC roots without stripping", test->name);
        }
    }
    // A static link refuses an IFUNC whose IRELATIVE relocation nothing applies, naming it and saying why.
    static const char* const unapplied[] = {
        "static_ifunc_unapplied",
        "static_pie_ifunc_unapplied",
        "static_ifunc_inert",
        "static_pie_ifunc_inert",
        "static_ifunc_inert_chain",
        "static_pie_ifunc_inert_chain",
        "static_ifunc_unflagged",
    };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(unapplied); c += 1)
    {
        ForeignTestPath errors;
        snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, unapplied[c]);
        const String8 diagnostic = foreign_test_read(arena, errors);
        const bool named = diagnostic.pointer != 0 && memmem(diagnostic.pointer, diagnostic.length, "driver_ifunc", 12) != 0 &&
                           memmem(diagnostic.pointer, diagnostic.length, "glibc's startup", 15) != 0 &&
                           memmem(diagnostic.pointer, diagnostic.length, "--startup-applies-irelative", 27) != 0;
        foreign_test_expect(tally, named, "a static IFUNC nothing applies is refused, naming it and saying why", unapplied[c]);
    }
    // A refusal's diagnostic is the same from the conversion on lanes as from the calling thread's.
    static const char* const refused[][2] = {
        { "eager_undefined", "eager_undefined_lanes" },
        { "no_implicit_crt", "no_implicit_crt_lanes" },
    };
    for (uint32_t pair = 0; pair < BUSTER_ARRAY_LENGTH(refused); pair += 1)
    {
        ForeignTestPath one;
        ForeignTestPath many;
        snprintf(one, sizeof(one), "%s/fdriver_%s.err", directory, refused[pair][0]);
        snprintf(many, sizeof(many), "%s/fdriver_%s.err", directory, refused[pair][1]);
        const String8 first = foreign_test_read(arena, one);
        const String8 second = foreign_test_read(arena, many);
        foreign_test_expect(tally, first.pointer != 0 && first.length != 0 && foreign_driver_test_same(first, second), "lanes refuse with the same diagnostic",
                            refused[pair][1]);
    }
    ForeignTestPath missing;
    snprintf(missing, sizeof(missing), "%s/fdriver_missing.o", directory);
    char* arguments[] = {
        files->objects[FOREIGN_DRIVER_TEST_START],
        missing,
    };
    foreign_driver_test_invoke(tally, directory, "missing_file", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), false, 0, arena);
    // A failure to open an input is the same by default, whose calling thread opens the first inputs (#594), as on one
    // lane and on 3: a file missing after an object, after the large one, after four of the large one (whose bytes pay
    // for the most lanes, so that the lanes open the missing one), and a -l name no directory has.
    char* after_large[] = {
        files->large,
        missing,
    };
    char* after_four[] = {
        files->large,
        files->large,
        files->large,
        files->large,
        missing,
    };
    char* nowhere[] = {
        files->objects[FOREIGN_DRIVER_TEST_START],
        (char*)"-L",
        (char*)directory,
        (char*)"-lfdriver_nowhere",
    };
    char* const* failing[] = {
        arguments,
        after_large,
        after_four,
        nowhere,
    };
    const uint32_t failing_counts[] = {
        BUSTER_ARRAY_LENGTH(arguments),
        BUSTER_ARRAY_LENGTH(after_large),
        BUSTER_ARRAY_LENGTH(after_four),
        BUSTER_ARRAY_LENGTH(nowhere),
    };
    for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(failing); f += 1)
    {
        String8 reference = { 0 };
        for (uint32_t way = 0; way < 3; way += 1)
        {
            char* inputs[8];
            uint32_t count = 0;
            if (way != 0)
            {
                inputs[count++] = way == 1 ? (char*)"--lanes=1" : (char*)"--lanes=3";
            }
            memcpy(inputs + count, failing[f], failing_counts[f] * sizeof(char*));
            count += failing_counts[f];
            char name[64];
            ForeignTestPath errors;
            snprintf(name, sizeof(name), "open_failure_%u_%u", f, way);
            snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
            foreign_driver_test_invoke(tally, directory, name, "-o", inputs, count, false, 0, arena);
            const String8 diagnostic = foreign_test_read(arena, errors);
            reference = way == 0 ? diagnostic : reference;
            foreign_test_expect(tally, way == 0 || foreign_driver_test_same(reference, diagnostic), "an input that doesn't open fails alike by default and on lanes", name);
        }
    }
    char* joined[] = {
        files->objects[FOREIGN_DRIVER_TEST_START],
    };
    foreign_driver_test_invoke(tally, directory, "attached=fdriver_equals_regression", "-oFILE", joined, BUSTER_ARRAY_LENGTH(joined), true, 42, arena);
    foreign_driver_test_invoke(tally, directory, "joined_output", "--output=FILE", joined, BUSTER_ARRAY_LENGTH(joined), true, 42, arena);
}

// The original fixtures put two relocated addresses in their only DATA atom and read them at runtime. This oracle
// inspects those addresses independently of the regular symbol table, so it cannot pass from metadata alone.
// A static link's IFUNCs need glibc's own startup files (#405's reviews), checked in both static modes with GCC's
// line around them (crti.o, crtbegin, libgcc and libc.a in a group, crtend, crtn.o): main calling an IFUNC after the
// system's start file (crt1.o, or rcrt1.o for a static PIE) links and runs, and so it does through a symbolic link to
// the start file, on 3 lanes; a copy of the start file elsewhere is refused, as are a _start of its own in its place
// that mentions __libc_start_main only in data (on 3 lanes too), and the system's start file with a __libc_start_main
// of the test's own (and for a static PIE, a relocator of its own), each naming the reason.
static void foreign_driver_test_startup(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    static const char* const variants[] = {
        "glibc",
        "linked",
        "copied",
        "inert",
        "own_libc_start",
    };
    for (uint32_t pie = 0; pie < 2; pie += 1)
    {
        const char* kind = pie != 0 ? "static_pie" : "static";
        Runtime system;
        const bool found = runtime_discover(&system, pie != 0 ? RUNTIME_KIND_STATIC_PIE : RUNTIME_KIND_STATIC) == RUNTIME_ERROR_NONE;
        ForeignTestPath objects[RUNTIME_OBJECTS] = { 0 };
        ForeignTestPath archives[BUSTER_RUNTIME_ARCHIVES] = { 0 };
        const uint32_t archive_count = found ? system.archive_count : 0;
        for (uint32_t i = 0; found && i < RUNTIME_OBJECTS; i += 1)
        {
            snprintf(objects[i], sizeof(objects[i]), "%.*s", (int)system.object_paths[i].length, system.object_paths[i].pointer);
        }
        for (uint32_t i = 0; i < archive_count; i += 1)
        {
            snprintf(archives[i], sizeof(archives[i]), "%.*s", (int)system.archives[i].path.length, system.archives[i].path.pointer);
        }
        runtime_release(&system);
        ForeignTestPath copied;
        ForeignTestPath linked;
        snprintf(copied, sizeof(copied), "%s/fdriver_%s_copied_start.o", directory, kind);
        snprintf(linked, sizeof(linked), "%s/fdriver_%s_linked_start.o", directory, kind);
        const String8 start = found ? foreign_test_read(arena, objects[RUNTIME_OBJECT_START]) : (String8){ 0 };
        unlink(linked);
        const bool placed = start.pointer != 0 && foreign_test_write(copied, start.pointer, start.length) && symlink(objects[RUNTIME_OBJECT_START], linked) == 0;
        foreign_test_expect(tally, found && archive_count != 0 && placed, "find the system's static start file and archives, copied and linked", kind);
        for (uint32_t v = 0; placed && v < BUSTER_ARRAY_LENGTH(variants); v += 1)
        {
            char* arguments[BUSTER_FOREIGN_DRIVER_TEST_ARGUMENTS];
            uint32_t count = 0;
            if (pie != 0)
            {
                arguments[count++] = (char*)"-static";
                arguments[count++] = (char*)"-pie";
                arguments[count++] = (char*)"--no-dynamic-linker";
                arguments[count++] = (char*)"-z";
                arguments[count++] = (char*)"text";
            }
            if (v == 1 || v == 3)
            {
                arguments[count++] = (char*)"--lanes";
                arguments[count++] = (char*)"3";
            }
            arguments[count++] = v == 1 ? linked : v == 2 ? copied : v == 3 ? files->objects[pie != 0 ? FOREIGN_DRIVER_TEST_INERT_START_PIE : FOREIGN_DRIVER_TEST_INERT_START] : objects[RUNTIME_OBJECT_START];
            for (uint32_t i = RUNTIME_OBJECT_INIT_PROLOGUE; i < RUNTIME_OBJECT_END; i += 1)
            {
                arguments[count++] = objects[i];
            }
            if (v != 3)
            {
                arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_IFUNC_MAIN];
            }
            if (v == 4)
            {
                arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_OWN_LIBC_START];
            }
            if (v == 4 && pie != 0)
            {
                arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_OWN_RELOCATOR];
            }
            arguments[count++] = (char*)"--start-group";
            for (uint32_t i = 0; i < archive_count; i += 1)
            {
                arguments[count++] = archives[i];
            }
            arguments[count++] = (char*)"--end-group";
            for (uint32_t i = RUNTIME_OBJECT_END; i < RUNTIME_OBJECTS; i += 1)
            {
                arguments[count++] = objects[i];
            }
            char name[64];
            snprintf(name, sizeof(name), "%s_startup_%s", kind, variants[v]);
            const bool success = v < 2;
            foreign_driver_test_invoke(tally, directory, name, "-o", arguments, count, success, 42, arena);
            if (!success)
            {
                ForeignTestPath errors;
                snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
                const String8 diagnostic = foreign_test_read(arena, errors);
                const bool reason = diagnostic.pointer != 0 && memmem(diagnostic.pointer, diagnostic.length, "glibc's startup", 15) != 0 &&
                                    memmem(diagnostic.pointer, diagnostic.length, "--startup-applies-irelative", 27) != 0;
                foreign_test_expect(tally, reason, "a static IFUNC is refused unless glibc's own startup files apply it, saying why", name);
            }
        }
    }
}

static bool foreign_driver_test_string_values(String8 bytes, uint64_t* first, uint64_t* second)
{
    const ExecutableTestImage image = executable_test_image(bytes);
    const Elf64_Shdr* data = executable_test_section(&image, ".data");
    const bool valid = data != 0 && data->sh_size == 2 * sizeof(uint64_t) && data->sh_offset <= bytes.length && data->sh_size <= bytes.length - data->sh_offset;
    if (valid)
    {
        memcpy(first, bytes.pointer + data->sh_offset, sizeof(*first));
        memcpy(second, bytes.pointer + data->sh_offset + sizeof(*first), sizeof(*second));
    }
    return valid;
}

// What the link alone writes on standard error: foreign_driver_test_invoke's file ends with its program's.
static String8 foreign_driver_test_link_errors(ForeignTestTally* tally, const char* directory, const char* name, char* const* inputs, uint32_t count, Arena* arena)
{
    ForeignTestPath executable;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(executable, sizeof(executable), "%s/fdriver_%s_link", directory, name);
    snprintf(output, sizeof(output), "%s/fdriver_%s_link.out", directory, name);
    snprintf(errors, sizeof(errors), "%s/fdriver_%s_link.err", directory, name);
    char* arguments[BUSTER_FOREIGN_DRIVER_TEST_ARGUMENTS] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-o", executable };
    const bool fits = count + 5 <= BUSTER_ARRAY_LENGTH(arguments);
    if (fits)
    {
        memcpy(arguments + 4, inputs, count * sizeof(char*));
    }
    foreign_test_expect(tally, fits && test_run(arguments, output, errors) == 0, "driver links fixture for its diagnostics", name);
    return foreign_test_read(arena, errors);
}

// --merge-strings merges in every kind of output (#5845), and no link says anything about it, under --fatal-warnings too.
static void foreign_driver_test_strings_kinds(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena, String8 interpreter)
{
    static const struct
    {
        const char* name;
        const char* kind;
        const char* option;
        uint32_t object;
        bool merged;
    } cases[] = {
        {
            .name = "strings_pie",
            .kind = "-pie",
            .option = "--merge-strings",
            .object = FOREIGN_DRIVER_TEST_STRINGS_PC,
            .merged = true,
        },
        {
            .name = "strings_pie_kept",
            .kind = "-pie",
            .option = "--no-merge-strings",
            .object = FOREIGN_DRIVER_TEST_STRINGS_PC,
        },
        {
            .name = "strings_no_pie",
            .kind = "-no-pie",
            .option = "--merge-strings",
            .object = FOREIGN_DRIVER_TEST_STRINGS,
            .merged = true,
        },
    };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        char* arguments[] = {
            (char*)cases[c].kind,
            (char*)"--dynamic-linker",
            interpreter.pointer,
            (char*)"--fatal-warnings",
            (char*)cases[c].option,
            files->objects[cases[c].object],
        };
        const String8 bytes = foreign_driver_test_invoke(tally, directory, cases[c].name, "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        const char text[] = "driver duplicate string";
        const uint8_t* const first = bytes.pointer != 0 ? memmem(bytes.pointer, bytes.length, text, sizeof(text)) : 0;
        const uint64_t past = first != 0 ? (uint64_t)(first - (const uint8_t*)bytes.pointer) + 1 : 0;
        const bool repeated = first != 0 && memmem(bytes.pointer + past, bytes.length - past, text, sizeof(text)) != 0;
        foreign_test_expect(tally, first != 0 && repeated == !cases[c].merged, "the shared literal is kept once where the link merges and twice where it doesn't", cases[c].name);
        const String8 errors = foreign_driver_test_link_errors(tally, directory, cases[c].name, arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
        foreign_test_expect(tally, errors.pointer != 0 && errors.length == 0, "a link says nothing of its literals", cases[c].name);
    }
}

static void foreign_driver_test_strings(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    for (uint32_t mode = 0; mode < 6; mode += 1)
    {
        char name[64];
        char* arguments[4];
        uint32_t count = 0;
        snprintf(name, sizeof(name), "strings_%u", mode);
        arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_STRINGS];
        if (mode >= 4)
        {
            arguments[count++] = (char*)"--gc-sections";
            arguments[count++] = (char*)(mode == 4 ? "--merge-strings" : "--no-merge-strings");
        }
        else if (mode != 0)
        {
            arguments[count++] = (char*)(mode == 3 ? "--no-merge-strings" : "--merge-strings");
        }
        if (mode == 2 || mode == 3)
        {
            arguments[count++] = (char*)(mode == 2 ? "--no-merge-strings" : "--merge-strings");
        }
        const String8 bytes = foreign_driver_test_invoke(tally, directory, name, "-o", arguments, count, true, 42, arena);
        uint64_t first = 0;
        uint64_t second = 0;
        const bool named = foreign_driver_test_string_values(bytes, &first, &second);
        foreign_test_expect(tally, named, "driver emits both relocated string addresses", name);
        foreign_test_expect(tally, named && ((first == second) == (mode != 2 && mode != 5)), "last string option controls pooling, initially enabled", name);
    }
    // Instructions' PC-relative references, by the strings' own symbols, move with them.
    for (uint32_t merged = 0; merged < 2; merged += 1)
    {
        char* arguments[] = {
            files->objects[FOREIGN_DRIVER_TEST_STRINGS_PC],
            (char*)(merged != 0 ? "--merge-strings" : "--no-merge-strings"),
        };
        const char* name = merged != 0 ? "strings_pc_merged" : "strings_pc_plain";
        const String8 bytes = foreign_driver_test_invoke(tally, directory, name, "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        uint64_t first = 0;
        uint64_t second = 0;
        const bool named = foreign_driver_test_string_values(bytes, &first, &second);
        foreign_test_expect(tally, named && (first == second) == (merged != 0), "PC-relative references don't keep their literals from merging", name);
    }
}

static void foreign_driver_test_dynamic(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena, ForeignTestSystem* system, String8 interpreter)
{
    char loader_option[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
    snprintf(loader_option, sizeof(loader_option), "--dynamic-linker=%.*s", (int)interpreter.length, interpreter.pointer);
    for (uint32_t explicit_loader = 0; explicit_loader < 2; explicit_loader += 1)
    {
        char* arguments[] = {
            (char*)"-pie",
            files->objects[FOREIGN_DRIVER_TEST_CALL],
            (char*)"-L",
            (char*)directory,
            (char*)"-lfdriver_choice",
            (char*)"-rpath",
            (char*)"$ORIGIN",
            (char*)(explicit_loader == 0 ? "--enable-new-dtags" : "--disable-new-dtags"),
            loader_option,
        };
        const char* name = explicit_loader == 0 ? "default_pie_search_and_loader" : "default_pie_search_joined_loader";
        const uint32_t count = BUSTER_ARRAY_LENGTH(arguments) - (explicit_loader == 0 ? 1u : 0u);
        const String8 bytes = foreign_driver_test_invoke(tally, directory, name, "-o", arguments, count, true, 42, arena);
        foreign_driver_test_structure(tally, bytes, ET_DYN, interpreter, name);
        const DynamicTestImage image = dynamic_test_image(bytes);
        uint64_t path_offset = 0;
        uint64_t other = 0;
        const Elf64_Shdr* strings = dynamic_test_section(&image, ".dynstr");
        const bool tagged = dynamic_test_tag(&image, explicit_loader == 0 ? DT_RUNPATH : DT_RPATH, &path_offset);
        const bool opposite = dynamic_test_tag(&image, explicit_loader == 0 ? DT_RPATH : DT_RUNPATH, &other);
        foreign_test_expect(tally, tagged && !opposite && strings != NULL && path_offset + sizeof("$ORIGIN") <= strings->sh_size &&
                                  memcmp(image.file.pointer + strings->sh_offset + path_offset, "$ORIGIN", sizeof("$ORIGIN")) == 0,
                            "raw linker emits the selected runtime search-path tag", name);
        const char* needed[2] = { 0 };
        const uint32_t found = dynamic_test_needed(&image, needed, BUSTER_ARRAY_LENGTH(needed));
        foreign_test_expect(tally, image.valid && found == 1 && needed[0] != 0 && strcmp(needed[0], "libfdriver_choice.so") == 0,
                            "PIE defaults to shared library with different result from same-name archive", name);
    }
    {
        // -rpath on a static link matches GNU ld and lld (#5612): a static executable has no dynamic section or tag,
        // while a static PIE accepts it and may retain the tag with no interpreter to use it.
        char* static_arguments[] = { (char*)"-static", (char*)"-rpath", (char*)"$ORIGIN", files->objects[FOREIGN_DRIVER_TEST_START] };
        const String8 linked = foreign_driver_test_invoke(tally, directory, "static_rpath_ignored", "-o", static_arguments, BUSTER_ARRAY_LENGTH(static_arguments), true, 42, arena);
        foreign_driver_test_structure(tally, linked, ET_EXEC, (String8){ 0 }, "static_rpath_ignored");
        const ExecutableTestImage static_image = executable_test_image_of(linked, ET_EXEC);
        foreign_test_expect(tally, static_image.valid && executable_test_segment(&static_image, PT_DYNAMIC) == 0,
                            "a static executable has no dynamic section or runtime search path", "static_rpath_ignored");
        char* static_pie_arguments[] = { (char*)"-static", (char*)"-pie", (char*)"-rpath", (char*)"$ORIGIN", files->objects[FOREIGN_DRIVER_TEST_START] };
        const String8 static_pie = foreign_driver_test_invoke(tally, directory, "static_pie_rpath_ignored", "-o", static_pie_arguments, BUSTER_ARRAY_LENGTH(static_pie_arguments), true, 42, arena);
        foreign_driver_test_structure(tally, static_pie, ET_DYN, (String8){ 0 }, "static_pie_rpath_ignored");
        const DynamicTestImage pie_image = dynamic_test_image(static_pie);
        uint64_t pie_runpath = 0;
        const Elf64_Shdr* pie_strings = dynamic_test_section(&pie_image, ".dynstr");
        bool pie_interpreted = false;
        for (uint32_t p = 0; pie_image.valid && p < pie_image.header->e_phnum; p += 1)
        {
            pie_interpreted = pie_interpreted || pie_image.program_headers[p].p_type == PT_INTERP;
        }
        const bool pie_tagged = pie_image.valid && dynamic_test_tag(&pie_image, DT_RUNPATH, &pie_runpath) && pie_strings != 0 &&
                                pie_runpath + sizeof("$ORIGIN") <= pie_strings->sh_size &&
                                memcmp(pie_image.file.pointer + pie_strings->sh_offset + pie_runpath, "$ORIGIN", sizeof("$ORIGIN")) == 0;
        foreign_test_expect(tally, pie_tagged && !pie_interpreted, "a static PIE keeps the runtime search-path tag with no interpreter", "static_pie_rpath_ignored");
        char* file_arguments[] = { (char*)"-pie", (char*)"-R", files->objects[FOREIGN_DRIVER_TEST_CALL] };
        foreign_driver_test_invoke(tally, directory, "just_symbols_refused", "-o", file_arguments, BUSTER_ARRAY_LENGTH(file_arguments), false, 0, arena);
    }
    for (uint32_t mode = 0; mode < 3; mode += 1)
    {
        char name[64];
        char* arguments[24];
        uint32_t count = 0;
        snprintf(name, sizeof(name), "needed_%u", mode);
        arguments[count++] = (char*)"-pie";
        arguments[count++] = (char*)"--dynamic-linker";
        arguments[count++] = interpreter.pointer;
        arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_CALL];
        arguments[count++] = (char*)"-L";
        arguments[count++] = (char*)directory;
        arguments[count++] = (char*)(mode == 2 ? "-Bstatic" : "-Bdynamic");
        arguments[count++] = (char*)"--lanes";
        arguments[count++] = (char*)"3";
        arguments[count++] = (char*)"-lfdriver_pick";
        arguments[count++] = (char*)(mode == 0 ? "--as-needed" : "--no-as-needed");
        arguments[count++] = (char*)"--no-gc-sections";
        arguments[count++] = (char*)"-Bdynamic";
        arguments[count++] = (char*)"-l";
        arguments[count++] = (char*)"fdriver_unused";
        const String8 bytes = foreign_driver_test_invoke(tally, directory, name, "--output", arguments, count, true, 42, arena);
        foreign_driver_test_structure(tally, bytes, ET_DYN, interpreter, name);
        const DynamicTestImage image = dynamic_test_image(bytes);
        const char* needed[4] = { 0 };
        const uint32_t expected = mode == 1 ? 2 : 1;
        const uint32_t found = dynamic_test_needed(&image, needed, BUSTER_ARRAY_LENGTH(needed));
        const bool first = found != 0 && needed[0] != 0 && strcmp(needed[0], mode == 2 ? "libfdriver_unused.so" : "libfdriver_pick.so") == 0;
        const bool second = mode != 1 || (found > 1 && needed[1] != 0 && strcmp(needed[1], "libfdriver_unused.so") == 0);
        foreign_test_expect(tally, image.valid && found == expected && first && second, "driver preserves library search mode and as-needed scope", name);
    }
    {
        char* arguments[] = {
            (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, files->objects[FOREIGN_DRIVER_TEST_CALL],
            (char*)"-L", (char*)directory, (char*)"--as-needed", (char*)"-Bdynamic", (char*)"--push-state",
            (char*)"-Bstatic", (char*)"--no-as-needed", (char*)"--push-state", (char*)"-Bdynamic",
            (char*)"--pop-state", (char*)"-lfdriver_pick", (char*)"--pop-state", (char*)"-lfdriver_unused",
        };
        const String8 bytes = foreign_driver_test_invoke(tally, directory, "nested_state", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        const DynamicTestImage image = dynamic_test_image(bytes);
        const char* needed[2] = { 0 };
        foreign_test_expect(tally, image.valid && dynamic_test_needed(&image, needed, BUSTER_ARRAY_LENGTH(needed)) == 0,
                            "nested state restores static library selection and as-needed", 0);
    }
    // Two files by one soname (#4194): the loader gets one file for the name, so the link binds to the first needed one
    // alone, and refuses driver_pick when only the second exports it, as GNU ld and lld refuse it; but a first one
    // under --as-needed that nothing needs leaves the name to the second, as GNU ld leaves it; and one file given before
    // and after its reference, under --as-needed, serves it once.
    for (uint32_t order = 0; order < 4; order += 1)
    {
        static const char* const names[] = { "clash_first_needed", "clash_second_first", "clash_first_unneeded", "clash_around_reference" };
        char* arguments[16];
        uint32_t count = 0;
        arguments[count++] = (char*)"-pie";
        arguments[count++] = (char*)"--dynamic-linker";
        arguments[count++] = interpreter.pointer;
        arguments[count++] = (char*)"-rpath";
        arguments[count++] = (char*)"$ORIGIN/fdriver_clash_b";
        if (order >= 2)
        {
            arguments[count++] = (char*)"--as-needed";
        }
        if (order == 3)
        {
            arguments[count++] = files->clash[1];
        }
        arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_CALL];
        arguments[count++] = files->clash[order == 1 ? 1 : order == 3 ? 1 : 0];
        if (order != 3)
        {
            arguments[count++] = files->clash[order == 1 ? 0 : 1];
        }
        const bool links = order != 0;
        const String8 bytes = foreign_driver_test_invoke(tally, directory, names[order], "-o", arguments, count, links, 42, arena);
        const DynamicTestImage image = dynamic_test_image(bytes);
        const char* needed[3] = { 0 };
        const uint32_t found = links ? dynamic_test_needed(&image, needed, BUSTER_ARRAY_LENGTH(needed)) : 0;
        foreign_test_expect(tally, !links || (image.valid && found == 1 && needed[0] != 0 && strcmp(needed[0], "libfdriver_clash.so") == 0),
                            "libraries by one soname are one DT_NEEDED entry", names[order]);
    }
    // Both needed in one round, for driver_unused and driver_pick: the first shadows the second, and driver_pick goes
    // to the next library that exports it, which is needed, as GNU ld and lld link it (#4194).
    {
        char* arguments[] = {
            (char*)"-pie", (char*)"--dynamic-linker", interpreter.pointer, (char*)"-rpath", (char*)"$ORIGIN/fdriver_clash_a:$ORIGIN",
            files->objects[FOREIGN_DRIVER_TEST_SCOPED_CALL], (char*)"--as-needed", files->clash[0], files->clash[1], files->needed,
        };
        const String8 bytes = foreign_driver_test_invoke(tally, directory, "clash_shadowed_in_round", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 49, arena);
        const DynamicTestImage image = dynamic_test_image(bytes);
        const char* needed[3] = { 0 };
        const uint32_t found = dynamic_test_needed(&image, needed, BUSTER_ARRAY_LENGTH(needed));
        foreign_test_expect(tally,
                            image.valid && found == 2 && needed[0] != 0 && strcmp(needed[0], "libfdriver_clash.so") == 0 && needed[1] != 0 &&
                                strcmp(needed[1], "libfdriver_pick.so") == 0,
                            "a library shadowed in the round that needs it leaves its name to the next", "clash_shadowed_in_round");
    }
    {
        char* arguments[] = {
            (char*)"-pie", (char*)"--dynamic-linker", interpreter.pointer, files->objects[FOREIGN_DRIVER_TEST_CALL], (char*)"-L", (char*)directory, (char*)"-lfdriver_quoted",
        };
        const String8 bytes = foreign_driver_test_invoke(tally, directory, "quoted_script_name", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        const DynamicTestImage image = dynamic_test_image(bytes);
        const char* needed[2] = { 0 };
        const uint32_t found = dynamic_test_needed(&image, needed, BUSTER_ARRAY_LENGTH(needed));
        foreign_test_expect(tally, image.valid && found == 1 && needed[0] != 0 && strcmp(needed[0], "libfdriver_pick.so") == 0,
                            "a script's quoted name with spaces is one file", "quoted_script_name");
    }
    ForeignTestPath no_archive;
    snprintf(no_archive, sizeof(no_archive), "%s/libfdriver_unused.a", directory);
    foreign_test_expect(tally, access(no_archive, F_OK) != 0 && errno == ENOENT, "scoped-static fixture has no DSO archive fallback", no_archive);
    for (uint32_t alias = 0; alias < 2; alias += 1)
    {
        const char* name = alias == 0 ? "scoped_static_restores_dso" : "scoped_bstatic_restores_dso";
        char* arguments[] = {
            (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, files->objects[FOREIGN_DRIVER_TEST_SCOPED_CALL],
            (char*)"-L", (char*)directory, (char*)"--as-needed", (char*)"--push-state",
            (char*)(alias == 0 ? "-static" : "-Bstatic"), (char*)"--push-state", (char*)"-Bdynamic", (char*)"--pop-state",
            (char*)"-lfdriver_pick", (char*)"--pop-state", (char*)"-lfdriver_unused",
        };
        const String8 bytes = foreign_driver_test_invoke(tally, directory, name, "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 49, arena);
        foreign_driver_test_structure(tally, bytes, ET_DYN, interpreter, name);
        const DynamicTestImage image = dynamic_test_image(bytes);
        const char* needed[2] = { 0 };
        const uint32_t found = dynamic_test_needed(&image, needed, BUSTER_ARRAY_LENGTH(needed));
        foreign_test_expect(tally, image.valid && found == 1 && needed[0] != 0 && strcmp(needed[0], "libfdriver_unused.so") == 0,
                            "scoped static archive is required and pop restores the required DSO", name);
    }
    foreign_test_expect(tally, system->found, "find explicit system CRT inputs", 0);
    if (system->found)
    {
        char* arguments[BUSTER_FOREIGN_DRIVER_TEST_ARGUMENTS];
        uint32_t count = 0;
        arguments[count++] = (char*)"-pie";
        arguments[count++] = (char*)"-dynamic-linker";
        arguments[count++] = interpreter.pointer;
        for (uint32_t i = 0; i < RUNTIME_OBJECT_END; i += 1)
        {
            arguments[count++] = system->objects[i];
        }
        arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_MAIN];
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(system->directories); i += 1)
        {
            arguments[count++] = system->directories[i];
        }
        arguments[count++] = (char*)"-lgcc";
        arguments[count++] = (char*)"--push-state";
        arguments[count++] = (char*)"--as-needed";
        arguments[count++] = (char*)"-lgcc_s";
        arguments[count++] = (char*)"--pop-state";
        arguments[count++] = (char*)"-lc";
        arguments[count++] = (char*)"-lgcc";
        arguments[count++] = (char*)"--push-state";
        arguments[count++] = (char*)"--as-needed";
        arguments[count++] = (char*)"-lgcc_s";
        arguments[count++] = (char*)"--pop-state";
        for (uint32_t i = RUNTIME_OBJECT_END; i < RUNTIME_OBJECTS; i += 1)
        {
            arguments[count++] = system->objects[i];
        }
        const String8 bytes = foreign_driver_test_invoke(tally, directory, "explicit_crt", "-o", arguments, count, true, 42, arena);
        foreign_driver_test_structure(tally, bytes, ET_DYN, interpreter, "explicit_crt");
    }
}

static void foreign_driver_test_oracles(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena, String8 interpreter)
{
    static const char* const linkers[] = {
        "ld.bfd",
        "ld.lld",
    };
    for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(linkers); l += 1)
    {
        for (uint32_t fixture = 0; fixture < 3; fixture += 1)
        {
            ForeignTestPath executable;
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(executable, sizeof(executable), "%s/fdriver_oracle_%u_%u", directory, l, fixture);
            snprintf(output, sizeof(output), "%s/fdriver_oracle_%u_%u.out", directory, l, fixture);
            snprintf(errors, sizeof(errors), "%s/fdriver_oracle_%u_%u.err", directory, l, fixture);
            char* arguments[16];
            uint32_t count = 0;
            arguments[count++] = (char*)linkers[l];
            arguments[count++] = (char*)"-o";
            arguments[count++] = executable;
            arguments[count++] = (char*)"-e";
            arguments[count++] = (char*)"_start";
            arguments[count++] = files->objects[fixture == 2 ? FOREIGN_DRIVER_TEST_CALL : FOREIGN_DRIVER_TEST_START];
            if (fixture == 2)
            {
                arguments[count++] = (char*)"-pie";
                arguments[count++] = (char*)"--dynamic-linker";
                arguments[count++] = interpreter.pointer;
                arguments[count++] = files->needed;
            }
            else
            {
                arguments[count++] = (char*)"-static";
                if (fixture == 1)
                {
                    arguments[count++] = (char*)"--gc-sections";
                    arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_DEAD];
                }
            }
            arguments[count] = 0;
            const bool linked = test_run(arguments, output, errors) == 0;
            foreign_test_expect(tally, linked, "reference linker accepts original driver fixture", linkers[l]);
            if (linked)
            {
                foreign_test_expect(tally, foreign_driver_test_run(directory, executable, output, errors, arena) == 42, "reference driver fixture exits 42", linkers[l]);
                const String8 bytes = foreign_test_read(arena, executable);
                foreign_driver_test_structure(tally, bytes, fixture == 2 ? ET_DYN : ET_EXEC, fixture == 2 ? interpreter : (String8){ 0 }, linkers[l]);
            }
        }
    }
}

static void foreign_driver_test_interpreter(ForeignTestTally* tally, const char* directory, const Runtime* searched)
{
    Runtime discovered;
    const RuntimeError found = runtime_discover_interpreter(&discovered);
    const bool same = found == RUNTIME_ERROR_NONE && discovered.loader_path.length == searched->loader_path.length &&
                      memcmp(discovered.loader_path.pointer, searched->loader_path.pointer, searched->loader_path.length) == 0;
    foreign_test_expect(tally, same, "interpreter-only discovery matches the whole search's interpreter", 0);
    bool unsearched = discovered.gcc_directory.length == 0 && discovered.gcc_versions.length == 0 && discovered.gcc_s_path.length == 0;
    for (uint32_t i = 0; i < RUNTIME_OBJECTS; i += 1)
    {
        unsearched = unsearched && discovered.object_paths[i].length == 0;
    }
    foreign_test_expect(tally, unsearched && discovered.probe_count != 0 && runtime_probes_current(&discovered),
                        "interpreter-only discovery records its paths without searching for GCC or the crt objects", 0);
    runtime_release(&discovered);

    char path[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(path, sizeof(path), "%s/interpreter-script.ld", directory);
    char text[4 * BUSTER_RUNTIME_PATH_BYTES];
    const RuntimeError expected[] = { RUNTIME_ERROR_NONE, RUNTIME_ERROR_MISSING, RUNTIME_ERROR_MISSING, RUNTIME_ERROR_IMPORT, RUNTIME_ERROR_FILE, RUNTIME_ERROR_MEMORY };
    // libc.so's archive, which the scripts name as the system's does.
    const String8 nonshared = searched->archives[searched->archive_count - 1].path;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(expected); i += 1)
    {
        int length = 0;
        if (i == 0 || i == 5)
        {
            length = snprintf(text, sizeof(text), "GROUP ( %.*s %.*s AS_NEEDED ( %.*s ) )\n", (int)searched->libc_path.length, searched->libc_path.pointer,
                              (int)nonshared.length, nonshared.pointer, (int)searched->loader_path.length, searched->loader_path.pointer);
        }
        else if (i == 1)
        {
            length = snprintf(text, sizeof(text), "GROUP ( %.*s %.*s )\n", (int)searched->libc_path.length, searched->libc_path.pointer, (int)nonshared.length,
                              nonshared.pointer);
        }
        else if (i == 2)
        {
            length = snprintf(text, sizeof(text), "GROUP ( libc.so.6 libc_nonshared.a AS_NEEDED ( ld-linux-x86-64.so.2 ) )\n");
        }
        else
        {
            length = snprintf(text, sizeof(text), "GROUP (\n");
        }
        const bool written = length > 0 && (uint32_t)length < sizeof(text) && test_write_file(path, text, (uint64_t)length);
        const bool removed = i != 4 || unlink(path) == 0;
        Runtime scripted;
        const bool begun = runtime_begin(&scripted);
        scripted.libc_script = begun ? runtime_copy_path(&scripted, path) : (String8){ 0 };
        scripted.probe_count = i == 5 ? scripted.probe_capacity : scripted.probe_count;
        const RuntimeError result = written && removed && scripted.libc_script.length != 0 ? runtime_read_interpreter(&scripted) : RUNTIME_ERROR_MEMORY;
        const bool loader = i == 0 ? scripted.loader_path.length == searched->loader_path.length &&
                            memcmp(scripted.loader_path.pointer, searched->loader_path.pointer, searched->loader_path.length) == 0 : scripted.loader_path.length == 0;
        foreign_test_expect(tally, result == expected[i] && loader, "interpreter script requirements and failure do not publish a partial path", path);
        runtime_release(&scripted);
    }
    unlink(path);
}

// The large object (ForeignDriverTestFiles.large): FOREIGN_DRIVER_TEST_START's _start and twice
// BUSTER_FOREIGN_DRIVER_LANE_BYTES of zeros in .rodata, so that its bytes pay for 3 lanes by default, or the CPUs'.
static bool foreign_driver_test_large(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files)
{
    char text[512];
    snprintf(text, sizeof(text),
             ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
             "mov $42,%%edi\nmov $60,%%eax\nsyscall\n.size _start,.-_start\n"
             ".section .rodata.large,\"a\",@progbits\n.globl driver_large\ndriver_large:\n.zero %llu\n"
             ".section .note.GNU-stack,\"\",@progbits\n",
             (unsigned long long)(2 * BUSTER_FOREIGN_DRIVER_LANE_BYTES));
    ForeignTestPath source;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(source, sizeof(source), "%s/fdriver_large.S", directory);
    snprintf(files->large, sizeof(files->large), "%s/fdriver_large.o", directory);
    snprintf(output, sizeof(output), "%s/fdriver_large_compile.out", directory);
    snprintf(errors, sizeof(errors), "%s/fdriver_large_compile.err", directory);
    char* arguments[] = {
        (char*)BUSTER_TEST_CC,
        (char*)"-c",
        (char*)"-fPIC",
        source,
        (char*)"-o",
        files->large,
        0,
    };
    struct stat status;
    const bool made = foreign_test_write(source, text, strlen(text)) && test_run(arguments, output, errors) == 0 && stat(files->large, &status) == 0 &&
                      (uint64_t)status.st_size >= 2 * BUSTER_FOREIGN_DRIVER_LANE_BYTES;
    foreign_test_expect(tally, made, "assemble the large driver fixture", files->large);
    return made;
}

// --time: a link reports every stage (the first inputs' opening and the session's start among them, with the session's
// lanes) and the phases of the resolution, the conversion and the writer on standard error, at 1 and 3 lanes and by
// default, and still writes the program; a link that fails reports no stages, only its diagnostic; one of 8 lanes
// started on one CPU runs on one lane, the most the command takes (foreign_driver_cpus), on a session of one; and by
// default, a link of one small object chooses one lane before any worker starts (#4273), on a session of one, and its
// opening reports the objects' bytes that chose it.
static void foreign_driver_test_time(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    static const char* const expected[] = {
        "link-foreign: ",
        "  arguments ",
        "  interpreter ",
        "  open ",
        "  lanes ",
        "  resolve ",
        " winners ",
        "  convert ",
        " sections ",
        " relocations ",
        " exports ",
        "  merge-strings ",
        "  write ",
        " lanes+symbols ",
        " chunks ",
        " finish ",
        "  release ",
    };
    const uint32_t cpus = foreign_driver_cpus();
    for (uint32_t way = 0; way < 5; way += 1)
    {
        const bool fails = way == 2;
        const bool pinned = way == 3;
        const bool chosen = way == 4;
        ForeignTestPath executable;
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(executable, sizeof(executable), "%s/fdriver_time_%u", directory, way);
        snprintf(output, sizeof(output), "%s/fdriver_time_%u.out", directory, way);
        snprintf(errors, sizeof(errors), "%s/fdriver_time_%u.err", directory, way);
        char* arguments[8];
        uint32_t count = 0;
        arguments[count++] = (char*)"/proc/self/exe";
        arguments[count++] = (char*)"link-foreign";
        arguments[count++] = (char*)"--time";
        if (!chosen)
        {
            arguments[count++] = way == 1 ? (char*)"--lanes=3" : pinned ? (char*)"--lanes=8" : (char*)"--lanes=1";
        }
        arguments[count++] = (char*)"-o";
        arguments[count++] = executable;
        arguments[count++] = fails ? files->objects[FOREIGN_DRIVER_TEST_POISON] : files->objects[FOREIGN_DRIVER_TEST_START];
        arguments[count] = 0;
        // The pinned way's child starts on this thread's first CPU alone, as posix_spawn gives it this thread's mask.
        uint64_t saved[16] = { 0 };
        const bool masked = pinned && syscall(SYS_sched_getaffinity, 0, sizeof(saved), saved) > 0;
        uint64_t one[16] = { 0 };
        uint32_t word = 0;
        while (masked && word + 1 < BUSTER_ARRAY_LENGTH(saved) && saved[word] == 0)
        {
            word += 1;
        }
        one[word] = saved[word] & (~saved[word] + 1);
        const bool narrowed = masked && syscall(SYS_sched_setaffinity, 0, sizeof(one), one) == 0;
        const int status = !pinned || narrowed ? test_run(arguments, output, errors) : -1;
        const bool restored = !narrowed || syscall(SYS_sched_setaffinity, 0, sizeof(saved), saved) == 0;
        const String8 report = foreign_test_read(arena, errors);
        // The lanes it ran on: 1, 3 (or fewer CPUs'), pinned 1, and by default 1, its object's bytes paying for no more.
        const uint32_t lanes = way == 1 ? (cpus < 3 ? cpus : 3) : 1;
        char header[64];
        snprintf(header, sizeof(header), " ms on %u lane%s\n", lanes, lanes == 1 ? "" : "s");
        bool complete = report.pointer != 0 && memmem(report.pointer, report.length, header, strlen(header)) != 0;
        // The opening's objects, by default: the object's own bytes.
        struct stat object;
        char opened[64];
        const bool sized = chosen && stat(files->objects[FOREIGN_DRIVER_TEST_START], &object) == 0;
        snprintf(opened, sizeof(opened), " objects %llu bytes\n", sized ? (unsigned long long)object.st_size : 0ull);
        const bool counted = report.pointer != 0 && memmem(report.pointer, report.length, " objects ", strlen(" objects ")) != 0;
        complete = complete && (chosen ? sized && memmem(report.pointer, report.length, opened, strlen(opened)) != 0 : !counted);
        // The session's lanes (#905, #4273): a small default link runs on 1 lane with no session threads (1 of 1).
        const uint32_t session = way == 1 ? lanes : 1;
        char sessioned[64];
        snprintf(sessioned, sizeof(sessioned), " session %u of %u\n", session, session);
        complete = complete && (fails || memmem(report.pointer, report.length, sessioned, strlen(sessioned)) != 0);
        bool none = report.pointer != 0;
        for (uint32_t i = 0; report.pointer != 0 && i < BUSTER_ARRAY_LENGTH(expected); i += 1)
        {
            const bool found = memmem(report.pointer, report.length, expected[i], strlen(expected[i])) != 0;
            complete = complete && found;
            none = none && (i == 0 || !found);
        }
        if (fails)
        {
            foreign_test_expect(tally, status > 0 && none, "a failed link with --time reports no stages", errors);
        }
        else
        {
            foreign_test_expect(tally, status == 0 && complete && restored, "--time reports every stage and phase, and the lanes it ran on", errors);
            foreign_driver_test_expect_runs(tally, status == 0, "a link with --time runs", executable, directory, executable, output, errors, arena);
        }
    }
}

// An object's weight, which chooses the default lanes (foreign_object_weight, #5847): compressed sections in the first
// batch of headers and in the last, partial one at their ch_size, and headers and streams that a malformed object lies
// about counted as stored, or at most BUSTER_FOREIGN_WEIGHT_SECTION_BYTES. The section headers end the bytes, which end
// a page before one that can't be read.
static void foreign_driver_test_weight(ForeignTestTally* tally)
{
    enum
    {
        WEIGHT_PLAIN,
        WEIGHT_COMPRESSED,
        WEIGHT_EXTENDED_COUNT,
        WEIGHT_COUNT_PAST_FILE,
        WEIGHT_HEADERS_PAST_FILE,
        WEIGHT_ENTRY_SIZE,
        WEIGHT_ELF32,
        WEIGHT_HUGE,
        WEIGHT_SMALLER,
        WEIGHT_OFFSET_PAST_FILE,
        WEIGHT_OFFSET_WRAPS,
        WEIGHT_SIZE_WRAPS,
        WEIGHT_SHORT_STREAM,
        WEIGHT_CASES,
    };
    static const char* const names[WEIGHT_CASES] = {
        "no compressed section",
        "two compressed sections",
        "the sections' number in section 0",
        "more sections than the file holds",
        "section headers past the file",
        "another section header size",
        "an ELF32 object",
        "ch_size of 2^64 - 1",
        "ch_size under the stream's size",
        "a stream past the file",
        "a stream whose offset wraps",
        "a stream whose size wraps",
        "a stream shorter than its header",
    };
    enum
    {
        SECTIONS = 11,
        STREAM = 64,
        LENGTH = sizeof(Elf64_Ehdr) + 2 * STREAM + SECTIONS * sizeof(Elf64_Shdr),
        PAGE = 4096,
    };
    uint8_t* const pages = mmap(0, 2 * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    const bool mapped = pages != MAP_FAILED && mprotect(pages + PAGE, PAGE, PROT_NONE) == 0;
    foreign_test_expect(tally, mapped, "map the weighed object", "weight");
    for (uint32_t which = 0; mapped && which < WEIGHT_CASES; which += 1)
    {
        const uint64_t streams = sizeof(Elf64_Ehdr);
        const uint64_t table = streams + 2 * STREAM;
        Elf64_Ehdr header = {
            .e_type = ET_REL,
            .e_shoff = table,
            .e_shentsize = sizeof(Elf64_Shdr),
            .e_shnum = SECTIONS,
        };
        memcpy(header.e_ident, ELFMAG, SELFMAG);
        header.e_ident[EI_CLASS] = ELFCLASS64;
        Elf64_Shdr sections[SECTIONS] = { 0 };
        const uint64_t flags = which == WEIGHT_PLAIN ? 0 : SHF_COMPRESSED;
        sections[2] = (Elf64_Shdr){ .sh_type = SHT_PROGBITS, .sh_flags = flags, .sh_offset = streams, .sh_size = STREAM };
        sections[SECTIONS - 1] = (Elf64_Shdr){ .sh_type = SHT_PROGBITS, .sh_flags = flags, .sh_offset = streams + STREAM, .sh_size = STREAM };
        Elf64_Chdr first = { .ch_type = ELFCOMPRESS_ZLIB, .ch_size = 5000000 };
        const Elf64_Chdr last = { .ch_type = ELFCOMPRESS_ZSTD, .ch_size = 1000 };
        const uint64_t last_added = last.ch_size - STREAM;
        uint64_t expected = LENGTH + last_added;
        switch (which)
        {
            case WEIGHT_COMPRESSED: expected += first.ch_size - STREAM; break;
            case WEIGHT_EXTENDED_COUNT:
                header.e_shnum = 0;
                sections[0].sh_size = SECTIONS;
                expected += first.ch_size - STREAM;
                break;
            case WEIGHT_COUNT_PAST_FILE:
                header.e_shnum = 0;
                sections[0].sh_size = UINT64_MAX;
                expected += first.ch_size - STREAM;
                break;
            case WEIGHT_PLAIN: expected = LENGTH; break;
            case WEIGHT_HEADERS_PAST_FILE:
                header.e_shoff = UINT64_MAX - 63;
                expected = LENGTH;
                break;
            case WEIGHT_ENTRY_SIZE:
                header.e_shentsize = 40;
                expected = LENGTH;
                break;
            case WEIGHT_ELF32:
                header.e_ident[EI_CLASS] = ELFCLASS32;
                expected = LENGTH;
                break;
            case WEIGHT_HUGE:
                first.ch_size = UINT64_MAX;
                expected += BUSTER_FOREIGN_WEIGHT_SECTION_BYTES;
                break;
            case WEIGHT_SMALLER: first.ch_size = STREAM - 1; break;
            case WEIGHT_OFFSET_PAST_FILE: sections[2].sh_offset = LENGTH - STREAM + 1; break;
            case WEIGHT_OFFSET_WRAPS: sections[2].sh_offset = UINT64_MAX - 8; break;
            case WEIGHT_SIZE_WRAPS: sections[2].sh_size = UINT64_MAX - 8; break;
            case WEIGHT_SHORT_STREAM: sections[2].sh_size = sizeof(Elf64_Chdr) - 1; break;
        }
        uint8_t* const bytes = pages + PAGE - LENGTH;
        memcpy(bytes, &header, sizeof(header));
        memcpy(bytes + streams, &first, sizeof(first));
        memcpy(bytes + streams + STREAM, &last, sizeof(last));
        memcpy(bytes + table, sections, sizeof(sections));
        const uint64_t weight = foreign_object_weight((String8){ .pointer = (char*)bytes, .length = LENGTH });
        foreign_test_expect(tally, weight == expected && foreign_driver_lanes(weight, BUSTER_FOREIGN_DRIVER_LANES) <= BUSTER_FOREIGN_DRIVER_LANES,
                            "an object's weight counts its compressed sections decompressed", names[which]);
    }
    if (pages != MAP_FAILED)
    {
        munmap(pages, 2 * PAGE);
    }
}

// The default lanes of an object whose bytes in the file pay for one lane and whose .debug_abbrev, decompressed, pays
// for three (#5847), and of one whose stored bytes pay for two and all of them for four: each links on those, into its
// link on one lane's bytes; and a copy of the first whose ch_size is 2^64 - 1 is
// refused on its default lanes with the diagnostic of its link on one.
static void foreign_driver_test_compressed(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const char text[] = ".globl _start\n_start:\nmov $42,%edi\nmov $60,%eax\nsyscall\n.section .debug_abbrev,\"\",@progbits\n.fill 7000000,1,1\n";
    const uint64_t mark = arena->length;
    ForeignTestPath source;
    static const char stored[] = ".data\n.fill 3300000,1,1\n";
    ForeignTestPath large_source;
    ForeignTestPath objects[3];
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(source, sizeof(source), "%s/fdriver_compressed.s", directory);
    snprintf(large_source, sizeof(large_source), "%s/fdriver_compressed_stored.s", directory);
    snprintf(objects[2], sizeof(objects[2]), "%s/fdriver_compressed_stored.o", directory);
    snprintf(objects[0], sizeof(objects[0]), "%s/fdriver_compressed.o", directory);
    snprintf(objects[1], sizeof(objects[1]), "%s/fdriver_compressed_huge.o", directory);
    snprintf(output, sizeof(output), "%s/fdriver_compressed.out", directory);
    snprintf(errors, sizeof(errors), "%s/fdriver_compressed.err", directory);
    char* assemble[] = { (char*)"as", (char*)"--compress-debug-sections=zlib", source, (char*)"-o", objects[0], 0 };
    // The assembler reads its files one after another, as one source.
    char* assemble_large[] = { (char*)"as", (char*)"--compress-debug-sections=zlib", source, large_source, (char*)"-o", objects[2], 0 };
    const bool assembled = foreign_test_write(source, text, sizeof(text) - 1) && test_run(assemble, output, errors) == 0 &&
                           foreign_test_write(large_source, stored, sizeof(stored) - 1) && test_run(assemble_large, output, errors) == 0;
    const String8 bytes = assembled ? foreign_test_read(arena, objects[0]) : (String8){ 0 };
    ImportElf elf = { 0 };
    bool ready = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
    bool found = false;
    for (uint32_t section = 1; ready && section < elf.section_count; section += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, section);
        if ((header.sh_flags & SHF_COMPRESSED) != 0 && header.sh_size >= sizeof(Elf64_Chdr))
        {
            const uint64_t huge = UINT64_MAX;
            memcpy(bytes.pointer + header.sh_offset + offsetof(Elf64_Chdr, ch_size), &huge, sizeof(huge));
            found = true;
        }
    }
    ready = ready && found && bytes.length < BUSTER_FOREIGN_DRIVER_LANE_BYTES && foreign_test_write(objects[1], bytes.pointer, bytes.length);
    foreign_test_expect(tally, ready, "assemble a compressed section that pays for lanes, and its malformed copy", errors);
    const uint32_t cpus = foreign_driver_cpus();
    const uint32_t listed = lane_test_process_cores();
    const uint32_t cores = listed != 0 ? listed : lane_core_count();
    const uint32_t most = cpus < cores ? cpus : cores;
    for (uint32_t object = 0; ready && object < 3; object += 1)
    {
        const bool refused = object == 1;
        const uint32_t paid = object == 2 ? 4 : 3;
        const uint32_t lanes = most < paid ? most : paid;
        String8 written[2] = { 0 };
        String8 said[2] = { 0 };
        int status[2] = { 0 };
        for (uint32_t way = 0; way < 2; way += 1)
        {
            ForeignTestPath executable;
            snprintf(executable, sizeof(executable), "%s/fdriver_compressed_%u_%u", directory, object, way);
            char* arguments[8];
            uint32_t count = 0;
            arguments[count++] = (char*)"/proc/self/exe";
            arguments[count++] = (char*)"link-foreign";
            arguments[count++] = (char*)"--time";
            if (way == 0)
            {
                arguments[count++] = (char*)"--lanes=1";
            }
            arguments[count++] = (char*)"-o";
            arguments[count++] = executable;
            arguments[count++] = objects[object];
            arguments[count] = 0;
            status[way] = test_run(arguments, output, errors);
            said[way] = foreign_test_read(arena, errors);
            if (!refused)
            {
                foreign_driver_test_expect_runs(tally, status[way] == 0, "a link of compressed sections runs", executable, directory, executable, output, errors, arena);
                written[way] = foreign_test_read(arena, executable);
            }
        }
        if (!refused)
        {
            char header[64];
            snprintf(header, sizeof(header), " ms on %u lane%s\n", lanes, lanes == 1 ? "" : "s");
            const bool chosen = said[1].pointer != 0 && memmem(said[1].pointer, said[1].length, header, strlen(header)) != 0;
            foreign_test_expect(tally, chosen, "a compressed section pays for lanes at its decompressed size", objects[object]);
            foreign_test_expect(tally, foreign_driver_test_same(written[0], written[1]), "a compressed section's link on its lanes writes its link on one lane's bytes", objects[object]);
        }
        else
        {
            foreign_test_expect(tally, status[0] > 0 && status[0] == status[1] && said[0].length != 0 && foreign_driver_test_same(said[0], said[1]),
                                "a compressed section of 2^64 - 1 bytes is refused alike on one lane and by default", objects[object]);
        }
    }
    arena_pop_to(arena, mark);
}

// What an archive adds to the bytes that choose the default lanes (foreign_archive_weight, #6429): its symbol index's
// bytes, wherever ar put the index and whatever the width of its numbers; all of it where the link reads every member,
// of a thin archive the container alone, which hasn't its members' bytes; and nothing where its first headers don't read.
// The bytes end a page before one that can't be read.
static void foreign_driver_test_archive_weight(ForeignTestTally* tally)
{
    enum
    {
        HEADER = BUSTER_IMPORT_ARCHIVE_HEADER_BYTES,
        INDEX = 96,
        NAMES = 32,
        MEMBER = 200,
        PAGE = 4096,
    };
    typedef struct ArchiveCase ArchiveCase;
    struct ArchiveCase
    {
        const char* name;
        // The headers' names in their order, each with its size below, or null.
        const char* headers[3];
        uint64_t sizes[3];
        uint32_t cut; // bytes that are missing at the end
        uint32_t flags;
        uint64_t index;
        bool thin;
        bool lone;
        bool all;
    };
    static const ArchiveCase cases[] = {
        { .name = "an empty archive" },
        { .name = "an empty thin archive", .thin = true },
        { .name = "a member and no index", .headers = { "a.o/" }, .sizes = { MEMBER }, .all = true },
        { .name = "long names, a member and no index", .headers = { "//", "a.o/" }, .sizes = { NAMES, MEMBER }, .all = true },
        { .name = "an index and a member", .headers = { "/", "a.o/" }, .sizes = { INDEX, MEMBER }, .index = INDEX },
        { .name = "an index alone", .headers = { "/" }, .sizes = { INDEX }, .index = INDEX },
        { .name = "an index before the long names", .headers = { "/", "//", "a.o/" }, .sizes = { INDEX, NAMES, MEMBER }, .index = INDEX },
        { .name = "an index behind the long names", .headers = { "//", "/", "a.o/" }, .sizes = { NAMES, INDEX, MEMBER }, .index = INDEX },
        { .name = "an index of 64-bit numbers", .headers = { "/SYM64/", "a.o/" }, .sizes = { INDEX, MEMBER }, .index = INDEX },
        { .name = "a thin archive with an index", .headers = { "/", "//", "/0" }, .sizes = { INDEX, NAMES, MEMBER }, .index = INDEX, .thin = true },
        { .name = "a thin archive without an index", .headers = { "//", "/0" }, .sizes = { NAMES, MEMBER }, .thin = true, .all = true },
        { .name = "a thin archive under --whole-archive", .headers = { "/", "//", "/0" }, .sizes = { INDEX, NAMES, MEMBER }, .flags = BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE, .thin = true, .all = true },
        { .name = "an index that ends past the file", .headers = { "/" }, .sizes = { INDEX }, .cut = 1 },
        { .name = "an index's header that the file cuts short", .headers = { "/" }, .sizes = { 0 }, .cut = 2 },
        { .name = "long names that end past the file", .headers = { "/", "//" }, .sizes = { INDEX, NAMES }, .cut = 1 },
        { .name = "an index under --whole-archive", .headers = { "/", "a.o/" }, .sizes = { INDEX, MEMBER }, .flags = BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE, .all = true },
        { .name = "a lone object", .headers = { "/", "a.o/" }, .sizes = { INDEX, MEMBER }, .lone = true, .all = true },
    };
    // Small indexes, as static hello's 111 KB, leave a link on one lane, and the first that count take it to all.
    foreign_test_expect(tally, foreign_driver_lanes(foreign_index_weight(BUSTER_FOREIGN_INDEX_LEAST - 1), 8) == 1 && foreign_driver_lanes(foreign_index_weight(BUSTER_FOREIGN_INDEX_LEAST), BUSTER_FOREIGN_DRIVER_LANES) == BUSTER_FOREIGN_DRIVER_LANES,
                        "archives' indexes pay for no lane or for all", "weight");
    char* const pages = mmap(0, 2 * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    const bool mapped = pages != MAP_FAILED && mprotect(pages + PAGE, PAGE, PROT_NONE) == 0;
    foreign_test_expect(tally, mapped, "map the weighed archive", "weight");
    for (uint32_t which = 0; mapped && which < BUSTER_ARRAY_LENGTH(cases); which += 1)
    {
        const ArchiveCase* const c = &cases[which];
        uint64_t length = sizeof(BUSTER_IMPORT_ARCHIVE_MAGIC) - 1;
        uint64_t stored[BUSTER_ARRAY_LENGTH(c->headers)] = { 0 };
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(c->headers) && c->headers[i] != 0; i += 1)
        {
            // A thin archive's member is a file of its own, whose size its header has.
            stored[i] = c->thin && strcmp(c->headers[i], "/0") == 0 ? 0 : c->sizes[i];
            length += HEADER + stored[i];
        }
        length -= c->cut;
        char whole[PAGE];
        memset(whole, 0, sizeof(whole));
        memcpy(whole, c->thin ? BUSTER_IMPORT_THIN_ARCHIVE_MAGIC : BUSTER_IMPORT_ARCHIVE_MAGIC, sizeof(BUSTER_IMPORT_ARCHIVE_MAGIC) - 1);
        uint64_t at = sizeof(BUSTER_IMPORT_ARCHIVE_MAGIC) - 1;
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(c->headers) && c->headers[i] != 0; i += 1)
        {
            foreign_test_header(whole + at, c->headers[i], c->sizes[i]);
            at += HEADER + stored[i];
        }
        const ForeignInput input = {
            .kind = FOREIGN_KIND_ARCHIVE,
            .flags = c->flags,
            .lone = c->lone,
            .bytes = {
                .pointer = pages + PAGE - length,
                .length = length,
            },
        };
        memcpy(input.bytes.pointer, whole, length);
        uint64_t indexes = 0;
        const uint64_t weight = foreign_archive_weight(&input, &indexes);
        foreign_test_expect(tally, weight == (c->all ? length : 0) && indexes == c->index, "an archive's weight is what the link reads of it", c->name);
    }
    if (pages != MAP_FAILED)
    {
        munmap(pages, 2 * PAGE);
    }
}

// 60,000 names that begin so make an index of more than BUSTER_FOREIGN_INDEX_LEAST.
#define BUSTER_FOREIGN_TEST_LONG_NAME "a_name_in_the_index_which_is_as_long_as_those_that_cxx_compilers_make_of_templates_"

// Links `inputs` by default and on one lane: the default has to be `lanes`, both outputs the same bytes, and the program to run.
static void foreign_driver_test_default_lanes(ForeignTestTally* tally, const char* directory, const char* stem, const char* name, char* const* inputs, uint32_t count, uint32_t lanes, Arena* arena)
{
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(output, sizeof(output), "%s/%s.out", directory, stem);
    snprintf(errors, sizeof(errors), "%s/%s.err", directory, stem);
    String8 written[2] = { 0 };
    String8 said[2] = { 0 };
    for (uint32_t way = 0; way < 2; way += 1)
    {
        ForeignTestPath executable;
        snprintf(executable, sizeof(executable), "%s/%s_%u", directory, stem, way);
        char* arguments[16] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"--time", way == 0 ? (char*)"--lanes=1" : (char*)"--eh-frame-hdr", (char*)"-u", (char*)"_start", (char*)"-o", executable };
        memcpy(arguments + 8, inputs, count * sizeof(char*));
        const int status = test_run(arguments, output, errors);
        said[way] = foreign_test_read(arena, errors);
        foreign_driver_test_expect_runs(tally, status == 0, "a link from an archive runs", executable, directory, executable, output, errors, arena);
        written[way] = foreign_test_read(arena, executable);
    }
    char header[64];
    snprintf(header, sizeof(header), " ms on %u lane%s\n", lanes, lanes == 1 ? "" : "s");
    foreign_test_expect(tally, said[1].pointer != 0 && memmem(said[1].pointer, said[1].length, header, strlen(header)) != 0, "an archive pays for lanes", name);
    foreign_test_expect(tally, foreign_driver_test_same(written[0], written[1]), "an archive's link on its lanes writes its link on one lane's bytes", name);
}

// The most lanes that a link takes by default: one per core, and BUSTER_FOREIGN_DRIVER_LANES on a larger machine.
static uint32_t foreign_driver_test_most_lanes(void)
{
    const uint32_t cpus = foreign_driver_cpus();
    const uint32_t listed = lane_test_process_cores();
    const uint32_t cores = listed != 0 ? listed : lane_core_count();
    const uint32_t eligible = cpus < cores ? cpus : cores;
    return eligible < BUSTER_FOREIGN_DRIVER_LANES ? eligible : BUSTER_FOREIGN_DRIVER_LANES;
}

// The default lanes of a link whose code is all in one archive (#6429): one with an index that pays for lanes, over a
// small member; and one without an index, whose member is large. Each links on the lanes that its weight pays for, more
// than one, into its link on one lane's bytes, and runs.
static void foreign_driver_test_archive_lanes(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const char start[] = ".globl _start\n_start:\nmov $42,%edi\nmov $60,%eax\nsyscall\n";
    static const char* const more[2] = {
        ".altmacro\n.macro named n\n.globl " BUSTER_FOREIGN_TEST_LONG_NAME "\\n\n" BUSTER_FOREIGN_TEST_LONG_NAME "\\n:\n.byte 0\n.endm\n.data\n.set i,0\n.rept 60000\nnamed %i\n.set i,i+1\n.endr\n",
        ".data\n.fill 3300000,1,1\n",
    };
    static const char* const names[2] = { "an index that pays for lanes", "a large archive without an index" };
    const uint32_t most = foreign_driver_test_most_lanes();
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(output, sizeof(output), "%s/fdriver_archive_lanes.out", directory);
    snprintf(errors, sizeof(errors), "%s/fdriver_archive_lanes.err", directory);
    for (uint32_t which = 0; which < 2; which += 1)
    {
        const uint64_t mark = arena->length;
        ForeignTestPath sources[2];
        ForeignTestPath object;
        ForeignTestPath archive;
        snprintf(sources[0], sizeof(sources[0]), "%s/fdriver_archive_lanes_start.s", directory);
        snprintf(sources[1], sizeof(sources[1]), "%s/fdriver_archive_lanes_%u.s", directory, which);
        snprintf(object, sizeof(object), "%s/fdriver_archive_lanes_%u.o", directory, which);
        snprintf(archive, sizeof(archive), "%s/fdriver_archive_lanes_%u.a", directory, which);
        char* assemble[] = { (char*)"as", sources[0], sources[1], (char*)"-o", object, 0 };
        bool ready = foreign_test_write(sources[0], start, sizeof(start) - 1) && foreign_test_write(sources[1], more[which], strlen(more[which])) && test_run(assemble, output, errors) == 0;
        if (ready && which == 0)
        {
            char* const members[] = { object };
            ready = foreign_test_write_archive(archive, members, 1, false, arena);
        }
        else if (ready)
        {
            const String8 member = foreign_test_read(arena, object);
            const uint64_t magic = sizeof(BUSTER_IMPORT_ARCHIVE_MAGIC) - 1;
            char* const bytes = arena_push(arena, magic + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES + member.length, 1);
            ready = member.pointer != 0 && bytes != 0;
            if (ready)
            {
                memcpy(bytes, BUSTER_IMPORT_ARCHIVE_MAGIC, magic);
                foreign_test_header(bytes + magic, "large.o/", member.length);
                memcpy(bytes + magic + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES, member.pointer, member.length);
                ready = foreign_test_write(archive, bytes, magic + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES + member.length);
            }
        }
        const ForeignInput input = {
            .kind = FOREIGN_KIND_ARCHIVE,
            .bytes = ready ? foreign_test_read(arena, archive) : (String8){ 0 },
        };
        uint64_t indexes = 0;
        const uint64_t weight = ready && input.bytes.pointer != 0 ? foreign_archive_weight(&input, &indexes) : 0;
        const uint32_t lanes = ready && input.bytes.pointer != 0 ? foreign_driver_lanes(weight + foreign_index_weight(indexes), most) : 0;
        foreign_test_expect(tally, lanes > 1 || (lanes == 1 && most == 1), "make an archive that pays for lanes", names[which]);
        if (lanes != 0)
        {
            char stem[32];
            snprintf(stem, sizeof(stem), "fdriver_archive_lanes_%u", which);
            foreign_driver_test_default_lanes(tally, directory, stem, names[which], (char*[]){ archive }, 1, lanes, arena);
        }
        arena_pop_to(arena, mark);
    }
}

// The default lanes of a link with three archives (#6429), whose indexes count together: each is far too small to pay for lanes,
// and their sum lies just above the least that does, or just below it. The program's code is in the last one's member.
static void foreign_driver_test_archive_sum(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    enum
    {
        ARCHIVES = 3,
        // An index's bytes for each name: its member's place, the name with a letter and six digits, and the end.
        NAME = 4 + sizeof(BUSTER_FOREIGN_TEST_LONG_NAME) - 1 + 7 + 1,
    };
    static const char start[] = ".globl _start\n_start:\ncall foreign_lanes_last\nmov %eax,%edi\nmov $60,%eax\nsyscall\n";
    static const char* const names[2] = { "three archives just below the least", "three archives just above the least" };
    const uint32_t most = foreign_driver_test_most_lanes();
    ForeignTestPath output;
    ForeignTestPath errors;
    ForeignTestPath source;
    ForeignTestPath started;
    snprintf(output, sizeof(output), "%s/fdriver_archive_sum.out", directory);
    snprintf(errors, sizeof(errors), "%s/fdriver_archive_sum.err", directory);
    snprintf(source, sizeof(source), "%s/fdriver_archive_sum.s", directory);
    snprintf(started, sizeof(started), "%s/fdriver_archive_sum_start.o", directory);
    char* assemble[] = { (char*)"as", source, (char*)"-o", started, 0 };
    bool ready = foreign_test_write(source, start, sizeof(start) - 1) && test_run(assemble, output, errors) == 0;
    foreign_test_expect(tally, ready, "assemble the program that starts from three archives", source);
    for (uint32_t above = 0; ready && above < 2; above += 1)
    {
        const uint64_t mark = arena->length;
        // Two names less each, or one more, than fit into the least.
        const uint32_t count = (uint32_t)(BUSTER_FOREIGN_INDEX_LEAST / (ARCHIVES * NAME)) + (above != 0 ? 1 : -2);
        ForeignTestPath archives[ARCHIVES];
        uint64_t indexes = 0;
        uint64_t weight = 0;
        bool alone = true;
        for (uint32_t a = 0; ready && a < ARCHIVES; a += 1)
        {
            char text[512];
            ForeignTestPath object;
            snprintf(text, sizeof(text), "%s.altmacro\n.macro named n\n.globl " BUSTER_FOREIGN_TEST_LONG_NAME "%c\\n\n" BUSTER_FOREIGN_TEST_LONG_NAME "%c\\n:\n.byte 0\n.endm\n.data\n.set i,100000\n.rept %u\nnamed %%i\n.set i,i+1\n.endr\n",
                     a == ARCHIVES - 1 ? ".globl foreign_lanes_last\nforeign_lanes_last:\nmov $42,%eax\nret\n" : "", (char)('a' + a), (char)('a' + a), count);
            snprintf(object, sizeof(object), "%s/fdriver_archive_sum_%u_%u.o", directory, above, a);
            snprintf(archives[a], sizeof(archives[a]), "%s/fdriver_archive_sum_%u_%u.a", directory, above, a);
            assemble[3] = object;
            ready = foreign_test_write(source, text, strlen(text)) && test_run(assemble, output, errors) == 0 && foreign_test_write_archive(archives[a], (char*[]){ object }, 1, false, arena);
            const ForeignInput input = {
                .kind = FOREIGN_KIND_ARCHIVE,
                .bytes = ready ? foreign_test_read(arena, archives[a]) : (String8){ 0 },
            };
            ready = ready && input.bytes.pointer != 0;
            uint64_t index = 0;
            weight += ready ? foreign_archive_weight(&input, &index) : 0;
            alone = alone && index != 0 && foreign_index_weight(index) == 0;
            indexes += index;
        }
        const bool near = above != 0 ? indexes >= BUSTER_FOREIGN_INDEX_LEAST && indexes < BUSTER_FOREIGN_INDEX_LEAST + 1024 : indexes < BUSTER_FOREIGN_INDEX_LEAST && indexes + 1024 > BUSTER_FOREIGN_INDEX_LEAST;
        foreign_test_expect(tally, ready && alone && near && weight == 0, "make archives whose indexes come to the least that pays for lanes together", names[above]);
        if (ready)
        {
            char stem[32];
            snprintf(stem, sizeof(stem), "fdriver_archive_sum_%u", above);
            foreign_driver_test_default_lanes(tally, directory, stem, names[above], (char*[]){ started, archives[0], archives[1], archives[2] }, 1 + ARCHIVES, above != 0 ? most : 1, arena);
        }
        arena_pop_to(arena, mark);
    }
}

// A link whose threads can't start (#501, #905): in a child limited to the processes it has, link-foreign on 3 lanes
// must run on one lane (its session's fallback, which no later stage retries) and link, as on one lane, which starts no
// thread; and by default (#594), the large object, whose bytes pay for lanes, link on one lane, and a small one, which
// takes one, link. RLIMIT_NPROC doesn't limit root, and with one CPU the command takes one lane. An alarm, which execve
// keeps, ends a child that hangs.
static void foreign_driver_test_unstarted(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena, bool large)
{
    static const char sentinel[] = "existing driver output\000must survive failed link\377";
    if (geteuid() == 0)
    {
        printf("  %s: a team that doesn't start isn't checked as root, whom RLIMIT_NPROC doesn't limit\n", tally->check);
    }
    for (uint32_t way = 0; geteuid() != 0 && way < 4; way += 1)
    {
        const bool chosen = way >= 2;
        const bool laned = way == 1 && foreign_driver_cpus() > 1;
        const bool skipped = way == 2 && !large;
        ForeignTestPath executable;
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(executable, sizeof(executable), "%s/fdriver_unstarted_%u", directory, way);
        snprintf(output, sizeof(output), "%s/fdriver_unstarted_%u.out", directory, way);
        snprintf(errors, sizeof(errors), "%s/fdriver_unstarted_%u.err", directory, way);
        char* arguments[8];
        uint32_t count = 0;
        arguments[count++] = (char*)"/proc/self/exe";
        arguments[count++] = (char*)"link-foreign";
        if (!chosen)
        {
            arguments[count++] = way == 0 ? (char*)"--lanes=1" : (char*)"--lanes=3";
        }
        arguments[count++] = (char*)"-o";
        arguments[count++] = executable;
        arguments[count++] = way == 2 ? files->large : files->objects[FOREIGN_DRIVER_TEST_START];
        arguments[count] = 0;
        const bool prepared = !skipped && foreign_test_write(executable, sentinel, sizeof(sentinel));
        fflush(stdout);
        fflush(stderr);
        const pid_t child = prepared ? fork() : -1;
        if (child == 0)
        {
#if BUSTER_SANITIZER_RESOURCES
            const bool limited = setenv("BUSTER_TEST_NO_LANE_THREADS", "1", 1) == 0;
#else
            const struct rlimit limit = {
                .rlim_cur = 0,
                .rlim_max = 0,
            };
            const bool limited = setrlimit(RLIMIT_NPROC, &limit) == 0;
#endif
            const int out = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            const int err = open(errors, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (out >= 0 && err >= 0 && dup2(out, 1) == 1 && dup2(err, 2) == 2 && limited)
            {
                alarm(BUSTER_TEST_RUN_SECONDS);
                execv(arguments[0], arguments);
            }
            _exit(127);
        }
        int status = 0;
        const bool waited = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status);
        const int exited = waited ? WEXITSTATUS(status) : -1;
        if (laned)
        {
            const String8 diagnostic = foreign_test_read(arena, errors);
            foreign_driver_test_expect_runs(tally, exited == 0 && diagnostic.length == 0, "a link of --lanes whose threads can't start runs on one lane", errors, directory, executable, output, errors, arena);
        }
        else if (way == 2 && !skipped)
        {
            foreign_driver_test_expect_runs(tally, exited == 0, "a link that chose its lanes runs on one when its threads can't start", executable, directory, executable, output, errors, arena);
        }
        else if (!skipped)
        {
            foreign_driver_test_expect_runs(tally, exited == 0, "a link on one lane starts no thread", executable, directory, executable, output, errors, arena);
        }
    }
}

// The command's threads (#501, #905): a library preloaded into link-foreign counts its calls of pthread_create, which
// its session makes once for the whole command, before any input is opened, one per lane past the first: none on one
// lane, and on 3 (or the CPUs') as many as the lanes past the first, for a static executable, a PIE, and with section
// GC, unwind deduplication and string merging after the conversion; and by default, whatever lanes its objects' bytes
// then pay for (#594), the most the command takes (BUSTER_FOREIGN_DRIVER_LANES, at most the CPUs' cores, #905, and its
// lane 1, which counts them, where one core leaves it no other), for a small object and for the large one, whose link on
// the lanes its bytes pay for writes the bytes of its link on one lane, which starts none. Each program must still run:
// after the command has ended, and from the command's exit, which the test stops with ptrace before the command's
// address space goes (foreign_driver_test_link_traced, #5055). An output that the command still held open for writing
// as it exited, as the large link's shared mapping of it did until the address space was torn down, fails the run from
// the exit with ETXTBSY every time, and the run after the end whenever the teardown comes after the command's parent
// has seen it end.
static void foreign_driver_test_threads(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena, String8 interpreter, bool large)
{
    static const char counter[] = "#define _GNU_SOURCE\n"
                                  "#include <dlfcn.h>\n"
                                  "#include <pthread.h>\n"
                                  "#include <stdio.h>\n"
                                  "#include <stdlib.h>\n"
                                  "typedef int (*Create)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);\n"
                                  "static unsigned created;\n"
                                  "int pthread_create(pthread_t* thread, const pthread_attr_t* attributes, void* (*start)(void*), void* argument)\n"
                                  "{\n"
                                  "    Create create = (Create)dlsym(RTLD_NEXT, \"pthread_create\");\n"
                                  "    __atomic_add_fetch(&created, 1, __ATOMIC_RELAXED);\n"
                                  "    return create != 0 ? create(thread, attributes, start, argument) : 11;\n"
                                  "}\n"
                                  "__attribute__((destructor)) static void report(void)\n"
                                  "{\n"
                                  "    const char* path = getenv(\"FDRIVER_THREADS\");\n"
                                  "    FILE* file = path != 0 ? fopen(path, \"w\") : 0;\n"
                                  "    if (file != 0)\n"
                                  "    {\n"
                                  "        fprintf(file, \"%u\\n\", created);\n"
                                  "        fclose(file);\n"
                                  "    }\n"
                                  "}\n";
    ForeignTestPath source;
    ForeignTestPath library;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(source, sizeof(source), "%s/fdriver_threads.c", directory);
    snprintf(library, sizeof(library), "%s/fdriver_threads.so", directory);
    snprintf(output, sizeof(output), "%s/fdriver_threads.out", directory);
    snprintf(errors, sizeof(errors), "%s/fdriver_threads.err", directory);
    char* compile[] = {
        (char*)BUSTER_TEST_CC,
        (char*)"-shared",
        (char*)"-fPIC",
        (char*)"-O1",
        source,
        (char*)"-o",
        library,
        0,
    };
    const bool built = foreign_test_write(source, counter, strlen(counter)) && test_run(compile, output, errors) == 0;
    foreign_test_expect(tally, built, "compile the preloaded counter of pthread_create", source);
    const uint32_t cpus = foreign_driver_cpus();
    // The large object's link on its lanes by default, which its link on one lane must write again.
    String8 chosen_bytes = { 0 };
    // Ways 7 and 8 give --threads, lld's most rather than a count (#5848): 1 for the large object, 3 for the small one.
    for (uint32_t way = 0; built && way < 9; way += 1)
    {
        const uint64_t saved = arena->length;
        const bool chosen = way == 4 || way == 5;
        const bool on_large = way == 5 || way == 6 || way == 7;
        const uint32_t most = BUSTER_FOREIGN_DRIVER_LANES < cpus ? BUSTER_FOREIGN_DRIVER_LANES : cpus;
        // Without --lanes, small links pick 1 lane before any worker starts (0 threads); large links start only what their bytes pay for (#4273).
        uint32_t paid = 1;
        if (on_large && large)
        {
            struct stat large_stat;
            if (stat(files->large, &large_stat) == 0)
            {
                paid = foreign_driver_lanes((uint64_t)large_stat.st_size, most);
            }
        }
        const uint32_t listed = chosen && on_large ? lane_test_process_cores() : 0;
        const uint32_t cores = listed != 0 ? listed : lane_core_count();
        const uint32_t per_core = cores < paid ? cores : paid;
        const uint32_t lanes = way == 0 || way >= 6 ? 1 : chosen ? (on_large ? per_core : 1) : cpus < 3 ? cpus : 3;
        const uint32_t threads = chosen && on_large && paid > 1 && per_core < 2 ? 1 : lanes - 1;
        ForeignTestPath executable;
        ForeignTestPath counted;
        ForeignTestPath lanes_counted;
        char preload[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
        char count_path[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
        char lanes_path[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
        snprintf(executable, sizeof(executable), "%s/fdriver_threads_%u", directory, way);
        snprintf(counted, sizeof(counted), "%s/fdriver_threads_%u.count", directory, way);
        snprintf(lanes_counted, sizeof(lanes_counted), "%s/fdriver_threads_%u.lanes", directory, way);
        snprintf(preload, sizeof(preload), "LD_PRELOAD=%s", library);
        snprintf(count_path, sizeof(count_path), "FDRIVER_THREADS=%s", counted);
        snprintf(lanes_path, sizeof(lanes_path), "BUSTER_TEST_THREADS=%s", lanes_counted);
        char* arguments[16];
        uint32_t count = 0;
        arguments[count++] = (char*)"/proc/self/exe";
        arguments[count++] = (char*)"link-foreign";
        if (!chosen)
        {
            arguments[count++] = way == 7 ? (char*)"--threads=1" : way == 8 ? (char*)"--threads=3" : way == 0 || way == 6 ? (char*)"--lanes=1" : (char*)"--lanes=3";
        }
        arguments[count++] = (char*)"-o";
        arguments[count++] = executable;
        if (on_large)
        {
            arguments[count++] = files->large;
        }
        else if (way == 2)
        {
            arguments[count++] = (char*)"-pie";
            arguments[count++] = (char*)"--dynamic-linker";
            arguments[count++] = interpreter.pointer;
            arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_CALL];
            arguments[count++] = files->needed;
        }
        else
        {
            arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_START];
        }
        if (way == 3)
        {
            arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_DEAD];
            arguments[count++] = (char*)"--gc-sections";
            arguments[count++] = (char*)"--dedup-unwind";
            arguments[count++] = (char*)"--merge-strings";
        }
        arguments[count] = 0;
        // The environment without its own LD_PRELOAD, FDRIVER_THREADS and BUSTER_TEST_THREADS, and with the counter's
        // and the lanes' own count's (lane_threads_report), which a static executable, where nothing is preloaded, gives
        // alone.
        uint64_t inherited = 0;
        for (char** entry = environ; entry != 0 && *entry != 0; entry += 1)
        {
            inherited += 1;
        }
        char** environment = BUSTER_ARENA_PUSH_ARRAY(arena, char*, inherited + 4);
        uint64_t used = 0;
        for (uint64_t i = 0; environment != 0 && i < inherited; i += 1)
        {
            if (strncmp(environ[i], "LD_PRELOAD=", strlen("LD_PRELOAD=")) != 0 && strncmp(environ[i], "FDRIVER_THREADS=", strlen("FDRIVER_THREADS=")) != 0 &&
                strncmp(environ[i], "BUSTER_TEST_THREADS=", strlen("BUSTER_TEST_THREADS=")) != 0)
            {
                environment[used] = environ[i];
                used += 1;
            }
        }
        unlink(counted);
        unlink(lanes_counted);
        // Traced, so that its program runs from the command's exit as well (foreign_driver_test_link_traced); but not
        // under AddressSanitizer, whose leak check stops the process's threads with ptrace as it exits, which a traced
        // process refuses: such a build's program runs after the command's end alone.
#if __has_feature(address_sanitizer)
        const bool traced = false;
#else
        const bool traced = true;
#endif
        ForeignTestPath exit_output;
        ForeignTestPath exit_errors;
        snprintf(exit_output, sizeof(exit_output), "%s.exit.out", executable);
        snprintf(exit_errors, sizeof(exit_errors), "%s.exit.err", executable);
        TestRun at_exit = { 0 };
        int status = -1;
        if (environment != 0)
        {
            environment[used] = preload;
            environment[used + 1] = count_path;
            environment[used + 2] = lanes_path;
            environment[used + 3] = 0;
            status = traced ? foreign_driver_test_link_traced(arguments, output, errors, environment, directory, executable, exit_output, exit_errors, arena, &at_exit) : test_run_environment(arguments, output, errors, environment);
        }
        const String8 text = foreign_test_read(arena, counted);
        const String8 lanes_text = foreign_test_read(arena, lanes_counted);
        char expected[32];
        char lanes_expected[32];
        snprintf(lanes_expected, sizeof(lanes_expected), "%u\n", threads);
#if __has_feature(thread_sanitizer)
        // ThreadSanitizer starts a thread of its own with the process's first other one, through the same call.
        const uint32_t detector = threads > 0 ? 1 : 0;
#else
        const uint32_t detector = 0;
#endif
        snprintf(expected, sizeof(expected), "%u\n", threads + detector);
        // The preloaded counter's, but in a static executable, and the lanes' own, which doesn't see a sanitizer's thread.
        const bool preloaded = BUSTER_HOST_STATIC_EXECUTABLE ||
                               (text.pointer != 0 && text.length == strlen(expected) && memcmp(text.pointer, expected, text.length) == 0);
        const bool started = preloaded && lanes_text.pointer != 0 && lanes_text.length == strlen(lanes_expected) &&
                             memcmp(lanes_text.pointer, lanes_expected, lanes_text.length) == 0;
        char detail[BUSTER_FOREIGN_TEST_PATH_BYTES + 128];
        snprintf(detail, sizeof(detail), "%s: %.*s thread(s) preloaded, %.*s by the lanes, for %u lane(s)", executable,
                 text.pointer != 0 ? (int)strcspn(text.pointer, "\n") : 0, text.pointer != 0 ? text.pointer : "",
                 lanes_text.pointer != 0 ? (int)strcspn(lanes_text.pointer, "\n") : 0, lanes_text.pointer != 0 ? lanes_text.pointer : "", lanes);
        const bool ran = !on_large || large;
        foreign_test_expect(tally, !ran || (status == 0 && started), "link-foreign starts a thread per lane past the first, once for the command", detail);
        // Its program's run from the command's exit: an output that the command still held open for writing as it exited
        // fails it with ETXTBSY every time.
        const bool exit_ran = at_exit.spawn_error == 0 && at_exit.wait_error == 0 && !at_exit.timed_out && WIFEXITED(at_exit.status) && WEXITSTATUS(at_exit.status) == 42;
        char exit_how[384];
        char exit_detail[BUSTER_FOREIGN_TEST_PATH_BYTES + 512];
        if (at_exit.spawn_error == ECHILD)
        {
            snprintf(exit_how, sizeof(exit_how), "the command never stopped at its exit");
        }
        else
        {
            foreign_driver_test_describe(&at_exit, exit_errors, arena, exit_how, sizeof(exit_how));
        }
        snprintf(exit_detail, sizeof(exit_detail), "%s: %s", executable, exit_how);
        foreign_test_expect(tally, !ran || !traced || (status == 0 && exit_ran), "a link on the command's threads runs from the command's exit, its output closed", exit_detail);
        // And after the command has ended, once: the merge queue's failures of this run (six candidates, 2026-12-12 to
        // 2026-12-14) were ETXTBSY from an output the command still held open (#5055), which retrying the run hid
        // rather than fixed. A spawn starved of processes or memory is retried by test_run_status itself.
        if (ran)
        {
            foreign_driver_test_expect_runs(tally, status == 0, "a link on the command's threads runs", executable, directory, executable, output, errors, arena);
        }
        arena_pop_to(arena, saved);
        // Read after the pop: the large link's bytes stay below the next way's pushes.
        if (way == 5 && ran)
        {
            chosen_bytes = foreign_test_read(arena, executable);
        }
        if ((way == 6 || way == 7) && ran)
        {
            const uint64_t mark = arena->length;
            const String8 one = foreign_test_read(arena, executable);
            foreign_test_expect(tally, foreign_driver_test_same(chosen_bytes, one), "a link on the lanes its bytes pay for writes its link on one lane's bytes", executable);
            arena_pop_to(arena, mark);
        }
    }
}

// -shared, with its soname by -soname and by GNU ld's -h: a library without an entry point or an interpreter, with
// DT_SONAME and its definition exported, which a PIE that calls it through its PLT links and the loader runs.
static void foreign_driver_test_shared(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena, String8 interpreter)
{
    static const char* const forms[] = { "-soname", "-h" };
    for (uint32_t form = 0; form < BUSTER_ARRAY_LENGTH(forms); form += 1)
    {
        ForeignTestPath library_directory;
        ForeignTestPath library;
        ForeignTestPath output;
        ForeignTestPath errors;
        char soname[64];
        snprintf(library_directory, sizeof(library_directory), "%s/fdriver_shared_%u", directory, form);
        snprintf(soname, sizeof(soname), "libfdriver_ours%u.so", form);
        snprintf(library, sizeof(library), "%s/%s", library_directory, soname);
        snprintf(output, sizeof(output), "%s/link.out", library_directory);
        snprintf(errors, sizeof(errors), "%s/link.err", library_directory);
        char* arguments[] = {
            (char*)"/proc/self/exe",
            (char*)"link-foreign",
            (char*)"-shared",
            (char*)forms[form],
            soname,
            (char*)"-o",
            library,
            files->objects[FOREIGN_DRIVER_TEST_FIRST],
            0,
        };
        const bool linked = mkdir(library_directory, 0755) == 0 && test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, linked, "driver links a shared library", forms[form]);
        const String8 bytes = linked ? foreign_test_read(arena, library) : (String8){ 0 };
        const DynamicTestImage image = dynamic_test_image(bytes);
        uint64_t value = 0;
        bool named = false;
        const Elf64_Shdr* strings = dynamic_test_section(&image, ".dynstr");
        if (image.valid && strings != 0 && dynamic_test_tag(&image, DT_SONAME, &value) && value < strings->sh_size)
        {
            named = strcmp((const char*)dynamic_test_bytes(&image, strings) + value, soname) == 0;
        }
        bool interpreted = false;
        for (uint32_t p = 0; image.valid && p < image.header->e_phnum; p += 1)
        {
            interpreted = interpreted || image.program_headers[p].p_type == PT_INTERP;
        }
        Elf64_Sym pick = { 0 };
        const bool exported = image.valid && foreign_dynamic_test_symbol(&image, "driver_pick", &pick) != 0 && pick.st_shndx != SHN_UNDEF;
        foreign_test_expect(tally, image.valid && image.header->e_entry == 0 && !interpreted && named && exported,
                            "a shared library has no entry point or interpreter, its soname and its export", forms[form]);
        // A PIE that calls driver_pick, which returns 42, from the library.
        ForeignTestPath executable;
        snprintf(executable, sizeof(executable), "%s/fdriver_shared_program_%u", directory, form);
        char* program[] = {
            (char*)"/proc/self/exe",
            (char*)"link-foreign",
            (char*)"-pie",
            (char*)"--dynamic-linker",
            interpreter.pointer,
            (char*)"-o",
            executable,
            files->objects[FOREIGN_DRIVER_TEST_CALL],
            library,
            0,
        };
        const bool built = linked && test_run(program, output, errors) == 0;
        foreign_test_expect(tally, built && foreign_driver_test_run(library_directory, executable, output, errors, arena) == 42, "a PIE runs the shared library's function",
                            forms[form]);
    }
}

static bool foreign_driver_test_contains(String8 text, const char* needle)
{
    return text.pointer != 0 && strstr(text.pointer, needle) != 0;
}

// Runs a link that must be refused and returns its diagnostics.
static String8 foreign_driver_test_diagnostic(ForeignTestTally* tally, const char* directory, const char* name, char* const* inputs, uint32_t count, Arena* arena)
{
    ForeignTestPath errors;
    snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
    foreign_driver_test_invoke(tally, directory, name, "-o", inputs, count, false, 0, arena);
    return foreign_test_read(arena, errors);
}

// The command's exit (#4273): link-foreign's process leaves its inputs' mappings and its arenas to its exit, which a
// process without lanes hands to the exit helper (#1444) and one with lanes to the kernel, and takes its arenas' huge
// pages advised or not as its host says. Whichever way, the link is the same: on one lane and on 3, with the helper
// forced (BUSTER_EXIT_HELPER=1, wherever PID 1 would reap it or not) and refused (=0), and with its arenas' huge pages
// advised (BUSTER_TEST_HUGE_ADVICE=1) and unadvised (=0), the same status and bytes, and --time's report written
// whole before the descriptors close. Each program must still run.
static void foreign_driver_test_exit(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    static const char* const lanes[2] = { "--lanes=1", "--lanes=3" };
    static const char* const settings[4] = { "BUSTER_EXIT_HELPER=0", "BUSTER_EXIT_HELPER=1", "BUSTER_TEST_HUGE_ADVICE=1", "BUSTER_TEST_HUGE_ADVICE=0" };
    String8 first = { 0 };
    for (uint32_t way = 0; way < 8; way += 1)
    {
        const uint64_t saved = arena->length;
        ForeignTestPath executable;
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(executable, sizeof(executable), "%s/fdriver_exit_%u", directory, way);
        snprintf(output, sizeof(output), "%s/fdriver_exit_%u.out", directory, way);
        snprintf(errors, sizeof(errors), "%s/fdriver_exit_%u.err", directory, way);
        char* arguments[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)lanes[way / 4], (char*)"--time", (char*)"-o", executable,
                              files->objects[FOREIGN_DRIVER_TEST_START], 0 };
        // The environment without the two settings, then with this way's.
        uint64_t inherited = 0;
        for (char** entry = environ; entry != 0 && *entry != 0; entry += 1)
        {
            inherited += 1;
        }
        char** environment = BUSTER_ARENA_PUSH_ARRAY(arena, char*, inherited + 2);
        uint64_t used = 0;
        for (uint64_t i = 0; environment != 0 && i < inherited; i += 1)
        {
            if (strncmp(environ[i], "BUSTER_EXIT_HELPER=", strlen("BUSTER_EXIT_HELPER=")) != 0 &&
                strncmp(environ[i], "BUSTER_TEST_HUGE_ADVICE=", strlen("BUSTER_TEST_HUGE_ADVICE=")) != 0)
            {
                environment[used] = environ[i];
                used += 1;
            }
        }
        int status = -1;
        if (environment != 0)
        {
            environment[used] = (char*)settings[way % 4];
            environment[used + 1] = 0;
            status = test_run_environment(arguments, output, errors, environment);
        }
        const String8 report = foreign_test_read(arena, errors);
        char detail[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        snprintf(detail, sizeof(detail), "%s: %s %s", executable, lanes[way / 4], settings[way % 4]);
        foreign_test_expect(tally, status == 0 && foreign_driver_test_contains(report, "link-foreign: ") && foreign_driver_test_contains(report, "  release "),
                            "link-foreign links and reports its stages whole, however its process exits", detail);
        foreign_driver_test_expect_runs(tally, status == 0, "a link by a process that leaves its memory to its exit runs", detail, directory, executable, output, errors, arena);
        arena_pop_to(arena, saved);
        // Read after the pop: the first link's bytes stay below the next way's pushes.
        if (way == 0)
        {
            first = foreign_test_read(arena, executable);
        }
        else
        {
            const uint64_t mark = arena->length;
            foreign_test_expect(tally, foreign_driver_test_same(first, foreign_test_read(arena, executable)),
                                "the same bytes with and without the exit helper, with advised and unadvised huge pages, on one lane and on three", detail);
            arena_pop_to(arena, mark);
        }
    }
}

// .preinit_array (buster#5027): collected before .init_array in every executable kind, bounded by
// __preinit_array_start/end, rooted under section GC, and refused in a shared library as GNU ld refuses it.
static void foreign_driver_test_preinit(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    {
        char* arguments[] = {
            files->objects[FOREIGN_DRIVER_TEST_PREINIT],
        };
        foreign_driver_test_invoke(tally, directory, "preinit_static", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    // No static-PIE case here: a crt-less static PIE has no startup to apply the entry's RELATIVE relocation
    // before _start walks it (with crt1.o it runs; verified end to end, #5027).
    {
        char* arguments[] = {
            (char*)"-pie",
            files->objects[FOREIGN_DRIVER_TEST_PREINIT],
        };
        foreign_driver_test_invoke(tally, directory, "preinit_pie", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"-no-pie",
            files->objects[FOREIGN_DRIVER_TEST_PREINIT],
        };
        foreign_driver_test_invoke(tally, directory, "preinit_no_pie", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"--gc-sections",
            files->objects[FOREIGN_DRIVER_TEST_PREINIT],
        };
        foreign_driver_test_invoke(tally, directory, "preinit_gc", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"-shared",
            files->objects[FOREIGN_DRIVER_TEST_PREINIT],
        };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "preinit_shared", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
        foreign_test_expect(tally,
                            foreign_driver_test_contains(diagnostic, "DT_PREINIT_ARRAY in shared object") &&
                                foreign_driver_test_contains(diagnostic, files->objects[FOREIGN_DRIVER_TEST_PREINIT]),
                            "a .preinit_array in a shared library is refused by input", diagnostic.pointer);
    }
}

// Local and hidden IFUNCs in a shared library (#5026): stubs with IRELATIVE slots the loader applies, at every
// lane count the conversion is driven with here (default and 3).
static void foreign_driver_test_shared_ifunc(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    ForeignTestPath library;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(library, sizeof(library), "%s/fdriver_ifunc_lib.so", directory);
    snprintf(output, sizeof(output), "%s/fdriver_ifunc_lib.out", directory);
    snprintf(errors, sizeof(errors), "%s/fdriver_ifunc_lib.err", directory);
    char* build[] = {
        (char*)"/proc/self/exe",
        (char*)"link-foreign",
        (char*)"-shared",
        files->objects[FOREIGN_DRIVER_TEST_IFUNC_LIB],
        (char*)"-o",
        library,
        0,
    };
    foreign_test_expect(tally, test_run(build, output, errors) == 0, "link a shared library with local and hidden IFUNCs", 0);
    for (uint32_t lanes = 0; lanes < 2; lanes += 1)
    {
        char* arguments[] = {
            (char*)"-pie",
            (char*)"--lanes",
            lanes == 0 ? (char*)"1" : (char*)"3",
            files->objects[FOREIGN_DRIVER_TEST_IFUNC_LIB_MAIN],
            library,
        };
        foreign_driver_test_invoke(tally, directory, lanes == 0 ? "shared_ifunc_1" : "shared_ifunc_3", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
}

// .gnu.warning sections (#5035): a tied warning prints once at its reference, a plain one on load, and
// --fatal-warnings fails the link after printing, writing nothing.
static void foreign_driver_test_warnings(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    {
        char* arguments[] = {
            (char*)"--fatal-warnings",
            files->objects[FOREIGN_DRIVER_TEST_WARNING_CALLER],
            files->objects[FOREIGN_DRIVER_TEST_WARNING],
        };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "warning_fatal", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
        foreign_test_expect(tally,
                            foreign_driver_test_contains(diagnostic, "in function `_start':") &&
                                foreign_driver_test_contains(diagnostic, ": warning: myfn is deprecated, use myfn2") &&
                                foreign_driver_test_contains(diagnostic, ": warning: plain warning text"),
                            "--fatal-warnings prints the tied and plain warnings, then fails", diagnostic.pointer);
        foreign_driver_test_invoke(tally, directory, "warning_fatal_refused", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), false, 0, arena);
    }
    {
        char* arguments[] = {
            files->objects[FOREIGN_DRIVER_TEST_WARNING_CALLER],
            files->objects[FOREIGN_DRIVER_TEST_WARNING],
        };
        foreign_driver_test_invoke(tally, directory, "warning_plain_link", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        // No reference to myfn: the tied warning stays silent, the plain one still prints (and fails the link).
        char* arguments[] = {
            (char*)"--fatal-warnings",
            files->objects[FOREIGN_DRIVER_TEST_START],
            files->objects[FOREIGN_DRIVER_TEST_WARNING],
        };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "warning_unref", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
        foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, ": warning: plain warning text") &&
                                       !foreign_driver_test_contains(diagnostic, "deprecated"),
                            "an unreferenced tied warning does not print; the plain one does", diagnostic.pointer);
    }
    {
        // --no-fatal-warnings last restores the default.
        char* arguments[] = {
            (char*)"--fatal-warnings",
            (char*)"--no-fatal-warnings",
            files->objects[FOREIGN_DRIVER_TEST_WARNING_CALLER],
            files->objects[FOREIGN_DRIVER_TEST_WARNING],
        };
        foreign_driver_test_invoke(tally, directory, "warning_no_fatal", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        // Without room for the warnings, or for the marks of their symbols, the search fails rather than find none (#5955).
        char* inputs[] = {
            files->objects[FOREIGN_DRIVER_TEST_WARNING_CALLER],
            files->objects[FOREIGN_DRIVER_TEST_WARNING],
        };
        const uint64_t saved = arena->length;
        ForeignCommand command = { 0 };
        Foreign foreign = { 0 };
        ForeignLink converted = { 0 };
        Arena names = arena_reserve(1ull << 28);
        const bool ready = foreign_test_command(&command, inputs, BUSTER_ARRAY_LENGTH(inputs), arena) && foreign_run(&foreign, &command, 1, 0).error == FOREIGN_ERROR_NONE &&
                           foreign_link_build_kind(&converted, &foreign, arena, &names, RUNTIME_KIND_STATIC, (String8){ 0 }, (ForeignLinkOptions){ .entry = foreign_string("_start") }).error == FOREIGN_LINK_ERROR_NONE;
        foreign_test_expect(tally, ready, "convert the warning fixture", "warning_room");
        ForeignDriverWarning storage[3];
        for (uint32_t room = 0; ready && room <= BUSTER_ARRAY_LENGTH(storage); room += 1)
        {
            // The fixture has two warnings: no room, room for one, for both, and for both with their marks.
            Arena small = { .base = (uint8_t*)storage, .capacity = room * sizeof(storage[0]) };
            uint32_t printed = 0;
            const bool fits = foreign_driver_warnings(&foreign, &converted, &small, &printed);
            foreign_test_expect(tally, fits == (room == BUSTER_ARRAY_LENGTH(storage)) && (!fits || printed == 2), "a warning search without room fails", "warning_room");
        }
        foreign_release(&foreign);
        arena_release(&names);
        arena_pop_to(arena, saved);
    }
}

// Single-dash long options (#5023, GNU ld's getopt_long_only): every spelling below links the start fixture and
// produces the double-dash form's bytes. -export-dynamic is the one gcc/clang -rdynamic passes.
static void foreign_driver_test_single_dash(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    static const char* const pairs[][2] = {
        { "sd_export", "-export-dynamic" },
        { "sd_gc", "-gc-sections" },
        { "sd_no_gc", "-no-gc-sections" },
        { "sd_no_undefined", "-no-undefined" },
        { "sd_as_needed", "-as-needed" },
        { "sd_no_as_needed", "-no-as-needed" },
        { "sd_whole", "-whole-archive" },
        { "sd_strip_all", "-strip-all" },
        { "sd_strip_debug", "-strip-debug" },
        { "sd_entry_eq", "-entry=_start" },
        // Not -l with the name anes=2.
        { "sd_lanes", "-lanes=2" },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(pairs); i += 1)
    {
        char* arguments[] = {
            (char*)pairs[i][1],
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        foreign_driver_test_invoke(tally, directory, pairs[i][0], "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"-start-group",
            files->objects[FOREIGN_DRIVER_TEST_START],
            (char*)"-end-group",
            (char*)"-push-state",
            (char*)"-pop-state",
        };
        foreign_driver_test_invoke(tally, directory, "sd_group_state", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"-e_start",
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        foreign_driver_test_invoke(tally, directory, "sd_entry_joined", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char joined[BUSTER_FOREIGN_TEST_PATH_BYTES + 4];
        snprintf(joined, sizeof(joined), "-L%s", directory);
        char* arguments[] = {
            joined,
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        foreign_driver_test_invoke(tally, directory, "sd_L_joined", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        ForeignTestPath script;
        snprintf(script, sizeof(script), "%s/fdriver_sd.ver", directory);
        foreign_test_expect(tally, foreign_test_write(script, "{ global: _start; local: *; };\n", 29), "write version script fixture", 0);
        char* separate[] = {
            (char*)"-version-script",
            script,
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        char joined_arg[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
        snprintf(joined_arg, sizeof(joined_arg), "-version-script=%s", script);
        char* joined[] = {
            joined_arg,
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        const String8 first = foreign_driver_test_invoke(tally, directory, "sd_version_separate", "-o", separate, BUSTER_ARRAY_LENGTH(separate), true, 42, arena);
        const String8 second = foreign_driver_test_invoke(tally, directory, "sd_version_joined", "-o", joined, BUSTER_ARRAY_LENGTH(joined), true, 42, arena);
        foreign_test_expect(tally, foreign_driver_test_same(first, second), "-version-script FILE and -version-script=FILE agree", 0);
    }
    {
        ForeignTestPath list;
        snprintf(list, sizeof(list), "%s/fdriver_sd.list", directory);
        foreign_test_expect(tally, foreign_test_write(list, "{ _start; };\n", 13), "write dynamic list fixture", 0);
        char* arguments[] = {
            (char*)"-dynamic-list",
            list,
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        foreign_driver_test_invoke(tally, directory, "sd_dynamic_list", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        // -hNAME and --soname NAME (separate) on a shared library, checked by its DT_SONAME bytes.
        static const char* const sonames[][2] = {
            { "sd_soname_h", "-hlibsd.so" },
            { "sd_soname_sep", "--soname" },
        };
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(sonames); i += 1)
        {
            ForeignTestPath library;
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(library, sizeof(library), "%s/fdriver_%s.so", directory, sonames[i][0]);
            snprintf(output, sizeof(output), "%s/fdriver_%s.out", directory, sonames[i][0]);
            snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, sonames[i][0]);
            char* arguments[] = {
                (char*)"/proc/self/exe",
                (char*)"link-foreign",
                (char*)"-shared",
                (char*)sonames[i][1],
                i == 0 ? files->objects[FOREIGN_DRIVER_TEST_START] : (char*)"libsd.so",
                i == 0 ? (char*)"-o" : files->objects[FOREIGN_DRIVER_TEST_START],
                i == 0 ? library : (char*)"-o",
                i == 0 ? 0 : library,
                0,
            };
            const bool made = test_run(arguments, output, errors) == 0;
            const String8 bytes = made ? foreign_test_read(arena, library) : (String8){ 0 };
            foreign_test_expect(tally, made && bytes.pointer != 0 && memmem(bytes.pointer, bytes.length, "libsd.so", 8) != 0,
                                "single-dash/separate soname spellings write DT_SONAME", sonames[i][0]);
        }
    }
}

// One-shot SHA-1/MD5 oracles for --build-id (#5044), independent of the writer's streaming digests.
static void foreign_driver_test_sha1(const uint8_t* bytes, uint64_t length, uint8_t* output)
{
    uint32_t state[5] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u };
    uint64_t at = 0;
    const uint64_t total = length + 9 + 64 - (length + 9) % 64;
    while (at < total)
    {
        uint8_t block[64];
        for (uint32_t i = 0; i < 64; i += 1)
        {
            block[i] = at + i < length ? bytes[at + i] : at + i == length ? 0x80 : 0;
        }
        if (at + 64 == total)
        {
            for (uint32_t i = 0; i < 8; i += 1)
            {
                block[63 - i] = (uint8_t)(length * 8 >> (8 * i));
            }
        }
        uint32_t words[80];
        for (uint32_t i = 0; i < 16; i += 1)
        {
            words[i] = ((uint32_t)block[4 * i] << 24) | ((uint32_t)block[4 * i + 1] << 16) | ((uint32_t)block[4 * i + 2] << 8) | block[4 * i + 3];
        }
        for (uint32_t i = 16; i < 80; i += 1)
        {
            const uint32_t joined = words[i - 3] ^ words[i - 8] ^ words[i - 14] ^ words[i - 16];
            words[i] = (joined << 1) | (joined >> 31);
        }
        uint32_t a = state[0];
        uint32_t b = state[1];
        uint32_t c = state[2];
        uint32_t d = state[3];
        uint32_t e = state[4];
        for (uint32_t i = 0; i < 80; i += 1)
        {
            const uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
            const uint32_t k = i < 20 ? 0x5a827999u : i < 40 ? 0x6ed9eba1u : i < 60 ? 0x8f1bbcdcu : 0xca62c1d6u;
            const uint32_t next = ((a << 5) | (a >> 27)) + f + e + k + words[i];
            e = d;
            d = c;
            c = (b << 30) | (b >> 2);
            b = a;
            a = next;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
        at += 64;
    }
    for (uint32_t i = 0; i < 5; i += 1)
    {
        output[4 * i] = (uint8_t)(state[i] >> 24);
        output[4 * i + 1] = (uint8_t)(state[i] >> 16);
        output[4 * i + 2] = (uint8_t)(state[i] >> 8);
        output[4 * i + 3] = (uint8_t)state[i];
    }
}

static void foreign_driver_test_md5(const uint8_t* bytes, uint64_t length, uint8_t* output)
{
    static const uint32_t rounds[64] = {
        0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u, 0x698098d8u, 0x8b44f7afu, 0xffff5bb1u,
        0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u, 0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u,
        0xd8a1e681u, 0xe7d3fbc8u, 0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au, 0xfffa3942u,
        0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u, 0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u,
        0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u, 0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du,
        0x85845dd1u, 0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u,
    };
    static const uint8_t shifts[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
    };
    uint32_t state[4] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u };
    uint64_t at = 0;
    const uint64_t total = length + 9 + 64 - (length + 9) % 64;
    while (at < total)
    {
        uint8_t block[64];
        for (uint32_t i = 0; i < 64; i += 1)
        {
            block[i] = at + i < length ? bytes[at + i] : at + i == length ? 0x80 : 0;
        }
        if (at + 64 == total)
        {
            for (uint32_t i = 0; i < 8; i += 1)
            {
                block[56 + i] = (uint8_t)(length * 8 >> (8 * i));
            }
        }
        uint32_t words[16];
        for (uint32_t i = 0; i < 16; i += 1)
        {
            words[i] = (uint32_t)block[4 * i] | ((uint32_t)block[4 * i + 1] << 8) | ((uint32_t)block[4 * i + 2] << 16) | ((uint32_t)block[4 * i + 3] << 24);
        }
        uint32_t a = state[0];
        uint32_t b = state[1];
        uint32_t c = state[2];
        uint32_t d = state[3];
        for (uint32_t i = 0; i < 64; i += 1)
        {
            uint32_t f = 0;
            uint32_t word_at = 0;
            if (i < 16)
            {
                f = (b & c) | (~b & d);
                word_at = i;
            }
            else if (i < 32)
            {
                f = (d & b) | (~d & c);
                word_at = (5 * i + 1) % 16;
            }
            else if (i < 48)
            {
                f = b ^ c ^ d;
                word_at = (3 * i + 5) % 16;
            }
            else
            {
                f = c ^ (b | ~d);
                word_at = (7 * i) % 16;
            }
            const uint32_t summed = a + f + rounds[i] + words[word_at];
            const uint32_t shift = shifts[i];
            a = d;
            d = c;
            c = b;
            b += (summed << shift) | (summed >> (32 - shift));
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        at += 64;
    }
    for (uint32_t i = 0; i < 4; i += 1)
    {
        output[4 * i] = (uint8_t)state[i];
        output[4 * i + 1] = (uint8_t)(state[i] >> 8);
        output[4 * i + 2] = (uint8_t)(state[i] >> 16);
        output[4 * i + 3] = (uint8_t)(state[i] >> 24);
    }
}

// Whether `bytes`' PT_GNU_STACK carries PF_X.
static bool foreign_driver_test_stack_executable(String8 bytes)
{
    ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
    if (!image.valid)
    {
        image = executable_test_image_of(bytes, ET_DYN);
    }
    const Elf64_Phdr* stack = image.valid ? executable_test_segment(&image, PT_GNU_STACK) : 0;
    return stack != 0 && (stack->p_flags & PF_X) != 0;
}

// The descriptor of `bytes`' build-id note, or 0 for none.
static const uint8_t* foreign_driver_test_note_id(String8 bytes, uint32_t* descriptor)
{
    ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
    if (!image.valid)
    {
        image = executable_test_image_of(bytes, ET_DYN);
    }
    const Elf64_Shdr* note = image.valid ? executable_test_section(&image, ".note.gnu.build-id") : 0;
    const uint8_t* result = note != 0 && note->sh_size > sizeof(Elf64_Nhdr) + 4 ? (const uint8_t*)bytes.pointer + note->sh_offset + sizeof(Elf64_Nhdr) + 4 : 0;
    *descriptor = result != 0 ? (uint32_t)(note->sh_size - sizeof(Elf64_Nhdr) - 4) : 0;
    return result;
}

// Whether the symbol table of the ELF file `bytes` defines `name`.
static bool foreign_driver_test_defines(String8 bytes, const char* name)
{
    ForeignDriverSymbolsTable symbols = foreign_driver_symbols_table(bytes);
    Elf64_Sym symbol = { 0 };
    const uint32_t found = foreign_driver_symbols_find(&symbols, name, &symbol);
    return found != 0 && symbol.st_shndx != SHN_UNDEF;
}

// The program headers of `type` in `bytes`, UINT32_MAX for bytes that aren't an ELF file's.
static uint32_t foreign_driver_test_segments(String8 bytes, uint32_t type)
{
    Elf64_Ehdr header = { 0 };
    uint32_t count = UINT32_MAX;
    if (bytes.pointer != 0 && bytes.length >= sizeof(header))
    {
        memcpy(&header, bytes.pointer, sizeof(header));
        count = header.e_phoff <= bytes.length && header.e_phnum <= (bytes.length - header.e_phoff) / sizeof(Elf64_Phdr) ? 0 : UINT32_MAX;
    }
    for (uint32_t i = 0; count != UINT32_MAX && i < header.e_phnum; i += 1)
    {
        Elf64_Phdr program;
        memcpy(&program, bytes.pointer + header.e_phoff + i * sizeof(program), sizeof(program));
        count += program.p_type == type ? 1 : 0;
    }
    return count;
}

// Writes to `text` what the ELF file `bytes` says of its notes: its loaded note sections as name@alignment:size, then
// after a bar its PT_NOTEs as the sections in each joined by +, @alignment and =how many notes a walk by that alignment
// reads, "broken" for one that doesn't end at the segment's end.
static void foreign_driver_test_describe_notes(String8 bytes, char* text, uint64_t capacity)
{
    const ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
    uint64_t used = 0;
    text[0] = 0;
    for (uint32_t i = 1; image.valid && i < image.header->e_shnum; i += 1)
    {
        const Elf64_Shdr* section = &image.section_headers[i];
        if (section->sh_type == SHT_NOTE && (section->sh_flags & SHF_ALLOC) != 0 && used < capacity)
        {
            used += (uint64_t)snprintf(text + used, capacity - used, "%s@%llu:%llu ", image.names + section->sh_name, (unsigned long long)section->sh_addralign,
                                       (unsigned long long)section->sh_size);
        }
    }
    used += used < capacity ? (uint64_t)snprintf(text + used, capacity - used, "|") : 0;
    for (uint32_t p = 0; image.valid && p < image.header->e_phnum; p += 1)
    {
        const Elf64_Phdr* segment = &image.program_headers[p];
        if (segment->p_type == PT_NOTE)
        {
            const char* separator = " ";
            for (uint32_t i = 1; i < image.header->e_shnum && used < capacity; i += 1)
            {
                const Elf64_Shdr* section = &image.section_headers[i];
                if (section->sh_type == SHT_NOTE && section->sh_offset >= segment->p_offset && section->sh_offset + section->sh_size <= segment->p_offset + segment->p_filesz)
                {
                    used += (uint64_t)snprintf(text + used, capacity - used, "%s%s", separator, image.names + section->sh_name);
                    separator = "+";
                }
            }
            const uint64_t alignment = segment->p_align > 4 ? segment->p_align : 4;
            uint32_t notes = 0;
            uint64_t at = 0;
            bool whole = segment->p_offset <= bytes.length && segment->p_filesz <= bytes.length - segment->p_offset;
            while (whole && at < segment->p_filesz)
            {
                Elf64_Nhdr note;
                whole = segment->p_filesz - at >= sizeof(note) + 4;
                if (whole)
                {
                    memcpy(&note, bytes.pointer + segment->p_offset + at, sizeof(note));
                    whole = note.n_namesz == 4 && memcmp(bytes.pointer + segment->p_offset + at + sizeof(note), "GNU", 4) == 0;
                    at = executable_align(at + sizeof(note) + 4, alignment) + note.n_descsz;
                    whole = whole && at <= segment->p_filesz;
                    at = executable_align(at, alignment);
                    notes += 1;
                }
            }
            used += used < capacity ? (uint64_t)snprintf(text + used, capacity - used, whole ? "@%llu=%u" : "@%llu=broken", (unsigned long long)segment->p_align, notes) : 0;
        }
    }
}

// The notes of a link without a build ID and with one, of the default layout and of -dT's inserted section (#5033,
// #5848, #5920): each has a PT_NOTE that a reader can walk, and there are as many program headers as there is room for.
// The expected text was read beside GNU ld 2.42's and lld 23's outputs of the same lines: one SHT_NOTE section per note
// name, and a PT_NOTE per run of one alignment, are theirs. The order is the writer's, as each linker has its own, and
// so is the property note's PT_NOTE of its own.
static void foreign_driver_test_notes(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    static const char script[] = "SECTIONS { .note.package : { *(.note.package) } } INSERT AFTER .note.gnu.build-id;\n";
    static const struct
    {
        const char* build_id;
        bool inserted;
        ForeignDriverTestFixture fixture;
        uint32_t program_headers;
        const char* notes;
    } cases[] = {
        {
            "--build-id=none",
            false,
            FOREIGN_DRIVER_TEST_NOTES_START,
            5,
            ".note.package@4:20 | .note.package@4=1",
        },
        {
            "--build-id=sha1",
            false,
            FOREIGN_DRIVER_TEST_NOTES_START,
            5,
            ".note.gnu.build-id@4:36 .note.package@4:20 | .note.gnu.build-id+.note.package@4=2",
        },
        {
            "--build-id=none",
            true,
            FOREIGN_DRIVER_TEST_NOTES_START,
            5,
            ".note.package@4:20 | .note.package@4=1",
        },
        {
            "--build-id=sha1",
            true,
            FOREIGN_DRIVER_TEST_NOTES_START,
            5,
            ".note.gnu.build-id@4:36 .note.package@4:20 | .note.gnu.build-id+.note.package@4=2",
        },
        {
            "--build-id=none",
            false,
            FOREIGN_DRIVER_TEST_NOTES_WORDS,
            5,
            ".note.package@4:20 .note.words@4:20 | .note.package+.note.words@4=2",
        },
        {
            "--build-id=sha1",
            false,
            FOREIGN_DRIVER_TEST_NOTES_WORDS,
            5,
            ".note.gnu.build-id@4:36 .note.package@4:20 .note.words@4:20 | .note.gnu.build-id+.note.package+.note.words@4=3",
        },
        {
            "--build-id=none",
            true,
            FOREIGN_DRIVER_TEST_NOTES_WORDS,
            5,
            ".note.package@4:20 .note.words@4:20 | .note.package+.note.words@4=2",
        },
        {
            "--build-id=sha1",
            true,
            FOREIGN_DRIVER_TEST_NOTES_WORDS,
            5,
            ".note.gnu.build-id@4:36 .note.package@4:20 .note.words@4:20 | .note.gnu.build-id+.note.package+.note.words@4=3",
        },
        {
            "--build-id=none",
            false,
            FOREIGN_DRIVER_TEST_NOTES_ALIGNED,
            6,
            ".note.aligned@8:24 .note.package@4:20 | .note.aligned@8=1 .note.package@4=1",
        },
        {
            "--build-id=sha1",
            false,
            FOREIGN_DRIVER_TEST_NOTES_ALIGNED,
            7,
            ".note.gnu.build-id@4:36 .note.aligned@8:24 .note.package@4:20 | .note.gnu.build-id@4=1 .note.aligned@8=1 .note.package@4=1",
        },
        {
            "--build-id=none",
            true,
            FOREIGN_DRIVER_TEST_NOTES_ALIGNED,
            6,
            ".note.package@4:20 .note.aligned@8:24 | .note.package@4=1 .note.aligned@8=1",
        },
        {
            "--build-id=sha1",
            true,
            FOREIGN_DRIVER_TEST_NOTES_ALIGNED,
            6,
            ".note.gnu.build-id@4:36 .note.package@4:20 .note.aligned@8:24 | .note.gnu.build-id+.note.package@4=2 .note.aligned@8=1",
        },
        {
            "--build-id=none",
            false,
            FOREIGN_DRIVER_TEST_NOTES_PROPERTY,
            7,
            ".note.gnu.property@8:32 .note.package@8:24 .note.aligned@8:24 | .note.gnu.property@8=1 .note.package+.note.aligned@8=2",
        },
        {
            "--build-id=sha1",
            false,
            FOREIGN_DRIVER_TEST_NOTES_PROPERTY,
            8,
            ".note.gnu.build-id@4:36 .note.gnu.property@8:32 .note.package@8:24 .note.aligned@8:24 | .note.gnu.build-id@4=1 .note.gnu.property@8=1 .note.package+.note.aligned@8=2",
        },
        {
            "--build-id=none",
            true,
            FOREIGN_DRIVER_TEST_NOTES_PROPERTY,
            8,
            ".note.package@8:24 .note.gnu.property@8:32 .note.aligned@8:24 | .note.package@8=1 .note.gnu.property@8=1 .note.aligned@8=1",
        },
        {
            "--build-id=sha1",
            true,
            FOREIGN_DRIVER_TEST_NOTES_PROPERTY,
            9,
            ".note.gnu.build-id@4:36 .note.package@8:24 .note.gnu.property@8:32 .note.aligned@8:24 | .note.gnu.build-id@4=1 .note.package@8=1 .note.gnu.property@8=1 .note.aligned@8=1",
        },
    };
    ForeignTestPath path;
    snprintf(path, sizeof(path), "%s/fdriver_notes.ld", directory);
    foreign_test_expect(tally, foreign_test_write(path, script, sizeof(script) - 1), "write the notes' script", 0);
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(cases); i += 1)
    {
        char* arguments[] = {
            (char*)"-static",
            (char*)cases[i].build_id,
            files->objects[cases[i].fixture],
            (char*)"-dT",
            path,
        };
        const uint32_t count = cases[i].inserted ? BUSTER_ARRAY_LENGTH(arguments) : BUSTER_ARRAY_LENGTH(arguments) - 2;
        const String8 linked = foreign_driver_test_invoke(tally, directory, "notes", "-o", arguments, count, true, 42, arena);
        const ExecutableTestImage image = executable_test_image_of(linked, ET_EXEC);
        char notes[1024];
        foreign_driver_test_describe_notes(linked, notes, sizeof(notes));
        foreign_test_expect(tally, strcmp(notes, cases[i].notes) == 0, "the note sections and PT_NOTEs are the expected ones", notes);
        foreign_test_expect(tally, image.valid && image.header->e_phnum == cases[i].program_headers && foreign_driver_test_segments(linked, PT_NULL) == 0,
                            "every program header there is room for is written", notes);
    }
}

// -z execstack / -z noexecstack (#5031): an executable-stack input is refused by name without either, links with
// PF_X under execstack (last of the two counts), and links NX under noexecstack, overriding the request.
static void foreign_driver_test_execstack(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    {
        char* arguments[] = {
            (char*)"-z",
            (char*)"execstack",
            files->objects[FOREIGN_DRIVER_TEST_EXECSTACK],
        };
        const String8 linked = foreign_driver_test_invoke(tally, directory, "execstack", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 43, arena);
        foreign_test_expect(tally, foreign_driver_test_stack_executable(linked), "-z execstack's PT_GNU_STACK is executable and its trampoline ran", 0);
    }
    {
        char* arguments[] = {
            files->objects[FOREIGN_DRIVER_TEST_EXECSTACK_PLAIN],
        };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "execstack_refused", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
        foreign_test_expect(tally,
                            foreign_driver_test_contains(diagnostic, "requires an executable stack, but -z execstack is not specified") &&
                                foreign_driver_test_contains(diagnostic, files->objects[FOREIGN_DRIVER_TEST_EXECSTACK_PLAIN]),
                            "an executable-stack input is refused by input, pointing at -z execstack", diagnostic.pointer);
    }
    {
        char* arguments[] = {
            (char*)"-znoexecstack",
            files->objects[FOREIGN_DRIVER_TEST_EXECSTACK_PLAIN],
        };
        const String8 linked = foreign_driver_test_invoke(tally, directory, "noexecstack", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 44, arena);
        foreign_test_expect(tally, !foreign_driver_test_stack_executable(linked), "-z noexecstack overrides the request and stays NX", 0);
    }
    {
        char* arguments[] = {
            (char*)"-z",
            (char*)"execstack",
            (char*)"-z",
            (char*)"noexecstack",
            files->objects[FOREIGN_DRIVER_TEST_EXECSTACK_PLAIN],
        };
        const String8 linked = foreign_driver_test_invoke(tally, directory, "execstack_last_noexec", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 44, arena);
        foreign_test_expect(tally, !foreign_driver_test_stack_executable(linked), "-z noexecstack last wins over -z execstack", 0);
    }
    {
        char* arguments[] = {
            (char*)"-z",
            (char*)"noexecstack",
            (char*)"-z",
            (char*)"execstack",
            files->objects[FOREIGN_DRIVER_TEST_EXECSTACK_PLAIN],
        };
        const String8 linked = foreign_driver_test_invoke(tally, directory, "execstack_last_exec", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 44, arena);
        foreign_test_expect(tally, foreign_driver_test_stack_executable(linked), "-z execstack last wins over -z noexecstack", 0);
    }
}

// --build-id styles (#5044): 0xHEX writes exactly those bytes, sha1/md5 digest the output with the descriptor
// zeroed, uuid is 16 fresh bytes, and an unrecognized style warns and keeps the own hash.
static void foreign_driver_test_build_id(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    {
        char* arguments[] = {
            (char*)"--build-id=0x1234abcd",
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        const String8 linked = foreign_driver_test_invoke(tally, directory, "build_id_hex", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        uint32_t descriptor = 0;
        const uint8_t* const id = foreign_driver_test_note_id(linked, &descriptor);
        foreign_test_expect(tally, id != 0 && descriptor == 4 && memcmp(id, "\x12\x34\xab\xcd", 4) == 0, "--build-id=0xHEX writes exactly those bytes", 0);
    }
    {
        char* arguments[] = {
            (char*)"--build-id=0x1a16165161e82cf46e36010e9e5fe6ecc4631a80",
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        const String8 linked = foreign_driver_test_invoke(tally, directory, "build_id_hex20", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        uint32_t descriptor = 0;
        const uint8_t* const id = foreign_driver_test_note_id(linked, &descriptor);
        static const uint8_t expected[20] = { 0x1a, 0x16, 0x16, 0x51, 0x61, 0xe8, 0x2c, 0xf4, 0x6e, 0x36, 0x01, 0x0e, 0x9e, 0x5f, 0xe6, 0xec, 0xc4, 0x63, 0x1a, 0x80 };
        foreign_test_expect(tally, id != 0 && descriptor == 20 && memcmp(id, expected, 20) == 0, "a 20-byte --build-id=0xHEX (Go's cgo id) writes exactly", 0);
    }
    for (uint32_t style = 1; style <= 2; style += 1)
    {
        char* arguments[] = {
            (char*)(style == 1 ? "--build-id=sha1" : "--build-id=md5"),
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        const String8 linked = foreign_driver_test_invoke(tally, directory, style == 1 ? "build_id_sha1" : "build_id_md5", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        uint32_t descriptor = 0;
        const uint8_t* const id = foreign_driver_test_note_id(linked, &descriptor);
        const uint32_t wanted = style == 1 ? 20 : 16;
        uint8_t digest[20];
        uint8_t* const copy = arena_push(arena, linked.length + 1, 1);
        bool matches = id != 0 && descriptor == wanted && copy != 0;
        if (matches)
        {
            memcpy(copy, linked.pointer, linked.length);
            memset(copy + (id - (const uint8_t*)linked.pointer), 0, wanted);
            if (style == 1)
            {
                foreign_driver_test_sha1(copy, linked.length, digest);
            }
            else
            {
                foreign_driver_test_md5(copy, linked.length, digest);
            }
            matches = memcmp(digest, id, wanted) == 0;
        }
        foreign_test_expect(tally, matches, style == 1 ? "sha1 is the output's SHA-1 with the descriptor zeroed, 20 bytes" : "md5 is the output's MD5 with the descriptor zeroed, 16 bytes", 0);
    }
    {
        char* arguments[] = {
            (char*)"--build-id=uuid",
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        const String8 first = foreign_driver_test_invoke(tally, directory, "build_id_uuid1", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        const String8 second = foreign_driver_test_invoke(tally, directory, "build_id_uuid2", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        uint32_t first_size = 0;
        uint32_t second_size = 0;
        const uint8_t* const first_id = foreign_driver_test_note_id(first, &first_size);
        const uint8_t* const second_id = foreign_driver_test_note_id(second, &second_size);
        foreign_test_expect(tally, first_id != 0 && second_id != 0 && first_size == 16 && second_size == 16 && memcmp(first_id, second_id, 16) != 0,
                            "uuid writes 16 fresh bytes each link", 0);
    }
    {
        char* plain[] = {
            (char*)"--build-id",
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        char* unknown[] = {
            (char*)"--build-id=fnv",
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        const String8 baseline = foreign_driver_test_invoke(tally, directory, "build_id_bare", "-o", plain, BUSTER_ARRAY_LENGTH(plain), true, 42, arena);
        const String8 linked = foreign_driver_test_invoke(tally, directory, "build_id_unknown", "-o", unknown, BUSTER_ARRAY_LENGTH(unknown), true, 42, arena);
        foreign_test_expect(tally, foreign_driver_test_same(baseline, linked), "an unrecognized style keeps the bare --build-id output", 0);
        char* warn_fail[] = {
            (char*)"--build-id=fnv",
            (char*)"-e",
            (char*)"nosuch_entry",
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "build_id_warn", warn_fail, BUSTER_ARRAY_LENGTH(warn_fail), arena);
        foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "warning: unrecognized --build-id style ignored"),
                            "an unrecognized style warns as GNU ld warns", diagnostic.pointer);
    }
}

// Groups without GRP_COMDAT (clang's profile instrumentation, buster#5048): never deduplicated against another
// input's group of the same signature, and kept whole under section GC.
static void foreign_driver_test_plain_groups(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    {
        char* arguments[] = {
            files->objects[FOREIGN_DRIVER_TEST_GROUP_CHECK],
            files->objects[FOREIGN_DRIVER_TEST_GROUP_PLAIN_A],
            files->objects[FOREIGN_DRIVER_TEST_GROUP_PLAIN_B],
        };
        foreign_driver_test_invoke(tally, directory, "group_plain", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"--lanes=1",
            files->objects[FOREIGN_DRIVER_TEST_GROUP_CHECK],
            files->objects[FOREIGN_DRIVER_TEST_GROUP_PLAIN_A],
            files->objects[FOREIGN_DRIVER_TEST_GROUP_PLAIN_B],
        };
        foreign_driver_test_invoke(tally, directory, "group_plain_one_lane", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"--gc-sections",
            files->objects[FOREIGN_DRIVER_TEST_GROUP_GC],
        };
        const String8 linked = foreign_driver_test_invoke(tally, directory, "group_plain_gc", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 43, arena);
        foreign_test_expect(tally, linked.pointer != 0 && memmem(linked.pointer, linked.length, "NGMATE42", 8) != 0,
                            "a plain group's unreferenced member survives --gc-sections with its referenced mate", 0);
    }
}

// What an R_X86_64_NONE refers to is kept under section GC with the section that has it, and what that needs too (#6544), as with GNU
// ld, lld, mold and wild. _start holds 19 functions h0 to h18, so that some are past the last whole eight relocations, and two of
// other files: one by a weak name that both files define, and one by the name of a section that shares its atom with others
// (__start_kept's). A section that nothing refers to holds nothing.
static void foreign_driver_test_none(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const char macro[] = ".macro part name\n.section .text.\\name,\"ax\",@progbits\n.globl \\name\n.type \\name,@function\n\\name:\n.endm\n"
                                ".macro hold name\n.reloc ., R_X86_64_NONE, \\name\n.endm\n";
    static const char start[] = "part _start\nlea __start_kept(%rip),%rax\nmovl $0,%edi\n.irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18\nhold h\\n\n.endr\n"
                                "hold twice\nhold missing\n.weak missing\ncall used\nmovl $42,%edi\nmovl $60,%eax\nsyscall\n"
                                ".irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18\npart h\\n\nret\n.endr\n"
                                "part used\nret\npart dropped\nhold by_dropped\nret\npart by_dropped\nret\n.weak twice\npart twice_first\n.weak twice\ntwice:\ncall by_twice\nret\n"
                                "part by_twice\n.reloc ., R_X86_64_NONE, local\nret\n.section .text.local,\"ax\",@progbits\n.type local,@function\nlocal:\nret\n";
    static const char other[] = "part twice_second\n.weak twice\ntwice:\nret\n.section kept,\"a\",@progbits\n.quad 1\nhold by_kept\n.quad 2\npart by_kept\nret\n";
    static const struct
    {
        const char* name;
        // How many symbols of the name the output has.
        uint32_t count;
    } names[] = {
        { "used", 1 },
        { "twice", 1 },
        { "twice_first", 1 },
        { "by_twice", 1 },
        { "local", 1 },
        { "by_kept", 1 },
        { "dropped", 0 },
        { "by_dropped", 0 },
        { "twice_second", 0 },
    };
    static const char* const lanes[] = { "1", "3", "8" };
    const uint64_t mark = arena->length;
    const char* texts[] = { start, other };
    char objects[2][BUSTER_FOREIGN_TEST_PATH_BYTES];
    char log[BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(log, sizeof(log), "%s/none.err", directory);
    bool ready = true;
    for (uint32_t o = 0; ready && o < BUSTER_ARRAY_LENGTH(objects); o += 1)
    {
        char source[BUSTER_FOREIGN_TEST_PATH_BYTES];
        snprintf(source, sizeof(source), "%s/none_%u.s", directory, o);
        snprintf(objects[o], sizeof(objects[o]), "%s/none_%u.o", directory, o);
        FILE* file = fopen(source, "w");
        ready = file != 0 && fprintf(file, "%s%s.section .note.GNU-stack,\"\",@progbits\n", macro, texts[o]) > 0;
        ready = file != 0 && fclose(file) == 0 && ready;
        char* assemble[] = { (char*)BUSTER_TEST_CC, (char*)"-c", source, (char*)"-o", objects[o], 0 };
        ready = ready && test_run(assemble, "/dev/null", log) == 0;
    }
    foreign_test_expect(tally, ready, "assemble the files with R_X86_64_NONE relocations", log);
    for (uint32_t l = 0; ready && l < BUSTER_ARRAY_LENGTH(lanes); l += 1)
    {
        char name[64];
        snprintf(name, sizeof(name), "none_%s", lanes[l]);
        char* arguments[] = { objects[0], objects[1], (char*)"--gc-sections", (char*)"--lanes", (char*)lanes[l] };
        const String8 linked = foreign_driver_test_invoke(tally, directory, name, "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(linked);
        for (uint32_t n = 0; n < BUSTER_ARRAY_LENGTH(names) + 19; n += 1)
        {
            Elf64_Sym symbol;
            char held[8];
            snprintf(held, sizeof(held), "h%u", n < 19 ? n : 0);
            const char* wanted = n < 19 ? held : names[n - 19].name;
            const uint32_t expected = n < 19 ? 1 : names[n - 19].count;
            const uint32_t found = foreign_driver_symbols_find(&table, wanted, &symbol);
            foreign_test_expect(tally, table.valid && found == expected, expected != 0 ? "section GC keeps what an R_X86_64_NONE refers to" : "section GC drops what only a dropped section holds", wanted);
        }
    }
    arena_pop_to(arena, mark);
}

// The section header of `name` in an object's bytes, to change it in place; 0 without one.
static Elf64_Shdr* foreign_driver_test_header(String8 bytes, const char* name)
{
    ImportElf elf;
    Elf64_Shdr* result = 0;
    if (bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE)
    {
        for (uint32_t s = 1; result == 0 && s < elf.section_count; s += 1)
        {
            const Elf64_Shdr header = import_section_header(&elf, s);
            String8 found = { 0 };
            const bool named = import_section_name(&elf, &header, &found) && found.length == strlen(name) && memcmp(found.pointer, name, found.length) == 0;
            result = named ? (Elf64_Shdr*)(void*)(bytes.pointer + elf.section_offset + (uint64_t)s * sizeof(Elf64_Shdr)) : 0;
        }
    }
    return result;
}

// The first number of the version of the clang that the tests compile with, or 0.
static uint32_t foreign_driver_test_clang_version(const char* directory, Arena* arena)
{
    ForeignTestPath version;
    snprintf(version, sizeof(version), "%s/fdriver_clang_version", directory);
    char* ask[] = { (char*)BUSTER_TEST_CC, (char*)"-dumpversion", 0 };
    const String8 text = test_run(ask, version, "/dev/null") == 0 ? foreign_test_read(arena, version) : (String8){ 0 };
    return text.length != 0 ? (uint32_t)strtoul(text.pointer, 0, 10) : 0;
}

// Relocations that the linker doesn't read, SHT_REL's and SHT_CREL's: they fail the link by the object's, the archive
// member's and the section's name, where the link once lost SHT_CREL's without a word. Ones that apply to an excluded
// section are left out with it, as clang's call-graph profile and its SHT_REL section are (#6305), also when real ones
// come after them. The types are written into an object by hand, so that no particular clang has to know them.
static void foreign_driver_test_unread_relocations(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const char text[] = ".section .profile,\"e\",@progbits\n.quad unread_function\n"
                               ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
                               "call unread_function\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                               ".section .text.unread,\"ax\",@progbits\n.globl unread_function\n.type unread_function,@function\nunread_function:\n"
                               "mov $42,%eax\nret\n.size unread_function,.-unread_function\n"
                               ".section .note.GNU-stack,\"\",@progbits\n";
    // What each object's two relocation sections become: the profile's, which comes first, and the code's.
    static const struct
    {
        const char* name;
        uint32_t profile;
        uint32_t code;
        const char* says;
    } cases[] = {
        { "unread_rel", SHT_REL, SHT_RELA, 0 },
        { "unread_crel", BUSTER_IMPORT_SHT_CREL, SHT_RELA, 0 },
        { "unread_rel_code", SHT_REL, SHT_REL, "SHT_REL" },
        { "unread_crel_code", SHT_REL, BUSTER_IMPORT_SHT_CREL, "CREL" },
    };
    ForeignTestPath source;
    ForeignTestPath object;
    snprintf(source, sizeof(source), "%s/fdriver_unread.S", directory);
    snprintf(object, sizeof(object), "%s/fdriver_unread.o", directory);
    char* compile[] = { (char*)BUSTER_TEST_CC, (char*)"-c", source, (char*)"-o", object, 0 };
    const bool made = foreign_test_write(source, text, sizeof(text) - 1) && test_run(compile, "/dev/null", "/dev/null") == 0;
    foreign_test_expect(tally, made, "assemble the object of unread relocations", 0);
    for (uint32_t c = 0; made && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const String8 bytes = foreign_test_read(arena, object);
        Elf64_Shdr* const profile = foreign_driver_test_header(bytes, ".profile");
        Elf64_Shdr* const profiled = foreign_driver_test_header(bytes, ".rela.profile");
        Elf64_Shdr* const code = foreign_driver_test_header(bytes, ".rela.text.start");
        ForeignTestPath changed;
        snprintf(changed, sizeof(changed), "%s/fdriver_%s.o", directory, cases[c].name);
        bool ready = profile != 0 && profiled != 0 && code != 0 && profiled < code;
        if (ready)
        {
            profile->sh_type = BUSTER_IMPORT_SHT_LLVM_CALL_GRAPH_PROFILE;
            profiled->sh_type = cases[c].profile;
            code->sh_type = cases[c].code;
            ready = foreign_test_write(changed, bytes.pointer, bytes.length);
        }
        foreign_test_expect(tally, ready, "change an object's relocation sections", cases[c].name);
        static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
        for (uint32_t l = 0; ready && l < BUSTER_ARRAY_LENGTH(lanes); l += 1)
        {
            char name[64];
            char* arguments[] = { (char*)lanes[l], changed, (char*)"-r" };
            snprintf(name, sizeof(name), "%s_%c", cases[c].name, lanes[l][8]);
            if (cases[c].says == 0)
            {
                foreign_driver_test_invoke(tally, directory, name, "-o", arguments, 2, true, 42, arena);
                foreign_driver_test_link_errors(tally, directory, name, arguments, 3, arena);
                ForeignTestPath merged;
                snprintf(merged, sizeof(merged), "%s/fdriver_%s_link", directory, name);
                const String8 written = foreign_test_read(arena, merged);
                foreign_test_expect(tally, foreign_driver_test_header(written, ".text.start") != 0 && foreign_driver_test_header(written, ".profile") == 0,
                                    "-r drops the call-graph profile", name);
                char* again[] = { (char*)lanes[l], merged };
                snprintf(name, sizeof(name), "%s_%c_again", cases[c].name, lanes[l][8]);
                foreign_driver_test_invoke(tally, directory, name, "-o", again, 2, true, 42, arena);
            }
            else
            {
                for (uint32_t count = 2; count <= 3; count += 1)
                {
                    const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, name, arguments, count, arena);
                    foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, cases[c].says) && foreign_driver_test_contains(diagnostic, changed) &&
                                                   foreign_driver_test_contains(diagnostic, ".rela.text.start"),
                                        "relocations that aren't read are refused by object and section", diagnostic.pointer);
                }
            }
        }
        const char* const members[] = { "fdriver_unread_crel_code.o" };
        if (ready && cases[c].code == BUSTER_IMPORT_SHT_CREL)
        {
            char* const archive = foreign_test_archive(directory, "libfdriver_unread.a", members, 1, false, arena);
            foreign_test_expect(tally, archive != 0, "write the archive of unread relocations", 0);
            char* arguments[] = { (char*)"-u", (char*)"_start", archive };
            const String8 diagnostic = archive != 0 ? foreign_driver_test_diagnostic(tally, directory, "unread_member", arguments, 3, arena) : (String8){ 0 };
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, archive != 0 ? archive : "") && foreign_driver_test_contains(diagnostic, members[0]) &&
                                           foreign_driver_test_contains(diagnostic, ".rela.text.start"),
                                "a member's compact relocations are refused by archive, member and section", diagnostic.pointer);
        }
    }
    // The same from clang, which writes them from version 19 on: one that should and doesn't is a failure.
    ForeignTestPath compact;
    snprintf(compact, sizeof(compact), "%s/fdriver_unread_clang.o", directory);
    char* compile_compact[] = { (char*)BUSTER_TEST_CC, (char*)"-c", (char*)"-Wa,--crel,--allow-experimental-crel", source, (char*)"-o", compact, 0 };
    const uint32_t version = foreign_driver_test_clang_version(directory, arena);
    foreign_test_expect(tally, version != 0, "the compiler's version", BUSTER_TEST_CC);
    const bool written = made && version >= 19 && test_run(compile_compact, "/dev/null", "/dev/null") == 0;
    foreign_test_expect(tally, written || (version != 0 && version < 19), "clang 19 and later write compact relocations", BUSTER_TEST_CC);
    if (written)
    {
        char* arguments[] = { compact };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "unread_clang", arguments, 1, arena);
        foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, ".crel.text.start") && foreign_driver_test_contains(diagnostic, "CREL"),
                            "clang's compact relocations are refused by section", diagnostic.pointer);
    }
    else
    {
        printf("foreign driver: clang %u writes no compact relocations; only the ones made by hand are tested\n", version);
    }
}

// Legacy .ctors/.dtors (#5028): GNU ld's order (prioritized groups first, plain entries reversed) in static and
// PIE kinds, on the vector and exact paths alike.
static void foreign_driver_test_ctors(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    {
        char* arguments[] = {
            files->objects[FOREIGN_DRIVER_TEST_CTORS],
        };
        foreign_driver_test_invoke(tally, directory, "ctors_static", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"--lanes=1",
            files->objects[FOREIGN_DRIVER_TEST_CTORS],
        };
        foreign_driver_test_invoke(tally, directory, "ctors_one_lane", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"-pie",
            files->objects[FOREIGN_DRIVER_TEST_CTORS],
        };
        foreign_driver_test_invoke(tally, directory, "ctors_pie", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
}

// .init_array and .fini_array priorities of any decimal length (#5580), including an unnumbered array last;
// linked with no transformation, on one lane and under section GC.
static void foreign_driver_test_init_priorities(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    static const char* const names[] = { "init_priorities", "init_priorities_one_lane", "init_priorities_gc" };
    for (uint32_t mode = 0; mode < BUSTER_ARRAY_LENGTH(names); mode += 1)
    {
        char* arguments[4];
        uint32_t count = 0;
        if (mode == 1)
        {
            arguments[count++] = (char*)"--lanes=1";
        }
        else if (mode == 2)
        {
            arguments[count++] = (char*)"--gc-sections";
        }
        arguments[count++] = files->objects[FOREIGN_DRIVER_TEST_INIT_PRIORITIES];
        const String8 bytes = foreign_driver_test_invoke(tally, directory, names[mode], "-o", arguments, count, true, 42, arena);
        foreign_driver_test_structure(tally, bytes, ET_EXEC, (String8){ 0 }, names[mode]);
    }
}

// The small-field and GOT32 relocations (#5030): applied in static and PIE kinds, refused where GNU ld refuses.
static void foreign_driver_test_smallreloc(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    {
        char* arguments[] = {
            files->objects[FOREIGN_DRIVER_TEST_SMALLRELOC],
            files->objects[FOREIGN_DRIVER_TEST_SMALLRELOC_END],
        };
        foreign_driver_test_invoke(tally, directory, "smallreloc_static", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"-pie",
            files->objects[FOREIGN_DRIVER_TEST_SMALLRELOC],
            files->objects[FOREIGN_DRIVER_TEST_SMALLRELOC_END],
        };
        foreign_driver_test_invoke(tally, directory, "smallreloc_pie", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
    }
    {
        char* arguments[] = {
            (char*)"-pie",
            files->objects[FOREIGN_DRIVER_TEST_SMALLRELOC_MOVABLE],
            files->objects[FOREIGN_DRIVER_TEST_SMALLRELOC_END],
        };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "smallreloc_movable", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
        foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "absolute 8/16-bit relocation"),
                            "an ABS8 against a movable symbol is refused in a PIE", diagnostic.pointer);
    }
    {
        char* arguments[] = {
            (char*)"-shared",
            files->objects[FOREIGN_DRIVER_TEST_SMALLRELOC],
            files->objects[FOREIGN_DRIVER_TEST_SMALLRELOC_END],
        };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "smallreloc_shared", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
        foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "absolute 8/16-bit relocation"),
                            "an ABS8 is refused in a shared library, as GNU ld refuses it", diagnostic.pointer);
    }
    {
        // Run directly, not through the diagnostic helper: a patch-time fit failure happens after the output
        // file is opened, so no sentinel survives it (as for every fit failure).
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(output, sizeof(output), "%s/fdriver_smallreloc_overflow.out", directory);
        snprintf(errors, sizeof(errors), "%s/fdriver_smallreloc_overflow.err", directory);
        char* arguments[] = {
            (char*)"/proc/self/exe",
            (char*)"link-foreign",
            files->objects[FOREIGN_DRIVER_TEST_SMALLRELOC_OVERFLOW],
            files->objects[FOREIGN_DRIVER_TEST_SMALLRELOC_END],
            files->objects[FOREIGN_DRIVER_TEST_START],
            (char*)"-o",
            output,
            0,
        };
        const int status = test_run(arguments, output, errors);
        const String8 diagnostic = foreign_test_read(arena, errors);
        foreign_test_expect(tally, status != 0 && foreign_driver_test_contains(diagnostic, "does not fit"),
                            "an ABS8 that does not fit is refused", diagnostic.pointer);
    }
}

// -z max-page-size (#5045): every PT_LOAD aligned to the page size with congruent vaddr/offset, in each kind;
// a non-power-of-two value is refused.
static void foreign_driver_test_max_page(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    static const char* const kinds[][2] = {
        { "maxpage_static", "" },
        { "maxpage_pie", "-pie" },
        { "maxpage_no_pie", "-no-pie" },
    };
    for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(kinds); k += 1)
    {
        char* plain[] = {
            (char*)"-z",
            (char*)"max-page-size=0x10000",
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        char* flagged[] = {
            (char*)"-z",
            (char*)"max-page-size=0x10000",
            (char*)kinds[k][1],
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        char** arguments = k == 0 ? plain : flagged;
        const uint32_t count = k == 0 ? BUSTER_ARRAY_LENGTH(plain) : BUSTER_ARRAY_LENGTH(flagged);
        const String8 linked = foreign_driver_test_invoke(tally, directory, kinds[k][0], "-o", arguments, count, true, 42, arena);
        ExecutableTestImage image = executable_test_image_of(linked, ET_EXEC);
        if (!image.valid)
        {
            image = executable_test_image_of(linked, ET_DYN);
        }
        bool aligned = image.valid;
        for (uint32_t i = 0; image.valid && i < image.header->e_phnum; i += 1)
        {
            const Elf64_Phdr* const program = image.program_headers + i;
            aligned = aligned && (program->p_type != PT_LOAD || (program->p_align == 0x10000 && program->p_vaddr % 0x10000 == program->p_offset % 0x10000 &&
                                                                 program->p_vaddr % 0x10000 == 0));
        }
        foreign_test_expect(tally, aligned, "every PT_LOAD is 64 KiB aligned and congruent", kinds[k][0]);
    }
    {
        ForeignTestPath library;
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(library, sizeof(library), "%s/fdriver_maxpage.so", directory);
        snprintf(output, sizeof(output), "%s/fdriver_maxpage.out", directory);
        snprintf(errors, sizeof(errors), "%s/fdriver_maxpage.err", directory);
        char* arguments[] = {
            (char*)"/proc/self/exe",
            (char*)"link-foreign",
            (char*)"-shared",
            (char*)"-z",
            (char*)"max-page-size=0x200000",
            files->objects[FOREIGN_DRIVER_TEST_START],
            (char*)"-o",
            library,
            0,
        };
        const bool made = test_run(arguments, output, errors) == 0;
        const String8 bytes = made ? foreign_test_read(arena, library) : (String8){ 0 };
        const ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
        bool aligned = made && image.valid;
        for (uint32_t i = 0; image.valid && i < image.header->e_phnum; i += 1)
        {
            const Elf64_Phdr* const program = image.program_headers + i;
            aligned = aligned && (program->p_type != PT_LOAD || program->p_align == 0x200000);
        }
        foreign_test_expect(tally, aligned, "a shared library's PT_LOADs are 2 MiB aligned", "maxpage_shared");
    }
    {
        char* arguments[] = {
            (char*)"-z",
            (char*)"max-page-size=0x3000",
            files->objects[FOREIGN_DRIVER_TEST_START],
        };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "maxpage_bad", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
        foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "unsupported linker option '-z max-page-size=0x3000'"),
                            "a non-power-of-two max-page-size is refused", diagnostic.pointer);
    }
}

// One .note.ABI-tag in the output (#5052): the input's section and the writer's own are the same note, so the
// input's makes no atom when the writer's is emitted.
static void foreign_driver_test_abi_tag(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    static const char* const names[] = { "abi_tag_static", "abi_tag_pie" };
    for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(names); k += 1)
    {
        char* plain[] = {
            files->objects[FOREIGN_DRIVER_TEST_START],
            files->objects[FOREIGN_DRIVER_TEST_ABI_TAG],
        };
        char* pie[] = {
            (char*)"-pie",
            files->objects[FOREIGN_DRIVER_TEST_START],
            files->objects[FOREIGN_DRIVER_TEST_ABI_TAG],
        };
        char** arguments = k == 0 ? plain : pie;
        const uint32_t count = k == 0 ? BUSTER_ARRAY_LENGTH(plain) : BUSTER_ARRAY_LENGTH(pie);
        const String8 linked = foreign_driver_test_invoke(tally, directory, names[k], "-o", arguments, count, true, 42, arena);
        ExecutableTestImage image = executable_test_image_of(linked, ET_EXEC);
        if (!image.valid)
        {
            image = executable_test_image_of(linked, ET_DYN);
        }
        uint32_t tagged = 0;
        for (uint32_t i = 0; image.valid && i < image.header->e_shnum; i += 1)
        {
            tagged += strcmp(image.names + image.section_headers[i].sh_name, ".note.ABI-tag") == 0 ? 1 : 0;
        }
        foreign_test_expect(tally, image.valid && tagged == 1, "exactly one .note.ABI-tag section reaches the output", names[k]);
    }
}

// GCC's collect2 and LLVM's drivers pass LTO plugin options to the linker. They are taken and ignored when no input
// needs the plugin; an object or loaded archive member that does is refused by input, member and section.
static void foreign_driver_test_plugin(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    ForeignTestPath plugin;
    ForeignTestPath versioned_plugin;
    ForeignTestPath bad_plugin;
    ForeignTestPath llvm_plugin;
    ForeignTestPath other_plugin;
    ForeignTestPath bitcode;
    ForeignTestPath wrapper;
    snprintf(plugin, sizeof(plugin), "%s/liblto_plugin.so", directory);
    snprintf(versioned_plugin, sizeof(versioned_plugin), "%s/liblto_plugin.so.7", directory);
    snprintf(bad_plugin, sizeof(bad_plugin), "%s/liblto_plugin.so.bad", directory);
    snprintf(llvm_plugin, sizeof(llvm_plugin), "%s/LLVMgold.so", directory);
    snprintf(other_plugin, sizeof(other_plugin), "%s/other_plugin.so", directory);
    snprintf(bitcode, sizeof(bitcode), "%s/fdriver_input.bc", directory);
    snprintf(wrapper, sizeof(wrapper), "%s/fdriver_wrapper.bc", directory);
    static const char plugin_bytes[] = "not a plugin this command reads";
    static const unsigned char bitcode_bytes[] = { 0x42, 0x43, 0xc0, 0xde, 0x00 };
    static const unsigned char wrapper_bytes[] = { 0xde, 0xc0, 0x17, 0x0b, 0x00 };
    const bool ready = foreign_test_write(plugin, plugin_bytes, sizeof(plugin_bytes)) && foreign_test_write(versioned_plugin, plugin_bytes, sizeof(plugin_bytes)) &&
                       foreign_test_write(bad_plugin, plugin_bytes, sizeof(plugin_bytes)) && foreign_test_write(llvm_plugin, plugin_bytes, sizeof(plugin_bytes)) &&
                       foreign_test_write(other_plugin, plugin_bytes, sizeof(plugin_bytes)) && foreign_test_write(bitcode, bitcode_bytes, sizeof(bitcode_bytes)) &&
                       foreign_test_write(wrapper, wrapper_bytes, sizeof(wrapper_bytes));
    foreign_test_expect(tally, ready, "write plugin and bitcode fixtures", 0);
    if (ready)
    {
        {
            // The baseline carries the same inputs (#5050: the named .so makes the line dynamic, as-needed drops it).
            char* baseline_arguments[] = {
                (char*)"--push-state",
                (char*)"--as-needed",
                files->needed,
                (char*)"--pop-state",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 baseline = foreign_driver_test_invoke(tally, directory, "plugin_baseline", "-o", baseline_arguments, BUSTER_ARRAY_LENGTH(baseline_arguments), true, 42, arena);
            char resolution[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
            snprintf(resolution, sizeof(resolution), "-plugin-opt=-fresolution=%s/resolution.res", directory);
            char* arguments[] = {
                (char*)"-plugin",
                plugin,
                resolution,
                (char*)"-plugin-opt=-pass-through=-lgcc",
                (char*)"-plugin-opt",
                (char*)"-pass-through=-lc",
                (char*)"--push-state",
                (char*)"--as-needed",
                files->needed,
                (char*)"--pop-state",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 linked = foreign_driver_test_invoke(tally, directory, "plugin_options", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_same(baseline, linked), "plugin options leave the output unchanged", 0);
        }
        {
            char joined[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            snprintf(joined, sizeof(joined), "--plugin=%s", llvm_plugin);
            char* arguments[] = {
                joined,
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            foreign_driver_test_invoke(tally, directory, "plugin_llvm", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        {
            char* arguments[] = {
                (char*)"-plugin",
                versioned_plugin,
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            foreign_driver_test_invoke(tally, directory, "plugin_versioned", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        {
            char* arguments[] = {
                (char*)"-plugin",
                other_plugin,
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_other", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally,
                                foreign_driver_test_contains(diagnostic, "unsupported plugin:") && foreign_driver_test_contains(diagnostic, other_plugin),
                                "an arbitrary plugin is refused by name", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                (char*)"-plugin",
                bad_plugin,
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_bad_version", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally,
                                foreign_driver_test_contains(diagnostic, "unsupported plugin:") && foreign_driver_test_contains(diagnostic, bad_plugin),
                                "a version suffix that isn't numeric is refused", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                (char*)"-plugin",
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_missing", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "invalid or missing value for -plugin"),
                                "a plugin without its path is refused", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                (char*)"-plugin-opt",
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_opt_missing", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "invalid or missing value for -plugin-opt"),
                                "a plugin option without its value is refused", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                (char*)"-plugin",
                plugin,
                (char*)"-plugin-opt=-fresolution=/dev/null",
                files->objects[FOREIGN_DRIVER_TEST_LTO],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_lto_direct", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally,
                                foreign_driver_test_contains(diagnostic, ".gnu.lto_.opts") && foreign_driver_test_contains(diagnostic, files->objects[FOREIGN_DRIVER_TEST_LTO]),
                                "a GCC LTO object is refused by section and input", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                (char*)"--lanes",
                (char*)"8",
                files->objects[FOREIGN_DRIVER_TEST_LTO],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_lto_direct_lanes", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally,
                                foreign_driver_test_contains(diagnostic, ".gnu.lto_.opts") && foreign_driver_test_contains(diagnostic, files->objects[FOREIGN_DRIVER_TEST_LTO]),
                                "a GCC LTO object is refused on several lanes", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                files->objects[FOREIGN_DRIVER_TEST_LTO_LLVM],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_lto_llvm_direct", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally,
                                foreign_driver_test_contains(diagnostic, ".llvm.lto") && foreign_driver_test_contains(diagnostic, files->objects[FOREIGN_DRIVER_TEST_LTO_LLVM]),
                                "a mixed LTO object is refused by its first plugin section and input", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                bitcode,
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_bitcode", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "LLVM bitcode") && foreign_driver_test_contains(diagnostic, bitcode),
                                "raw LLVM bitcode is refused by input", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                wrapper,
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_wrapper", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "LLVM bitcode") && foreign_driver_test_contains(diagnostic, wrapper),
                                "wrapped LLVM bitcode is refused by input", diagnostic.pointer);
        }
        const char* members[] = {
            "fdriver_lto_function.o",
        };
        const char* bitcode_members[] = {
            "fdriver_input.bc",
        };
        char* lazy = foreign_test_archive(directory, "libfdriver_lto_lazy.a", members, BUSTER_ARRAY_LENGTH(members), false, arena);
        char* thin = foreign_test_archive(directory, "libfdriver_lto_thin.a", members, BUSTER_ARRAY_LENGTH(members), true, arena);
        char* bitcode_archive = foreign_test_archive(directory, "libfdriver_bitcode.a", bitcode_members, BUSTER_ARRAY_LENGTH(bitcode_members), false, arena);
        foreign_test_expect(tally, lazy != 0 && thin != 0 && bitcode_archive != 0, "write LTO archives", 0);
        if (lazy != 0)
        {
            char* arguments[] = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                lazy,
            };
            foreign_driver_test_invoke(tally, directory, "plugin_lto_unneeded", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        if (thin != 0)
        {
            char* arguments[] = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                thin,
            };
            foreign_driver_test_invoke(tally, directory, "plugin_lto_thin_unneeded", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        if (lazy != 0)
        {
            char* arguments[] = {
                files->objects[FOREIGN_DRIVER_TEST_LTO_CALL],
                lazy,
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_lto_lazy", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally,
                                foreign_driver_test_contains(diagnostic, ".gnu.lto_.opts") && foreign_driver_test_contains(diagnostic, lazy) &&
                                    foreign_driver_test_contains(diagnostic, "fdriver_lto_function.o"),
                                "a lazy archive's LTO member is refused by archive, member and section", diagnostic.pointer);
        }
        if (thin != 0)
        {
            char* arguments[] = {
                files->objects[FOREIGN_DRIVER_TEST_LTO_CALL],
                thin,
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_lto_thin", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally,
                                foreign_driver_test_contains(diagnostic, ".gnu.lto_.opts") && foreign_driver_test_contains(diagnostic, thin) &&
                                    foreign_driver_test_contains(diagnostic, "fdriver_lto_function.o"),
                                "a thin archive's LTO member is refused by archive, member and section", diagnostic.pointer);
        }
        if (lazy != 0)
        {
            char* arguments[] = {
                (char*)"--whole-archive",
                lazy,
                (char*)"--no-whole-archive",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_lto_whole", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, ".gnu.lto_.opts") && foreign_driver_test_contains(diagnostic, lazy),
                                "a whole archive's LTO member is refused though nothing calls it", diagnostic.pointer);
        }
        if (bitcode_archive != 0)
        {
            char* arguments[] = {
                (char*)"--whole-archive",
                bitcode_archive,
                (char*)"--no-whole-archive",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "plugin_bitcode_whole", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally,
                                foreign_driver_test_contains(diagnostic, "LLVM bitcode") && foreign_driver_test_contains(diagnostic, bitcode_archive) &&
                                    foreign_driver_test_contains(diagnostic, "fdriver_input.bc"),
                                "a whole archive's bitcode member is refused by archive and member", diagnostic.pointer);
        }
        {
            // A fat object (no __gnu_lto_slim) links from its ordinary sections, its excluded LTO sections dropped,
            // with or without the plugin options GCC's driver passes (buster#5032).
            char* arguments[] = {
                (char*)"-plugin",
                plugin,
                (char*)"-plugin-opt=-fresolution=/dev/null",
                files->objects[FOREIGN_DRIVER_TEST_LTO_FAT],
            };
            foreign_driver_test_invoke(tally, directory, "plugin_lto_fat", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        {
            char* arguments[] = {
                files->objects[FOREIGN_DRIVER_TEST_LTO_FAT],
            };
            foreign_driver_test_invoke(tally, directory, "plugin_lto_fat_plain", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        {
            const char* fat_members[] = {
                "fdriver_lto_fat_function.o",
            };
            char* fat_archive = foreign_test_archive(directory, "libfdriver_lto_fat.a", fat_members, BUSTER_ARRAY_LENGTH(fat_members), false, arena);
            foreign_test_expect(tally, fat_archive != 0, "write a fat LTO archive", 0);
            if (fat_archive != 0)
            {
                char* arguments[] = {
                    files->objects[FOREIGN_DRIVER_TEST_LTO_CALL],
                    fat_archive,
                };
                foreign_driver_test_invoke(tally, directory, "plugin_lto_fat_archive", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            }
        }
    }
}

// The PT_GNU_STACK segment's p_memsz (-z stack-size's value) in `bytes`, or UINT64_MAX when it has none.
static uint64_t foreign_driver_test_stack_memsz(String8 bytes)
{
    Elf64_Ehdr header = { 0 };
    uint64_t result = UINT64_MAX;
    if (bytes.pointer != 0 && bytes.length >= sizeof(header))
    {
        memcpy(&header, bytes.pointer, sizeof(header));
    }
    const bool valid = result == UINT64_MAX && header.e_phoff <= bytes.length &&
                       (uint64_t)header.e_phnum * sizeof(Elf64_Phdr) <= bytes.length - header.e_phoff;
    for (uint32_t p = 0; valid && p < header.e_phnum; p += 1)
    {
        Elf64_Phdr segment;
        memcpy(&segment, bytes.pointer + header.e_phoff + p * sizeof(segment), sizeof(segment));
        if (segment.p_type == PT_GNU_STACK)
        {
            result = segment.p_memsz;
        }
    }
    return result;
}

// The `index`-th PT_LOAD's file offset and virtual address in `bytes` (-z noseparate-code's compact offsets,
// -z common-page-size's aligned addresses), or false when there is no such segment.
static bool foreign_driver_test_load(String8 bytes, uint32_t index, uint64_t* offset, uint64_t* address)
{
    Elf64_Ehdr header = { 0 };
    bool result = false;
    if (bytes.pointer != 0 && bytes.length >= sizeof(header))
    {
        memcpy(&header, bytes.pointer, sizeof(header));
    }
    const bool valid = header.e_phoff <= bytes.length && (uint64_t)header.e_phnum * sizeof(Elf64_Phdr) <= bytes.length - header.e_phoff;
    for (uint32_t p = 0; valid && !result && p < header.e_phnum; p += 1)
    {
        Elf64_Phdr segment;
        memcpy(&segment, bytes.pointer + header.e_phoff + p * sizeof(segment), sizeof(segment));
        if (segment.p_type == PT_LOAD && index-- == 0)
        {
            *offset = segment.p_offset;
            *address = segment.p_vaddr;
            result = true;
        }
    }
    return result;
}

// Whether `bytes`' .symtab has no local symbol past the null entry (-x's effect).
static bool foreign_driver_test_no_locals(String8 bytes)
{
    ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
    const Elf64_Shdr* symtab = image.valid ? executable_test_section(&image, ".symtab") : 0;
    const uint64_t count = symtab != 0 && symtab->sh_entsize == sizeof(Elf64_Sym) ? symtab->sh_size / sizeof(Elf64_Sym) : 0;
    bool result = symtab != 0;
    for (uint64_t i = 1; result && i < count; i += 1)
    {
        Elf64_Sym symbol;
        memcpy(&symbol, bytes.pointer + symtab->sh_offset + i * sizeof(symbol), sizeof(symbol));
        result = ELF64_ST_BIND(symbol.st_info) != STB_LOCAL;
    }
    return result;
}

// Whether `bytes`' .dynsym carries `name` (the symbols table above reads .symtab, which names every definition).
static bool foreign_driver_test_dynamic_exported(String8 bytes, const char* name)
{
    ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
    if (!image.valid)
    {
        image = executable_test_image_of(bytes, ET_EXEC);
    }
    const Elf64_Shdr* dynsym = image.valid ? executable_test_section(&image, ".dynsym") : 0;
    const Elf64_Shdr* dynstr = image.valid ? executable_test_section(&image, ".dynstr") : 0;
    const uint64_t count = dynsym != 0 && dynsym->sh_entsize == sizeof(Elf64_Sym) ? dynsym->sh_size / sizeof(Elf64_Sym) : 0;
    bool result = false;
    for (uint64_t i = 0; dynstr != 0 && i < count && !result; i += 1)
    {
        Elf64_Sym symbol;
        memcpy(&symbol, bytes.pointer + dynsym->sh_offset + i * sizeof(symbol), sizeof(symbol));
        result = symbol.st_name < dynstr->sh_size && strcmp(bytes.pointer + dynstr->sh_offset + symbol.st_name, name) == 0;
    }
    return result;
}

// `name`'s visibility in `bytes`' .dynsym (STV_*), or UINT32_MAX when it is not exported there.
static uint32_t foreign_driver_test_dynsym_visibility(String8 bytes, const char* name)
{
    ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
    const Elf64_Shdr* dynsym = image.valid ? executable_test_section(&image, ".dynsym") : 0;
    const Elf64_Shdr* dynstr = image.valid ? executable_test_section(&image, ".dynstr") : 0;
    const uint64_t count = dynsym != 0 && dynsym->sh_entsize == sizeof(Elf64_Sym) ? dynsym->sh_size / sizeof(Elf64_Sym) : 0;
    uint32_t result = UINT32_MAX;
    for (uint64_t i = 0; dynstr != 0 && i < count && result == UINT32_MAX; i += 1)
    {
        Elf64_Sym symbol;
        memcpy(&symbol, bytes.pointer + dynsym->sh_offset + i * sizeof(symbol), sizeof(symbol));
        if (symbol.st_name < dynstr->sh_size && strcmp(bytes.pointer + dynstr->sh_offset + symbol.st_name, name) == 0)
        {
            result = ELF64_ST_VISIBILITY(symbol.st_other);
        }
    }
    return result;
}

// The output's .note.gnu.property (#5024): whether the section exists, how many NT_GNU_PROPERTY_TYPE_0
// notes it holds, the FEATURE_1_AND and ISA_1_NEEDED values (0 when absent), and PT_GNU_PROPERTY's presence.
static void foreign_driver_test_gnu_property(String8 bytes, bool* has_section, uint32_t* notes, uint32_t* feature1_and, uint32_t* isa_needed,
                                             bool* has_segment)
{
    *has_section = false;
    *notes = 0;
    *feature1_and = 0;
    *isa_needed = 0;
    *has_segment = false;
    ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
    if (!image.valid)
    {
        image = executable_test_image_of(bytes, ET_DYN);
    }
    const Elf64_Shdr* section = image.valid ? executable_test_section(&image, ".note.gnu.property") : 0;
    if (section != 0 && section->sh_offset + section->sh_size <= bytes.length)
    {
        *has_section = true;
        uint64_t at = section->sh_offset;
        const uint64_t end = at + section->sh_size;
        while (at + sizeof(Elf64_Nhdr) <= end)
        {
            Elf64_Nhdr note;
            memcpy(&note, bytes.pointer + at, sizeof(note));
            const uint64_t name_at = at + sizeof(Elf64_Nhdr);
            const uint64_t desc_at = name_at + ((note.n_namesz + 3ull) & ~3ull);
            const uint64_t next = desc_at + ((note.n_descsz + 3ull) & ~3ull);
            if (next <= at || next > end)
            {
                break;
            }
            if (note.n_type == NT_GNU_PROPERTY_TYPE_0 && note.n_namesz == 4 && memcmp(bytes.pointer + name_at, "GNU", 4) == 0)
            {
                *notes += 1;
                uint64_t entry = desc_at;
                const uint64_t desc_end = desc_at + note.n_descsz;
                while (entry + 8 <= desc_end)
                {
                    uint32_t type = 0;
                    uint32_t datasz = 0;
                    memcpy(&type, bytes.pointer + entry, 4);
                    memcpy(&datasz, bytes.pointer + entry + 4, 4);
                    if (datasz == 4 && entry + 12 <= desc_end)
                    {
                        uint32_t value = 0;
                        memcpy(&value, bytes.pointer + entry + 8, 4);
                        if (type == 0xc0000002u)
                        {
                            *feature1_and = value;
                        }
                        else if (type == 0xc0008002u)
                        {
                            *isa_needed = value;
                        }
                    }
                    entry += 8 + ((datasz + 7ull) & ~7ull);
                }
            }
            at = next;
        }
    }
    Elf64_Ehdr header;
    if (bytes.pointer != 0 && bytes.length >= sizeof(header))
    {
        memcpy(&header, bytes.pointer, sizeof(header));
        if (memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_phoff + (uint64_t)header.e_phnum * sizeof(Elf64_Phdr) <= bytes.length)
        {
            for (uint32_t p = 0; p < header.e_phnum; p += 1)
            {
                Elf64_Phdr program;
                memcpy(&program, bytes.pointer + header.e_phoff + (uint64_t)p * sizeof(program), sizeof(program));
                *has_segment = *has_segment || program.p_type == PT_GNU_PROPERTY;
            }
        }
    }
}

// The symbol table entry of `name` in the ELF file `bytes`, zero for none.
static Elf64_Sym foreign_driver_test_symbol(String8 bytes, const char* name)
{
    ForeignDriverSymbolsTable symbols = foreign_driver_symbols_table(bytes);
    Elf64_Sym symbol = { 0 };
    const uint32_t found = foreign_driver_symbols_find(&symbols, name, &symbol);
    return found != 0 ? symbol : (Elf64_Sym){ 0 };
}

// --defsym NAME=SYMBOL (#5848), as GNU ld and lld define NAME: at SYMBOL's place and in its section, not absolute, with
// its type and a size of 0, on one lane and on three; through another --defsym in either order; at an offset, without
// the type (lld's); and from an archive's member or a --start-lib object that nothing else needs. A symbol without a
// place, a place outside the section and any other expression are refused, naming them.
static void foreign_driver_test_defsym_symbols(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena)
{
    static const struct
    {
        const char* name;
        const char* first;
        const char* second;
        const char* lanes;
        uint64_t offset;
    } cases[] = {
        { "defsym_symbol", "--defsym=driver_alias=driver_defsymmed", "--no-undefined", "--lanes=1", 0 },
        { "defsym_symbol_lanes", "--defsym=driver_alias=driver_defsymmed", "--no-undefined", "--lanes=3", 0 },
        { "defsym_chain", "--defsym=driver_alias=driver_step", "--defsym=driver_step=driver_defsymmed", "--lanes=1", 0 },
        { "defsym_chain_reversed", "--defsym=driver_step=driver_defsymmed", "--defsym=driver_alias=driver_step", "--lanes=1", 0 },
        { "defsym_offset", "--defsym=driver_alias=driver_defsymmed+0x3-2", "--no-undefined", "--lanes=1", 1 },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(cases); i += 1)
    {
        char* arguments[] = {
            (char*)cases[i].first,
            (char*)cases[i].second,
            (char*)cases[i].lanes,
            files->objects[FOREIGN_DRIVER_TEST_START],
            (char*)"--start-lib",
            files->objects[FOREIGN_DRIVER_TEST_DEFSYM_LIB],
            (char*)"--end-lib",
        };
        const String8 linked = foreign_driver_test_invoke(tally, directory, cases[i].name, "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        const Elf64_Sym target = foreign_driver_test_symbol(linked, "driver_defsymmed");
        const Elf64_Sym alias = foreign_driver_test_symbol(linked, "driver_alias");
        const uint8_t type = cases[i].offset == 0 ? STT_OBJECT : STT_NOTYPE;
        foreign_test_expect(tally, target.st_value != 0 && alias.st_value == target.st_value + cases[i].offset && alias.st_shndx == target.st_shndx &&
                                       target.st_shndx != SHN_ABS && alias.st_size == 0 && ELF64_ST_TYPE(alias.st_info) == type && ELF64_ST_BIND(alias.st_info) == STB_GLOBAL,
                            "--defsym NAME=SYMBOL takes the symbol's place in its section", cases[i].name);
    }
    static const char* const refused[][2] = {
        { "--defsym=driver_alias=driver_missing", "symbol driver_missing has no place to take: nothing defines it" },
        { "--defsym=driver_alias=driver_alias", "symbol driver_alias has no place to take: it is defined by itself" },
        { "--defsym=driver_alias=_end", "symbol _end has no place to take: the linker defines it" },
        { "--defsym=driver_alias=driver_defsymmed+4096", "symbol driver_defsymmed has no place to take: the place is outside its section" },
        { "--defsym=driver_alias=driver_defsymmed-1", "symbol driver_defsymmed has no place to take: the place is outside its section" },
        { "--defsym=driver_alias=driver_defsymmed*2", "unsupported --defsym 'driver_alias=driver_defsymmed*2'" },
        { "--defsym=driver_alias=.", "unsupported --defsym 'driver_alias=.'" },
        { "--defsym=driver_alias=", "unsupported --defsym 'driver_alias='" },
        { "--defsym=driver_alias=driver_defsymmed+", "unsupported --defsym 'driver_alias=driver_defsymmed+'" },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(refused); i += 1)
    {
        char* arguments[] = {
            (char*)refused[i][0],
            files->objects[FOREIGN_DRIVER_TEST_START],
            files->objects[FOREIGN_DRIVER_TEST_DEFSYM_LIB],
        };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "defsym_refused", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
        foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, refused[i][1]), "a --defsym without a place is refused, saying why", diagnostic.pointer);
    }
}

// --dynamic-list exports its defined names in a dynamic executable's and a static PIE's .dynsym (QEMU's plugin
// symbols, #4955), ignoring names the link doesn't define; -E/--export-dynamic exports every defined global
// (#4973); a version node's name or an unreadable file is refused
// as GNU ld refuses them. --no-allow-shlib-undefined (and --allow-shlib-undefined last undoing it, #4977)
// checks needed libraries' references in the raw command too (#4954), while the default keeps link-foreign's
// unchecked libraries (#4947); --no-undefined and -z defs/-z undefs are the separate own-references check
// (#5043), refusing a shared library's own unresolved references while leaving needed libraries' alone. The kernel link's other options (#4962) are taken as what the output already
// is, except a malformed max-page-size, which is refused by name.
static void foreign_driver_test_link_options(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena, String8 interpreter)
{
    ForeignTestPath poison;
    ForeignTestPath list;
    ForeignTestPath bad_list;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(poison, sizeof(poison), "%s/libfdriver_poison.so", directory);
    snprintf(list, sizeof(list), "%s/fdriver_list.syms", directory);
    snprintf(bad_list, sizeof(bad_list), "%s/fdriver_bad_list.syms", directory);
    snprintf(output, sizeof(output), "%s/fdriver_options.out", directory);
    snprintf(errors, sizeof(errors), "%s/fdriver_options.err", directory);
    static const char list_bytes[] = "{ driver_pick; driver_nosuch; };\n";
    static const char bad_list_bytes[] = "V1 { driver_pick; };\n";
    char* build[] = {
        (char*)BUSTER_TEST_CC,
        (char*)"-shared",
        (char*)"-nostdlib",
        (char*)"-Wl,-soname,libfdriver_poison.so",
        files->objects[FOREIGN_DRIVER_TEST_POISON],
        (char*)"-o",
        poison,
        0,
    };
    const bool ready = foreign_test_write(list, list_bytes, sizeof(list_bytes)) && foreign_test_write(bad_list, bad_list_bytes, sizeof(bad_list_bytes)) &&
                       test_run(build, output, errors) == 0;
    foreign_test_expect(tally, ready, "write dynamic-list and poison-library fixtures", 0);
    if (ready)
    {
        char joined[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
        char bad_joined[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
        snprintf(joined, sizeof(joined), "--dynamic-list=%s", list);
        snprintf(bad_joined, sizeof(bad_joined), "--dynamic-list=%s", bad_list);
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                joined,
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "dynamic_list_pie", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_pick") && !foreign_driver_test_dynamic_exported(bytes, "driver_nosuch"),
                                "a dynamic list exports its defined name and ignores the rest", "dynamic_list_pie");
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "dynamic_list_absent", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            foreign_test_expect(tally, !foreign_driver_test_dynamic_exported(bytes, "driver_pick"),
                                "without a dynamic list the name is not exported", "dynamic_list_absent");
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"--dynamic-list",
                list,
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "dynamic_list_separate", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_pick"),
                                "a dynamic list in separate-argument form exports too", "dynamic_list_separate");
        }
        {
            char* arguments[] = {
                (char*)"-static",
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                joined,
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "dynamic_list_static_pie", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_pick"),
                                "a static PIE's dynamic list exports too", "dynamic_list_static_pie");
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"--export-dynamic",
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "export_dynamic_pie", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_pick") && foreign_driver_test_dynamic_exported(bytes, "_start"),
                                "--export-dynamic exports every defined global", "export_dynamic_pie");
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"-E",
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "export_dynamic_short", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_pick"), "-E exports too", "export_dynamic_short");
        }
        {
            char* arguments[] = {
                (char*)"-static",
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"--export-dynamic",
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "export_dynamic_static_pie", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_pick"), "a static PIE's --export-dynamic exports too", "export_dynamic_static_pie");
        }
        {
            // -z nodelete/nodlopen/initfirst/interpose/origin set DT_FLAGS_1 bits (#5034), norelro drops PT_GNU_RELRO,
            // lazy is the default -z binds against (last wins), and the diagnostics-only options pass without effect.
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                (char*)"-z",
                (char*)"nodelete",
                (char*)"-z",
                (char*)"initfirst",
                (char*)"--verbose",
                (char*)"--trace",
                (char*)"-nostdlib",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 linked = foreign_driver_test_invoke(tally, directory, "z_flags1", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            uint64_t flags1 = 0;
            {
                const ExecutableTestImage image = executable_test_image_of(linked, ET_DYN);
                const Elf64_Shdr* const dynamic_section = image.valid ? executable_test_section(&image, ".dynamic") : 0;
                for (uint64_t i = 0; dynamic_section != 0 && i < dynamic_section->sh_size / sizeof(Elf64_Dyn); i += 1)
                {
                    const Elf64_Dyn* const entry = (const Elf64_Dyn*)(linked.pointer + dynamic_section->sh_offset) + i;
                    flags1 = entry->d_tag == DT_FLAGS_1 ? entry->d_un.d_val : flags1;
                }
            }
            foreign_test_expect(tally, (flags1 & 0x28) == 0x28, "-z nodelete and initfirst set DT_FLAGS_1 bits 0x8 and 0x20", "z_flags1");
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                (char*)"-z",
                (char*)"norelro",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 linked = foreign_driver_test_invoke(tally, directory, "z_norelro", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            const ExecutableTestImage image = executable_test_image_of(linked, ET_DYN);
            foreign_test_expect(tally, image.valid && executable_test_segment(&image, PT_GNU_RELRO) == 0, "-z norelro emits no PT_GNU_RELRO", "z_norelro");
        }
        {
            char* missing[] = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--require-defined=nosuch_symbol",
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "require_missing", missing, BUSTER_ARRAY_LENGTH(missing), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "required symbol `nosuch_symbol' not defined"),
                                "--require-defined names the missing symbol, as GNU ld", diagnostic.pointer);
            char* present[] = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--require-defined",
                (char*)"_start",
            };
            foreign_driver_test_invoke(tally, directory, "require_present", "-o", present, BUSTER_ARRAY_LENGTH(present), true, 42, arena);
        }
        {
            // Pattern semantics (#5038): *, brackets, extern "C", quoted names, exact-over-wildcard precedence.
            ForeignTestPath glob_list;
            ForeignTestPath cpp_list;
            ForeignTestPath bad_glob;
            ForeignTestPath version;
            snprintf(glob_list, sizeof(glob_list), "%s/fdriver_glob.list", directory);
            snprintf(cpp_list, sizeof(cpp_list), "%s/fdriver_glob_cpp.list", directory);
            snprintf(bad_glob, sizeof(bad_glob), "%s/fdriver_glob_bad.list", directory);
            snprintf(version, sizeof(version), "%s/fdriver_glob.ver", directory);
            const bool ready = foreign_test_write(glob_list, "{ driver_*; };\n", sizeof("{ driver_*; };\n")) &&
                               foreign_test_write(cpp_list, "{ extern \"C++\" { driver_pick; }; };\n", sizeof("{ extern \"C++\" { driver_pick; }; };\n")) &&
                               foreign_test_write(bad_glob, "{ driver_[a-; };\n", sizeof("{ driver_[a-; };\n")) &&
                               foreign_test_write(version, "VER_1 { global: driver_*; local: driver_pick; };\n", sizeof("VER_1 { global: driver_*; local: driver_pick; };\n"));
            foreign_test_expect(tally, ready, "write glob fixtures", 0);
            char* glob_args[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_ENTRY],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"--dynamic-list",
                glob_list,
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "glob_star", "-o", glob_args, BUSTER_ARRAY_LENGTH(glob_args), true, 19, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_pick") && foreign_driver_test_dynamic_exported(bytes, "driver_alternate"),
                                "a * dynamic-list pattern exports every match", "glob_star");
            char* version_args[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_ENTRY],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"--version-script",
                version,
            };
            const String8 version_bytes = foreign_driver_test_invoke(tally, directory, "glob_precedence", "-o", version_args, BUSTER_ARRAY_LENGTH(version_args), true, 19, arena);
            foreign_test_expect(tally, !foreign_driver_test_dynamic_exported(version_bytes, "driver_pick") &&
                                           foreign_driver_test_dynamic_exported(version_bytes, "driver_alternate"),
                                "an exact local pattern beats a wildcard global (#5038 precedence)", "glob_precedence");
            char* cpp_args[] = {
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"--dynamic-list",
                cpp_list,
            };
            const String8 cpp_diagnostic = foreign_driver_test_diagnostic(tally, directory, "glob_cpp", cpp_args, BUSTER_ARRAY_LENGTH(cpp_args), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(cpp_diagnostic, "extern \"C++\" blocks are not supported"),
                                "an extern C++ block is refused by name, never silently unmatched", cpp_diagnostic.pointer);
            char* bad_args[] = {
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"--dynamic-list",
                bad_glob,
            };
            const String8 bad_diagnostic = foreign_driver_test_diagnostic(tally, directory, "glob_bad", bad_args, BUSTER_ARRAY_LENGTH(bad_args), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(bad_diagnostic, "syntax error in dynamic list"),
                                "a malformed bracket pattern is refused", bad_diagnostic.pointer);
        }
        {
            // The default kind (#5050): with neither -static nor -pie, a named dynamic linker makes a dynamic
            // position-dependent executable (ET_EXEC), as the gcc/clang -no-pie lines do.
            char* arguments[] = {
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "default_dynamic_linker", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            {
                ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
                foreign_test_expect(tally, image.valid && executable_test_segment(&image, PT_INTERP) != 0, "a named dynamic linker defaults to a dynamic executable", "default_dynamic_linker");
            }
        }
        {
            // An explicit shared library input does the same.
            char* arguments[] = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->needed,
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "default_shared_input", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            {
                ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
                foreign_test_expect(tally, image.valid && executable_test_segment(&image, PT_INTERP) != 0, "a shared library input defaults to a dynamic executable", "default_shared_input");
            }
        }
        {
            // Neither: the static default stands.
            char* arguments[] = {
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "default_static", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            {
                ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
                foreign_test_expect(tally, image.valid && executable_test_segment(&image, PT_INTERP) == 0, "no dynamic evidence keeps the static default", "default_static");
            }
        }
        {
            // --export-dynamic-symbol exports only the named symbol (#5051), joined, separate and single-dash alike.
            char* joined[] = {
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_ENTRY],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"--export-dynamic-symbol=driver_pick",
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "export_symbol_joined", "-o", joined, BUSTER_ARRAY_LENGTH(joined), true, 19, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_pick") && !foreign_driver_test_dynamic_exported(bytes, "driver_alternate"),
                                "--export-dynamic-symbol=symbol exports it and no other", "export_symbol_joined");
        }
        {
            char* separate[] = {
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"-export-dynamic-symbol",
                (char*)"driver_pick",
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "export_symbol_separate", "-o", separate, BUSTER_ARRAY_LENGTH(separate), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_pick"), "-export-dynamic-symbol symbol (separate, single-dash) exports it", "export_symbol_separate");
        }
        {
            char* listed[] = {
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"--export-dynamic-symbol-list",
                list,
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "export_symbol_list", "-o", listed, BUSTER_ARRAY_LENGTH(listed), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_pick"), "--export-dynamic-symbol-list exports its names", "export_symbol_list");
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_START],
                bad_joined,
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "dynamic_list_syntax", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "syntax error in dynamic list"),
                                "a version node's name in a dynamic list is a syntax error", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--dynamic-list=/nonexistent/fdriver_list.syms",
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "dynamic_list_missing", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "cannot read dynamic list"),
                                "an unreadable dynamic list is refused by path", diagnostic.pointer);
        }
        {
            // --no-undefined alone (#5043): the PIE's own references resolve, and with the needed-libraries
            // check allowed off (on by default, #5015) its missing one is left alone.
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                poison,
                (char*)"--no-undefined",
                (char*)"--allow-shlib-undefined",
            };
            foreign_driver_test_invoke(tally, directory, "no_undefined_poison_allowed", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        {
            // The default refuses, as GNU ld's does (#4947): no flag needed for the refusal above.
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                poison,
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "shlib_undefined_default", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "undefined reference to 'driver_missing'") &&
                                            foreign_driver_test_contains(diagnostic, poison),
                                "by default a needed library's missing reference is refused", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                poison,
                (char*)"--no-undefined",
                (char*)"--allow-shlib-undefined",
            };
            foreign_driver_test_invoke(tally, directory, "shlib_undefined_allowed", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        {
            // #5043: -z defs is the own-references check alone; the PIE's own references resolve, and the needed
            // library's missing one is --no-allow-shlib-undefined's to refuse.
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                poison,
                (char*)"-z",
                (char*)"defs",
                (char*)"--allow-shlib-undefined",
            };
            foreign_driver_test_invoke(tally, directory, "z_defs_poison_allowed", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            char* joined[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                poison,
                (char*)"-zdefs",
                (char*)"--allow-shlib-undefined",
            };
            foreign_driver_test_invoke(tally, directory, "z_defs_joined_allowed", "-o", joined, BUSTER_ARRAY_LENGTH(joined), true, 42, arena);
            char* refused[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                poison,
                (char*)"--no-allow-shlib-undefined",
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "no_allow_shlib_poison", refused, BUSTER_ARRAY_LENGTH(refused), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "undefined reference to 'driver_missing'") &&
                                            foreign_driver_test_contains(diagnostic, poison),
                                "--no-allow-shlib-undefined refuses a needed library's missing reference", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                poison,
                (char*)"--no-undefined",
                (char*)"-z",
                (char*)"undefs",
                (char*)"--allow-shlib-undefined",
            };
            foreign_driver_test_invoke(tally, directory, "z_undefs_allowed", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        {
            // The needed-libraries axis's last wins across its spellings (#5043): --no-allow-shlib-undefined then
            // --allow-shlib-undefined links; the reverse refuses.
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                poison,
                (char*)"--no-allow-shlib-undefined",
                (char*)"--allow-shlib-undefined",
            };
            foreign_driver_test_invoke(tally, directory, "shlib_undefined_last_allowed", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            char* reversed[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                poison,
                (char*)"--allow-shlib-undefined",
                (char*)"--no-allow-shlib-undefined",
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "shlib_undefined_last_refused", reversed, BUSTER_ARRAY_LENGTH(reversed), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "undefined reference to 'driver_missing'") &&
                                            foreign_driver_test_contains(diagnostic, poison),
                                "--no-allow-shlib-undefined last refuses again (last wins)", diagnostic.pointer);
        }
        {
            // The own-references axis (#5043): a shared library's own unresolved reference is refused under
            // --no-undefined and -z defs (naming the symbol and its object), allowed without them and undone
            // by -z undefs; a needed library's unresolved reference alone never refuses under them.
            char* refused[] = {
                (char*)"-shared",
                files->objects[FOREIGN_DRIVER_TEST_DEAD],
                (char*)"--no-undefined",
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "shared_no_undefined_dead", refused, BUSTER_ARRAY_LENGTH(refused), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "undefined symbol: driver_missing") &&
                                            foreign_driver_test_contains(diagnostic, files->objects[FOREIGN_DRIVER_TEST_DEAD]),
                                "--no-undefined refuses a shared library's own unresolved reference, by symbol and object",
                                diagnostic.pointer);
            char* defs[] = {
                (char*)"-shared",
                files->objects[FOREIGN_DRIVER_TEST_DEAD],
                (char*)"-z",
                (char*)"defs",
            };
            const String8 joined_diagnostic = foreign_driver_test_diagnostic(tally, directory, "shared_defs_dead", defs, BUSTER_ARRAY_LENGTH(defs), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(joined_diagnostic, "undefined symbol: driver_missing"),
                                "-z defs refuses it likewise", joined_diagnostic.pointer);
            static const struct
            {
                const char* options[6];
                uint32_t input;
                const char* verdict;
            } allowed_forms[] = {
                { { NULL }, FOREIGN_DRIVER_TEST_DEAD, "a shared library's own unresolved reference links by default" },
                { { "-z", "defs", "-z", "undefs", NULL }, FOREIGN_DRIVER_TEST_DEAD, "-z undefs after -z defs leaves it to the loader" },
                { { "-z", "defs", "--allow-shlib-undefined", NULL }, FOREIGN_DRIVER_TEST_START, "a needed library's unresolved reference alone does not refuse under -z defs" },
                { { "--no-undefined", "--allow-shlib-undefined", NULL }, FOREIGN_DRIVER_TEST_START, "nor under --no-undefined" },
            };
            for (uint32_t form = 0; form < BUSTER_ARRAY_LENGTH(allowed_forms); form += 1)
            {
                char name[64];
                snprintf(name, sizeof(name), "shared_own_undefined_%u", form);
                ForeignTestPath library;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(library, sizeof(library), "%s/fdriver_%s.so", directory, name);
                snprintf(output, sizeof(output), "%s/fdriver_%s.out", directory, name);
                snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
                char* arguments[16];
                uint32_t count = 0;
                arguments[count++] = (char*)"/proc/self/exe";
                arguments[count++] = (char*)"link-foreign";
                arguments[count++] = (char*)"-shared";
                for (uint32_t o = 0; allowed_forms[form].options[o] != NULL; o += 1)
                {
                    arguments[count++] = (char*)allowed_forms[form].options[o];
                }
                arguments[count++] = (char*)"-o";
                arguments[count++] = library;
                arguments[count++] = files->objects[allowed_forms[form].input];
                if (allowed_forms[form].input == FOREIGN_DRIVER_TEST_START)
                {
                    arguments[count++] = poison;
                }
                arguments[count] = NULL;
                const bool linked = test_run(arguments, output, errors) == 0;
                foreign_test_expect(tally, linked, allowed_forms[form].verdict, name);
            }
        }
        {
            // A non-alloc section carrying a defined symbol links and is emitted under its name (#5069), as
            // GNU ld and lld emit it (#5199): a non-alloc section at address 0 holding its bytes, which no
            // PT_LOAD covers, its symbol at its offset in it; the program runs (42).
            char* arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_COVFUN],
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "covfun_section", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            const ExecutableTestImage image = executable_test_image(bytes);
            const Elf64_Shdr* section = executable_test_section(&image, "__llvm_covfun");
            const uint64_t expected = 0x1122334455667788ull;
            bool placed = section != 0 && section->sh_type == SHT_PROGBITS && (section->sh_flags & SHF_ALLOC) == 0 && section->sh_addr == 0 &&
                          section->sh_size == sizeof(expected) && section->sh_offset <= bytes.length - sizeof(expected) &&
                          memcmp(bytes.pointer + section->sh_offset, &expected, sizeof(expected)) == 0;
            for (uint32_t p = 0; placed && p < image.header->e_phnum; p += 1)
            {
                const Elf64_Phdr* segment = &image.program_headers[p];
                placed = segment->p_type != PT_LOAD || section->sh_offset + section->sh_size <= segment->p_offset ||
                         section->sh_offset >= segment->p_offset + segment->p_filesz;
            }
            foreign_test_expect(tally, placed, "a coverage section is emitted under its name, unloaded", "covfun_section");
            const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
            Elf64_Sym symbol = { 0 };
            const bool found = section != 0 && table.valid && foreign_driver_symbols_find(&table, "__covrec_mainx", &symbol) == 1;
            foreign_test_expect(tally, found && symbol.st_shndx == (uint16_t)(section - image.section_headers) && symbol.st_value == 0,
                                "a coverage section's symbol is its offset in it", "covfun_section");
        }
        {
            // A symbol in an empty orphan section (#5198): the layout drops the section, as GNU ld does, and the
            // symbol keeps its address in a nearby allocated output section instead of indexing past the
            // section map (the writer segfaulted on crtbegin's __TMC_END__).
            ForeignTestPath orphan_script;
            snprintf(orphan_script, sizeof(orphan_script), "%s/fdriver_empty_orphan.ld", directory);
            static const char orphan_bytes[] = "ENTRY(_start)\nSECTIONS { . = 0x400000; .text : { *(.text*) } }\n";
            const bool written = foreign_test_write(orphan_script, orphan_bytes, sizeof(orphan_bytes) - 1);
            foreign_test_expect(tally, written, "write empty orphan script fixture", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-static",
                    (char*)"-T",
                    orphan_script,
                    files->objects[FOREIGN_DRIVER_TEST_EMPTY_ORPHAN],
                };
                const String8 bytes = foreign_driver_test_invoke(tally, directory, "empty_orphan", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
                const ExecutableTestImage image = executable_test_image(bytes);
                Elf64_Sym symbol = { 0 };
                const bool found = bytes.pointer != 0 && table.valid && foreign_driver_symbols_find(&table, "orphan_end", &symbol) != 0;
                const bool allocated = found && image.valid && symbol.st_shndx != SHN_UNDEF && symbol.st_shndx < image.header->e_shnum &&
                                       (image.section_headers[symbol.st_shndx].sh_flags & SHF_ALLOC) != 0;
                foreign_test_expect(tally, allocated, "an empty orphan section's symbol names an allocated output section", "empty_orphan");
            }
        }
        {
            // A script section at AT(0x900000) (#5054): its own PT_LOAD with p_paddr the LMA, file offset by
            // its VMA, flags kept, and the program's data and bss intact (42).
            ForeignTestPath at_script;
            snprintf(at_script, sizeof(at_script), "%s/fdriver_at.ld", directory);
            static const char at_bytes[] =
                "ENTRY(_start)\nSECTIONS {\n  . = 0x400000;\n  .text : { *(.text .text.*) }\n"
                "  . = ALIGN(0x1000);\n  .data : { *(.data .data.*) }\n  .bss : { *(.bss .bss.*) }\n"
                "  .lma : AT(0x900000) { LONG(1) }\n}\n";
            const bool written = foreign_test_write(at_script, at_bytes, sizeof(at_bytes) - 1);
            foreign_test_expect(tally, written, "write AT script fixture", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-static",
                    (char*)"-T",
                    at_script,
                    files->objects[FOREIGN_DRIVER_TEST_AT_LMA],
                };
                const String8 bytes = foreign_driver_test_invoke(tally, directory, "at_lma", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                bool placed = false;
                if (bytes.pointer != 0 && bytes.length >= sizeof(Elf64_Ehdr))
                {
                    Elf64_Ehdr header;
                    memcpy(&header, bytes.pointer, sizeof(header));
                    placed = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 &&
                             header.e_phoff + (uint64_t)header.e_phnum * sizeof(Elf64_Phdr) <= bytes.length;
                    for (uint32_t p = 0; placed && p < header.e_phnum; p += 1)
                    {
                        Elf64_Phdr program;
                        memcpy(&program, bytes.pointer + header.e_phoff + (uint64_t)p * sizeof(program), sizeof(program));
                        placed = program.p_type != PT_LOAD || program.p_paddr != 0x900000 || (program.p_filesz <= program.p_memsz && program.p_offset % 0x1000 == program.p_vaddr % 0x1000);
                    }
                }
                foreign_test_expect(tally, placed, "the AT section is its own load segment at the LMA, file offset by its VMA", "at_lma");
            }
        }
        {
            // The merged .note.gnu.property (#5024): a CET object alone keeps FEATURE_1_AND and gains a
            // PT_GNU_PROPERTY segment; adding the plain START object (no note) clears FEATURE_1_AND to
            // absence while ISA_1_NEEDED stays, still one note; START alone carries no property at all.
            char* cet_arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_PROPERTY_CET],
            };
            const String8 cet_bytes = foreign_driver_test_invoke(tally, directory, "property_cet", "-o", cet_arguments, BUSTER_ARRAY_LENGTH(cet_arguments), true, 42, arena);
            bool has_section = false;
            bool has_segment = false;
            uint32_t notes = 0;
            uint32_t feature1_and = 0;
            uint32_t isa_needed = 0;
            foreign_driver_test_gnu_property(cet_bytes, &has_section, &notes, &feature1_and, &isa_needed, &has_segment);
            foreign_test_expect(tally, has_section && notes == 1 && feature1_and == 3 && isa_needed == 15 && has_segment,
                                "a CET object's property merges into one note with its segment", "property_cet");
            char* mixed_arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_PROPERTY_CET],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
            };
            const String8 mixed_bytes = foreign_driver_test_invoke(tally, directory, "property_mixed", "-o", mixed_arguments, BUSTER_ARRAY_LENGTH(mixed_arguments), true, 42, arena);
            foreign_driver_test_gnu_property(mixed_bytes, &has_section, &notes, &feature1_and, &isa_needed, &has_segment);
            foreign_test_expect(tally, has_section && notes == 1 && feature1_and == 0 && isa_needed == 15 && has_segment,
                                "a plain object clears FEATURE_1_AND while ISA_1_NEEDED stays", "property_mixed");
            char* plain_arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 plain_bytes = foreign_driver_test_invoke(tally, directory, "property_plain", "-o", plain_arguments, BUSTER_ARRAY_LENGTH(plain_arguments), true, 42, arena);
            foreign_driver_test_gnu_property(plain_bytes, &has_section, &notes, &feature1_and, &isa_needed, &has_segment);
            foreign_test_expect(tally, !has_section && notes == 0 && !has_segment, "no property note means no property section or segment", "property_plain");
            // Sections aligned past a page link at their alignment (#5029): 42 only if both land.
            char* arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_BIGALIGN],
            };
            foreign_driver_test_invoke(tally, directory, "bigalign", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        {
            // --image-base (#5034): the static image loads at the given base. -Ttext derives the base so .text
            // begins at its address; -Tdata and a --section-start for another section refuse by name.
            char* based_arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--image-base=0x200000",
            };
            const String8 based = foreign_driver_test_invoke(tally, directory, "image_base", "-o", based_arguments, BUSTER_ARRAY_LENGTH(based_arguments), true, 42, arena);
            bool based_ok = false;
            if (based.pointer != 0 && based.length >= sizeof(Elf64_Ehdr))
            {
                Elf64_Ehdr header;
                memcpy(&header, based.pointer, sizeof(header));
                based_ok = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_type == ET_EXEC &&
                           header.e_phoff + (uint64_t)header.e_phnum * sizeof(Elf64_Phdr) <= based.length;
                uint64_t lowest_load = UINT64_MAX;
                for (uint32_t p = 0; based_ok && p < header.e_phnum; p += 1)
                {
                    Elf64_Phdr program;
                    memcpy(&program, based.pointer + header.e_phoff + (uint64_t)p * sizeof(program), sizeof(program));
                    lowest_load = program.p_type == PT_LOAD && program.p_vaddr < lowest_load ? program.p_vaddr : lowest_load;
                }
                based_ok = based_ok && lowest_load == 0x200000;
                based_ok = based_ok && header.e_entry >= 0x200000;
            }
            foreign_test_expect(tally, based_ok, "--image-base places the image at the given base", "image_base");
            char* text_arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"-Ttext=0x100000",
            };
            const String8 text_based = foreign_driver_test_invoke(tally, directory, "ttext", "-o", text_arguments, BUSTER_ARRAY_LENGTH(text_arguments), true, 42, arena);
            bool text_ok = false;
            if (text_based.pointer != 0 && text_based.length >= sizeof(Elf64_Ehdr))
            {
                Elf64_Ehdr header;
                memcpy(&header, text_based.pointer, sizeof(header));
                text_ok = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_type == ET_EXEC &&
                          header.e_phoff + (uint64_t)header.e_phnum * sizeof(Elf64_Phdr) <= text_based.length;
                uint64_t text_load = UINT64_MAX;
                for (uint32_t p = 0; text_ok && p < header.e_phnum; p += 1)
                {
                    Elf64_Phdr program;
                    memcpy(&program, text_based.pointer + header.e_phoff + (uint64_t)p * sizeof(program), sizeof(program));
                    text_load = program.p_type == PT_LOAD && (program.p_flags & PF_X) != 0 ? program.p_vaddr : text_load;
                }
                text_ok = text_ok && text_load == 0x100000 && header.e_entry >= 0x100000;
            }
            foreign_test_expect(tally, text_ok, "-Ttext places .text at the given address", "ttext");
            char* data_arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"-Tdata=0x140000",
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "tdata_refused", data_arguments, BUSTER_ARRAY_LENGTH(data_arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "sets a section address, which the fixed layout cannot honour"),
                                "-Tdata refuses by name", diagnostic.pointer);
            char* start_arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--section-start=.data=0x140000",
            };
            const String8 start_diagnostic = foreign_driver_test_diagnostic(tally, directory, "section_start_refused", start_arguments, BUSTER_ARRAY_LENGTH(start_arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(start_diagnostic, "--section-start"),
                                "a --section-start for another section refuses by name", start_diagnostic.pointer);
        }
        {
            // --require-defined (#5034): a defined name links, an absent one is refused by name after the
            // resolution, as GNU ld words it; --undefined-version is taken without effect.
            char* defined_arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--require-defined=_start",
                (char*)"--undefined-version",
            };
            foreign_driver_test_invoke(tally, directory, "require_defined", "-o", defined_arguments, BUSTER_ARRAY_LENGTH(defined_arguments), true, 42, arena);
            char* missing_arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--require-defined",
                (char*)"driver_nosuch",
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "require_defined_missing", missing_arguments,
                                                                      BUSTER_ARRAY_LENGTH(missing_arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "required symbol `driver_nosuch' not defined"),
                                "--require-defined refuses an undefined name by name", diagnostic.pointer);
        }
        {
            // -Map/--cref (#5034): the map file carries the memory configuration, the output sections with
            // their input sections, and driver_pick's cross-reference lines (defined in FIRST, called by CALL).
            ForeignTestPath map_path;
            snprintf(map_path, sizeof(map_path), "%s/fdriver_link_map.map", directory);
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                (char*)"-Map",
                map_path,
                (char*)"--cref",
            };
            foreign_driver_test_invoke(tally, directory, "link_map", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            const String8 map = foreign_test_read(arena, map_path);
            foreign_test_expect(tally, foreign_driver_test_contains(map, "Memory Configuration") && foreign_driver_test_contains(map, ".text") &&
                                             foreign_driver_test_contains(map, "fdriver_first") && foreign_driver_test_contains(map, "Cross Reference Table") &&
                                             foreign_driver_test_contains(map, "driver_pick"),
                                "the map file carries sections, inputs and the cref table", map.pointer);
        }
        {
            // Input sections keep link order in a foreign link (#5049): the begin/end markers bracket the
            // middle object's two entries, so the iteration sums 42 over 2 entries.
            char* arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_TAB_MAIN],
                files->objects[FOREIGN_DRIVER_TEST_TAB_BEGIN],
                files->objects[FOREIGN_DRIVER_TEST_TAB_MID],
                files->objects[FOREIGN_DRIVER_TEST_TAB_END],
            };
            foreign_driver_test_invoke(tally, directory, "link_order_table", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            // --incremental's slack is for the plain sections alone (#5843): _start's .text gets it, and the markers still
            // bracket the two entries, in a section with a C identifier's name and in one with a dot.
            for (uint32_t dot = 0; dot < 2; dot += 1)
            {
                char* slack_arguments[] = {
                    (char*)"-static",
                    (char*)"--incremental",
                    files->objects[FOREIGN_DRIVER_TEST_TAB_MAIN],
                    files->objects[dot != 0 ? FOREIGN_DRIVER_TEST_DOT_TAB_BEGIN : FOREIGN_DRIVER_TEST_TAB_BEGIN],
                    files->objects[dot != 0 ? FOREIGN_DRIVER_TEST_DOT_TAB_MID : FOREIGN_DRIVER_TEST_TAB_MID],
                    files->objects[dot != 0 ? FOREIGN_DRIVER_TEST_DOT_TAB_END : FOREIGN_DRIVER_TEST_TAB_END],
                };
                const char* name = dot != 0 ? "incremental_dot_table" : "incremental_table";
                const String8 slack = foreign_driver_test_invoke(tally, directory, name, "-o", slack_arguments, BUSTER_ARRAY_LENGTH(slack_arguments), true, 42, arena);
                const ExecutableTestImage slack_image = executable_test_image_of(slack, ET_EXEC);
                const Elf64_Shdr* text = executable_test_section(&slack_image, ".text");
                foreign_test_expect(tally, text != 0 && text->sh_size >= 256, "--incremental reserves slack in .text", name);
            }
            // The same link order in a standard section (#5049): DATA_A's end label stays below DATA_B's
            // 64-aligned start, or the iteration's exit is 19, not 42.
            char* data_arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_DATA_MAIN],
                files->objects[FOREIGN_DRIVER_TEST_DATA_A],
                files->objects[FOREIGN_DRIVER_TEST_DATA_B],
            };
            foreign_driver_test_invoke(tally, directory, "link_order_data", "-o", data_arguments, BUSTER_ARRAY_LENGTH(data_arguments), true, 42, arena);
        }
        {
            // A writable+executable section is refused naming the section and its input (#5022), never
            // placed where its write flag is lost.
            char* arguments[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_AWX],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "awx_refused", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "section .wxsec in") &&
                                             foreign_driver_test_contains(diagnostic, "is writable and executable (\"awx\")") &&
                                             foreign_driver_test_contains(diagnostic, "fdriver_awx"),
                                "an awx section is refused naming the section and its input", diagnostic.pointer);
        }
        {
            // Named version nodes write .gnu.version_d (#5025): driver_pick exports at VER_1 (index 2)
            // in a PIE's .dynsym, with the section present.
            ForeignTestPath named_script;
            snprintf(named_script, sizeof(named_script), "%s/fdriver_verdef.ld", directory);
            const bool written = foreign_test_write(named_script, "VER_1 { global: driver_pick; };\n", 32);
            foreign_test_expect(tally, written, "write verdef script fixture", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-pie",
                    (char*)"-E",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    files->objects[FOREIGN_DRIVER_TEST_FIRST],
                    (char*)"--version-script",
                    named_script,
                };
                const String8 bytes = foreign_driver_test_invoke(tally, directory, "verdef_nodes", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                bool placed = false;
                if (bytes.pointer != 0 && bytes.length >= sizeof(Elf64_Ehdr))
                {
                    Elf64_Ehdr header;
                    memcpy(&header, bytes.pointer, sizeof(header));
                    placed = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 &&
                             header.e_phoff + (uint64_t)header.e_phnum * sizeof(Elf64_Phdr) <= bytes.length && header.e_shoff != 0;
                    // The section name is in .shstrtab and the node name in .dynstr: both strings present.
                    const char* verdef_name = ".gnu.version_d";
                    const char* node_name = "VER_1";
                    bool found_section = false;
                    bool found_node = false;
                    for (uint64_t at = 0; at + 14 <= bytes.length && !(found_section && found_node); at += 1)
                    {
                        found_section = found_section || memcmp(bytes.pointer + at, verdef_name, 14) == 0;
                        found_node = found_node || memcmp(bytes.pointer + at, node_name, 5) == 0;
                    }
                    placed = placed && found_section && found_node && foreign_driver_test_dynamic_exported(bytes, "driver_pick");
                }
                foreign_test_expect(tally, placed, "a named version node writes .gnu.version_d and exports at its version", "verdef_nodes");
            }
        }
        {
            // A .symver definition exports at its version (#5025): the pie's .gnu.version_d names VER_1 and
            // driver_pick is in .dynsym (at VER_1, hidden bit set in .gnu.version).
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-E",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                files->objects[FOREIGN_DRIVER_TEST_SYMVER_DEF],
                files->objects[FOREIGN_DRIVER_TEST_SYMVER_LONG],
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "symver_def", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            bool placed = false;
            if (bytes.pointer != 0)
            {
                bool found_section = false;
                bool found_node = false;
                for (uint64_t at = 0; at + 14 <= bytes.length && !(found_section && found_node); at += 1)
                {
                    found_section = found_section || memcmp(bytes.pointer + at, ".gnu.version_d", 14) == 0;
                    found_node = found_node || (at + 5 <= bytes.length && memcmp(bytes.pointer + at, "VER_1", 5) == 0);
                }
                placed = found_section && found_node && foreign_driver_test_dynamic_exported(bytes, "driver_pick") &&
                         foreign_driver_test_dynamic_exported(bytes, BUSTER_FOREIGN_DRIVER_TEST_LONG_NAME);
            }
            foreign_test_expect(tally, placed, "a .symver definition writes its version definition", "symver_def");
            const ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
            foreign_test_expect(tally, executable_test_section(&image, ".covrec_dot") != 0, "an unallocated section is kept for the symbol in it", "symver_def");
        }
        {
            // --sysroot (#4983): a script's absolute member resolves under the sysroot directory, which here is
            // the fixture directory itself holding the poison library under the member's absolute name.
            ForeignTestPath script;
            char joined[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            snprintf(script, sizeof(script), "%s/fdriver_sysroot.so", directory);
            snprintf(joined, sizeof(joined), "--sysroot=%s", directory);
            static const char script_bytes[] = "GROUP ( /libfdriver_poison.so )\n";
            const bool written = foreign_test_write(script, script_bytes, sizeof(script_bytes) - 1);
            foreign_test_expect(tally, written, "write sysroot script fixture", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-pie",
                    (char*)"--allow-shlib-undefined",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    script,
                    joined,
                };
                foreign_driver_test_invoke(tally, directory, "sysroot_script", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                char* without[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    script,
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "sysroot_absent", without, BUSTER_ARRAY_LENGTH(without), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "cannot read input") &&
                                                foreign_driver_test_contains(diagnostic, "/libfdriver_poison.so"),
                                    "without --sysroot the script's absolute member is read at the host path", diagnostic.pointer);
                // The same script inside a sysroot subdirectory, reached through spellings a textual prefix
                // check missed (#4983 residual): a "." component in the sysroot spelling, a ".." component in
                // the -L directory the script is found through, and the host script above (outside the
                // subdirectory) whose absolute member stays at the host path with the sysroot given, as GNU ld.
                ForeignTestPath subdirectory;
                ForeignTestPath poison_inside;
                ForeignTestPath script_inside;
                ForeignTestPath script_library;
                ForeignTestPath dotted_sysroot;
                ForeignTestPath dotted_directory;
                ForeignTestPath plain_sysroot;
                snprintf(subdirectory, sizeof(subdirectory), "%s/sysroot", directory);
                snprintf(poison_inside, sizeof(poison_inside), "%s/sysroot/libfdriver_poison.so", directory);
                snprintf(script_inside, sizeof(script_inside), "%s/sysroot/fdriver_sysroot_rel.so", directory);
                snprintf(script_library, sizeof(script_library), "%s/sysroot/libfdriver_rel.so", directory);
                snprintf(dotted_sysroot, sizeof(dotted_sysroot), "--sysroot=%s/./sysroot", directory);
                snprintf(dotted_directory, sizeof(dotted_directory), "-L%s/sysroot/../sysroot", directory);
                snprintf(plain_sysroot, sizeof(plain_sysroot), "--sysroot=%s", subdirectory);
                const String8 poison_bytes = foreign_test_read(arena, poison);
                const bool inside_ready = (mkdir(subdirectory, 0755) == 0 || errno == EEXIST) && poison_bytes.pointer != 0 &&
                                          foreign_test_write(poison_inside, poison_bytes.pointer, poison_bytes.length) &&
                                          foreign_test_write(script_inside, script_bytes, sizeof(script_bytes) - 1) &&
                                          foreign_test_write(script_library, script_bytes, sizeof(script_bytes) - 1);
                foreign_test_expect(tally, inside_ready, "write sysroot subdirectory fixtures", 0);
                if (inside_ready)
                {
                    char* dotted[] = {
                        (char*)"-pie",
                        (char*)"--allow-shlib-undefined",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        files->objects[FOREIGN_DRIVER_TEST_START],
                        script_inside,
                        dotted_sysroot,
                    };
                    foreign_driver_test_invoke(tally, directory, "sysroot_dot_script", "-o", dotted, BUSTER_ARRAY_LENGTH(dotted), true, 42, arena);
                    char* library[] = {
                        (char*)"-pie",
                        (char*)"--allow-shlib-undefined",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        files->objects[FOREIGN_DRIVER_TEST_START],
                        dotted_directory,
                        plain_sysroot,
                        (char*)"-lfdriver_rel",
                    };
                    foreign_driver_test_invoke(tally, directory, "sysroot_library_dotdot", "-o", library, BUSTER_ARRAY_LENGTH(library), true, 42, arena);
                    char* outside[] = {
                        (char*)"-pie",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        files->objects[FOREIGN_DRIVER_TEST_START],
                        script,
                        plain_sysroot,
                    };
                    const String8 outside_diagnostic = foreign_driver_test_diagnostic(tally, directory, "sysroot_outside", outside,
                                                                                             BUSTER_ARRAY_LENGTH(outside), arena);
                    foreign_test_expect(tally, foreign_driver_test_contains(outside_diagnostic, "cannot read input") &&
                                                    foreign_driver_test_contains(outside_diagnostic, "/libfdriver_poison.so"),
                                        "a host script outside the sysroot keeps its absolute member at the host path",
                                        outside_diagnostic.pointer);
                }
            }
        }
        {
            // An implicit script's directives (#5036): OUTPUT_ARCH/TARGET naming x86-64, ENTRY, SEARCH_DIR
            // finding -lfdscript in the fixture directory, EXTERN pulling its member for script_ext, numeric
            // assignments (a compound one's base included) and PROVIDE/HIDDEN defining absolutes, a true
            // ASSERT and NOCROSSREFS accepted: the constants sum with script_ext's 7 to exit 42. An INCLUDE
            // resolves beside the script. And a shift takes its count modulo 64, as GNU ld and lld do.
            ForeignTestPath archive_path;
            ForeignTestPath script;
            ForeignTestPath include_part;
            ForeignTestPath include_script;
            char script_text[1024];
            char include_text[512];
            snprintf(archive_path, sizeof(archive_path), "%s/libfdscript.a", directory);
            snprintf(script, sizeof(script), "%s/fdriver_script.ld", directory);
            snprintf(include_part, sizeof(include_part), "%s/fdscript_inc.ld", directory);
            snprintf(include_script, sizeof(include_script), "%s/fdriver_script_inc.ld", directory);
            const String8 member_bytes = foreign_test_read(arena, files->objects[FOREIGN_DRIVER_TEST_SCRIPT_EXT]);
            const bool padded = member_bytes.length % 2 != 0;
            char* archive_bytes = member_bytes.length != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, char, 68 + member_bytes.length + (padded ? 1 : 0)) : 0;
            bool written = archive_bytes != 0;
            if (written)
            {
                memset(archive_bytes, ' ', 68 + member_bytes.length + (padded ? 1 : 0));
                memcpy(archive_bytes, "!<arch>\n", 8);
                char* header = archive_bytes + 8;
                memcpy(header, "fdscript.o/", 11);
                header[16] = '0';
                header[28] = '0';
                header[34] = '0';
                memcpy(header + 40, "100644", 6);
                char size[16];
                const int used = snprintf(size, sizeof(size), "%llu", (unsigned long long)member_bytes.length);
                memcpy(header + 48, size, (uint64_t)used);
                header[58] = '`';
                header[59] = '\n';
                memcpy(archive_bytes + 68, member_bytes.pointer, member_bytes.length);
                if (padded)
                {
                    archive_bytes[68 + member_bytes.length] = '\n';
                }
                written = foreign_test_write(archive_path, archive_bytes, 68 + member_bytes.length + (padded ? 1 : 0));
            }
            const int script_length = snprintf(script_text, sizeof(script_text),
                                               "OUTPUT_ARCH(i386:x86-64)\nENTRY(_start)\nSEARCH_DIR(\"%s\")\n"
                                               "script_const = 2;\nscript_const += 8;\nscript_const <<= 66;\nscript_const >>= 66;\n"
                                               "PROVIDE(script_prov = 20);\nHIDDEN(script_hidden = 5);\n"
                                               "EXTERN(script_ext)\nASSERT(1 + 1 == 2, \"math broke\")\nNOCROSSREFS(.text)\n"
                                               "ASSERT((1 << 65) + (8 >> 67) == 3 && 1 << 3333 == 32, \"a shift's count is modulo 64\")\n",
                                               directory);
            const int include_length = snprintf(include_text, sizeof(include_text),
                                                "SEARCH_DIR(\"%s\")\nINCLUDE fdscript_inc.ld\n"
                                                "PROVIDE(script_prov = 20);\nHIDDEN(script_hidden = 5);\nEXTERN(script_ext)\n",
                                                directory);
            written = written && script_length > 0 && (uint64_t)script_length < sizeof(script_text) &&
                      foreign_test_write(script, script_text, (uint64_t)script_length) &&
                      include_length > 0 && (uint64_t)include_length < sizeof(include_text) &&
                      foreign_test_write(include_script, include_text, (uint64_t)include_length) &&
                      foreign_test_write(include_part, "script_const = 2;\nscript_const += 8;\n", strlen("script_const = 2;\nscript_const += 8;\n"));
            foreign_test_expect(tally, written, "write implicit script fixtures", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-static",
                    files->objects[FOREIGN_DRIVER_TEST_SCRIPT_CONST],
                    script,
                    (char*)"-lfdscript",
                };
                foreign_driver_test_invoke(tally, directory, "implicit_script", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                char* included_arguments[] = {
                    (char*)"-static",
                    files->objects[FOREIGN_DRIVER_TEST_SCRIPT_CONST],
                    include_script,
                    (char*)"-lfdscript",
                };
                foreign_driver_test_invoke(tally, directory, "implicit_script_include", "-o", included_arguments, BUSTER_ARRAY_LENGTH(included_arguments), true, 42, arena);
            }
        }
        {
            // A script ENTRY replaces the default entry (#5036): driver_alternate (42) runs, not _start (19).
            ForeignTestPath entry_script;
            snprintf(entry_script, sizeof(entry_script), "%s/fdriver_script_entry.ld", directory);
            const bool written = foreign_test_write(entry_script, "ENTRY(driver_alternate)\n", strlen("ENTRY(driver_alternate)\n"));
            foreign_test_expect(tally, written, "write script ENTRY fixture", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-static",
                    files->objects[FOREIGN_DRIVER_TEST_ENTRY],
                    entry_script,
                };
                foreign_driver_test_invoke(tally, directory, "script_entry", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            }
        }
        {
            // A script VERSION's local pattern hides its name from .dynsym (#5036); no version definition is
            // emitted yet (#5025), so the exported names carry no @@ suffix to check here.
            ForeignTestPath version_script;
            snprintf(version_script, sizeof(version_script), "%s/fdriver_script_version.ld", directory);
            static const char version_bytes[] = "VERSION {\n  VER_1 {\n    global: exported_one;\n    local: hidden_two;\n  };\n}\n";
            const bool written = foreign_test_write(version_script, version_bytes, sizeof(version_bytes) - 1);
            foreign_test_expect(tally, written, "write script VERSION fixture", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-pie",
                    (char*)"-E",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    files->objects[FOREIGN_DRIVER_TEST_SCRIPT_EXPORTS],
                    version_script,
                };
                const String8 bytes = foreign_driver_test_invoke(tally, directory, "script_version", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "exported_one") &&
                                                foreign_driver_test_dynamic_exported(bytes, "other_three") &&
                                                !foreign_driver_test_dynamic_exported(bytes, "hidden_two"),
                                    "a script VERSION hides its local pattern from .dynsym", "script_version");
            }
        }
        {
            // A false ASSERT speaks its message, and an unsupported command or output arch is named (#5036).
            ForeignTestPath bad_script;
            snprintf(bad_script, sizeof(bad_script), "%s/fdriver_script_bad.ld", directory);
            struct
            {
                const char* name;
                const char* text;
                uint64_t length;
                const char* message;
            } bad[] = {
                { "script_assert", "ASSERT(2 + 2 == 5, \"math broke badly\")\n", strlen("ASSERT(2 + 2 == 5, \"math broke badly\")\n"), "assertion failed: math broke badly" },
                { "script_phdrs", "PHDRS { text PT_LOAD; }\n", strlen("PHDRS { text PT_LOAD; }\n"), "unsupported linker script command 'PHDRS'" },
                { "script_bad_arch", "OUTPUT_ARCH(i386:arm)\n", strlen("OUTPUT_ARCH(i386:arm)\n"), "unsupported linker script command 'OUTPUT_ARCH'" },
            };
            for (uint32_t b = 0; b < BUSTER_ARRAY_LENGTH(bad); b += 1)
            {
                const bool written = foreign_test_write(bad_script, bad[b].text, bad[b].length);
                foreign_test_expect(tally, written, "write refused script fixture", bad[b].name);
                if (written)
                {
                    char* arguments[] = {
                        (char*)"-static",
                        files->objects[FOREIGN_DRIVER_TEST_SCRIPT_CONST],
                        bad_script,
                        files->objects[FOREIGN_DRIVER_TEST_SCRIPT_EXT],
                    };
                    const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, bad[b].name, arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
                    foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, bad[b].message), "refused script is named in the diagnostic", bad[b].name);
                }
            }
        }
        {
            // -m elf_i386 (#6016): 32-bit code gets an ELF32 file from a script's layout. Without one the link is refused,
            // where it used to write an ELF64 file, which runs that code in 64-bit mode. An INSERT script is no layout.
            ForeignTestPath source;
            ForeignTestPath object;
            ForeignTestPath errors;
            ForeignTestPath layout;
            ForeignTestPath insert;
            snprintf(source, sizeof(source), "%s/fdriver_i386.s", directory);
            snprintf(object, sizeof(object), "%s/fdriver_i386.o", directory);
            snprintf(errors, sizeof(errors), "%s/fdriver_i386_cc.err", directory);
            snprintf(layout, sizeof(layout), "%s/fdriver_i386.ld", directory);
            snprintf(insert, sizeof(insert), "%s/fdriver_i386_insert.ld", directory);
            static const char code[] = ".text\n.globl _start\n_start:\nmovl $1, %eax\nmovl $42, %ebx\nint $0x80\n";
            static const char layout_text[] = "SECTIONS { . = 0x08048000; .text : { *(.text) } }\n";
            static const char insert_text[] = "SECTIONS { .extra : { *(.extra) } } INSERT AFTER .text;\n";
            char* assemble[] = { (char*)BUSTER_TEST_CC, (char*)"-m32", (char*)"-c", source, (char*)"-o", object, 0 };
            const bool ready = foreign_test_write(source, code, sizeof(code) - 1) && foreign_test_write(layout, layout_text, sizeof(layout_text) - 1) &&
                               foreign_test_write(insert, insert_text, sizeof(insert_text) - 1) && test_run(assemble, "/dev/null", errors) == 0;
            foreign_test_expect(tally, ready, "write and assemble the 32-bit fixtures", 0);
            if (ready)
            {
                typedef struct I386Case I386Case;
                struct I386Case
                {
                    const char* name;
                    const char* emulation[2];
                    const char* kind;
                };
                const I386Case cases[] = {
                    { .name = "i386_static", .emulation = { "-m", "elf_i386" }, .kind = "-static" },
                    { .name = "i386_joined", .emulation = { "-m", "elf_i386" }, .kind = "-melf_i386" },
                    { .name = "i386_pie", .emulation = { "-m", "elf_i386" }, .kind = "-pie" },
                    { .name = "i386_shared", .emulation = { "-m", "elf_i386" }, .kind = "-shared" },
                    { .name = "i386_insert", .emulation = { "-T", insert }, .kind = "-melf_i386" },
                };
                for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
                {
                    char* arguments[] = { (char*)cases[c].emulation[0], (char*)cases[c].emulation[1], (char*)cases[c].kind, object };
                    const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, cases[c].name, arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
                    foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "-m elf_i386 is taken only with a linker script"),
                                        "a 32-bit link without a script's layout is refused by name", cases[c].name);
                }
                // The control: the same object with a layout. Its class is read, not run, as a host may not run 32-bit programs.
                ForeignTestPath executable;
                snprintf(executable, sizeof(executable), "%s/fdriver_i386_script", directory);
                char* arguments[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-m", (char*)"elf_i386", (char*)"-static", (char*)"-T", layout,
                                      object, (char*)"-o", executable, 0 };
                unlink(executable);
                const bool linked = test_run(arguments, "/dev/null", errors) == 0;
                const String8 output = foreign_test_read(arena, executable);
                Elf32_Ehdr header = { 0 };
                if (output.length >= sizeof(header))
                {
                    memcpy(&header, output.pointer, sizeof(header));
                }
                foreign_test_expect(tally, linked && header.e_ident[EI_CLASS] == ELFCLASS32 && header.e_machine == EM_386 && header.e_entry == 0x08048000,
                                    "a 32-bit link with a script's layout writes an ELF32 file", 0);

                // -m elf_i386 -T with GOT relocations (#6308): relax `mov sym@GOT(%reg), %r` to
                // `lea sym@GOTOFF(%reg), %r` (no .got exists in the scripted layout) and refuse every
                // non-relaxable GOT32/GOT32X relocation by name instead of silently writing 0.
                char* run_ctrl[] = { executable, 0 };
                const bool can_run_i386 = linked && test_run(run_ctrl, "/dev/null", "/dev/null") == 42;
                ForeignTestPath pic_src;
                ForeignTestPath pic_obj;
                ForeignTestPath pic_lds;
                ForeignTestPath pic_got_lds;
                ForeignTestPath pic_bin;
                ForeignTestPath pic_got_bin;
                ForeignTestPath pic_pie_bin;
                snprintf(pic_src, sizeof(pic_src), "%s/fdriver_i386_pic.c", directory);
                snprintf(pic_obj, sizeof(pic_obj), "%s/fdriver_i386_pic.o", directory);
                snprintf(pic_lds, sizeof(pic_lds), "%s/fdriver_i386_pic.ld", directory);
                snprintf(pic_got_lds, sizeof(pic_got_lds), "%s/fdriver_i386_pic_got.ld", directory);
                snprintf(pic_bin, sizeof(pic_bin), "%s/fdriver_i386_pic_bin", directory);
                snprintf(pic_got_bin, sizeof(pic_got_bin), "%s/fdriver_i386_pic_got_bin", directory);
                snprintf(pic_pie_bin, sizeof(pic_pie_bin), "%s/fdriver_i386_pic_pie_bin", directory);
                static const char pic_code[] =
                    "int v = 42;\n"
                    "extern int w;\n"
                    "int w = 1;\n"
                    "void _start(void) { __asm__ volatile(\"int $0x80\" :: \"a\"(1), \"b\"(w + v - 1)); }\n";
                static const char pic_lds_text[] = "SECTIONS { . = 0x08048000; .text : { *(.text .text.*) } .data : { *(.data .data.*) } }\n";
                static const char pic_got_lds_text[] =
                    "SECTIONS { . = 0x08048000; .text : { *(.text .text.*) } _GLOBAL_OFFSET_TABLE_ = .; .data : { *(.data .data.*) } }\n";
                char* compile_pic[] = {
                    (char*)BUSTER_TEST_CC,
                    (char*)"-m32",
                    (char*)"-O1",
                    (char*)"-ffreestanding",
                    (char*)"-fpic",
                    (char*)"-c",
                    pic_src,
                    (char*)"-o",
                    pic_obj,
                    0,
                };
                const bool pic_ready = foreign_test_write(pic_src, pic_code, sizeof(pic_code) - 1) &&
                                       foreign_test_write(pic_lds, pic_lds_text, sizeof(pic_lds_text) - 1) &&
                                       foreign_test_write(pic_got_lds, pic_got_lds_text, sizeof(pic_got_lds_text) - 1) &&
                                       test_run(compile_pic, "/dev/null", errors) == 0;
                foreign_test_expect(tally, pic_ready, "compile 32-bit -fpic fixture for #6308", errors);
                if (pic_ready)
                {
                    char* link_pic[] = {
                        (char*)"/proc/self/exe",
                        (char*)"link-foreign",
                        (char*)"-m",
                        (char*)"elf_i386",
                        (char*)"-static",
                        (char*)"-T",
                        pic_lds,
                        pic_obj,
                        (char*)"-o",
                        pic_bin,
                        0,
                    };
                    char* link_pic_got[] = {
                        (char*)"/proc/self/exe",
                        (char*)"link-foreign",
                        (char*)"-m",
                        (char*)"elf_i386",
                        (char*)"-static",
                        (char*)"-T",
                        pic_got_lds,
                        pic_obj,
                        (char*)"-o",
                        pic_got_bin,
                        0,
                    };
                    char* link_pic_pie[] = {
                        (char*)"/proc/self/exe",
                        (char*)"link-foreign",
                        (char*)"-m",
                        (char*)"elf_i386",
                        (char*)"-pie",
                        (char*)"--no-dynamic-linker",
                        (char*)"-T",
                        pic_lds,
                        pic_obj,
                        (char*)"-o",
                        pic_pie_bin,
                        0,
                    };
                    const bool ok_pic = test_run(link_pic, "/dev/null", errors) == 0;
                    const bool ok_got = test_run(link_pic_got, "/dev/null", errors) == 0;
                    const bool ok_pie = test_run(link_pic_pie, "/dev/null", errors) == 0;
                    char* run_pic[] = { pic_bin, 0 };
                    char* run_got[] = { pic_got_bin, 0 };
                    const bool ran_pic = !can_run_i386 || test_run(run_pic, "/dev/null", "/dev/null") == 42;
                    const bool ran_got = !can_run_i386 || test_run(run_got, "/dev/null", "/dev/null") == 42;
                    // Verify directly in the ELF32 output bytes that both `mov@GOT` loads relaxed to
                    // `lea` (0x8d) with the exact `.symtab` addresses of `v` and `w`, so the relaxation
                    // is checked even on hosts that cannot execute 32-bit binaries.
                    const String8 pic_bytes = ok_pic ? foreign_test_read(arena, pic_bin) : (String8){ 0 };
                    bool bytes_checked = false;
                    if (pic_bytes.length >= sizeof(Elf32_Ehdr))
                    {
                        Elf32_Ehdr eh = { 0 };
                        memcpy(&eh, pic_bytes.pointer, sizeof(eh));
                        if (eh.e_ident[EI_CLASS] == ELFCLASS32 && eh.e_machine == EM_386 && eh.e_shentsize == sizeof(Elf32_Shdr) &&
                            eh.e_shoff + (uint64_t)eh.e_shnum * sizeof(Elf32_Shdr) <= pic_bytes.length && eh.e_shstrndx < eh.e_shnum)
                        {
                            Elf32_Shdr shstr = { 0 };
                            memcpy(&shstr, pic_bytes.pointer + eh.e_shoff + (uint64_t)eh.e_shstrndx * sizeof(Elf32_Shdr), sizeof(shstr));
                            Elf32_Shdr text_sh = { 0 };
                            Elf32_Shdr sym_sh = { 0 };
                            Elf32_Shdr str_sh = { 0 };
                            bool found_text = false;
                            bool found_sym = false;
                            for (uint32_t s = 0; s < eh.e_shnum; s += 1)
                            {
                                Elf32_Shdr sh = { 0 };
                                memcpy(&sh, pic_bytes.pointer + eh.e_shoff + (uint64_t)s * sizeof(Elf32_Shdr), sizeof(sh));
                                if (shstr.sh_offset + sh.sh_name < pic_bytes.length)
                                {
                                    const char* sname = pic_bytes.pointer + shstr.sh_offset + sh.sh_name;
                                    if (strcmp(sname, ".text") == 0)
                                    {
                                        text_sh = sh;
                                        found_text = true;
                                    }
                                    else if (sh.sh_type == SHT_SYMTAB && sh.sh_link < eh.e_shnum)
                                    {
                                        sym_sh = sh;
                                        memcpy(&str_sh, pic_bytes.pointer + eh.e_shoff + (uint64_t)sh.sh_link * sizeof(Elf32_Shdr), sizeof(str_sh));
                                        found_sym = true;
                                    }
                                }
                            }
                            uint32_t v_addr = 0;
                            uint32_t w_addr = 0;
                            if (found_sym && sym_sh.sh_offset + sym_sh.sh_size <= pic_bytes.length &&
                                str_sh.sh_offset + str_sh.sh_size <= pic_bytes.length)
                            {
                                for (uint64_t off = 0; off + sizeof(Elf32_Sym) <= sym_sh.sh_size; off += sizeof(Elf32_Sym))
                                {
                                    Elf32_Sym sym = { 0 };
                                    memcpy(&sym, pic_bytes.pointer + sym_sh.sh_offset + off, sizeof(sym));
                                    if (sym.st_name < str_sh.sh_size)
                                    {
                                        const char* name = pic_bytes.pointer + str_sh.sh_offset + sym.st_name;
                                        v_addr = strcmp(name, "v") == 0 ? sym.st_value : v_addr;
                                        w_addr = strcmp(name, "w") == 0 ? sym.st_value : w_addr;
                                    }
                                }
                            }
                            if (found_text && v_addr != 0 && w_addr != 0 && text_sh.sh_offset + text_sh.sh_size <= pic_bytes.length)
                            {
                                bool found_lea_v = false;
                                bool found_lea_w = false;
                                const uint8_t* tb = (const uint8_t*)pic_bytes.pointer + text_sh.sh_offset;
                                for (uint64_t off = 0; off + 6 <= text_sh.sh_size; off += 1)
                                {
                                    if (tb[off] == 0x8d && (tb[off + 1] & 0xc0) == 0x80 && (tb[off + 1] & 0x07) != 4)
                                    {
                                        uint32_t disp = 0;
                                        memcpy(&disp, tb + off + 2, sizeof(disp));
                                        found_lea_v = found_lea_v || disp == v_addr;
                                        found_lea_w = found_lea_w || disp == w_addr;
                                    }
                                }
                                bytes_checked = found_lea_v && found_lea_w;
                            }
                        }
                    }
                    foreign_test_expect(tally, ok_pic && ran_pic, "-m elf_i386 -static -T relaxes mov@GOT to lea@GOTOFF and exits 42", errors);
                    foreign_test_expect(tally, ok_got && ran_got, "-m elf_i386 -static -T with _GLOBAL_OFFSET_TABLE_ relaxes mov@GOT and exits 42", errors);
                    foreign_test_expect(tally, ok_pie, "-m elf_i386 -pie --no-dynamic-linker -T relaxes mov@GOT on placed symbols", errors);
                    foreign_test_expect(tally, ok_pic && bytes_checked, "-m elf_i386 -T rewrites mov (0x8b) to lea (0x8d) with exact v/w addresses", errors);
                }

                // Non-relaxable GOT32/GOT32X cases must be refused by name (both 32-bit and 64-bit scripted).
                typedef struct BadGotCase BadGotCase;
                struct BadGotCase
                {
                    const char* name;
                    bool is64;
                    bool pie;
                    const char* asm_src;
                };
                static const BadGotCase bad_got[] = {
                    {
                        .name = "i386_got_cmp",
                        .is64 = false,
                        .pie = false,
                        .asm_src = ".data\n.globl w\nw: .long 1\n.text\n.globl _start\n_start:\ncmpl $0, w@GOT(%eax)\nret\n",
                    },
                    {
                        .name = "i386_got_nobase",
                        .is64 = false,
                        .pie = false,
                        .asm_src = ".data\n.globl w\nw: .long 1\n.text\n.globl _start\n_start:\nmovl w@GOT, %ecx\nret\n",
                    },
                    {
                        .name = "i386_got_data",
                        .is64 = false,
                        .pie = false,
                        .asm_src = ".data\n.globl w\nw: .long 1\n.byte 0x8b, 0x80\n.long w@GOT\n.text\n.globl _start\n_start:\nret\n",
                    },
                    {
                        .name = "i386_got_pie_weak",
                        .is64 = false,
                        .pie = true,
                        .asm_src = ".weak weak_u\n.text\n.globl _start\n_start:\nmovl weak_u@GOT(%eax), %ecx\nret\n",
                    },
                    {
                        .name = "x86_64_script_got32",
                        .is64 = true,
                        .pie = false,
                        .asm_src = ".data\n.globl w\nw: .long 1\n.text\n.globl _start\n_start:\nmovq w@GOT(%rbx), %rax\nret\n",
                    },
                };
                ForeignTestPath script64;
                snprintf(script64, sizeof(script64), "%s/fdriver_got64.ld", directory);
                static const char script64_text[] = "SECTIONS { . = 0x400000; .text : { *(.text) } .data : { *(.data) } }\n";
                const bool wrote64 = foreign_test_write(script64, script64_text, sizeof(script64_text) - 1);
                for (uint32_t b = 0; wrote64 && b < BUSTER_ARRAY_LENGTH(bad_got); b += 1)
                {
                    ForeignTestPath b_src;
                    ForeignTestPath b_obj;
                    snprintf(b_src, sizeof(b_src), "%s/fdriver_%s.s", directory, bad_got[b].name);
                    snprintf(b_obj, sizeof(b_obj), "%s/fdriver_%s.o", directory, bad_got[b].name);
                    const bool b_wrote = foreign_test_write(b_src, bad_got[b].asm_src, strlen(bad_got[b].asm_src));
                    char* asm_cmd[] = {
                        (char*)BUSTER_TEST_CC,
                        (char*)(bad_got[b].is64 ? "-m64" : "-m32"),
                        (char*)"-c",
                        b_src,
                        (char*)"-o",
                        b_obj,
                        0,
                    };
                    const bool b_ready = b_wrote && test_run(asm_cmd, "/dev/null", errors) == 0;
                    if (b_ready)
                    {
                        char* link_args[8];
                        uint32_t ac = 0;
                        if (!bad_got[b].is64)
                        {
                            link_args[ac++] = (char*)"-m";
                            link_args[ac++] = (char*)"elf_i386";
                        }
                        if (bad_got[b].pie)
                        {
                            link_args[ac++] = (char*)"-pie";
                            link_args[ac++] = (char*)"--no-dynamic-linker";
                        }
                        else
                        {
                            link_args[ac++] = (char*)"-static";
                        }
                        link_args[ac++] = (char*)"-T";
                        link_args[ac++] = bad_got[b].is64 ? script64 : pic_lds;
                        link_args[ac++] = b_obj;
                        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, bad_got[b].name, link_args, ac, arena);
                        foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "GOT relocation without a GOT in scripted output"),
                                            "non-relaxable GOT32 in scripted output is refused by name", bad_got[b].name);
                    }
                    else
                    {
                        foreign_test_expect(tally, false, "assemble non-relaxable GOT32 fixture", bad_got[b].name);
                    }
                }
            }
        }
        {
            // Multiple allocated note sections of one alignment (#5920): each distinct .note.* name keeps
            // its own SHT_NOTE section header while notes of one alignment share one PT_NOTE segment, matching
            // GNU ld and lld.
            ForeignTestPath src_a;
            ForeignTestPath src_b;
            ForeignTestPath obj_a;
            ForeignTestPath obj_b;
            ForeignTestPath out_none;
            ForeignTestPath out_bid;
            ForeignTestPath note_err;
            snprintf(src_a, sizeof(src_a), "%s/fdriver_notes_a.s", directory);
            snprintf(src_b, sizeof(src_b), "%s/fdriver_notes_b.s", directory);
            snprintf(obj_a, sizeof(obj_a), "%s/fdriver_notes_a.o", directory);
            snprintf(obj_b, sizeof(obj_b), "%s/fdriver_notes_b.o", directory);
            snprintf(out_none, sizeof(out_none), "%s/fdriver_notes_none", directory);
            snprintf(out_bid, sizeof(out_bid), "%s/fdriver_notes_bid", directory);
            snprintf(note_err, sizeof(note_err), "%s/fdriver_notes.err", directory);
            static const char notes_a[] =
                ".text\n.globl _start\n_start:\nmov $60, %eax\nxor %edi, %edi\nsyscall\n"
                ".section .note.package,\"a\",@note\n.p2align 2\n.long 4, 4, 1\n.asciz \"GNU\"\n.long 7\n"
                ".section .note.words,\"a\",@note\n.p2align 2\n.globl words_note_sym\nwords_note_sym:\n"
                ".long 4, 4, 2\n.asciz \"GNU\"\n.long 9\n"
                ".section .note.wide,\"a\",@note\n.p2align 3\n.long 4, 8, 3\n.asciz \"GNU\"\n.quad 0x1122334455667788\n";
            static const char notes_b[] =
                ".section .note.package,\"a\",@note\n.p2align 2\n.long 4, 4, 1\n.asciz \"GNU\"\n.long 8\n";
            char* asm_a[] = { (char*)BUSTER_TEST_CC, (char*)"-c", src_a, (char*)"-o", obj_a, 0 };
            char* asm_b[] = { (char*)BUSTER_TEST_CC, (char*)"-c", src_b, (char*)"-o", obj_b, 0 };
            const bool ready = foreign_test_write(src_a, notes_a, sizeof(notes_a) - 1) &&
                               foreign_test_write(src_b, notes_b, sizeof(notes_b) - 1) &&
                               test_run(asm_a, "/dev/null", note_err) == 0 && test_run(asm_b, "/dev/null", note_err) == 0;
            foreign_test_expect(tally, ready, "assemble multi-note fixtures for #5920", note_err);
            if (ready)
            {
                char* link_none[] = {
                    (char*)"/proc/self/exe",
                    (char*)"link-foreign",
                    (char*)"-static",
                    (char*)"--build-id=none",
                    obj_a,
                    obj_b,
                    (char*)"-o",
                    out_none,
                    0,
                };
                char* link_bid[] = {
                    (char*)"/proc/self/exe",
                    (char*)"link-foreign",
                    (char*)"-static",
                    (char*)"--build-id=sha1",
                    obj_a,
                    obj_b,
                    (char*)"-o",
                    out_bid,
                    0,
                };
                const bool ok_none = test_run(link_none, "/dev/null", note_err) == 0;
                const bool ok_bid = test_run(link_bid, "/dev/null", note_err) == 0;
                const String8 b_none = ok_none ? foreign_test_read(arena, out_none) : (String8){ 0 };
                const String8 b_bid = ok_bid ? foreign_test_read(arena, out_bid) : (String8){ 0 };
                const ExecutableTestImage img_none = executable_test_image(b_none);
                const ExecutableTestImage img_bid = executable_test_image(b_bid);
                const Elf64_Shdr* pkg = img_none.valid ? executable_test_section(&img_none, ".note.package") : 0;
                const Elf64_Shdr* words = img_none.valid ? executable_test_section(&img_none, ".note.words") : 0;
                const Elf64_Shdr* wide = img_none.valid ? executable_test_section(&img_none, ".note.wide") : 0;
                bool sections_ok = pkg != 0 && words != 0 && wide != 0 &&
                                   pkg->sh_type == SHT_NOTE && (pkg->sh_flags & SHF_ALLOC) != 0 && pkg->sh_size == 40 && pkg->sh_addralign == 4 &&
                                   words->sh_type == SHT_NOTE && (words->sh_flags & SHF_ALLOC) != 0 && words->sh_size == 20 && words->sh_addralign == 4 &&
                                   wide->sh_type == SHT_NOTE && (wide->sh_flags & SHF_ALLOC) != 0 && wide->sh_size == 24 && wide->sh_addralign == 8 &&
                                   words->sh_offset == pkg->sh_offset + 40 && words->sh_addr == pkg->sh_addr + 40;
                // Verify PT_NOTE segments cover both the 8-byte aligned note (24 bytes) and the 4-byte aligned pair (60 bytes).
                bool phdr_ok = false;
                if (sections_ok)
                {
                    bool saw_a4 = false;
                    bool saw_a8 = false;
                    for (uint32_t p = 0; p < img_none.header->e_phnum; p += 1)
                    {
                        const Elf64_Phdr* ph = &img_none.program_headers[p];
                        if (ph->p_type == PT_NOTE)
                        {
                            saw_a4 = saw_a4 || (ph->p_align == 4 && ph->p_offset == pkg->sh_offset && ph->p_filesz == 60);
                            saw_a8 = saw_a8 || (ph->p_align == 8 && ph->p_offset == wide->sh_offset && ph->p_filesz == 24);
                        }
                    }
                    phdr_ok = saw_a4 && saw_a8;
                }
                // Verify a symbol in .note.words points to .note.words's own section header index and address.
                bool sym_ok = false;
                if (sections_ok)
                {
                    const uint32_t words_idx = (uint32_t)(words - img_none.section_headers);
                    const Elf64_Shdr* symtab = executable_test_section(&img_none, ".symtab");
                    const Elf64_Shdr* strtab = executable_test_section(&img_none, ".strtab");
                    if (symtab != 0 && strtab != 0 && symtab->sh_offset + symtab->sh_size <= b_none.length &&
                        strtab->sh_offset + strtab->sh_size <= b_none.length)
                    {
                        for (uint64_t off = 0; off + sizeof(Elf64_Sym) <= symtab->sh_size; off += sizeof(Elf64_Sym))
                        {
                            Elf64_Sym sym = { 0 };
                            memcpy(&sym, b_none.pointer + symtab->sh_offset + off, sizeof(sym));
                            if (sym.st_name < strtab->sh_size && strcmp(b_none.pointer + strtab->sh_offset + sym.st_name, "words_note_sym") == 0)
                            {
                                sym_ok = sym.st_shndx == words_idx && sym.st_value == words->sh_addr;
                            }
                        }
                    }
                }
                // Verify --build-id=sha1 also preserves all three input note sections alongside .note.gnu.build-id.
                const Elf64_Shdr* bid_id = img_bid.valid ? executable_test_section(&img_bid, ".note.gnu.build-id") : 0;
                const Elf64_Shdr* bid_pkg = img_bid.valid ? executable_test_section(&img_bid, ".note.package") : 0;
                const Elf64_Shdr* bid_words = img_bid.valid ? executable_test_section(&img_bid, ".note.words") : 0;
                const Elf64_Shdr* bid_wide = img_bid.valid ? executable_test_section(&img_bid, ".note.wide") : 0;
                const bool bid_ok = ok_bid && bid_id != 0 && bid_pkg != 0 && bid_words != 0 && bid_wide != 0 &&
                                    bid_pkg->sh_size == 40 && bid_words->sh_size == 20 && bid_wide->sh_size == 24;
                foreign_test_expect(tally, ok_none && sections_ok, "note sections of one alignment each keep their own SHT_NOTE header (#5920)", note_err);
                foreign_test_expect(tally, phdr_ok, "PT_NOTE segments cover same-alignment note sections by alignment (#5920)", note_err);
                foreign_test_expect(tally, sym_ok, "symbol in second note section carries its own section header index (#5920)", note_err);
                foreign_test_expect(tally, bid_ok, "--build-id keeps distinct SHT_NOTE headers for all input note sections (#5920)", note_err);
            }
        }
        {
            // Multiple note sections under --emit-relocs (#5920, #6760): parse .symtab for 1 and 3 lanes and verify
            // no empty symbol entries, sh_info == index of first global symbol, exactly one STT_SECTION symbol per
            // allocated section (including every .note.* section), and valid .rela.text folding to .note.words.
            ForeignTestPath src_a;
            ForeignTestPath src_b;
            ForeignTestPath obj_a;
            ForeignTestPath obj_b;
            ForeignTestPath out_lanes[2];
            ForeignTestPath reloc_err;
            snprintf(src_a, sizeof(src_a), "%s/fdriver_notes_emit_a.s", directory);
            snprintf(src_b, sizeof(src_b), "%s/fdriver_notes_emit_b.s", directory);
            snprintf(obj_a, sizeof(obj_a), "%s/fdriver_notes_emit_a.o", directory);
            snprintf(obj_b, sizeof(obj_b), "%s/fdriver_notes_emit_b.o", directory);
            snprintf(out_lanes[0], sizeof(out_lanes[0]), "%s/fdriver_notes_emit_l1", directory);
            snprintf(out_lanes[1], sizeof(out_lanes[1]), "%s/fdriver_notes_emit_l3", directory);
            snprintf(reloc_err, sizeof(reloc_err), "%s/fdriver_notes_emit.err", directory);
            static const char emit_a[] =
                ".text\n"
                ".globl _start\n"
                "_start:\n"
                "movzbl local_note_sym(%rip), %edi\n"
                "addl local_ro_val(%rip), %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".section .rodata\n"
                ".p2align 2\n"
                "local_ro_val:\n"
                ".long 3\n"
                ".section .note.package,\"a\",@note\n"
                ".p2align 2\n"
                ".long 4, 4, 1\n.asciz \"GNU\"\n.long 7\n"
                ".section .note.words,\"a\",@note\n"
                ".p2align 2\n"
                ".globl words_emit_sym\n"
                "words_emit_sym:\n"
                ".long 4, 4, 2\n.asciz \"GNU\"\n"
                "local_note_sym:\n"
                ".long 9\n"
                ".section .note.wide,\"a\",@note\n"
                ".p2align 3\n"
                ".long 4, 8, 3\n.asciz \"GNU\"\n.quad 0x1122334455667788\n"
                ".section .note.extra,\"a\",@note\n"
                ".p2align 3\n"
                ".long 4, 8, 4\n.asciz \"GNU\"\n.quad 0x2233445566778899\n";
            static const char emit_b[] =
                ".section .note.package,\"a\",@note\n"
                ".p2align 2\n"
                ".long 4, 4, 1\n.asciz \"GNU\"\n.long 8\n";
            char* asm_a[] = { (char*)BUSTER_TEST_CC, (char*)"-c", src_a, (char*)"-o", obj_a, 0 };
            char* asm_b[] = { (char*)BUSTER_TEST_CC, (char*)"-c", src_b, (char*)"-o", obj_b, 0 };
            const bool ready = foreign_test_write(src_a, emit_a, sizeof(emit_a) - 1) &&
                               foreign_test_write(src_b, emit_b, sizeof(emit_b) - 1) &&
                               test_run(asm_a, "/dev/null", reloc_err) == 0 && test_run(asm_b, "/dev/null", reloc_err) == 0;
            foreign_test_expect(tally, ready, "assemble multi-note --emit-relocs fixtures (#5920, #6760)", reloc_err);
            if (ready)
            {
                String8 outputs[2] = { 0 };
                for (uint32_t l = 0; l < 2; l += 1)
                {
                    char* link_cmd[] = {
                        (char*)"/proc/self/exe",
                        (char*)"link-foreign",
                        (char*)"-static",
                        (char*)"--emit-relocs",
                        (char*)"--build-id=sha1",
                        (char*)(l == 0 ? "--lanes=1" : "--lanes=3"),
                        obj_a,
                        obj_b,
                        (char*)"-o",
                        out_lanes[l],
                        0,
                    };
                    char* run_cmd[] = { out_lanes[l], 0 };
                    const bool linked = test_run(link_cmd, "/dev/null", reloc_err) == 0;
                    const bool ran = linked && test_run(run_cmd, "/dev/null", "/dev/null") == 12;
                    outputs[l] = linked ? foreign_test_read(arena, out_lanes[l]) : (String8){ 0 };
                    const ExecutableTestImage img = executable_test_image(outputs[l]);
                    const Elf64_Shdr* symtab = img.valid ? executable_test_section(&img, ".symtab") : 0;
                    const Elf64_Shdr* strtab = img.valid ? executable_test_section(&img, ".strtab") : 0;
                    const Elf64_Shdr* rela_text = img.valid ? executable_test_section(&img, ".rela.text") : 0;
                    const Elf64_Shdr* sh_bid = img.valid ? executable_test_section(&img, ".note.gnu.build-id") : 0;
                    const Elf64_Shdr* sh_pkg = img.valid ? executable_test_section(&img, ".note.package") : 0;
                    const Elf64_Shdr* sh_words = img.valid ? executable_test_section(&img, ".note.words") : 0;
                    const Elf64_Shdr* sh_wide = img.valid ? executable_test_section(&img, ".note.wide") : 0;
                    const Elf64_Shdr* sh_extra = img.valid ? executable_test_section(&img, ".note.extra") : 0;
                    bool notes_present = sh_bid != 0 && sh_pkg != 0 && sh_words != 0 && sh_wide != 0 && sh_extra != 0 &&
                                         sh_pkg->sh_size == 40 && sh_words->sh_size == 20 && sh_wide->sh_size == 24 && sh_extra->sh_size == 24;
                    bool alloc_ordered = img.valid && img.header->e_shnum <= 64;
                    uint64_t prev_end = 0;
                    for (uint32_t s = 1; alloc_ordered && s < img.header->e_shnum; s += 1)
                    {
                        const Elf64_Shdr* sh = &img.section_headers[s];
                        if ((sh->sh_flags & SHF_ALLOC) != 0)
                        {
                            alloc_ordered = sh->sh_addr >= prev_end;
                            prev_end = sh->sh_addr + sh->sh_size;
                        }
                    }
                    bool symtab_ok = false;
                    bool sh_info_ok = false;
                    bool sec_syms_ok = false;
                    bool rela_ok = false;
                    if (notes_present && alloc_ordered && symtab != 0 && strtab != 0 && rela_text != 0 &&
                        symtab->sh_entsize == sizeof(Elf64_Sym) && (symtab->sh_size % sizeof(Elf64_Sym)) == 0 &&
                        symtab->sh_offset + symtab->sh_size <= outputs[l].length &&
                        strtab->sh_offset + strtab->sh_size <= outputs[l].length &&
                        rela_text->sh_offset + rela_text->sh_size <= outputs[l].length)
                    {
                        const uint32_t sym_count = (uint32_t)(symtab->sh_size / sizeof(Elf64_Sym));
                        const uint32_t words_idx = (uint32_t)(sh_words - img.section_headers);
                        uint32_t sec_sym_counts[64] = { 0 };
                        uint32_t words_sec_sym = 0;
                        uint32_t first_global = sym_count;
                        bool no_empty = sym_count > 1;
                        bool binds_ok = symtab->sh_info > 1 && symtab->sh_info < sym_count;
                        bool words_syms_ok = false;
                        bool saw_local_note = false;
                        bool saw_global_note = false;
                        for (uint32_t i = 0; i < sym_count; i += 1)
                        {
                            Elf64_Sym sym = { 0 };
                            memcpy(&sym, outputs[l].pointer + symtab->sh_offset + (uint64_t)i * sizeof(Elf64_Sym), sizeof(sym));
                            if (i == 0)
                            {
                                no_empty = no_empty && sym.st_name == 0 && sym.st_info == 0 && sym.st_other == 0 &&
                                           sym.st_shndx == SHN_UNDEF && sym.st_value == 0 && sym.st_size == 0;
                                continue;
                            }
                            const uint8_t bind = ELF64_ST_BIND(sym.st_info);
                            const uint8_t type = ELF64_ST_TYPE(sym.st_info);
                            if (bind == STB_LOCAL)
                            {
                                binds_ok = binds_ok && i < symtab->sh_info;
                            }
                            else
                            {
                                if (first_global == sym_count)
                                {
                                    first_global = i;
                                }
                                binds_ok = binds_ok && i >= symtab->sh_info;
                            }
                            if (type == STT_SECTION)
                            {
                                const bool valid_sec = bind == STB_LOCAL && sym.st_name == 0 && sym.st_shndx != SHN_UNDEF &&
                                                       sym.st_shndx < img.header->e_shnum;
                                no_empty = no_empty && valid_sec;
                                if (valid_sec)
                                {
                                    const Elf64_Shdr* target = &img.section_headers[sym.st_shndx];
                                    const uint64_t want_val = (target->sh_flags & SHF_ALLOC) != 0 ? target->sh_addr : 0;
                                    no_empty = no_empty && sym.st_value == want_val;
                                    sec_sym_counts[sym.st_shndx] += 1;
                                    if (sym.st_shndx == words_idx)
                                    {
                                        words_sec_sym = i;
                                    }
                                }
                            }
                            else
                            {
                                const bool has_name = sym.st_name != 0 && sym.st_name < strtab->sh_size &&
                                                      outputs[l].pointer[strtab->sh_offset + sym.st_name] != 0;
                                no_empty = no_empty && has_name;
                                if (has_name)
                                {
                                    const char* sname = outputs[l].pointer + strtab->sh_offset + sym.st_name;
                                    if (strcmp(sname, "local_note_sym") == 0)
                                    {
                                        saw_local_note = bind == STB_LOCAL && sym.st_shndx == words_idx && sym.st_value == sh_words->sh_addr + 16;
                                    }
                                    if (strcmp(sname, "words_emit_sym") == 0)
                                    {
                                        saw_global_note = bind == STB_GLOBAL && sym.st_shndx == words_idx && sym.st_value == sh_words->sh_addr;
                                    }
                                }
                            }
                        }
                        words_syms_ok = saw_local_note && saw_global_note;
                        symtab_ok = no_empty && words_syms_ok;
                        sh_info_ok = binds_ok && symtab->sh_info == first_global;
                        sec_syms_ok = true;
                        for (uint32_t s = 1; s < img.header->e_shnum; s += 1)
                        {
                            if ((img.section_headers[s].sh_flags & SHF_ALLOC) != 0 && sec_sym_counts[s] != 1)
                            {
                                sec_syms_ok = false;
                            }
                        }
                        bool saw_words_rela = false;
                        bool all_relas_valid = rela_text->sh_size > 0 && (rela_text->sh_size % sizeof(Elf64_Rela)) == 0;
                        for (uint64_t off = 0; all_relas_valid && off < rela_text->sh_size; off += sizeof(Elf64_Rela))
                        {
                            Elf64_Rela rela = { 0 };
                            memcpy(&rela, outputs[l].pointer + rela_text->sh_offset + off, sizeof(rela));
                            const uint32_t rsym = (uint32_t)ELF64_R_SYM(rela.r_info);
                            all_relas_valid = rsym != 0 && rsym < sym_count;
                            saw_words_rela = saw_words_rela || (words_sec_sym != 0 && rsym == words_sec_sym);
                        }
                        rela_ok = all_relas_valid && saw_words_rela;
                    }
                    foreign_test_expect(tally, ran && notes_present && alloc_ordered,
                                        l == 0 ? "multi-note --emit-relocs runs and emits ordered disjoint SHT_NOTE headers (1 lane)"
                                               : "multi-note --emit-relocs runs and emits ordered disjoint SHT_NOTE headers (3 lanes)",
                                        reloc_err);
                    foreign_test_expect(tally, symtab_ok,
                                        l == 0 ? "multi-note --emit-relocs .symtab has no empty entries and exact note symbol indices (1 lane)"
                                               : "multi-note --emit-relocs .symtab has no empty entries and exact note symbol indices (3 lanes)",
                                        reloc_err);
                    foreign_test_expect(tally, sh_info_ok,
                                        l == 0 ? "multi-note --emit-relocs .symtab sh_info equals first global symbol index (1 lane)"
                                               : "multi-note --emit-relocs .symtab sh_info equals first global symbol index (3 lanes)",
                                        reloc_err);
                    foreign_test_expect(tally, sec_syms_ok && rela_ok,
                                        l == 0 ? "multi-note --emit-relocs emits one STT_SECTION symbol per allocated section and folds note relocs (1 lane)"
                                               : "multi-note --emit-relocs emits one STT_SECTION symbol per allocated section and folds note relocs (3 lanes)",
                                        reloc_err);
                }
                const bool same = outputs[0].length != 0 && outputs[0].length == outputs[1].length &&
                                  memcmp(outputs[0].pointer, outputs[1].pointer, outputs[0].length) == 0;
                foreign_test_expect(tally, same, "multi-note --emit-relocs output is byte-identical across 1 and 3 lanes", reloc_err);
            }
        }
        {
            // Equal strong absolute definitions (#6682): GNU ld and lld accept multiple SHN_ABS definitions
            // of one name with identical values (in static, multi-lane, and -r links) and refuse differing
            // values (including high-32-bit differences, 3-way mismatches, and SHN_ABS 0 vs section offset 0).
            static const char* const abs_sources[] = {
                ".text\n.globl _start\n_start:\nmov $60, %eax\nmov $k, %edi\nsyscall\n",
                ".globl k\n.set k, 42\n.globl wide\n.set wide, 0x123456789abcdef0\n",
                ".globl k\n.set k, 42\n.globl wide\n.set wide, 0x123456789abcdef0\n",
                ".globl k\n.set k, 43\n",
                ".globl wide\n.set wide, 0x000000009abcdef0\n",
                ".globl k0\n.set k0, 0\n",
                ".data\n.globl k0\nk0:\n.long 1\n",
                ".weak k\n.set k, 99\n",
            };
            ForeignTestPath abs_objs[BUSTER_ARRAY_LENGTH(abs_sources)];
            ForeignTestPath abs_err;
            snprintf(abs_err, sizeof(abs_err), "%s/fdriver_abs_dup.err", directory);
            bool abs_ready = true;
            for (uint32_t i = 0; abs_ready && i < BUSTER_ARRAY_LENGTH(abs_sources); i += 1)
            {
                ForeignTestPath src;
                snprintf(src, sizeof(src), "%s/fdriver_abs_%u.s", directory, i);
                snprintf(abs_objs[i], sizeof(abs_objs[i]), "%s/fdriver_abs_%u.o", directory, i);
                char* asm_cmd[] = { (char*)BUSTER_TEST_CC, (char*)"-c", src, (char*)"-o", abs_objs[i], 0 };
                abs_ready = foreign_test_write(src, abs_sources[i], strlen(abs_sources[i])) && test_run(asm_cmd, "/dev/null", abs_err) == 0;
            }
            foreign_test_expect(tally, abs_ready, "assemble duplicate-absolute fixtures for #6682", abs_err);
            if (abs_ready)
            {
                // 1. Equal SHN_ABS (including 64-bit wide and an extra weak differing definition) on 1 and 3 lanes.
                for (uint32_t l = 0; l < 2; l += 1)
                {
                    ForeignTestPath out;
                    snprintf(out, sizeof(out), "%s/fdriver_abs_ok_%u", directory, l);
                    char* link_cmd[] = {
                        (char*)"/proc/self/exe",
                        (char*)"link-foreign",
                        (char*)"-static",
                        (char*)(l == 0 ? "--lanes=1" : "--lanes=3"),
                        abs_objs[0],
                        abs_objs[1],
                        abs_objs[2],
                        abs_objs[7],
                        (char*)"-o",
                        out,
                        0,
                    };
                    char* run_cmd[] = { out, 0 };
                    const bool ok = test_run(link_cmd, "/dev/null", abs_err) == 0 && test_run(run_cmd, "/dev/null", "/dev/null") == 42;
                    foreign_test_expect(tally, ok, l == 0 ? "equal strong SHN_ABS definitions link and exit 42 (1 lane, #6682)"
                                                          : "equal strong SHN_ABS definitions link and exit 42 (3 lanes, #6682)",
                                        abs_err);
                }
                // 2. Equal SHN_ABS in -r relocatable link succeeds.
                {
                    ForeignTestPath out_r;
                    snprintf(out_r, sizeof(out_r), "%s/fdriver_abs_r.o", directory);
                    char* relink_cmd[] = {
                        (char*)"/proc/self/exe",
                        (char*)"link-foreign",
                        (char*)"-r",
                        abs_objs[1],
                        abs_objs[2],
                        (char*)"-o",
                        out_r,
                        0,
                    };
                    foreign_test_expect(tally, test_run(relink_cmd, "/dev/null", abs_err) == 0,
                                        "equal strong SHN_ABS definitions link under -r (#6682)", abs_err);
                }
                // 3. Refusals: differing SHN_ABS, 3-way mismatch, high-32-bit mismatch, and SHN_ABS 0 vs section 0.
                {
                    char* diff_args[] = { (char*)"-static", abs_objs[0], abs_objs[1], abs_objs[3] };
                    const String8 d1 = foreign_driver_test_diagnostic(tally, directory, "abs_diff", diff_args, BUSTER_ARRAY_LENGTH(diff_args), arena);
                    foreign_test_expect(tally, foreign_driver_test_contains(d1, "multiple definitions: k"),
                                        "differing SHN_ABS definitions are refused (#6682)", d1.pointer);
                }
                {
                    char* three_args[] = { (char*)"-static", abs_objs[0], abs_objs[1], abs_objs[2], abs_objs[3] };
                    const String8 d2 = foreign_driver_test_diagnostic(tally, directory, "abs_three", three_args, BUSTER_ARRAY_LENGTH(three_args), arena);
                    foreign_test_expect(tally, foreign_driver_test_contains(d2, "multiple definitions: k"),
                                        "three SHN_ABS definitions with one differing are refused (#6682)", d2.pointer);
                }
                {
                    char* wide_args[] = { (char*)"-static", abs_objs[0], abs_objs[1], abs_objs[4] };
                    const String8 d3 = foreign_driver_test_diagnostic(tally, directory, "abs_wide_diff", wide_args, BUSTER_ARRAY_LENGTH(wide_args), arena);
                    foreign_test_expect(tally, foreign_driver_test_contains(d3, "multiple definitions: wide"),
                                        "SHN_ABS definitions differing only in upper 32 bits are refused (#6682)", d3.pointer);
                }
                {
                    char* mix_args[] = { (char*)"-static", abs_objs[0], abs_objs[1], abs_objs[5], abs_objs[6] };
                    const String8 d4 = foreign_driver_test_diagnostic(tally, directory, "abs_vs_sec", mix_args, BUSTER_ARRAY_LENGTH(mix_args), arena);
                    foreign_test_expect(tally, foreign_driver_test_contains(d4, "multiple definitions: k0"),
                                        "SHN_ABS 0 and section offset 0 are refused as multiple definitions (#6682)", d4.pointer);
                }
            }
        }
        {
            // -dT/--default-script (#5033): INSERT AFTER .note.gnu.build-id places the .note.package section
            // in the output (its bytes present), while INSERT BEFORE refuses by name as unsupported.
            ForeignTestPath default_script;
            ForeignTestPath before_script;
            snprintf(default_script, sizeof(default_script), "%s/fdriver_default.ld", directory);
            snprintf(before_script, sizeof(before_script), "%s/fdriver_default_before.ld", directory);
            static const char insert_after[] = "SECTIONS { .note.package : { *(.note.package) } } INSERT AFTER .note.gnu.build-id;\n";
            static const char insert_before[] = "SECTIONS { .note.package : { *(.note.package) } } INSERT BEFORE .note.gnu.build-id;\n";
            const bool written = foreign_test_write(default_script, insert_after, sizeof(insert_after) - 1) &&
                                 foreign_test_write(before_script, insert_before, sizeof(insert_before) - 1);
            foreign_test_expect(tally, written, "write -dT script fixtures", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-static",
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    files->objects[FOREIGN_DRIVER_TEST_NOTEPKG],
                    (char*)"-dT",
                    default_script,
                };
                const String8 output = foreign_driver_test_invoke(tally, directory, "default_script", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                bool placed = false;
                for (uint64_t at = 0; !placed && at + 7 <= output.length; at += 1)
                {
                    placed = memcmp(output.pointer + at, "pkg1234", 7) == 0;
                }
                foreign_test_expect(tally, placed, "the -dT inserted note's bytes are in the output", output.pointer);
                char* before_arguments[] = {
                    (char*)"-static",
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    files->objects[FOREIGN_DRIVER_TEST_NOTEPKG],
                    (char*)"-dT",
                    before_script,
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "default_script_before", before_arguments,
                                                                          BUSTER_ARRAY_LENGTH(before_arguments), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "unsupported -dT script item"), "-dT INSERT BEFORE refuses by name",
                                    diagnostic.pointer);
            }
        }
        {
            // An unindexed thin archive (#4985): no symbol index member, one member naming its file beside the
            // archive; mold synthesizes the index from the member, so driver_pick is found and pulled.
            ForeignTestPath member;
            ForeignTestPath archive_path;
            snprintf(member, sizeof(member), "%s/fdunidx.o", directory);
            snprintf(archive_path, sizeof(archive_path), "%s/libfdunidx.a", directory);
            const String8 bytes = foreign_test_read(arena, files->objects[FOREIGN_DRIVER_TEST_FIRST]);
            char* archive_bytes = bytes.length != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, char, 68) : 0;
            bool written = archive_bytes != 0 && foreign_test_write(member, bytes.pointer, bytes.length);
            if (written)
            {
                memset(archive_bytes, ' ', 68);
                memcpy(archive_bytes, "!<thin>\n", 8);
                char* header = archive_bytes + 8;
                memcpy(header, "fdunidx.o/", 10);
                header[16] = '0';
                header[28] = '0';
                header[34] = '0';
                memcpy(header + 40, "100644", 6);
                char size[16];
                const int used = snprintf(size, sizeof(size), "%llu", (unsigned long long)bytes.length);
                memcpy(header + 48, size, (uint64_t)used);
                header[58] = '`';
                header[59] = '\n';
                written = foreign_test_write(archive_path, archive_bytes, 68);
            }
            foreign_test_expect(tally, written, "write unindexed thin archive fixture", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    archive_path,
                };
                foreign_driver_test_invoke(tally, directory, "unindexed_thin", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            }
        }
        {
            // gnu2 TLS descriptors (#4944, #5579): a -mtls-dialect=gnu2 object links and runs in a PIE through its
            // descriptor pair, links -shared, and in a static link relaxes to local-exec (its own _start sets up
            // the thread pointer and the TLS value at TPOFF -4).
            static const char tlsdesc_source_text[] =
                "__thread int fdriver_tlsdesc_var = 7;\n"
                "int fdriver_tlsdesc_get(void) { return fdriver_tlsdesc_var; }\n";
            static const char tlsdesc_main_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "call fdriver_tlsdesc_get@PLT\n"
                "cmp $7, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            static const char tlsdesc_static_main_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "sub $128, %rsp\n"
                "lea 64(%rsp), %rax\n"
                "mov %rax, 64(%rsp)\n"
                "mov $0x1002, %edi\n"
                "mov %rax, %rsi\n"
                "mov $158, %eax\n"
                "syscall\n"
                "test %eax, %eax\n"
                "jne .Lbad\n"
                "movl $7, 60(%rsp)\n"
                "call fdriver_tlsdesc_get@PLT\n"
                "cmp $7, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            ForeignTestPath tlsdesc_source;
            ForeignTestPath tlsdesc_object;
            ForeignTestPath tlsdesc_main_source;
            ForeignTestPath tlsdesc_main_object;
            ForeignTestPath tlsdesc_static_source;
            ForeignTestPath tlsdesc_static_object;
            ForeignTestPath tlsdesc_output;
            ForeignTestPath tlsdesc_errors;
            snprintf(tlsdesc_source, sizeof(tlsdesc_source), "%s/fdriver_tlsdesc.c", directory);
            snprintf(tlsdesc_object, sizeof(tlsdesc_object), "%s/fdriver_tlsdesc.o", directory);
            snprintf(tlsdesc_main_source, sizeof(tlsdesc_main_source), "%s/fdriver_tlsdesc_main.S", directory);
            snprintf(tlsdesc_main_object, sizeof(tlsdesc_main_object), "%s/fdriver_tlsdesc_main.o", directory);
            snprintf(tlsdesc_static_source, sizeof(tlsdesc_static_source), "%s/fdriver_tlsdesc_static_main.S", directory);
            snprintf(tlsdesc_static_object, sizeof(tlsdesc_static_object), "%s/fdriver_tlsdesc_static_main.o", directory);
            snprintf(tlsdesc_output, sizeof(tlsdesc_output), "%s/fdriver_tlsdesc_compile.out", directory);
            snprintf(tlsdesc_errors, sizeof(tlsdesc_errors), "%s/fdriver_tlsdesc_compile.err", directory);
            char* tlsdesc_assemble[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIC", "-mtls-dialect=gnu2", tlsdesc_source, "-o", tlsdesc_object, 0 };
            char* tlsdesc_assemble_main[] = { (char*)BUSTER_TEST_CC, "-c", tlsdesc_main_source, "-o", tlsdesc_main_object, 0 };
            char* tlsdesc_assemble_static[] = { (char*)BUSTER_TEST_CC, "-c", tlsdesc_static_source, "-o", tlsdesc_static_object, 0 };
            const bool tlsdesc_made = foreign_test_write(tlsdesc_source, tlsdesc_source_text, strlen(tlsdesc_source_text)) &&
                                      foreign_test_write(tlsdesc_main_source, tlsdesc_main_text, strlen(tlsdesc_main_text)) &&
                                      foreign_test_write(tlsdesc_static_source, tlsdesc_static_main_text, strlen(tlsdesc_static_main_text)) &&
                                      test_run(tlsdesc_assemble, tlsdesc_output, tlsdesc_errors) == 0 &&
                                      test_run(tlsdesc_assemble_main, tlsdesc_output, tlsdesc_errors) == 0 &&
                                      test_run(tlsdesc_assemble_static, tlsdesc_output, tlsdesc_errors) == 0;
            foreign_test_expect(tally, tlsdesc_made, "assemble gnu2 TLS fixtures", 0);
            if (tlsdesc_made)
            {
                char* pie_arguments[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    tlsdesc_main_object,
                    tlsdesc_object,
                };
                foreign_driver_test_invoke(tally, directory, "tlsdesc_pie", "-o", pie_arguments, BUSTER_ARRAY_LENGTH(pie_arguments), true, 42, arena);
                char* static_arguments[] = {
                    (char*)"-static",
                    tlsdesc_static_object,
                    tlsdesc_object,
                };
                foreign_driver_test_invoke(tally, directory, "tlsdesc_static", "-o", static_arguments, BUSTER_ARRAY_LENGTH(static_arguments), true, 42, arena);
                ForeignTestPath tlsdesc_library;
                snprintf(tlsdesc_library, sizeof(tlsdesc_library), "%s/libfdriver_tlsdesc.so", directory);
                char* shared_arguments[] = { (char*)"/proc/self/exe", "link-foreign", "-shared", "-o", tlsdesc_library, tlsdesc_object, 0 };
                const bool shared_linked = test_run(shared_arguments, tlsdesc_output, tlsdesc_errors) == 0;
                foreign_test_expect(tally, shared_linked, "driver links a gnu2 shared library", 0);
            }
        }
        {
            // Needed libraries' unsatisfiable references (#4947): an executable link refuses by default, as GNU ld
            // does, with --allow-shlib-undefined lifting the refusal and -shared output unchecked either way. A
            // library whose wrap calls a symbol nothing defines, and a main that references wrap only by address
            // (so the allowed link runs), in the issue's shapes.
            static const char shlib_library_text[] =
                ".text\n"
                ".globl fdriver_shlib_wrap\n"
                ".type fdriver_shlib_wrap,@function\n"
                "fdriver_shlib_wrap:\n"
                "call fdriver_shlib_nosuch@PLT\n"
                "ret\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            static const char shlib_main_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".data\n"
                "fdriver_shlib_pointer: .quad fdriver_shlib_wrap\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            ForeignTestPath shlib_library_source;
            ForeignTestPath shlib_library_object;
            ForeignTestPath shlib_library;
            ForeignTestPath shlib_main_source;
            ForeignTestPath shlib_main_object;
            ForeignTestPath shlib_output;
            ForeignTestPath shlib_errors;
            snprintf(shlib_library_source, sizeof(shlib_library_source), "%s/fdriver_shlib_lib.S", directory);
            snprintf(shlib_library_object, sizeof(shlib_library_object), "%s/fdriver_shlib_lib.o", directory);
            snprintf(shlib_library, sizeof(shlib_library), "%s/libfdriver_shlib.so", directory);
            snprintf(shlib_main_source, sizeof(shlib_main_source), "%s/fdriver_shlib_main.S", directory);
            snprintf(shlib_main_object, sizeof(shlib_main_object), "%s/fdriver_shlib_main.o", directory);
            snprintf(shlib_output, sizeof(shlib_output), "%s/fdriver_shlib_compile.out", directory);
            snprintf(shlib_errors, sizeof(shlib_errors), "%s/fdriver_shlib_compile.err", directory);
            char* shlib_assemble_library[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIC", shlib_library_source, "-o", shlib_library_object, 0 };
            char* shlib_link_library[] = { (char*)BUSTER_TEST_CC, "-shared", "-nostdlib", "-Wl,-soname,libfdriver_shlib.so",
                                           shlib_library_object, "-o", shlib_library, 0 };
            char* shlib_assemble_main[] = { (char*)BUSTER_TEST_CC, "-c", shlib_main_source, "-o", shlib_main_object, 0 };
            const bool shlib_made = foreign_test_write(shlib_library_source, shlib_library_text, strlen(shlib_library_text)) &&
                                    foreign_test_write(shlib_main_source, shlib_main_text, strlen(shlib_main_text)) &&
                                    test_run(shlib_assemble_library, shlib_output, shlib_errors) == 0 &&
                                    test_run(shlib_link_library, shlib_output, shlib_errors) == 0 &&
                                    test_run(shlib_assemble_main, shlib_output, shlib_errors) == 0;
            foreign_test_expect(tally, shlib_made, "assemble shlib-undefined fixtures", 0);
            if (shlib_made)
            {
                char* refused[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-rpath",
                    (char*)"$ORIGIN",
                    shlib_main_object,
                    (char*)"-L",
                    (char*)directory,
                    (char*)"-l",
                    (char*)"fdriver_shlib",
                };
                foreign_driver_test_invoke(tally, directory, "shlib_undefined_refused", "-o", refused, BUSTER_ARRAY_LENGTH(refused), false, 0, arena);
                char* allowed[] = {
                    (char*)"-pie",
                    (char*)"--allow-shlib-undefined",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-rpath",
                    (char*)"$ORIGIN",
                    shlib_main_object,
                    (char*)"-L",
                    (char*)directory,
                    (char*)"-l",
                    (char*)"fdriver_shlib",
                };
                foreign_driver_test_invoke(tally, directory, "shlib_undefined_allowed", "-o", allowed, BUSTER_ARRAY_LENGTH(allowed), true, 42, arena);
            }
        }
        {
            // A needed library's version need (#4947): libA needs foo@V1, the libB on the line defines only
            // foo@@V2, so the executable link refuses by default and links with --allow-shlib-undefined.
            static const char ver_library_b1_text[] =
                "int fdriver_ver_foo_v1(void) { return 1; }\n"
                "__asm__(\".symver fdriver_ver_foo_v1,fdriver_ver_foo@@V1\");\n";
            static const char ver_library_b2_text[] =
                "int fdriver_ver_foo_v2(void) { return 1; }\n"
                "__asm__(\".symver fdriver_ver_foo_v2,fdriver_ver_foo@@V2\");\n";
            static const char ver_script_v1[] =
                "V1 {\n"
                "  global:\n"
                "    fdriver_ver_foo;\n"
                "  local:\n"
                "    *;\n"
                "};\n";
            static const char ver_script_v2[] =
                "V2 {\n"
                "  global:\n"
                "    fdriver_ver_foo;\n"
                "  local:\n"
                "    *;\n"
                "};\n";
            static const char ver_library_a_text[] =
                "extern int fdriver_ver_foo(void);\n"
                "__asm__(\".symver fdriver_ver_foo,fdriver_ver_foo@V1\");\n"
                "int fdriver_ver_wrap(void) { return fdriver_ver_foo(); }\n";
            static const char ver_main_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".data\n"
                "fdriver_ver_pointer: .quad fdriver_ver_wrap\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            ForeignTestPath ver_b1_source;
            ForeignTestPath ver_b1_map;
            ForeignTestPath ver_b1_library;
            ForeignTestPath ver_b2_source;
            ForeignTestPath ver_b2_map;
            ForeignTestPath ver_b2_library;
            ForeignTestPath ver_a_source;
            ForeignTestPath ver_a_object;
            ForeignTestPath ver_a_library;
            ForeignTestPath ver_main_source;
            ForeignTestPath ver_main_object;
            ForeignTestPath ver_output;
            ForeignTestPath ver_errors;
            ForeignTestPath ver_dir1;
            ForeignTestPath ver_dir2;
            snprintf(ver_b1_source, sizeof(ver_b1_source), "%s/fdriver_ver_b1.c", directory);
            snprintf(ver_b1_map, sizeof(ver_b1_map), "%s/fdriver_ver_v1.map", directory);
            snprintf(ver_dir1, sizeof(ver_dir1), "%s/fdriver_ver_v1", directory);
            snprintf(ver_b1_library, sizeof(ver_b1_library), "%s/libfdriver_verB.so", ver_dir1);
            snprintf(ver_b2_source, sizeof(ver_b2_source), "%s/fdriver_ver_b2.c", directory);
            snprintf(ver_b2_map, sizeof(ver_b2_map), "%s/fdriver_ver_v2.map", directory);
            snprintf(ver_dir2, sizeof(ver_dir2), "%s/fdriver_ver_v2", directory);
            snprintf(ver_b2_library, sizeof(ver_b2_library), "%s/libfdriver_verB.so", ver_dir2);
            snprintf(ver_a_source, sizeof(ver_a_source), "%s/fdriver_ver_a.c", directory);
            snprintf(ver_a_object, sizeof(ver_a_object), "%s/fdriver_ver_a.o", directory);
            snprintf(ver_a_library, sizeof(ver_a_library), "%s/libfdriver_verA.so", directory);
            snprintf(ver_main_source, sizeof(ver_main_source), "%s/fdriver_ver_main.S", directory);
            snprintf(ver_main_object, sizeof(ver_main_object), "%s/fdriver_ver_main.o", directory);
            snprintf(ver_output, sizeof(ver_output), "%s/fdriver_ver_compile.out", directory);
            snprintf(ver_errors, sizeof(ver_errors), "%s/fdriver_ver_compile.err", directory);
            char ver_script_b1[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            char ver_script_b2[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            snprintf(ver_script_b1, sizeof(ver_script_b1), "-Wl,--version-script=%s", ver_b1_map);
            snprintf(ver_script_b2, sizeof(ver_script_b2), "-Wl,--version-script=%s", ver_b2_map);
            char* ver_link_b1[] = { (char*)BUSTER_TEST_CC, "-shared", "-fPIC", ver_b1_source, ver_script_b1, "-Wl,-soname,libfdriver_verB.so", "-o", ver_b1_library, 0 };
            char* ver_link_b2[] = { (char*)BUSTER_TEST_CC, "-shared", "-fPIC", ver_b2_source, ver_script_b2, "-Wl,-soname,libfdriver_verB.so", "-o", ver_b2_library, 0 };
            char* ver_assemble_a[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIC", ver_a_source, "-o", ver_a_object, 0 };
            char* ver_link_a[] = { (char*)BUSTER_TEST_CC, "-shared", ver_a_object, "-L", ver_dir1, "-l", "fdriver_verB", "-Wl,-soname,libfdriver_verA.so", "-o", ver_a_library, 0 };
            char* ver_assemble_main[] = { (char*)BUSTER_TEST_CC, "-c", ver_main_source, "-o", ver_main_object, 0 };
            const bool ver_made = (mkdir(ver_dir1, 0755) == 0 || errno == EEXIST) && (mkdir(ver_dir2, 0755) == 0 || errno == EEXIST) &&
                                  foreign_test_write(ver_b1_source, ver_library_b1_text, strlen(ver_library_b1_text)) &&
                                  foreign_test_write(ver_b1_map, ver_script_v1, strlen(ver_script_v1)) &&
                                  foreign_test_write(ver_b2_source, ver_library_b2_text, strlen(ver_library_b2_text)) &&
                                  foreign_test_write(ver_b2_map, ver_script_v2, strlen(ver_script_v2)) &&
                                  foreign_test_write(ver_a_source, ver_library_a_text, strlen(ver_library_a_text)) &&
                                  foreign_test_write(ver_main_source, ver_main_text, strlen(ver_main_text)) &&
                                  test_run(ver_link_b1, ver_output, ver_errors) == 0 &&
                                  test_run(ver_link_b2, ver_output, ver_errors) == 0 &&
                                  test_run(ver_assemble_a, ver_output, ver_errors) == 0 &&
                                  test_run(ver_link_a, ver_output, ver_errors) == 0 &&
                                  test_run(ver_assemble_main, ver_output, ver_errors) == 0;
            foreign_test_expect(tally, ver_made, "assemble versioned-need fixtures", 0);
            if (ver_made)
            {
                char* refused[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-rpath",
                    (char*)"$ORIGIN",
                    ver_main_object,
                    (char*)"-L",
                    (char*)directory,
                    (char*)"-L",
                    ver_dir2,
                    (char*)"-l",
                    (char*)"fdriver_verA",
                    (char*)"-l",
                    (char*)"fdriver_verB",
                };
                foreign_driver_test_invoke(tally, directory, "shlib_version_refused", "-o", refused, BUSTER_ARRAY_LENGTH(refused), false, 0, arena);
                char* allowed[] = {
                    (char*)"-pie",
                    (char*)"--allow-shlib-undefined",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-rpath",
                    (char*)"$ORIGIN:$ORIGIN/fdriver_ver_v1:$ORIGIN/fdriver_ver_v2",
                    ver_main_object,
                    (char*)"-L",
                    (char*)directory,
                    (char*)"-L",
                    ver_dir2,
                    (char*)"-l",
                    (char*)"fdriver_verA",
                    (char*)"-l",
                    (char*)"fdriver_verB",
                };
                foreign_driver_test_invoke(tally, directory, "shlib_version_allowed", "-o", allowed, BUSTER_ARRAY_LENGTH(allowed), true, 42, arena);
            }
        }
        {
            // The medium and large PIC models' relocations (#4948, #5581): GOTPC32 and GOTPC64 against
            // _GLOBAL_OFFSET_TABLE_ (the GOT's base, slot offset 0), GOT64 slot offsets from the base, GOTOFF64
            // offsets from the base and a PLTOFF64 through the base, in the shapes gcc's medium and large output
            // assembles to.
            static const char medium_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "lea _GLOBAL_OFFSET_TABLE_(%rip), %rbx\n"
                "mov fdriver_medium_slot(%rip), %rcx\n"
                "cmp $4096, %rcx\n"
                "jae .Lbad\n"
                "mov (%rbx,%rcx), %rax\n"
                "mov (%rax), %eax\n"
                "cmp $123, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".data\n"
                "fdriver_medium_slot: .quad fdriver_medium_data@GOT\n"
                "fdriver_medium_data: .long 123\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            static const char large_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "lea .Lbase(%rip), %rax\n"
                "movabs $_GLOBAL_OFFSET_TABLE_-.Lbase, %rdx\n"
                "add %rax, %rdx\n"
                ".Lbase:\n"
                "movabs $fdriver_large_data@GOTOFF, %rcx\n"
                "mov (%rdx,%rcx), %eax\n"
                "cmp $123, %eax\n"
                "jne .Lbad\n"
                "movabs $fdriver_large_fn@PLTOFF, %rcx\n"
                "add %rdx, %rcx\n"
                "call *%rcx\n"
                "cmp $42, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".globl fdriver_large_fn\n"
                ".type fdriver_large_fn,@function\n"
                "fdriver_large_fn:\n"
                "mov $42, %eax\n"
                "ret\n"
                ".data\n"
                "fdriver_large_data: .long 123\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            static const struct
            {
                const char* name;
                const char* text;
            } models[] = {
                { "medium_model", medium_text },
                { "large_model", large_text },
            };
            for (uint32_t m = 0; m < BUSTER_ARRAY_LENGTH(models); m += 1)
            {
                ForeignTestPath source;
                ForeignTestPath object;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(source, sizeof(source), "%s/fdriver_%s.S", directory, models[m].name);
                snprintf(object, sizeof(object), "%s/fdriver_%s.o", directory, models[m].name);
                snprintf(output, sizeof(output), "%s/fdriver_%s_compile.out", directory, models[m].name);
                snprintf(errors, sizeof(errors), "%s/fdriver_%s_compile.err", directory, models[m].name);
                char* assemble[] = { (char*)BUSTER_TEST_CC, "-c", source, "-o", object, 0 };
                const bool made = foreign_test_write(source, models[m].text, strlen(models[m].text)) &&
                                  test_run(assemble, output, errors) == 0;
                foreign_test_expect(tally, made, "assemble code-model fixture", models[m].name);
                if (made)
                {
                    char* arguments[] = {
                        (char*)"-pie",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        object,
                    };
                    foreign_driver_test_invoke(tally, directory, models[m].name, "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                }
            }
        }
        {
            // A regular archive with no symbol index at all (#4946), the `ar rcS` spelling: the member's bytes are
            // inline and mold's synthesized index finds driver_pick in it under lazy extraction, as <thin> above.
            ForeignTestPath archive_path;
            snprintf(archive_path, sizeof(archive_path), "%s/libfdnoidx.a", directory);
            const String8 bytes = foreign_test_read(arena, files->objects[FOREIGN_DRIVER_TEST_FIRST]);
            const bool padded = bytes.length % 2 != 0;
            char* archive_bytes = bytes.length != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, char, 68 + bytes.length + (padded ? 1 : 0)) : 0;
            bool written = archive_bytes != 0;
            if (written)
            {
                memset(archive_bytes, ' ', 68 + bytes.length + (padded ? 1 : 0));
                memcpy(archive_bytes, "!<arch>\n", 8);
                char* header = archive_bytes + 8;
                memcpy(header, "fdnoidx.o/", 10);
                header[16] = '0';
                header[28] = '0';
                header[34] = '0';
                memcpy(header + 40, "100644", 6);
                char size[16];
                const int used = snprintf(size, sizeof(size), "%llu", (unsigned long long)bytes.length);
                memcpy(header + 48, size, (uint64_t)used);
                header[58] = '`';
                header[59] = '\n';
                memcpy(archive_bytes + 68, bytes.pointer, bytes.length);
                if (padded)
                {
                    archive_bytes[68 + bytes.length] = '\n';
                }
                written = foreign_test_write(archive_path, archive_bytes, 68 + bytes.length + (padded ? 1 : 0));
            }
            foreign_test_expect(tally, written, "write regular no-index archive fixture", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    archive_path,
                };
                foreign_driver_test_invoke(tally, directory, "unindexed_regular", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            }
        }
        {
            // A regular object's versioned reference (#4949): foo@V1 undefined in ref.o binds libB's foo@@V1 in a
            // PIE, and in a shared library output carries the version need (libB on its rpath at run time).
            static const char verref_library_text[] =
                "int fdriver_verref_foo_v1(void) { return 1; }\n"
                "int fdriver_verref_foo_v2(void) { return 2; }\n"
                "__asm__(\".symver fdriver_verref_foo_v1,fdriver_verref_foo@@V1\");\n"
                "__asm__(\".symver fdriver_verref_foo_v2,fdriver_verref_foo@V2\");\n";
            static const char verref_script_text[] =
                "V1 {\n"
                "  global:\n"
                "    fdriver_verref_foo;\n"
                "};\n"
                "V2 {\n"
                "  global:\n"
                "    fdriver_verref_foo;\n"
                "};\n";
            static const char verref_reference_text[] =
                "extern int fdriver_verref_foo(void);\n"
                "__asm__(\".symver fdriver_verref_foo,fdriver_verref_foo@V1\");\n"
                "int fdriver_verref_call(void) { return fdriver_verref_foo(); }\n";
            static const char verref_main_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "call fdriver_verref_call@PLT\n"
                "cmp $1, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            ForeignTestPath verref_library_source;
            ForeignTestPath verref_script;
            ForeignTestPath verref_library;
            ForeignTestPath verref_reference_source;
            ForeignTestPath verref_object;
            ForeignTestPath verref_pic_object;
            ForeignTestPath verref_shared_library;
            ForeignTestPath verref_main_source;
            ForeignTestPath verref_main_object;
            ForeignTestPath verref_output;
            ForeignTestPath verref_errors;
            snprintf(verref_library_source, sizeof(verref_library_source), "%s/fdriver_verref_lib.c", directory);
            snprintf(verref_script, sizeof(verref_script), "%s/fdriver_verref_v.map", directory);
            snprintf(verref_library, sizeof(verref_library), "%s/libfdriver_verref.so", directory);
            snprintf(verref_reference_source, sizeof(verref_reference_source), "%s/fdriver_verref_ref.c", directory);
            snprintf(verref_object, sizeof(verref_object), "%s/fdriver_verref_ref.o", directory);
            snprintf(verref_pic_object, sizeof(verref_pic_object), "%s/fdriver_verref_ref_pic.o", directory);
            snprintf(verref_shared_library, sizeof(verref_shared_library), "%s/libfdriver_verrefA.so", directory);
            snprintf(verref_main_source, sizeof(verref_main_source), "%s/fdriver_verref_main.S", directory);
            snprintf(verref_main_object, sizeof(verref_main_object), "%s/fdriver_verref_main.o", directory);
            snprintf(verref_output, sizeof(verref_output), "%s/fdriver_verref_compile.out", directory);
            snprintf(verref_errors, sizeof(verref_errors), "%s/fdriver_verref_compile.err", directory);
            char verref_script_arg[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            snprintf(verref_script_arg, sizeof(verref_script_arg), "-Wl,--version-script=%s", verref_script);
            char* verref_link_library[] = { (char*)BUSTER_TEST_CC, "-shared", "-fPIC", verref_library_source, verref_script_arg,
                                            "-Wl,-soname,libfdriver_verref.so", "-o", verref_library, 0 };
            char* verref_assemble[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIE", verref_reference_source, "-o", verref_object, 0 };
            char* verref_assemble_pic[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIC", verref_reference_source, "-o", verref_pic_object, 0 };
            char* verref_assemble_main[] = { (char*)BUSTER_TEST_CC, "-c", verref_main_source, "-o", verref_main_object, 0 };
            const bool verref_made = foreign_test_write(verref_library_source, verref_library_text, strlen(verref_library_text)) &&
                                     foreign_test_write(verref_script, verref_script_text, strlen(verref_script_text)) &&
                                     foreign_test_write(verref_reference_source, verref_reference_text, strlen(verref_reference_text)) &&
                                     foreign_test_write(verref_main_source, verref_main_text, strlen(verref_main_text)) &&
                                     test_run(verref_link_library, verref_output, verref_errors) == 0 &&
                                     test_run(verref_assemble, verref_output, verref_errors) == 0 &&
                                     test_run(verref_assemble_pic, verref_output, verref_errors) == 0 &&
                                     test_run(verref_assemble_main, verref_output, verref_errors) == 0;
            foreign_test_expect(tally, verref_made, "assemble versioned-reference fixtures", 0);
            if (verref_made)
            {
                char* pie_arguments[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-rpath",
                    (char*)"$ORIGIN",
                    verref_main_object,
                    verref_object,
                    (char*)"-L",
                    (char*)directory,
                    (char*)"-l",
                    (char*)"fdriver_verref",
                };
                foreign_driver_test_invoke(tally, directory, "verref_pie", "-o", pie_arguments, BUSTER_ARRAY_LENGTH(pie_arguments), true, 42, arena);
                char* shared_arguments[] = { (char*)"/proc/self/exe", "link-foreign", "-shared", "-soname", "libfdriver_verrefA.so", "-o", verref_shared_library,
                                             verref_pic_object, "-L", (char*)directory, "-l", "fdriver_verref", 0 };
                const bool shared_linked = test_run(shared_arguments, verref_output, verref_errors) == 0;
                foreign_test_expect(tally, shared_linked, "driver links a shared library needing foo@V1", 0);
                if (shared_linked)
                {
                    char* program_arguments[] = {
                        (char*)"-pie",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        (char*)"-rpath",
                        (char*)"$ORIGIN",
                        verref_main_object,
                        (char*)"-L",
                        (char*)directory,
                        (char*)"-l",
                        (char*)"fdriver_verrefA",
                    };
                    foreign_driver_test_invoke(tally, directory, "verref_shared_program", "-o", program_arguments, BUSTER_ARRAY_LENGTH(program_arguments), true, 42, arena);
                }
            }
        }
        {
            // The same reference against a non-default version (#4949): foo@V1 undefined in ref.o binds
            // libB's foo@V1 where foo@@V2 is the default, in a PIE (returning V1's 1, not the default's 2)
            // and in a shared library output carrying the V1 need.
            static const char verref2_library_text[] =
                "int fdriver_verref2_foo_v1(void) { return 1; }\n"
                "int fdriver_verref2_foo_v2(void) { return 2; }\n"
                "__asm__(\".symver fdriver_verref2_foo_v1,fdriver_verref2_foo@V1\");\n"
                "__asm__(\".symver fdriver_verref2_foo_v2,fdriver_verref2_foo@@V2\");\n";
            static const char verref2_script_text[] =
                "V1 {\n"
                "  global:\n"
                "    fdriver_verref2_foo;\n"
                "};\n"
                "V2 {\n"
                "  global:\n"
                "    fdriver_verref2_foo;\n"
                "} V1;\n";
            static const char verref2_reference_text[] =
                "extern int fdriver_verref2_foo(void);\n"
                "__asm__(\".symver fdriver_verref2_foo,fdriver_verref2_foo@V1\");\n"
                "int fdriver_verref2_call(void) { return fdriver_verref2_foo(); }\n";
            static const char verref2_main_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "call fdriver_verref2_call@PLT\n"
                "cmp $1, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            ForeignTestPath verref2_library_source;
            ForeignTestPath verref2_script;
            ForeignTestPath verref2_library;
            ForeignTestPath verref2_reference_source;
            ForeignTestPath verref2_object;
            ForeignTestPath verref2_pic_object;
            ForeignTestPath verref2_shared_library;
            ForeignTestPath verref2_main_source;
            ForeignTestPath verref2_main_object;
            ForeignTestPath verref2_output;
            ForeignTestPath verref2_errors;
            snprintf(verref2_library_source, sizeof(verref2_library_source), "%s/fdriver_verref2_lib.c", directory);
            snprintf(verref2_script, sizeof(verref2_script), "%s/fdriver_verref2_v.map", directory);
            snprintf(verref2_library, sizeof(verref2_library), "%s/libfdriver_verref2.so", directory);
            snprintf(verref2_reference_source, sizeof(verref2_reference_source), "%s/fdriver_verref2_ref.c", directory);
            snprintf(verref2_object, sizeof(verref2_object), "%s/fdriver_verref2_ref.o", directory);
            snprintf(verref2_pic_object, sizeof(verref2_pic_object), "%s/fdriver_verref2_ref_pic.o", directory);
            snprintf(verref2_shared_library, sizeof(verref2_shared_library), "%s/libfdriver_verref2A.so", directory);
            snprintf(verref2_main_source, sizeof(verref2_main_source), "%s/fdriver_verref2_main.S", directory);
            snprintf(verref2_main_object, sizeof(verref2_main_object), "%s/fdriver_verref2_main.o", directory);
            snprintf(verref2_output, sizeof(verref2_output), "%s/fdriver_verref2_compile.out", directory);
            snprintf(verref2_errors, sizeof(verref2_errors), "%s/fdriver_verref2_compile.err", directory);
            char verref2_script_arg[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            snprintf(verref2_script_arg, sizeof(verref2_script_arg), "-Wl,--version-script=%s", verref2_script);
            char* verref2_link_library[] = { (char*)BUSTER_TEST_CC, "-shared", "-fPIC", verref2_library_source, verref2_script_arg,
                                            "-Wl,-soname,libfdriver_verref2.so", "-o", verref2_library, 0 };
            char* verref2_assemble[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIE", verref2_reference_source, "-o", verref2_object, 0 };
            char* verref2_assemble_pic[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIC", verref2_reference_source, "-o", verref2_pic_object, 0 };
            char* verref2_assemble_main[] = { (char*)BUSTER_TEST_CC, "-c", verref2_main_source, "-o", verref2_main_object, 0 };
            const bool verref2_made = foreign_test_write(verref2_library_source, verref2_library_text, strlen(verref2_library_text)) &&
                                     foreign_test_write(verref2_script, verref2_script_text, strlen(verref2_script_text)) &&
                                     foreign_test_write(verref2_reference_source, verref2_reference_text, strlen(verref2_reference_text)) &&
                                     foreign_test_write(verref2_main_source, verref2_main_text, strlen(verref2_main_text)) &&
                                     test_run(verref2_link_library, verref2_output, verref2_errors) == 0 &&
                                     test_run(verref2_assemble, verref2_output, verref2_errors) == 0 &&
                                     test_run(verref2_assemble_pic, verref2_output, verref2_errors) == 0 &&
                                     test_run(verref2_assemble_main, verref2_output, verref2_errors) == 0;
            foreign_test_expect(tally, verref2_made, "assemble non-default-version fixtures", 0);
            if (verref2_made)
            {
                char* pie_arguments[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-rpath",
                    (char*)"$ORIGIN",
                    verref2_main_object,
                    verref2_object,
                    (char*)"-L",
                    (char*)directory,
                    (char*)"-l",
                    (char*)"fdriver_verref2",
                };
                foreign_driver_test_invoke(tally, directory, "verref2_pie", "-o", pie_arguments, BUSTER_ARRAY_LENGTH(pie_arguments), true, 42, arena);
                char* shared_arguments[] = { (char*)"/proc/self/exe", "link-foreign", "-shared", "-soname", "libfdriver_verref2A.so", "-o", verref2_shared_library,
                                             verref2_pic_object, "-L", (char*)directory, "-l", "fdriver_verref2", 0 };
                const bool shared_linked = test_run(shared_arguments, verref2_output, verref2_errors) == 0;
                foreign_test_expect(tally, shared_linked, "driver links a shared library needing foo@V1 (non-default)", 0);
                if (shared_linked)
                {
                    char* program_arguments[] = {
                        (char*)"-pie",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        (char*)"-rpath",
                        (char*)"$ORIGIN",
                        verref2_main_object,
                        (char*)"-L",
                        (char*)directory,
                        (char*)"-l",
                        (char*)"fdriver_verref2A",
                    };
                    foreign_driver_test_invoke(tally, directory, "verref2_shared_program", "-o", program_arguments, BUSTER_ARRAY_LENGTH(program_arguments), true, 42, arena);
                }
            }
        }
        {
            // A canonical PLT entry (#4950, #5553): a -no-pie executable that takes an imported function's address by
            // a PC32 fixup links it at a PLT entry the executable exports, so the library's own reference to the
            // function (through its GOT) binds to the same address, and direct and pointer calls both work.
            static const char canonical_library_text[] =
                ".text\n"
                ".globl fdriver_canonical_fn\n"
                ".type fdriver_canonical_fn,@function\n"
                "fdriver_canonical_fn:\n"
                "mov $1, %eax\n"
                "ret\n"
                ".globl fdriver_canonical_addr\n"
                ".type fdriver_canonical_addr,@function\n"
                "fdriver_canonical_addr:\n"
                "mov fdriver_canonical_fn@GOTPCREL(%rip), %rax\n"
                "ret\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            static const char canonical_main_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "lea fdriver_canonical_fn(%rip), %rbx\n"
                "call fdriver_canonical_addr@PLT\n"
                "cmp %rbx, %rax\n"
                "jne .Lbad\n"
                "call fdriver_canonical_fn@PLT\n"
                "cmp $1, %eax\n"
                "jne .Lbad\n"
                "call *%rbx\n"
                "cmp $1, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            ForeignTestPath canonical_library_source;
            ForeignTestPath canonical_library_object;
            ForeignTestPath canonical_library;
            ForeignTestPath canonical_main_source;
            ForeignTestPath canonical_main_object;
            ForeignTestPath canonical_output;
            ForeignTestPath canonical_errors;
            snprintf(canonical_library_source, sizeof(canonical_library_source), "%s/fdriver_canonical_lib.S", directory);
            snprintf(canonical_library_object, sizeof(canonical_library_object), "%s/fdriver_canonical_lib.o", directory);
            snprintf(canonical_library, sizeof(canonical_library), "%s/libfdriver_canonical.so", directory);
            snprintf(canonical_main_source, sizeof(canonical_main_source), "%s/fdriver_canonical_main.S", directory);
            snprintf(canonical_main_object, sizeof(canonical_main_object), "%s/fdriver_canonical_main.o", directory);
            snprintf(canonical_output, sizeof(canonical_output), "%s/fdriver_canonical_compile.out", directory);
            snprintf(canonical_errors, sizeof(canonical_errors), "%s/fdriver_canonical_compile.err", directory);
            char* canonical_assemble_library[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIC", canonical_library_source, "-o", canonical_library_object, 0 };
            char* canonical_link_library[] = { (char*)BUSTER_TEST_CC, "-shared", "-nostdlib", "-Wl,-soname,libfdriver_canonical.so",
                                               canonical_library_object, "-o", canonical_library, 0 };
            char* canonical_assemble_main[] = { (char*)BUSTER_TEST_CC, "-c", canonical_main_source, "-o", canonical_main_object, 0 };
            const bool canonical_made = foreign_test_write(canonical_library_source, canonical_library_text, strlen(canonical_library_text)) &&
                                        foreign_test_write(canonical_main_source, canonical_main_text, strlen(canonical_main_text)) &&
                                        test_run(canonical_assemble_library, canonical_output, canonical_errors) == 0 &&
                                        test_run(canonical_link_library, canonical_output, canonical_errors) == 0 &&
                                        test_run(canonical_assemble_main, canonical_output, canonical_errors) == 0;
            foreign_test_expect(tally, canonical_made, "assemble canonical-PLT fixtures", 0);
            if (canonical_made)
            {
                char* arguments[] = {
                    (char*)"-no-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-rpath",
                    (char*)"$ORIGIN",
                    canonical_main_object,
                    (char*)"-L",
                    (char*)directory,
                    (char*)"-l",
                    (char*)"fdriver_canonical",
                };
                foreign_driver_test_invoke(tally, directory, "canonical_plt", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            }
        }
        {
            // The medium and large PIC models' relocations (#4948, #5581): GOTPC32 and GOTPC64 against
            // _GLOBAL_OFFSET_TABLE_ (the GOT's base, slot offset 0), GOT64 slot offsets from the base, GOTOFF64
            // offsets from the base and a PLTOFF64 through the base, in the shapes gcc's medium and large output
            // assembles to.
            static const char medium_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "lea _GLOBAL_OFFSET_TABLE_(%rip), %rbx\n"
                "mov fdriver_medium_slot(%rip), %rcx\n"
                "cmp $4096, %rcx\n"
                "jae .Lbad\n"
                "mov (%rbx,%rcx), %rax\n"
                "mov (%rax), %eax\n"
                "cmp $123, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".data\n"
                "fdriver_medium_slot: .quad fdriver_medium_data@GOT\n"
                "fdriver_medium_data: .long 123\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            static const char large_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "lea .Lbase(%rip), %rax\n"
                "movabs $_GLOBAL_OFFSET_TABLE_-.Lbase, %rdx\n"
                "add %rax, %rdx\n"
                ".Lbase:\n"
                "movabs $fdriver_large_data@GOTOFF, %rcx\n"
                "mov (%rdx,%rcx), %eax\n"
                "cmp $123, %eax\n"
                "jne .Lbad\n"
                "movabs $fdriver_large_fn@PLTOFF, %rcx\n"
                "add %rdx, %rcx\n"
                "call *%rcx\n"
                "cmp $42, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".globl fdriver_large_fn\n"
                ".type fdriver_large_fn,@function\n"
                "fdriver_large_fn:\n"
                "mov $42, %eax\n"
                "ret\n"
                ".data\n"
                "fdriver_large_data: .long 123\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            static const struct
            {
                const char* name;
                const char* text;
            } models[] = {
                { "medium_model", medium_text },
                { "large_model", large_text },
            };
            for (uint32_t m = 0; m < BUSTER_ARRAY_LENGTH(models); m += 1)
            {
                ForeignTestPath source;
                ForeignTestPath object;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(source, sizeof(source), "%s/fdriver_%s.S", directory, models[m].name);
                snprintf(object, sizeof(object), "%s/fdriver_%s.o", directory, models[m].name);
                snprintf(output, sizeof(output), "%s/fdriver_%s_compile.out", directory, models[m].name);
                snprintf(errors, sizeof(errors), "%s/fdriver_%s_compile.err", directory, models[m].name);
                char* assemble[] = { (char*)BUSTER_TEST_CC, "-c", source, "-o", object, 0 };
                const bool made = foreign_test_write(source, models[m].text, strlen(models[m].text)) &&
                                  test_run(assemble, output, errors) == 0;
                foreign_test_expect(tally, made, "assemble code-model fixture", models[m].name);
                if (made)
                {
                    char* arguments[] = {
                        (char*)"-pie",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        object,
                    };
                    foreign_driver_test_invoke(tally, directory, models[m].name, "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                }
            }
        }
        {
            // A regular archive with no symbol index at all (#4946), the `ar rcS` spelling: the member's bytes are
            // inline and mold's synthesized index finds driver_pick in it under lazy extraction, as <thin> above.
            ForeignTestPath archive_path;
            snprintf(archive_path, sizeof(archive_path), "%s/libfdnoidx.a", directory);
            const String8 bytes = foreign_test_read(arena, files->objects[FOREIGN_DRIVER_TEST_FIRST]);
            const bool padded = bytes.length % 2 != 0;
            char* archive_bytes = bytes.length != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, char, 68 + bytes.length + (padded ? 1 : 0)) : 0;
            bool written = archive_bytes != 0;
            if (written)
            {
                memset(archive_bytes, ' ', 68 + bytes.length + (padded ? 1 : 0));
                memcpy(archive_bytes, "!<arch>\n", 8);
                char* header = archive_bytes + 8;
                memcpy(header, "fdnoidx.o/", 10);
                header[16] = '0';
                header[28] = '0';
                header[34] = '0';
                memcpy(header + 40, "100644", 6);
                char size[16];
                const int used = snprintf(size, sizeof(size), "%llu", (unsigned long long)bytes.length);
                memcpy(header + 48, size, (uint64_t)used);
                header[58] = '`';
                header[59] = '\n';
                memcpy(archive_bytes + 68, bytes.pointer, bytes.length);
                if (padded)
                {
                    archive_bytes[68 + bytes.length] = '\n';
                }
                written = foreign_test_write(archive_path, archive_bytes, 68 + bytes.length + (padded ? 1 : 0));
            }
            foreign_test_expect(tally, written, "write regular no-index archive fixture", 0);
            if (written)
            {
                char* arguments[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    archive_path,
                };
                foreign_driver_test_invoke(tally, directory, "unindexed_regular", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            }
        }
        {
            // A regular object's versioned reference (#4949): foo@V1 undefined in ref.o binds libB's foo@@V1 in a
            // PIE, and in a shared library output carries the version need (libB on its rpath at run time).
            static const char verref_library_text[] =
                "int fdriver_verref_foo_v1(void) { return 1; }\n"
                "int fdriver_verref_foo_v2(void) { return 2; }\n"
                "__asm__(\".symver fdriver_verref_foo_v1,fdriver_verref_foo@@V1\");\n"
                "__asm__(\".symver fdriver_verref_foo_v2,fdriver_verref_foo@V2\");\n";
            static const char verref_script_text[] =
                "V1 {\n"
                "  global:\n"
                "    fdriver_verref_foo;\n"
                "};\n"
                "V2 {\n"
                "  global:\n"
                "    fdriver_verref_foo;\n"
                "};\n";
            static const char verref_reference_text[] =
                "extern int fdriver_verref_foo(void);\n"
                "__asm__(\".symver fdriver_verref_foo,fdriver_verref_foo@V1\");\n"
                "int fdriver_verref_call(void) { return fdriver_verref_foo(); }\n";
            static const char verref_main_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "call fdriver_verref_call@PLT\n"
                "cmp $1, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            ForeignTestPath verref_library_source;
            ForeignTestPath verref_script;
            ForeignTestPath verref_library;
            ForeignTestPath verref_reference_source;
            ForeignTestPath verref_object;
            ForeignTestPath verref_pic_object;
            ForeignTestPath verref_shared_library;
            ForeignTestPath verref_main_source;
            ForeignTestPath verref_main_object;
            ForeignTestPath verref_output;
            ForeignTestPath verref_errors;
            snprintf(verref_library_source, sizeof(verref_library_source), "%s/fdriver_verref_lib.c", directory);
            snprintf(verref_script, sizeof(verref_script), "%s/fdriver_verref_v.map", directory);
            snprintf(verref_library, sizeof(verref_library), "%s/libfdriver_verref.so", directory);
            snprintf(verref_reference_source, sizeof(verref_reference_source), "%s/fdriver_verref_ref.c", directory);
            snprintf(verref_object, sizeof(verref_object), "%s/fdriver_verref_ref.o", directory);
            snprintf(verref_pic_object, sizeof(verref_pic_object), "%s/fdriver_verref_ref_pic.o", directory);
            snprintf(verref_shared_library, sizeof(verref_shared_library), "%s/libfdriver_verrefA.so", directory);
            snprintf(verref_main_source, sizeof(verref_main_source), "%s/fdriver_verref_main.S", directory);
            snprintf(verref_main_object, sizeof(verref_main_object), "%s/fdriver_verref_main.o", directory);
            snprintf(verref_output, sizeof(verref_output), "%s/fdriver_verref_compile.out", directory);
            snprintf(verref_errors, sizeof(verref_errors), "%s/fdriver_verref_compile.err", directory);
            char verref_script_arg[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            snprintf(verref_script_arg, sizeof(verref_script_arg), "-Wl,--version-script=%s", verref_script);
            char* verref_link_library[] = { (char*)BUSTER_TEST_CC, "-shared", "-fPIC", verref_library_source, verref_script_arg,
                                            "-Wl,-soname,libfdriver_verref.so", "-o", verref_library, 0 };
            char* verref_assemble[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIE", verref_reference_source, "-o", verref_object, 0 };
            char* verref_assemble_pic[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIC", verref_reference_source, "-o", verref_pic_object, 0 };
            char* verref_assemble_main[] = { (char*)BUSTER_TEST_CC, "-c", verref_main_source, "-o", verref_main_object, 0 };
            const bool verref_made = foreign_test_write(verref_library_source, verref_library_text, strlen(verref_library_text)) &&
                                     foreign_test_write(verref_script, verref_script_text, strlen(verref_script_text)) &&
                                     foreign_test_write(verref_reference_source, verref_reference_text, strlen(verref_reference_text)) &&
                                     foreign_test_write(verref_main_source, verref_main_text, strlen(verref_main_text)) &&
                                     test_run(verref_link_library, verref_output, verref_errors) == 0 &&
                                     test_run(verref_assemble, verref_output, verref_errors) == 0 &&
                                     test_run(verref_assemble_pic, verref_output, verref_errors) == 0 &&
                                     test_run(verref_assemble_main, verref_output, verref_errors) == 0;
            foreign_test_expect(tally, verref_made, "assemble versioned-reference fixtures", 0);
            if (verref_made)
            {
                char* pie_arguments[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-rpath",
                    (char*)"$ORIGIN",
                    verref_main_object,
                    verref_object,
                    (char*)"-L",
                    (char*)directory,
                    (char*)"-l",
                    (char*)"fdriver_verref",
                };
                foreign_driver_test_invoke(tally, directory, "verref_pie", "-o", pie_arguments, BUSTER_ARRAY_LENGTH(pie_arguments), true, 42, arena);
                char* shared_arguments[] = { (char*)"/proc/self/exe", "link-foreign", "-shared", "-soname", "libfdriver_verrefA.so", "-o", verref_shared_library,
                                             verref_pic_object, "-L", (char*)directory, "-l", "fdriver_verref", 0 };
                const bool shared_linked = test_run(shared_arguments, verref_output, verref_errors) == 0;
                foreign_test_expect(tally, shared_linked, "driver links a shared library needing foo@V1", 0);
                if (shared_linked)
                {
                    char* program_arguments[] = {
                        (char*)"-pie",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        (char*)"-rpath",
                        (char*)"$ORIGIN",
                        verref_main_object,
                        (char*)"-L",
                        (char*)directory,
                        (char*)"-l",
                        (char*)"fdriver_verrefA",
                    };
                    foreign_driver_test_invoke(tally, directory, "verref_shared_program", "-o", program_arguments, BUSTER_ARRAY_LENGTH(program_arguments), true, 42, arena);
                }
            }
        }
        {
            // The same reference against a non-default version (#4949): foo@V1 undefined in ref.o binds
            // libB's foo@V1 where foo@@V2 is the default, in a PIE (returning V1's 1, not the default's 2)
            // and in a shared library output carrying the V1 need.
            static const char verref2_library_text[] =
                "int fdriver_verref2_foo_v1(void) { return 1; }\n"
                "int fdriver_verref2_foo_v2(void) { return 2; }\n"
                "__asm__(\".symver fdriver_verref2_foo_v1,fdriver_verref2_foo@V1\");\n"
                "__asm__(\".symver fdriver_verref2_foo_v2,fdriver_verref2_foo@@V2\");\n";
            static const char verref2_script_text[] =
                "V1 {\n"
                "  global:\n"
                "    fdriver_verref2_foo;\n"
                "};\n"
                "V2 {\n"
                "  global:\n"
                "    fdriver_verref2_foo;\n"
                "} V1;\n";
            static const char verref2_reference_text[] =
                "extern int fdriver_verref2_foo(void);\n"
                "__asm__(\".symver fdriver_verref2_foo,fdriver_verref2_foo@V1\");\n"
                "int fdriver_verref2_call(void) { return fdriver_verref2_foo(); }\n";
            static const char verref2_main_text[] =
                ".text\n"
                ".globl _start\n"
                ".type _start,@function\n"
                "_start:\n"
                "call fdriver_verref2_call@PLT\n"
                "cmp $1, %eax\n"
                "jne .Lbad\n"
                "mov $42, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".Lbad:\n"
                "mov $5, %edi\n"
                "mov $60, %eax\n"
                "syscall\n"
                ".section .note.GNU-stack,\"\",@progbits\n";
            ForeignTestPath verref2_library_source;
            ForeignTestPath verref2_script;
            ForeignTestPath verref2_library;
            ForeignTestPath verref2_reference_source;
            ForeignTestPath verref2_object;
            ForeignTestPath verref2_pic_object;
            ForeignTestPath verref2_shared_library;
            ForeignTestPath verref2_main_source;
            ForeignTestPath verref2_main_object;
            ForeignTestPath verref2_output;
            ForeignTestPath verref2_errors;
            snprintf(verref2_library_source, sizeof(verref2_library_source), "%s/fdriver_verref2_lib.c", directory);
            snprintf(verref2_script, sizeof(verref2_script), "%s/fdriver_verref2_v.map", directory);
            snprintf(verref2_library, sizeof(verref2_library), "%s/libfdriver_verref2.so", directory);
            snprintf(verref2_reference_source, sizeof(verref2_reference_source), "%s/fdriver_verref2_ref.c", directory);
            snprintf(verref2_object, sizeof(verref2_object), "%s/fdriver_verref2_ref.o", directory);
            snprintf(verref2_pic_object, sizeof(verref2_pic_object), "%s/fdriver_verref2_ref_pic.o", directory);
            snprintf(verref2_shared_library, sizeof(verref2_shared_library), "%s/libfdriver_verref2A.so", directory);
            snprintf(verref2_main_source, sizeof(verref2_main_source), "%s/fdriver_verref2_main.S", directory);
            snprintf(verref2_main_object, sizeof(verref2_main_object), "%s/fdriver_verref2_main.o", directory);
            snprintf(verref2_output, sizeof(verref2_output), "%s/fdriver_verref2_compile.out", directory);
            snprintf(verref2_errors, sizeof(verref2_errors), "%s/fdriver_verref2_compile.err", directory);
            char verref2_script_arg[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            snprintf(verref2_script_arg, sizeof(verref2_script_arg), "-Wl,--version-script=%s", verref2_script);
            char* verref2_link_library[] = { (char*)BUSTER_TEST_CC, "-shared", "-fPIC", verref2_library_source, verref2_script_arg,
                                            "-Wl,-soname,libfdriver_verref2.so", "-o", verref2_library, 0 };
            char* verref2_assemble[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIE", verref2_reference_source, "-o", verref2_object, 0 };
            char* verref2_assemble_pic[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIC", verref2_reference_source, "-o", verref2_pic_object, 0 };
            char* verref2_assemble_main[] = { (char*)BUSTER_TEST_CC, "-c", verref2_main_source, "-o", verref2_main_object, 0 };
            const bool verref2_made = foreign_test_write(verref2_library_source, verref2_library_text, strlen(verref2_library_text)) &&
                                     foreign_test_write(verref2_script, verref2_script_text, strlen(verref2_script_text)) &&
                                     foreign_test_write(verref2_reference_source, verref2_reference_text, strlen(verref2_reference_text)) &&
                                     foreign_test_write(verref2_main_source, verref2_main_text, strlen(verref2_main_text)) &&
                                     test_run(verref2_link_library, verref2_output, verref2_errors) == 0 &&
                                     test_run(verref2_assemble, verref2_output, verref2_errors) == 0 &&
                                     test_run(verref2_assemble_pic, verref2_output, verref2_errors) == 0 &&
                                     test_run(verref2_assemble_main, verref2_output, verref2_errors) == 0;
            foreign_test_expect(tally, verref2_made, "assemble non-default-version fixtures", 0);
            if (verref2_made)
            {
                char* pie_arguments[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-rpath",
                    (char*)"$ORIGIN",
                    verref2_main_object,
                    verref2_object,
                    (char*)"-L",
                    (char*)directory,
                    (char*)"-l",
                    (char*)"fdriver_verref2",
                };
                foreign_driver_test_invoke(tally, directory, "verref2_pie", "-o", pie_arguments, BUSTER_ARRAY_LENGTH(pie_arguments), true, 42, arena);
                char* shared_arguments[] = { (char*)"/proc/self/exe", "link-foreign", "-shared", "-soname", "libfdriver_verref2A.so", "-o", verref2_shared_library,
                                             verref2_pic_object, "-L", (char*)directory, "-l", "fdriver_verref2", 0 };
                const bool shared_linked = test_run(shared_arguments, verref2_output, verref2_errors) == 0;
                foreign_test_expect(tally, shared_linked, "driver links a shared library needing foo@V1 (non-default)", 0);
                if (shared_linked)
                {
                    char* program_arguments[] = {
                        (char*)"-pie",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        (char*)"-rpath",
                        (char*)"$ORIGIN",
                        verref2_main_object,
                        (char*)"-L",
                        (char*)directory,
                        (char*)"-l",
                        (char*)"fdriver_verref2A",
                    };
                    foreign_driver_test_invoke(tally, directory, "verref2_shared_program", "-o", program_arguments, BUSTER_ARRAY_LENGTH(program_arguments), true, 42, arena);
                }
            }
        }
        {
            // --version-script (#4989): with -E exporting both string globals, the script's global pattern keeps
            // driver_string_a exported and local:* hides driver_string_b; a malformed script and a missing file
            // are refused by path.
            ForeignTestPath map;
            ForeignTestPath bad_map;
            snprintf(map, sizeof(map), "%s/fdriver_version.map", directory);
            snprintf(bad_map, sizeof(bad_map), "%s/fdriver_version_bad.map", directory);
            static const char map_bytes[] = "{\n  global:\n    driver_string_a;\n  local:\n    *;\n};\n";
            static const char bad_map_bytes[] = "{\n  driver_string_a;\n};\n";
            const bool written = foreign_test_write(map, map_bytes, sizeof(map_bytes) - 1) &&
                                 foreign_test_write(bad_map, bad_map_bytes, sizeof(bad_map_bytes) - 1);
            foreign_test_expect(tally, written, "write version script fixtures", 0);
            if (written)
            {
                char joined[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
                snprintf(joined, sizeof(joined), "--version-script=%s", map);
                char* arguments[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-E",
                    files->objects[FOREIGN_DRIVER_TEST_STRINGS],
                    joined,
                };
                const String8 bytes = foreign_driver_test_invoke(tally, directory, "version_script_local", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "driver_string_a") &&
                                                !foreign_driver_test_dynamic_exported(bytes, "driver_string_b"),
                                    "version script exports its global and localizes the rest under -E", "version_script_local");
        }
        {
            // An allocated note's defined global resolves and reads back (#4993).
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_NOTE],
            };
            foreign_driver_test_invoke(tally, directory, "note_symbol", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                char bad_joined[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
                snprintf(bad_joined, sizeof(bad_joined), "--version-script=%s", bad_map);
                char* bad_arguments[] = {
                    (char*)"-pie",
                    files->objects[FOREIGN_DRIVER_TEST_STRINGS],
                    bad_joined,
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "version_script_syntax", bad_arguments, BUSTER_ARRAY_LENGTH(bad_arguments), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "syntax error in version script") &&
                                                foreign_driver_test_contains(diagnostic, bad_map),
                                    "a pattern with no keyword is a syntax error by path", diagnostic.pointer);
                char* missing_arguments[] = {
                    (char*)"-pie",
                    files->objects[FOREIGN_DRIVER_TEST_STRINGS],
                    (char*)"--version-script=/nonexistent/fdriver_version.map",
                };
                const String8 missing = foreign_driver_test_diagnostic(tally, directory, "version_script_missing", missing_arguments, BUSTER_ARRAY_LENGTH(missing_arguments), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(missing, "cannot read version script"),
                                    "an unreadable version script is refused by path", missing.pointer);
            }
        }
        {
            // A version-script-localized definition called through the PLT (#5147): its GOT slot binds locally, so the
            // exported entry point runs the hidden helper instead of jumping through a symbol-0 relocation.
            static const char script_helper_text[] = "int fdriver_script_helper(void) { return 42; }\n"
                                                     "int fdriver_script_api(void) { return fdriver_script_helper(); }\n";
            static const char script_main_text[] = ".text\n"
                                                   ".globl _start\n"
                                                   ".type _start,@function\n"
                                                   "_start:\n"
                                                   "call fdriver_script_api@PLT\n"
                                                   "cmp $42, %eax\n"
                                                   "jne .Lbad\n"
                                                   "mov $42, %edi\n"
                                                   "mov $60, %eax\n"
                                                   "syscall\n"
                                                   ".Lbad:\n"
                                                   "mov $5, %edi\n"
                                                   "mov $60, %eax\n"
                                                   "syscall\n"
                                                   ".section .note.GNU-stack,\"\",@progbits\n";
            static const char script_map_text[] = "V1 {\n"
                                                  "  global:\n"
                                                  "    fdriver_script_api;\n"
                                                  "  local:\n"
                                                  "    *;\n"
                                                  "};\n";
            ForeignTestPath script_helper_source;
            ForeignTestPath script_helper_object;
            ForeignTestPath script_map;
            ForeignTestPath script_library;
            ForeignTestPath script_main_source;
            ForeignTestPath script_main_object;
            ForeignTestPath script_output;
            ForeignTestPath script_errors;
            snprintf(script_helper_source, sizeof(script_helper_source), "%s/fdriver_script_lib.c", directory);
            snprintf(script_helper_object, sizeof(script_helper_object), "%s/fdriver_script_lib.o", directory);
            snprintf(script_map, sizeof(script_map), "%s/fdriver_script.map", directory);
            snprintf(script_library, sizeof(script_library), "%s/libfdriver_script.so", directory);
            snprintf(script_main_source, sizeof(script_main_source), "%s/fdriver_script_main.S", directory);
            snprintf(script_main_object, sizeof(script_main_object), "%s/fdriver_script_main.o", directory);
            snprintf(script_output, sizeof(script_output), "%s/fdriver_script_compile.out", directory);
            snprintf(script_errors, sizeof(script_errors), "%s/fdriver_script_compile.err", directory);
            char* assemble_helper[] = { (char*)BUSTER_TEST_CC, "-c", "-fPIC", script_helper_source, "-o", script_helper_object, 0 };
            char* assemble_main[] = { (char*)BUSTER_TEST_CC, "-c", script_main_source, "-o", script_main_object, 0 };
            const bool script_made = foreign_test_write(script_helper_source, script_helper_text, strlen(script_helper_text)) &&
                                     foreign_test_write(script_map, script_map_text, strlen(script_map_text)) &&
                                     foreign_test_write(script_main_source, script_main_text, strlen(script_main_text)) &&
                                     test_run(assemble_helper, script_output, script_errors) == 0 &&
                                     test_run(assemble_main, script_output, script_errors) == 0;
            foreign_test_expect(tally, script_made, "assemble version-script-hidden helper fixtures", 0);
            if (script_made)
            {
                char* shared_arguments[] = { (char*)"/proc/self/exe", "link-foreign", "-shared", "-soname", "libfdriver_script.so", "-o", script_library,
                                             script_helper_object, (char*)"--version-script", script_map, 0 };
                const bool shared_linked = test_run(shared_arguments, script_output, script_errors) == 0;
                foreign_test_expect(tally, shared_linked, "driver links a shared library with a localized helper", 0);
                if (shared_linked)
                {
                    char* program_arguments[] = {
                        (char*)"-pie",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        (char*)"-rpath",
                        (char*)"$ORIGIN",
                        script_main_object,
                        (char*)"-L",
                        (char*)directory,
                        (char*)"-l",
                        (char*)"fdriver_script",
                    };
                    foreign_driver_test_invoke(tally, directory, "script_hidden_helper", "-o", program_arguments, BUSTER_ARRAY_LENGTH(program_arguments), true, 42, arena);
                }
            }
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--rpath-link=/nonexistent/fdriver_link_dir",
                (char*)"--no-undefined",
            };
            foreign_driver_test_invoke(tally, directory, "rpath_link_accepted", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"-z",
                (char*)"max-page-size=0x200000",
                (char*)"--build-id=sha1",
                (char*)"--fatal-warnings",
                (char*)"--no-warn-rwx-segments",
                (char*)"--discard-none",
                (char*)"--verbose",
                (char*)"-t",
                (char*)"--print-gc-sections",
                (char*)"--stats",
                (char*)"--no-demangle",
                (char*)"--warn-common",
                (char*)"--warn-once",
                (char*)"--reduce-memory-overheads",
                (char*)"--no-copy-dt-needed-entries",
                (char*)"--orphan-handling=error",
            };
            foreign_driver_test_invoke(tally, directory, "kernel_options_accepted", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
        {
            char* arguments[] = {
                (char*)"--build-id=sha1",
                (char*)"--build-id=none",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            // --build-id=none (#5848), last of them: no note, no section of it and no PT_NOTE, as GNU ld and lld write.
            const String8 without = foreign_driver_test_invoke(tally, directory, "build_id_none", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            uint32_t descriptor = 0;
            foreign_test_expect(tally, without.pointer != 0 && foreign_driver_test_note_id(without, &descriptor) == 0 && foreign_driver_test_segments(without, PT_NOTE) == 0,
                                "--build-id=none writes no build ID and no PT_NOTE", 0);
            char* again[] = {
                (char*)"--build-id=none",
                (char*)"--build-id",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 with = foreign_driver_test_invoke(tally, directory, "build_id_again", "-o", again, BUSTER_ARRAY_LENGTH(again), true, 42, arena);
            foreign_test_expect(tally, with.pointer != 0 && foreign_driver_test_note_id(with, &descriptor) != 0 && foreign_driver_test_segments(with, PT_NOTE) == 1,
                                "a --build-id after --build-id=none writes the note", 0);
        }
        {
            // A link of its own hash style and one that says nothing write the same file under every spelling of lld's
            // --color-diagnostics (#5848); a value lld refuses is refused.
            static const char* const spellings[] = { "--color-diagnostics", "--color-diagnostics=always", "--color-diagnostics=auto", "--color-diagnostics=never", "--no-color-diagnostics", "-color-diagnostics" };
            char* plain[] = {
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 expected = foreign_driver_test_invoke(tally, directory, "color_plain", "-o", plain, BUSTER_ARRAY_LENGTH(plain), true, 42, arena);
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(spellings); i += 1)
            {
                char* arguments[] = {
                    (char*)spellings[i],
                    files->objects[FOREIGN_DRIVER_TEST_START],
                };
                const String8 linked = foreign_driver_test_invoke(tally, directory, "color", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                foreign_test_expect(tally, foreign_driver_test_same(expected, linked), "--color-diagnostics changes no output byte", spellings[i]);
            }
            static const char* const refused[] = { "--color-diagnostics=sometimes", "--threads=0", "--threads=two", "--threads=" };
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(refused); i += 1)
            {
                char* arguments[] = {
                    (char*)refused[i],
                    files->objects[FOREIGN_DRIVER_TEST_START],
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "option_value", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, refused[i]), "a value lld refuses is refused by name", diagnostic.pointer);
            }
        }
        {
            // --start-lib and --end-lib (#5848): an object between them is loaded only for a name something needs, as
            // lld and gold load it, whatever --whole-archive says, and one that isn't clashes with nothing.
            char* unneeded[] = {
                files->objects[FOREIGN_DRIVER_TEST_START],
                (char*)"--whole-archive",
                (char*)"--start-lib",
                files->objects[FOREIGN_DRIVER_TEST_DEFSYM_LIB],
                files->objects[FOREIGN_DRIVER_TEST_DEFSYM_MAIN],
                (char*)"--end-lib",
            };
            const String8 left_out = foreign_driver_test_invoke(tally, directory, "start_lib_unneeded", "-o", unneeded, BUSTER_ARRAY_LENGTH(unneeded), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_defines(left_out, "_start") && !foreign_driver_test_defines(left_out, "driver_defsymmed"),
                                "an unneeded object between --start-lib and --end-lib isn't linked", 0);
            char* needed[] = {
                (char*)"-u",
                (char*)"driver_defsymmed",
                (char*)"--start-lib",
                files->objects[FOREIGN_DRIVER_TEST_DEFSYM_LIB],
                (char*)"--end-lib",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 loaded = foreign_driver_test_invoke(tally, directory, "start_lib_needed", "-o", needed, BUSTER_ARRAY_LENGTH(needed), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_defines(loaded, "driver_defsymmed"), "a needed object between --start-lib and --end-lib is linked", 0);
            static const char* const pairs[][4] = {
                { "--start-lib", "--start-lib", "--end-lib", "it is inside another --start-lib" },
                { "--start-lib", "--end-lib", "--end-lib", "no --start-lib is before it" },
                { "--start-lib", "--end-lib", "--start-lib", "no --end-lib is after it" },
            };
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(pairs); i += 1)
            {
                char* arguments[] = {
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    (char*)pairs[i][0],
                    (char*)pairs[i][1],
                    (char*)pairs[i][2],
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "start_lib_pairs", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, pairs[i][3]), "an unpaired --start-lib or --end-lib is refused, saying why", diagnostic.pointer);
            }
        }
        {
            char* arguments[] = {
                (char*)"-zmax-page-size=banana",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "max_page_size_bad", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "unsupported linker option"),
                                "a malformed max-page-size is refused", diagnostic.pointer);
        }
        // Distribution defaults and identification probes (#5033): -O1 and --sort-common are hints GNU ld may
        // ignore; -z pack-relative-relocs links (packing itself takes a needed library's GLIBC_ABI_DT_RELR).
        {
            char* arguments[] = {
                (char*)"-O1",
                (char*)"--sort-common",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            foreign_driver_test_invoke(tally, directory, "optimization_hints", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            char* pack[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                (char*)"-z",
                (char*)"pack-relative-relocs",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            foreign_driver_test_invoke(tally, directory, "pack_relative_relocs", "-o", pack, BUSTER_ARRAY_LENGTH(pack), true, 42, arena);
        }
        {
            // -Bsymbolic-functions/-Bsymbolic (#5033, #5171): the shared library's own function stays exported at
            // default visibility (as GNU ld leaves it, so copy relocations against its data still link), binds
            // locally in the writer, and the full form also sets DT_SYMBOLIC with DF_SYMBOLIC.
            static const char* const forms[] = { "-Bsymbolic-functions", "-Bsymbolic" };
            for (uint32_t form = 0; form < BUSTER_ARRAY_LENGTH(forms); form += 1)
            {
                char name[64];
                snprintf(name, sizeof(name), "symbolic_%u", form);
                ForeignTestPath library;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(library, sizeof(library), "%s/fdriver_%s.so", directory, name);
                snprintf(output, sizeof(output), "%s/fdriver_%s.out", directory, name);
                snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
                char* arguments[] = {
                    (char*)"/proc/self/exe",
                    (char*)"link-foreign",
                    (char*)"-shared",
                    (char*)forms[form],
                    (char*)"-o",
                    library,
                    files->objects[FOREIGN_DRIVER_TEST_FIRST],
                    0,
                };
                const bool linked = test_run(arguments, output, errors) == 0;
                const String8 bytes = linked ? foreign_test_read(arena, library) : (String8){ 0 };
                const DynamicTestImage image = dynamic_test_image(bytes);
                uint64_t flags = 0;
                uint64_t symbolic_tag = 0;
                const bool flagged = image.valid && dynamic_test_tag(&image, DT_FLAGS, &flags);
                const bool tagged = image.valid && dynamic_test_tag(&image, DT_SYMBOLIC, &symbolic_tag);
                foreign_test_expect(tally,
                                    linked && foreign_driver_test_dynsym_visibility(bytes, "driver_pick") == STV_DEFAULT &&
                                        (form == 0 ? !flagged && !tagged : flagged && tagged && (flags & DF_SYMBOLIC) != 0),
                                    form == 0 ? "-Bsymbolic-functions binds the library's own function locally at default visibility"
                                              : "-Bsymbolic binds locally at default visibility and sets DT_SYMBOLIC with DF_SYMBOLIC",
                                    name);
                if (linked)
                {
                    char library_option[64];
                    snprintf(library_option, sizeof(library_option), "-l:fdriver_%s.so", name);
                    char* program_arguments[] = {
                        (char*)"-pie",
                        (char*)"-dynamic-linker",
                        interpreter.pointer,
                        (char*)"-rpath",
                        (char*)"$ORIGIN",
                        files->objects[FOREIGN_DRIVER_TEST_CALL],
                        (char*)"-L",
                        (char*)directory,
                        library_option,
                    };
                    foreign_driver_test_invoke(tally, directory, name, "-o", program_arguments, BUSTER_ARRAY_LENGTH(program_arguments), true, 42, arena);
                }
            }
        }
        {
            // -v and -V print the version line (-V the emulations too) and link the line's inputs, or exit 0 without any;
            // --version prints and exits 0 either way (#5033, #5844), as GNU ld 2.42 does.
            typedef struct VersionCase VersionCase;
            struct VersionCase
            {
                const char* name;
                const char* option;
                const char* input;
                bool succeeds;
                bool links;
                bool prints;
                bool emulations;
            };
            const char* const start = files->objects[FOREIGN_DRIVER_TEST_START];
            const char* const missing = "/nonexistent/fdriver_version.o";
            const VersionCase cases[] = {
                { .name = "version_v_alone", .option = "-v", .succeeds = true, .prints = true },
                { .name = "version_V_alone", .option = "-V", .succeeds = true, .prints = true, .emulations = true },
                // The emulation is no input: -V answers before -m elf_i386's need of a layout script refuses a link (#6016).
                { .name = "version_V_i386_alone", .option = "-V", .input = "-melf_i386", .succeeds = true, .prints = true, .emulations = true },
                { .name = "version_long_alone", .option = "--version", .succeeds = true, .prints = true },
                { .name = "version_v_input", .option = "-v", .input = start, .succeeds = true, .links = true, .prints = true },
                { .name = "version_V_input", .option = "-V", .input = start, .succeeds = true, .links = true, .prints = true, .emulations = true },
                { .name = "version_long_input", .option = "--version", .input = start, .succeeds = true, .prints = true },
                { .name = "version_v_missing", .option = "-v", .input = missing, .prints = true },
                { .name = "version_V_missing", .option = "-V", .input = missing, .prints = true, .emulations = true },
                { .name = "version_none_input", .option = "-static", .input = start, .succeeds = true, .links = true },
                { .name = "version_none_alone", .option = "-static" },
            };
            for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
            {
                const VersionCase* const test = &cases[c];
                ForeignTestPath executable;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(executable, sizeof(executable), "%s/fdriver_%s", directory, test->name);
                snprintf(output, sizeof(output), "%s/fdriver_%s.out", directory, test->name);
                snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, test->name);
                char* arguments[] = {
                    (char*)"/proc/self/exe",
                    (char*)"link-foreign",
                    (char*)test->option,
                    (char*)"-o",
                    executable,
                    (char*)test->input,
                    0,
                };
                unlink(executable);
                const int status = test_run(arguments, output, errors);
                const String8 printed = foreign_test_read(arena, output);
                foreign_test_expect(tally, test->succeeds ? status == 0 : status > 0, "the version option's exit status is GNU ld's", test->name);
                foreign_test_expect(tally, printed.pointer != 0 && foreign_driver_test_contains(printed, "GNU ld-compatible") == test->prints,
                                    "the version line is printed for a version option alone", test->name);
                foreign_test_expect(tally, printed.pointer != 0 && foreign_driver_test_contains(printed, "Supported emulations:\n   elf_x86_64\n") == test->emulations,
                                    "the emulations are printed for -V alone", test->name);
                foreign_test_expect(tally, (access(executable, F_OK) == 0) == test->links, "the output is written when the line links", test->name);
                if (test->links && status == 0)
                {
                    foreign_test_expect(tally, foreign_driver_test_run(directory, executable, output, errors, arena) == 42, "the linked output runs", test->name);
                }
            }
        }

        {
            // #5037's diagnostics: a TLS mismatch names the symbol, both inputs and the defining section; a
            // reference into a discarded COMDAT section names the symbol, the referencing section and input,
            // and the discarded section.
            char* tls_def[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_TLSREF_PLAIN],
                files->objects[FOREIGN_DRIVER_TEST_TLSDEF],
            };
            const String8 tls_diagnostic = foreign_driver_test_diagnostic(tally, directory, "tls_definition_mismatch", tls_def, BUSTER_ARRAY_LENGTH(tls_def), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(tls_diagnostic, "driver_tlsvar: TLS definition in ") &&
                                            foreign_driver_test_contains(tls_diagnostic, "section .tbss") &&
                                            foreign_driver_test_contains(tls_diagnostic, "mismatches non-TLS reference in ") &&
                                            foreign_driver_test_contains(tls_diagnostic, files->objects[FOREIGN_DRIVER_TEST_TLSREF_PLAIN]),
                                "a TLS definition referenced non-TLS-ly is refused by name", tls_diagnostic.pointer);
            char* tls_ref[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_TLSREF],
                files->objects[FOREIGN_DRIVER_TEST_PLAINDEF],
            };
            const String8 ref_diagnostic = foreign_driver_test_diagnostic(tally, directory, "tls_reference_mismatch", tls_ref, BUSTER_ARRAY_LENGTH(tls_ref), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(ref_diagnostic, "driver_plainvar: TLS reference in ") &&
                                            foreign_driver_test_contains(ref_diagnostic, "mismatches non-TLS definition in ") &&
                                            foreign_driver_test_contains(ref_diagnostic, "section .data"),
                                "a plain definition referenced TLS-ly is refused by name", ref_diagnostic.pointer);
            char* comdat[] = {
                (char*)"-static",
                files->objects[FOREIGN_DRIVER_TEST_COMDAT_ONE],
                files->objects[FOREIGN_DRIVER_TEST_COMDAT_TWO],
            };
            const String8 comdat_diagnostic = foreign_driver_test_diagnostic(tally, directory, "discarded_comdat_reference", comdat, BUSTER_ARRAY_LENGTH(comdat), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(comdat_diagnostic, "driver_helper") &&
                                            foreign_driver_test_contains(comdat_diagnostic, "discarded section .text.driver_dup") &&
                                            foreign_driver_test_contains(comdat_diagnostic, "referenced in section .text") &&
                                            foreign_driver_test_contains(comdat_diagnostic, files->objects[FOREIGN_DRIVER_TEST_COMDAT_TWO]),
                                "a reference into a discarded COMDAT section is refused by name", comdat_diagnostic.pointer);
        }
        {
            // --compress-debug-sections (#5034): =none is the output already; =zlib is refused by name (no
            // compressor in tree to write it with).
            char* arguments[] = {
                (char*)"--compress-debug-sections=none",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            foreign_driver_test_invoke(tally, directory, "compress_debug_none", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            char* refused[] = {
                (char*)"--compress-debug-sections=zlib",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "compress_debug_zlib", refused, BUSTER_ARRAY_LENGTH(refused), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "unsupported linker option '--compress-debug-sections=zlib'"),
                                "--compress-debug-sections=zlib is refused by name", diagnostic.pointer);
        }
        {
            // --sysroot (#5046): -L=/opt/libs and -L$SYSROOT/opt/libs search under the sysroot, and a script
            // inside it resolves its absolute member there too.
            char sysroot[BUSTER_FOREIGN_TEST_PATH_BYTES];
            char opt[BUSTER_FOREIGN_TEST_PATH_BYTES];
            char libs[BUSTER_FOREIGN_TEST_PATH_BYTES];
            snprintf(sysroot, sizeof(sysroot), "%s/sysroot", directory);
            snprintf(opt, sizeof(opt), "%s/opt", sysroot);
            snprintf(libs, sizeof(libs), "%s/libs", opt);
            const bool made = (mkdir(sysroot, 0755) == 0 || errno == EEXIST) && (mkdir(opt, 0755) == 0 || errno == EEXIST) &&
                              (mkdir(libs, 0755) == 0 || errno == EEXIST);
            const char* const members[] = { "fdriver_first.o" };
            char* archive = made ? foreign_test_archive(directory, "sysroot/opt/libs/libsysrootpick.a", members, BUSTER_ARRAY_LENGTH(members), false, arena) :
                                   NULL;
            foreign_test_expect(tally, archive != NULL, "build the sysroot library archive", 0);
            char sysroot_arg[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
            char script_path[BUSTER_FOREIGN_TEST_PATH_BYTES];
            snprintf(sysroot_arg, sizeof(sysroot_arg), "--sysroot=%s", sysroot);
            snprintf(script_path, sizeof(script_path), "%s/script.ld", opt);
            static const char script_text[] = "INPUT ( \"/opt/libs/libsysrootpick.a\" )\n";
            const bool scripted = archive != NULL && foreign_test_write(script_path, script_text, sizeof(script_text) - 1);
            foreign_test_expect(tally, scripted, "write the sysroot script", 0);
            {
                char* arguments[] = {
                    (char*)"-L=/opt/libs",
                    sysroot_arg,
                    files->objects[FOREIGN_DRIVER_TEST_CALL],
                    (char*)"-lsysrootpick",
                };
                foreign_driver_test_invoke(tally, directory, "sysroot_equals_dir", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                char* dollar[] = {
                    (char*)"-L$SYSROOT/opt/libs",
                    sysroot_arg,
                    files->objects[FOREIGN_DRIVER_TEST_CALL],
                    (char*)"-lsysrootpick",
                };
                foreign_driver_test_invoke(tally, directory, "sysroot_dollar_dir", "-o", dollar, BUSTER_ARRAY_LENGTH(dollar), true, 42, arena);
                char* inside[] = {
                    sysroot_arg,
                    files->objects[FOREIGN_DRIVER_TEST_CALL],
                    script_path,
                };
                foreign_driver_test_invoke(tally, directory, "sysroot_script_inside", "-o", inside, BUSTER_ARRAY_LENGTH(inside), true, 42, arena);
            }
        }

        // #5034's second tranche: muldefs (the first definition wins), stack-size, separate-code, common-page-size,
        // discard locals and exclude-libs, each as GNU ld does it.
        {
            char* refused[] = {
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                files->objects[FOREIGN_DRIVER_TEST_SECOND],
            };
            foreign_driver_test_invoke(tally, directory, "muldefs_refused", "-o", refused, BUSTER_ARRAY_LENGTH(refused), false, 0, arena);
            char* allowed[] = {
                (char*)"--allow-multiple-definition",
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                files->objects[FOREIGN_DRIVER_TEST_SECOND],
            };
            foreign_driver_test_invoke(tally, directory, "muldefs_allowed", "-o", allowed, BUSTER_ARRAY_LENGTH(allowed), true, 42, arena);
            char* zallowed[] = {
                (char*)"-z",
                (char*)"muldefs",
                files->objects[FOREIGN_DRIVER_TEST_CALL],
                files->objects[FOREIGN_DRIVER_TEST_FIRST],
                files->objects[FOREIGN_DRIVER_TEST_SECOND],
            };
            foreign_driver_test_invoke(tally, directory, "muldefs_z", "-o", zallowed, BUSTER_ARRAY_LENGTH(zallowed), true, 42, arena);
        }
        {
            char* arguments[] = {
                (char*)"-z",
                (char*)"stack-size=8388608",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "stack_size", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_stack_memsz(bytes) == 8388608, "stack-size sets PT_GNU_STACK's p_memsz", "stack_size");
            char* bad[] = {
                (char*)"-zstack-size=abc",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "stack_size_bad", bad, BUSTER_ARRAY_LENGTH(bad), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "unsupported linker option"),
                                "a malformed stack-size is refused", diagnostic.pointer);
        }
        {
            char* plain[] = { files->objects[FOREIGN_DRIVER_TEST_START] };
            const String8 separate = foreign_driver_test_invoke(tally, directory, "separate_code", "-o", plain, BUSTER_ARRAY_LENGTH(plain), true, 42, arena);
            uint64_t separate_offset = 0;
            uint64_t separate_address = 0;
            const bool have_separate = foreign_driver_test_load(separate, 1, &separate_offset, &separate_address);
            char* compact[] = {
                (char*)"-z",
                (char*)"noseparate-code",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 noseparate = foreign_driver_test_invoke(tally, directory, "noseparate_code", "-o", compact, BUSTER_ARRAY_LENGTH(compact), true, 42, arena);
            uint64_t compact_offset = 0;
            uint64_t compact_address = 0;
            const bool have_compact = foreign_driver_test_load(noseparate, 1, &compact_offset, &compact_address);
            foreign_test_expect(tally, have_separate && have_compact && separate_offset >= 0x1000 && compact_offset < 0x1000 &&
                                            compact_address == separate_address + (compact_offset & 0xfff),
                                "noseparate-code compacts segment file offsets, keeping their addresses", "noseparate_code");
            char* common[] = {
                (char*)"-z",
                (char*)"common-page-size=65536",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 common_bytes = foreign_driver_test_invoke(tally, directory, "common_page_size", "-o", common, BUSTER_ARRAY_LENGTH(common), true, 42, arena);
            uint64_t common_offset = 0;
            uint64_t common_address = 0;
            const bool have_common = foreign_driver_test_load(common_bytes, 1, &common_offset, &common_address);
            foreign_test_expect(tally, have_common && have_separate && common_address - separate_address >= 0x10000 - 0x1000,
                                "common-page-size aligns segment transitions to the common page", "common_page_size");
            char* bad[] = {
                (char*)"-zcommon-page-size=4097",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "common_page_size_bad", bad, BUSTER_ARRAY_LENGTH(bad), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "unsupported linker option"),
                                "a non-power-of-two common-page-size is refused", diagnostic.pointer);
        }
        {
            char* arguments[] = {
                (char*)"-x",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "discard_all", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_no_locals(bytes), "discard-all leaves no local in the symbol table", "discard_all");
        }
        {
            // --exclude-libs: the archive member's driver_pick is hidden in the shared library (by ALL and by its
            // file name alike), while the caller's own _start stays exported; an unmatched name hides nothing.
            static const char* const exclusions[] = { "--exclude-libs=ALL", "--exclude-libs=libfdriver_pick.a", "--exclude-libs=libfdriver_other.a" };
            for (uint32_t form = 0; form < BUSTER_ARRAY_LENGTH(exclusions); form += 1)
            {
                char name[64];
                snprintf(name, sizeof(name), "exclude_libs_%u", form);
                ForeignTestPath library;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(library, sizeof(library), "%s/fdriver_%s.so", directory, name);
                snprintf(output, sizeof(output), "%s/fdriver_%s.out", directory, name);
                snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
                char* arguments[] = {
                    (char*)"/proc/self/exe",
                    (char*)"link-foreign",
                    (char*)"-shared",
                    (char*)exclusions[form],
                    (char*)"-o",
                    library,
                    files->objects[FOREIGN_DRIVER_TEST_CALL],
                    files->first,
                    0,
                };
                const bool linked = test_run(arguments, output, errors) == 0;
                const String8 bytes = linked ? foreign_test_read(arena, library) : (String8){ 0 };
                const bool hidden = !foreign_driver_test_dynamic_exported(bytes, "driver_pick");
                foreign_test_expect(tally, linked && (form == 2 ? !hidden : hidden) && foreign_driver_test_dynamic_exported(bytes, "_start"),
                                    form == 2 ? "an unmatched exclude-libs name hides nothing" : "exclude-libs hides the archive member's symbol", name);
            }
        }

        {
            // --wrap (#5034): references to the wrapped name go to its wrapper, __real_ ones to the name itself
            // (exit 110 + 10); without the wrap the __real_ reference is simply undefined.
            char* arguments[] = {
                (char*)"--wrap=driver_wrapped",
                files->objects[FOREIGN_DRIVER_TEST_WRAP_MAIN],
                files->objects[FOREIGN_DRIVER_TEST_WRAP_LIB],
            };
            foreign_driver_test_invoke(tally, directory, "wrap", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 120, arena);
            char* separated[] = {
                (char*)"--wrap",
                (char*)"driver_wrapped",
                (char*)"--lanes=1",
                files->objects[FOREIGN_DRIVER_TEST_WRAP_MAIN],
                files->objects[FOREIGN_DRIVER_TEST_WRAP_LIB],
            };
            foreign_driver_test_invoke(tally, directory, "wrap_separate_one_lane", "-o", separated, BUSTER_ARRAY_LENGTH(separated), true, 120, arena);
            char* unwrapped[] = {
                files->objects[FOREIGN_DRIVER_TEST_WRAP_MAIN],
                files->objects[FOREIGN_DRIVER_TEST_WRAP_LIB],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "wrap_absent", unwrapped, BUSTER_ARRAY_LENGTH(unwrapped), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "undefined symbol: __real_driver_wrapped"),
                                "without --wrap the __real_ reference is undefined", diagnostic.pointer);
        }
        {
            // --hash-style (#5034): sysv emits .hash with DT_HASH and no .gnu.hash; both emits both; gnu (the
            // default) only .gnu.hash. An unknown style is refused by name.
            static const char* const styles[] = { "gnu", "sysv", "both" };
            for (uint32_t form = 0; form < BUSTER_ARRAY_LENGTH(styles); form += 1)
            {
                char name[64];
                snprintf(name, sizeof(name), "hash_style_%u", form);
                ForeignTestPath library;
                ForeignTestPath output;
                ForeignTestPath errors;
                char style[40];
                snprintf(library, sizeof(library), "%s/fdriver_%s.so", directory, name);
                snprintf(output, sizeof(output), "%s/fdriver_%s.out", directory, name);
                snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
                snprintf(style, sizeof(style), "--hash-style=%s", styles[form]);
                char* arguments[] = {
                    (char*)"/proc/self/exe",
                    (char*)"link-foreign",
                    (char*)"-shared",
                    style,
                    (char*)"-o",
                    library,
                    files->objects[FOREIGN_DRIVER_TEST_FIRST],
                    0,
                };
                const bool linked = test_run(arguments, output, errors) == 0;
                const String8 bytes = linked ? foreign_test_read(arena, library) : (String8){ 0 };
                const ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
                const DynamicTestImage dynamic_image = dynamic_test_image(bytes);
                uint64_t value = 0;
                const bool sysv = image.valid && executable_test_section(&image, ".hash") != 0 &&
                                  dynamic_image.valid && dynamic_test_tag(&dynamic_image, DT_HASH, &value);
                const bool gnu = image.valid && executable_test_section(&image, ".gnu.hash") != 0 &&
                                 dynamic_image.valid && dynamic_test_tag(&dynamic_image, DT_GNU_HASH, &value);
                foreign_test_expect(tally, linked && sysv == (form != 0) && gnu == (form != 1),
                                    form == 0 ? "--hash-style=gnu emits only .gnu.hash" :
                                    form == 1 ? "--hash-style=sysv emits only .hash with DT_HASH" :
                                                "--hash-style=both emits both hash sections",
                                    name);
            }
            char* bad[] = {
                (char*)"--hash-style=nosuch",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "hash_style_bad", bad, BUSTER_ARRAY_LENGTH(bad), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "unsupported linker option '--hash-style=nosuch'"),
                                "an unknown hash style is refused by name", diagnostic.pointer);
        }
        {
            // --defsym (#5034): a numeric definition wins over the object's own, and the last given wins.
            char* arguments[] = {
                (char*)"--defsym=driver_defsymmed=0x37",
                files->objects[FOREIGN_DRIVER_TEST_DEFSYM_MAIN],
                files->objects[FOREIGN_DRIVER_TEST_DEFSYM_LIB],
            };
            foreign_driver_test_invoke(tally, directory, "defsym_override", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 55, arena);
            char* separated[] = {
                (char*)"--defsym",
                (char*)"driver_defsymmed=55",
                files->objects[FOREIGN_DRIVER_TEST_DEFSYM_MAIN],
            };
            foreign_driver_test_invoke(tally, directory, "defsym_separate", "-o", separated, BUSTER_ARRAY_LENGTH(separated), true, 55, arena);
            char* last[] = {
                (char*)"--defsym=driver_defsymmed=1",
                (char*)"--defsym=driver_defsymmed=42",
                files->objects[FOREIGN_DRIVER_TEST_DEFSYM_MAIN],
            };
            foreign_driver_test_invoke(tally, directory, "defsym_last_wins", "-o", last, BUSTER_ARRAY_LENGTH(last), true, 42, arena);
            foreign_driver_test_defsym_symbols(tally, directory, files, arena);
            // An unreferenced --defsym still defines its absolute symbol in a shared library, as GNU ld's does.
            {
                ForeignTestPath library;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(library, sizeof(library), "%s/fdriver_defsym_shared.so", directory);
                snprintf(output, sizeof(output), "%s/fdriver_defsym_shared.out", directory);
                snprintf(errors, sizeof(errors), "%s/fdriver_defsym_shared.err", directory);
                char* shared_arguments[] = {
                    (char*)"/proc/self/exe",
                    (char*)"link-foreign",
                    (char*)"-shared",
                    files->objects[FOREIGN_DRIVER_TEST_DEFSYM_LIB],
                    (char*)"--defsym=driver_defsymmed=0x37",
                    (char*)"-o",
                    library,
                    0,
                };
                const bool linked = test_run(shared_arguments, output, errors) == 0;
                const String8 bytes = linked ? foreign_test_read(arena, library) : (String8){ 0 };
                const ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
                const Elf64_Shdr* dynsym = image.valid ? executable_test_section(&image, ".dynsym") : 0;
                const Elf64_Shdr* dynstr = image.valid ? executable_test_section(&image, ".dynstr") : 0;
                const uint64_t count = dynsym != 0 && dynsym->sh_entsize == sizeof(Elf64_Sym) ? dynsym->sh_size / sizeof(Elf64_Sym) : 0;
                bool exported_abs = false;
                for (uint64_t i = 0; dynstr != 0 && i < count; i += 1)
                {
                    Elf64_Sym symbol;
                    memcpy(&symbol, bytes.pointer + dynsym->sh_offset + i * sizeof(symbol), sizeof(symbol));
                    const char* text = symbol.st_name < dynstr->sh_size ? bytes.pointer + dynstr->sh_offset + symbol.st_name : "";
                    exported_abs = exported_abs || (strcmp(text, "driver_defsymmed") == 0 && symbol.st_shndx == SHN_ABS && symbol.st_value == 0x37);
                }
                foreign_test_expect(tally, linked && exported_abs, "an unreferenced --defsym exports absolute in a shared library", "defsym_shared");
            }
        }
        {
            // -z notext (#5034): a shared link refuses the fixture's ABS64 text relocation until -z notext takes
            // it as DT_TEXTREL; -z text last restores the refusal.
            char* refused[] = {
                (char*)"-shared",
                files->objects[FOREIGN_DRIVER_TEST_TEXTREL],
            };
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "textrel_refused", refused, BUSTER_ARRAY_LENGTH(refused), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "text relocation"),
                                "a shared link refuses a text relocation by default", diagnostic.pointer);
            char* restored[] = {
                (char*)"-shared",
                (char*)"-z",
                (char*)"notext",
                (char*)"-z",
                (char*)"text",
                files->objects[FOREIGN_DRIVER_TEST_TEXTREL],
            };
            const String8 restored_diagnostic = foreign_driver_test_diagnostic(tally, directory, "textrel_restored", restored, BUSTER_ARRAY_LENGTH(restored), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(restored_diagnostic, "text relocation"),
                                "-z text after -z notext refuses again (last wins)", restored_diagnostic.pointer);
            ForeignTestPath library;
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(library, sizeof(library), "%s/fdriver_textrel.so", directory);
            snprintf(output, sizeof(output), "%s/fdriver_textrel.out", directory);
            snprintf(errors, sizeof(errors), "%s/fdriver_textrel.err", directory);
            char* arguments[] = {
                (char*)"/proc/self/exe",
                (char*)"link-foreign",
                (char*)"-shared",
                (char*)"-z",
                (char*)"notext",
                (char*)"-o",
                library,
                files->objects[FOREIGN_DRIVER_TEST_TEXTREL],
                0,
            };
            const bool linked = test_run(arguments, output, errors) == 0;
            const String8 bytes = linked ? foreign_test_read(arena, library) : (String8){ 0 };
            const DynamicTestImage image = dynamic_test_image(bytes);
            uint64_t value = 0;
            foreign_test_expect(tally, linked && image.valid && dynamic_test_tag(&image, DT_TEXTREL, &value),
                                "-z notext links the text relocation with DT_TEXTREL", "textrel_notext");
        }
        {
            // --no-eh-frame-hdr (#5034): no .eh_frame_hdr section with it, one without; --eh-frame-hdr last wins.
            char* plain[] = { files->objects[FOREIGN_DRIVER_TEST_START] };
            const String8 with_hdr = foreign_driver_test_invoke(tally, directory, "eh_frame_hdr_default", "-o", plain, BUSTER_ARRAY_LENGTH(plain), true, 42, arena);
            char* suppressed[] = {
                (char*)"--no-eh-frame-hdr",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 without_hdr = foreign_driver_test_invoke(tally, directory, "eh_frame_hdr_suppressed", "-o", suppressed, BUSTER_ARRAY_LENGTH(suppressed), true, 42, arena);
            char* restored[] = {
                (char*)"--no-eh-frame-hdr",
                (char*)"--eh-frame-hdr",
                files->objects[FOREIGN_DRIVER_TEST_START],
            };
            const String8 restored_hdr = foreign_driver_test_invoke(tally, directory, "eh_frame_hdr_restored", "-o", restored, BUSTER_ARRAY_LENGTH(restored), true, 42, arena);
            const ExecutableTestImage plain_image = executable_test_image_of(with_hdr, ET_EXEC);
            const ExecutableTestImage suppressed_image = executable_test_image_of(without_hdr, ET_EXEC);
            const ExecutableTestImage restored_image = executable_test_image_of(restored_hdr, ET_EXEC);
            foreign_test_expect(tally,
                                plain_image.valid && executable_test_section(&plain_image, ".eh_frame_hdr") != 0 &&
                                    suppressed_image.valid && executable_test_section(&suppressed_image, ".eh_frame_hdr") == 0 &&
                                    restored_image.valid && executable_test_section(&restored_image, ".eh_frame_hdr") != 0,
                                "--no-eh-frame-hdr suppresses .eh_frame_hdr, --eh-frame-hdr last restores it", "eh_frame_hdr");
        }
        {
            // A scripted link's .eh_frame_hdr (#5201), as GNU ld's --eh-frame-hdr builds it: in the section a script names;
            // after .eh_frame where the script names only that; after an orphan .eh_frame where it names neither; under
            // the script's own PT_GNU_EH_FRAME where it has PHDRS. --no-eh-frame-hdr leaves none.
            static const char* const scripts[] = {
                "ENTRY(_start)\nSECTIONS { . = 0x400000; .text : { *(.text.helper) *(.text.start) } .eh_frame_hdr : { *(.eh_frame_hdr) } "
                ".eh_frame : { KEEP(*(.eh_frame)) } }\n",
                "ENTRY(_start)\nSECTIONS { . = 0x400000; .text : { *(.text.helper) *(.text.start) } .eh_frame : { KEEP(*(.eh_frame)) } }\n",
                "ENTRY(_start)\nSECTIONS { . = 0x400000; .text : { *(.text.helper) *(.text.start) } }\n",
                "ENTRY(_start)\nPHDRS { text PT_LOAD FILEHDR PHDRS; eh PT_GNU_EH_FRAME; }\nSECTIONS { . = 0x400000 + SIZEOF_HEADERS; "
                ".text : { *(.text.helper) *(.text.start) } :text .eh_frame_hdr : { *(.eh_frame_hdr) } :text :eh .eh_frame : { KEEP(*(.eh_frame)) } :text }\n",
            };
            static const char* const names[] = {
                "script_eh_frame_hdr_named",
                "script_eh_frame_hdr_after_frame",
                "script_eh_frame_hdr_orphan",
                "script_eh_frame_hdr_phdrs",
            };
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(scripts); i += 1)
            {
                ForeignTestPath script;
                char joined[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
                snprintf(script, sizeof(script), "%s/fdriver_%s.lds", directory, names[i]);
                snprintf(joined, sizeof(joined), "--script=%s", script);
                const bool written = foreign_test_write(script, scripts[i], strlen(scripts[i]));
                foreign_test_expect(tally, written, "write the scripted .eh_frame_hdr fixture", names[i]);
                char* arguments[] = {
                    files->objects[FOREIGN_DRIVER_TEST_SCRIPT_UNWIND],
                    joined,
                };
                const String8 bytes = written ? foreign_driver_test_invoke(tally, directory, names[i], "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena)
                                              : (String8){ 0 };
                const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
                Elf64_Sym helper;
                Elf64_Sym start;
                const bool found = table.valid && foreign_driver_symbols_find(&table, "helper", &helper) == 1 && foreign_driver_symbols_find(&table, "_start", &start) == 1;
                const uint64_t locations[] = {
                    found ? helper.st_value : 0,
                    found ? start.st_value : 0,
                };
                foreign_test_expect(tally, found && helper.st_value < start.st_value && foreign_driver_test_eh_frame_hdr(bytes, locations, 2),
                                    "a scripted link indexes its FDEs in .eh_frame_hdr under PT_GNU_EH_FRAME", names[i]);
                if (i == 1)
                {
                    char* suppressed[] = {
                        (char*)"--no-eh-frame-hdr",
                        files->objects[FOREIGN_DRIVER_TEST_SCRIPT_UNWIND],
                        joined,
                    };
                    const String8 without = written ? foreign_driver_test_invoke(tally, directory, "script_eh_frame_hdr_suppressed", "-o", suppressed,
                                                                                 BUSTER_ARRAY_LENGTH(suppressed), true, 42, arena)
                                                    : (String8){ 0 };
                    const ExecutableTestImage image = executable_test_image_of(without, ET_EXEC);
                    foreign_test_expect(tally,
                                        image.valid && executable_test_section(&image, ".eh_frame_hdr") == 0 && executable_test_segment(&image, PT_GNU_EH_FRAME) == 0,
                                        "--no-eh-frame-hdr leaves a scripted link without .eh_frame_hdr", "script_eh_frame_hdr_suppressed");
                }
            }
        }
        {
            // -b binary (#5034): the blob is embedded as a synthetic object whose _binary_ symbols carry its
            // size absolute and its bounds in .data; an unknown format is refused by name.
            ForeignTestPath blob;
            snprintf(blob, sizeof(blob), "%s/fdriver_blob.bin", directory);
            static const char blob_bytes[] = "AB\0\1hello";
            const bool written = foreign_test_write(blob, blob_bytes, sizeof(blob_bytes) - 1);
            foreign_test_expect(tally, written, "write binary-embed fixture", 0);
            if (written)
            {
                ForeignTestPath library;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(library, sizeof(library), "%s/fdriver_blob.so", directory);
                snprintf(output, sizeof(output), "%s/fdriver_blob.out", directory);
                snprintf(errors, sizeof(errors), "%s/fdriver_blob.err", directory);
                char* arguments[] = {
                    (char*)"/proc/self/exe",
                    (char*)"link-foreign",
                    (char*)"-shared",
                    (char*)"-b",
                    (char*)"binary",
                    (char*)"-o",
                    library,
                    blob,
                    0,
                };
                const bool linked = test_run(arguments, output, errors) == 0;
                const String8 bytes = linked ? foreign_test_read(arena, library) : (String8){ 0 };
                const ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
                const Elf64_Shdr* dynsym = image.valid ? executable_test_section(&image, ".dynsym") : 0;
                const Elf64_Shdr* dynstr = image.valid ? executable_test_section(&image, ".dynstr") : 0;
                const uint64_t count = dynsym != 0 && dynsym->sh_entsize == sizeof(Elf64_Sym) ? dynsym->sh_size / sizeof(Elf64_Sym) : 0;
                bool start = false;
                bool size = false;
                for (uint64_t i = 0; dynstr != 0 && i < count; i += 1)
                {
                    Elf64_Sym symbol;
                    memcpy(&symbol, bytes.pointer + dynsym->sh_offset + i * sizeof(symbol), sizeof(symbol));
                    const char* text = symbol.st_name < dynstr->sh_size ? bytes.pointer + dynstr->sh_offset + symbol.st_name : "";
                    const uint64_t length = strlen(text);
                    const uint64_t start_suffix = strlen("_fdriver_blob_bin_start");
                    const uint64_t size_suffix = strlen("_fdriver_blob_bin_size");
                    start = start || (length >= start_suffix && strcmp(text + length - start_suffix, "_fdriver_blob_bin_start") == 0);
                    size = size || (length >= size_suffix && strcmp(text + length - size_suffix, "_fdriver_blob_bin_size") == 0 && symbol.st_shndx == SHN_ABS &&
                                    symbol.st_value == sizeof(blob_bytes) - 1);
                }
                foreign_test_expect(tally, linked && start && size,
                                    "-b binary embeds the blob with _binary_ start and absolute size symbols", "binary_embed");
                char* bad[] = {
                    (char*)"-b",
                    (char*)"nosuchformat",
                    blob,
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "binary_bad_format", bad, BUSTER_ARRAY_LENGTH(bad), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "invalid input option: -b"),
                                    "an unknown -b format is refused by name", diagnostic.pointer);
            }
        }

        {
            // -b binary (#5034): the blob is embedded as a synthetic object whose _binary_ symbols carry its
            // size absolute and its bounds in .data; an unknown format is refused by name.
            ForeignTestPath blob;
            snprintf(blob, sizeof(blob), "%s/fdriver_blob.bin", directory);
            static const char blob_bytes[] = "AB\0\1hello";
            const bool written = foreign_test_write(blob, blob_bytes, sizeof(blob_bytes) - 1);
            foreign_test_expect(tally, written, "write binary-embed fixture", 0);
            if (written)
            {
                ForeignTestPath library;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(library, sizeof(library), "%s/fdriver_blob.so", directory);
                snprintf(output, sizeof(output), "%s/fdriver_blob.out", directory);
                snprintf(errors, sizeof(errors), "%s/fdriver_blob.err", directory);
                char* arguments[] = {
                    (char*)"/proc/self/exe",
                    (char*)"link-foreign",
                    (char*)"-shared",
                    (char*)"-b",
                    (char*)"binary",
                    (char*)"-o",
                    library,
                    blob,
                    0,
                };
                const bool linked = test_run(arguments, output, errors) == 0;
                const String8 bytes = linked ? foreign_test_read(arena, library) : (String8){ 0 };
                const ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
                const Elf64_Shdr* dynsym = image.valid ? executable_test_section(&image, ".dynsym") : 0;
                const Elf64_Shdr* dynstr = image.valid ? executable_test_section(&image, ".dynstr") : 0;
                const uint64_t count = dynsym != 0 && dynsym->sh_entsize == sizeof(Elf64_Sym) ? dynsym->sh_size / sizeof(Elf64_Sym) : 0;
                bool start = false;
                bool size = false;
                for (uint64_t i = 0; dynstr != 0 && i < count; i += 1)
                {
                    Elf64_Sym symbol;
                    memcpy(&symbol, bytes.pointer + dynsym->sh_offset + i * sizeof(symbol), sizeof(symbol));
                    const char* text = symbol.st_name < dynstr->sh_size ? bytes.pointer + dynstr->sh_offset + symbol.st_name : "";
                    const uint64_t length = strlen(text);
                    const uint64_t start_suffix = strlen("_fdriver_blob_bin_start");
                    const uint64_t size_suffix = strlen("_fdriver_blob_bin_size");
                    start = start || (length >= start_suffix && strcmp(text + length - start_suffix, "_fdriver_blob_bin_start") == 0);
                    size = size || (length >= size_suffix && strcmp(text + length - size_suffix, "_fdriver_blob_bin_size") == 0 && symbol.st_shndx == SHN_ABS &&
                                    symbol.st_value == sizeof(blob_bytes) - 1);
                }
                foreign_test_expect(tally, linked && start && size,
                                    "-b binary embeds the blob with _binary_ start and absolute size symbols", "binary_embed");
                char* bad[] = {
                    (char*)"-b",
                    (char*)"nosuchformat",
                    blob,
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "binary_bad_format", bad, BUSTER_ARRAY_LENGTH(bad), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "invalid input option: -b"),
                                    "an unknown -b format is refused by name", diagnostic.pointer);
            }
        }

        // A linker script (#4963): its layout, assignments and entry are honored for a static executable alone.
        ForeignTestPath script_path;
        ForeignTestPath bad_script_path;
        ForeignTestPath assert_script_path;
        ForeignTestPath sort_script_path;
        snprintf(script_path, sizeof(script_path), "%s/fdriver_script.lds", directory);
        snprintf(bad_script_path, sizeof(bad_script_path), "%s/fdriver_bad_script.lds", directory);
        snprintf(assert_script_path, sizeof(assert_script_path), "%s/fdriver_assert_script.lds", directory);
        snprintf(sort_script_path, sizeof(sort_script_path), "%s/fdriver_sort_script.lds", directory);
        static const char script_bytes[] = "ENTRY(_start)\nSECTIONS { . = 0x400000; .text : AT(0x400000) { _text = .; *(.text) *(.text.start) } marker = 0x1234; }\n";
        static const char bad_script_bytes[] = "SECTIONS { .text : { *(.text) }\n";
        static const char assert_script_bytes[] = "ENTRY(_start)\nSECTIONS { . = 0x400000; .text : AT(0x400000) { *(.text) *(.text.start) } . = ASSERT(1 == 2, \"nope\"); }\n";
        static const char sort_script_bytes[] =
            "ENTRY(_start)\nSECTIONS { . = 0x400000; .text : AT(0x400000) { *(.text) *(.text.start) *(SORT_BY_ALIGNMENT(.hot.*)) } }\n";
        const bool script_ready = foreign_test_write(script_path, script_bytes, sizeof(script_bytes)) &&
                                  foreign_test_write(bad_script_path, bad_script_bytes, sizeof(bad_script_bytes)) &&
                                  foreign_test_write(assert_script_path, assert_script_bytes, sizeof(assert_script_bytes)) &&
                                  foreign_test_write(sort_script_path, sort_script_bytes, sizeof(sort_script_bytes));
        foreign_test_expect(tally, script_ready, "write linker-script fixtures", 0);
        if (script_ready)
        {
            char joined_script[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            char bad_joined_script[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            char assert_joined_script[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            char sort_joined_script[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
            snprintf(joined_script, sizeof(joined_script), "--script=%s", script_path);
            snprintf(bad_joined_script, sizeof(bad_joined_script), "--script=%s", bad_script_path);
            snprintf(assert_joined_script, sizeof(assert_joined_script), "--script=%s", assert_script_path);
            snprintf(sort_joined_script, sizeof(sort_joined_script), "--script=%s", sort_script_path);
            {
                char* arguments[] = {
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    joined_script,
                };
                const String8 bytes = foreign_driver_test_invoke(tally, directory, "scripted_static", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
                Elf64_Sym marker;
                Elf64_Sym text;
                Elf64_Shdr text_section;
                // _text is assigned inside .text: GNU ld's symtab holds it in that section, not absolute, at .text's own
                // address (its value stays absolute beside the section index, as nm reads it).
                const uint32_t text_index = foreign_driver_symbols_section(&table.image, ".text", &text_section);
                foreign_test_expect(tally, table.valid && foreign_driver_symbols_find(&table, "marker", &marker) == 1 && marker.st_value == 0x1234 &&
                                               foreign_driver_symbols_find(&table, "_text", &text) == 1 && text_index != 0 && text_index != UINT32_MAX &&
                                               text.st_shndx == text_index && text.st_value == text_section.sh_addr,
                                    "a scripted layout honors its assignments", "scripted_static");
            }
            {
                char* arguments[] = {
                    files->objects[FOREIGN_DRIVER_TEST_SCRIPT_SORT],
                    sort_joined_script,
                };
                const String8 bytes = foreign_driver_test_invoke(tally, directory, "scripted_sort", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
                Elf64_Sym hot_a;
                Elf64_Sym hot_b;
                // Equal alignments keep input order under SORT_BY_ALIGNMENT, as GNU ld leaves them: .hot.b precedes .hot.a.
                foreign_test_expect(tally, table.valid && foreign_driver_symbols_find(&table, "hot_a", &hot_a) == 1 &&
                                               foreign_driver_symbols_find(&table, "hot_b", &hot_b) == 1 && hot_b.st_value < hot_a.st_value,
                                    "a scripted SORT_BY_ALIGNMENT keeps input order on a tie", "scripted_sort");
            }
            {
                // The default script's expressions (#5053): SIZEOF_HEADERS, SEGMENT_START, CONSTANT, DEFINED, and
                // PROVIDE/HIDDEN at SECTIONS level and inside an output section, and a shift by more than 63.
                ForeignTestPath expr_path;
                snprintf(expr_path, sizeof(expr_path), "%s/fdriver_expr_script.lds", directory);
                static const char expr_bytes[] =
                    "ENTRY(_start)\nSECTIONS { . = SEGMENT_START(\"text-segment\", 0x400000) + SIZEOF_HEADERS; .text : AT(0x400000) { _text = .; "
                    "PROVIDE(provided_in = .); *(.text) *(.text.start) } marker = 0x1234; PROVIDE(foo = .); HIDDEN(hidden_v = .); "
                    "_end_val = DEFINED(marker) ? marker : 0; _missing_val = DEFINED(nosuch_symbol) ? 1 : 7; . = ALIGN(CONSTANT(MAXPAGESIZE)); "
                    "_shifted = (1 << 65) + (8 >> 67); }\n";
                foreign_test_expect(tally, foreign_test_write(expr_path, expr_bytes, sizeof(expr_bytes)), "write expression script fixture", 0);
                char joined_expr[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
                snprintf(joined_expr, sizeof(joined_expr), "--script=%s", expr_path);
                char* arguments[] = {
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    joined_expr,
                };
                const String8 bytes = foreign_driver_test_invoke(tally, directory, "scripted_exprs", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
                const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
                Elf64_Sym end_val;
                Elf64_Sym missing_val;
                Elf64_Sym shifted;
                Elf64_Sym hidden_v;
                Elf64_Sym text_sym;
                Elf64_Shdr text_section;
                const uint32_t text_index = foreign_driver_symbols_section(&table.image, ".text", &text_section);
                foreign_test_expect(tally, table.valid && foreign_driver_symbols_find(&table, "_end_val", &end_val) == 1 && end_val.st_value == 0x1234 &&
                                               foreign_driver_symbols_find(&table, "_missing_val", &missing_val) == 1 && missing_val.st_value == 7 &&
                                               foreign_driver_symbols_find(&table, "_shifted", &shifted) == 1 && shifted.st_value == 3 &&
                                               foreign_driver_symbols_find(&table, "hidden_v", &hidden_v) == 1 &&
                                               hidden_v.st_other == STV_HIDDEN &&
                                               foreign_driver_symbols_find(&table, "_text", &text_sym) == 1 && text_index != 0 && text_index != UINT32_MAX &&
                                               text_sym.st_shndx == text_index && text_sym.st_value == text_section.sh_addr,
                                    "SIZEOF_HEADERS/SEGMENT_START/DEFINED/HIDDEN in a default-script-shaped layout", "scripted_exprs");
            }
            {
                char* arguments[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    joined_script,
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "scripted_pie", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "only for a static executable"),
                                    "a linker script is refused for a dynamic executable", diagnostic.pointer);
            }
            {
                char* arguments[] = {
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    bad_joined_script,
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "scripted_syntax", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "syntax error in linker script"),
                                    "a malformed linker script is refused by file and line", diagnostic.pointer);
            }
            {
                char* arguments[] = {
                    files->objects[FOREIGN_DRIVER_TEST_START],
                    assert_joined_script,
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "scripted_assert", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "executable writing failed"),
                                    "a false script ASSERT fails the link", diagnostic.pointer);
            }
        }
    }
}

// A static input may define __tls_get_addr as an ordinary function. Its unwind/debug references, direct calls,
// address and non-relaxable GOT slot must survive, while genuine GD/LD sequences still relax, even beside those
// calls, through the PLT and GOT forms (the GOT form's call follows a TLSLD access's relaxation). The original
// freestanding TLS entry installs its own one-word TLS block and TCB, without a C runtime.
static void foreign_driver_test_tls_definition(ForeignTestTally* tally, const char* directory, ForeignDriverTestFiles* files, Arena* arena, bool cross_check, String8 interpreter, const ForeignTestSystem* system)
{
    static const ForeignDriverTestSource sources[] = {
        {
            .name = "fdriver_tls_definition",
            .text = "void *__tls_get_addr(unsigned long *pair) { return pair; }\n",
        },
        {
            .name = "fdriver_tls_call",
            .text = ".text\n.globl _start\n.type _start,@function\n_start:\n"
                    "call driver_tls_ordinary\nmov %eax,%edi\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
                    ".globl driver_tls_ordinary\n.type driver_tls_ordinary,@function\ndriver_tls_ordinary:\n"
                    "sub $8,%rsp\nlea driver_tls_pair(%rip),%rdi\ncall __tls_get_addr@PLT\n"
                    "lea driver_tls_pair(%rip),%rdi\ncmp %rdi,%rax\njne 1f\n"
                    "xor %eax,%eax\nadd __tls_get_addr@GOTPCREL(%rip),%rax\n"
                    "lea __tls_get_addr(%rip),%rcx\ncmp %rcx,%rax\njne 1f\n"
                    "call *%rax\nlea driver_tls_pair(%rip),%rdi\ncmp %rdi,%rax\njne 1f\n"
                    "mov $42,%eax\njmp 2f\n1: mov $1,%eax\n2: add $8,%rsp\nret\n.size driver_tls_ordinary,.-driver_tls_ordinary\n"
                    ".data\n.balign 8\ndriver_tls_pair:\n.quad 17,19\n.section .note.GNU-stack,\"\",@progbits\n",
        },
        {
            .name = "fdriver_tls_access",
            .text = ".text\n.globl driver_tls_entry\n.type driver_tls_entry,@function\ndriver_tls_entry:\n"
                    "call driver_tls_ordinary\ncmp $42,%eax\njne 1f\n"
                    "lea driver_tls_tcb(%rip),%rsi\nmov %rsi,(%rsi)\nmov $0x1002,%edi\nmov $158,%eax\nsyscall\n"
                    "test %eax,%eax\njne 1f\n"
                    "data16 lea driver_tls_value@TLSGD(%rip),%rdi\n.value 0x6666\nrex64 call __tls_get_addr@PLT\n"
                    "cmpq $41,(%rax)\njne 1f\n"
                    "lea driver_tls_value@TLSLD(%rip),%rdi\ncall *__tls_get_addr@GOTPCREL(%rip)\n"
                    "cmpq $41,driver_tls_value@DTPOFF(%rax)\njne 1f\n"
                    "mov $42,%edi\njmp 2f\n1: mov $1,%edi\n2: mov $60,%eax\nsyscall\n.size driver_tls_entry,.-driver_tls_entry\n"
                    ".section .tdata,\"awT\",@progbits\n.balign 8\n.type driver_tls_value,@tls_object\ndriver_tls_value:\n.quad 41\n.size driver_tls_value,8\n"
                    ".data\n.balign 8\n.quad 41\ndriver_tls_tcb:\n.quad 0\n.section .note.GNU-stack,\"\",@progbits\n",
        },
        {
            .name = "fdriver_tls_import",
            .text = ".text\n.globl _start\n.type _start,@function\n_start:\n"
                    "lea driver_tls_tcb(%rip),%rsi\nmov %rsi,(%rsi)\nmov $0x1002,%edi\nmov $158,%eax\nsyscall\n"
                    "test %eax,%eax\njne 1f\n"
                    "data16 lea driver_tls_value@TLSGD(%rip),%rdi\n.value 0x6666\nrex64 call __tls_get_addr@PLT\n"
                    "cmpq $41,(%rax)\njne 1f\n"
                    "lea driver_tls_value@TLSLD(%rip),%rdi\ncall __tls_get_addr@PLT\n"
                    "cmpq $41,driver_tls_value@DTPOFF(%rax)\njne 1f\n"
                    "mov $42,%edi\njmp 2f\n1: mov $1,%edi\n2: mov $60,%eax\nsyscall\n.size _start,.-_start\n"
                    ".section .tdata,\"awT\",@progbits\n.balign 8\n.type driver_tls_value,@tls_object\ndriver_tls_value:\n"
                    ".quad 41\n.size driver_tls_value,8\n"
                    ".data\n.balign 8\ndriver_tls_tcb:\n.quad 0\n.section .note.GNU-stack,\"\",@progbits\n",
        },
    };
    static const char* const linkers[] = {
        "ld.bfd",
        "ld.lld",
    };
    const uint64_t saved = arena->length;
    for (uint32_t debug = 0; debug < 2; debug += 1)
    {
        ForeignTestPath objects[BUSTER_ARRAY_LENGTH(sources)];
        bool ready = true;
        for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(sources); f += 1)
        {
            ForeignTestPath source;
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(source, sizeof(source), "%s/%s.%s", directory, sources[f].name, f == 0 ? "c" : "S");
            snprintf(objects[f], sizeof(objects[f]), "%s/%s_%u.o", directory, sources[f].name, debug);
            snprintf(output, sizeof(output), "%s/%s_%u_compile.out", directory, sources[f].name, debug);
            snprintf(errors, sizeof(errors), "%s/%s_%u_compile.err", directory, sources[f].name, debug);
            char* arguments[] = {
                (char*)BUSTER_TEST_CC,
                (char*)"-c",
                (char*)"-fPIC",
                (char*)"-fno-stack-protector",
                (char*)(debug != 0 ? "-g" : "-g0"),
                source,
                (char*)"-o",
                objects[f],
                0,
            };
            const bool made = foreign_test_write(source, sources[f].text, strlen(sources[f].text)) && test_run(arguments, output, errors) == 0;
            foreign_test_expect(tally, made, "compile defined TLS helper fixture", sources[f].name);
            ready = ready && made;
        }
        for (uint32_t fixture = 0; ready && fixture < 3; fixture += 1)
        {
            char* inputs[3];
            const uint32_t count = fixture == 2 ? 3 : 2;
            inputs[0] = fixture == 0 ? files->objects[FOREIGN_DRIVER_TEST_START] : objects[1];
            inputs[1] = objects[0];
            inputs[2] = objects[2];
            const char* entry = fixture == 2 ? "driver_tls_entry" : "_start";
            String8 reference = { 0 };
            for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
            {
                char name[96];
                char lanes[16];
                snprintf(name, sizeof(name), "tls_definition_%u_%u_%u", debug, fixture, foreign_test_lanes[l]);
                snprintf(lanes, sizeof(lanes), "%u", foreign_test_lanes[l]);
                char* arguments[16];
                memcpy(arguments, inputs, count * sizeof(*arguments));
                uint32_t used = count;
                arguments[used++] = (char*)"-static";
                arguments[used++] = (char*)"-e";
                arguments[used++] = (char*)entry;
                arguments[used++] = (char*)"--lanes";
                arguments[used++] = lanes;
                const String8 bytes = foreign_driver_test_invoke(tally, directory, name, "-o", arguments, used, true, 42, arena);
                foreign_driver_test_structure(tally, bytes, ET_EXEC, (String8){ 0 }, name);
                if (l == 0)
                {
                    reference = bytes;
                }
                else
                {
                    foreign_test_expect(tally, foreign_driver_test_same(reference, bytes), "defined TLS helper output agrees across lanes", name);
                }
            }
            for (uint32_t linker = 0; cross_check && linker < BUSTER_ARRAY_LENGTH(linkers); linker += 1)
            {
                ForeignTestPath executable;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(executable, sizeof(executable), "%s/fdriver_tls_oracle_%u_%u_%u", directory, debug, fixture, linker);
                snprintf(output, sizeof(output), "%s/fdriver_tls_oracle_%u_%u_%u.out", directory, debug, fixture, linker);
                snprintf(errors, sizeof(errors), "%s/fdriver_tls_oracle_%u_%u_%u.err", directory, debug, fixture, linker);
                char* arguments[] = {
                    (char*)linkers[linker],
                    (char*)"-static",
                    (char*)"-e",
                    (char*)entry,
                    (char*)"-o",
                    executable,
                    inputs[0],
                    inputs[1],
                    fixture == 2 ? inputs[2] : 0,
                    0,
                };
                const bool linked = test_run(arguments, output, errors) == 0;
                foreign_test_expect(tally, linked, "reference linker accepts defined TLS helper", linkers[linker]);
                if (linked)
                {
                    foreign_test_expect(tally, foreign_driver_test_run(directory, executable, output, errors, arena) == 42,
                                        "reference defined TLS helper and relaxed accesses return expected status", linkers[linker]);
                }
            }
        }
        // The access object alone as a dynamic PIE, its __tls_get_addr an import the relaxation consumes
        // (#4986): through the lanes/GC conversion its dynamic tls_get_addr must remap with the symbols, or
        // no access's call is consumed and the writer refuses the link.
        foreign_test_expect(tally, system->found, "find system CRT inputs for TLS import case", 0);
        for (uint32_t l = 1; system->found && l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
        {
            char name[96];
            char lanes[16];
            snprintf(name, sizeof(name), "tls_import_%u_%u", debug, foreign_test_lanes[l]);
            snprintf(lanes, sizeof(lanes), "%u", foreign_test_lanes[l]);
            ForeignTestPath executable;
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(executable, sizeof(executable), "%s/fdriver_%s", directory, name);
            snprintf(output, sizeof(output), "%s/fdriver_%s.out", directory, name);
            snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
            char* arguments[] = {
                (char*)"/proc/self/exe",
                (char*)"link-foreign",
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                objects[3],
                (char*)system->directories[0],
                (char*)system->directories[1],
                (char*)system->directories[2],
                (char*)"-lc",
                (char*)"--lanes",
                lanes,
                (char*)"-o",
                executable,
                0,
            };
            const int status = test_run(arguments, output, errors);
            foreign_test_expect(tally, status == 0, "dynamic PIE relaxes imported __tls_get_addr accesses (link only; the fake TCB cannot run them)", name);
            if (status == 0)
            {
                foreign_driver_test_structure(tally, foreign_test_read(arena, executable), ET_DYN, interpreter, name);
            }
        }
    }
    arena_pop_to(arena, saved);
}

// A command with no path can finish even when it has fewer bytes than the path table would need.
static void foreign_driver_test_runpath_storage(ForeignTestTally* tally)
{
    String8 storage[2];
    Arena arena = { .base = (uint8_t*)storage, .capacity = sizeof(storage) - 1 };
    LinkerOptions options = { 0 };
    char* arguments[] = { (char*)"--disable-new-dtags", (char*)"-rpath", (char*)"" };
    int index = 0;
    const LinkerOption tags = linker_options_read(BUSTER_ARRAY_LENGTH(arguments), arguments, &index);
    const bool flags = linker_options_parse(&options, &tags, BUSTER_ARRAY_LENGTH(arguments), arguments, &index, &arena);
    const bool empty = flags && linker_options_finish(&options, &arena);
    foreign_test_expect(tally, empty && options.old_dtags && options.runpath.pointer == NULL && arena.length == 0,
                        "no RUNPATH uses no path storage", 0);

    index = 1;
    const LinkerOption runpath = linker_options_read(BUSTER_ARRAY_LENGTH(arguments), arguments, &index);
    const bool path = !linker_options_lacks_value(&runpath) && linker_options_parse(&options, &runpath, BUSTER_ARRAY_LENGTH(arguments), arguments, &index, &arena);
    foreign_test_expect(tally, path && index == 2 && options.resource && options.paths == NULL && options.path_count == 0 &&
                        arena.length == 0 && !linker_options_finish(&options, &arena), "first empty RUNPATH requires the component table", 0);
}

typedef struct ForeignDriverDynsymMatch ForeignDriverDynsymMatch;
struct ForeignDriverDynsymMatch
{
    Elf64_Sym symbol;
    uint16_t version;
    uint32_t index;
};

// Entries named `name` in a dynamic image's .dynsym, up to `capacity` copied to `matches`, with their .gnu.version
// entries (VER_NDX_GLOBAL without one): how many the table has. `type` is its ELF type (ET_EXEC or ET_DYN).
static uint32_t foreign_driver_test_dynsym_matches(String8 bytes, uint16_t type, const char* name, ForeignDriverDynsymMatch* matches, uint32_t capacity)
{
    const ExecutableTestImage image = executable_test_image_of(bytes, type);
    const Elf64_Shdr* dynsym = image.valid ? executable_test_section(&image, ".dynsym") : 0;
    const Elf64_Shdr* dynstr = image.valid ? executable_test_section(&image, ".dynstr") : 0;
    const Elf64_Shdr* versym = image.valid ? executable_test_section(&image, ".gnu.version") : 0;
    const bool table = dynsym != 0 && dynstr != 0 && dynsym->sh_entsize == sizeof(Elf64_Sym) && dynsym->sh_offset <= bytes.length &&
                       dynsym->sh_size <= bytes.length - dynsym->sh_offset && dynstr->sh_offset <= bytes.length &&
                       dynstr->sh_size <= bytes.length - dynstr->sh_offset;
    const uint64_t count = table ? dynsym->sh_size / sizeof(Elf64_Sym) : 0;
    const bool versions = table && versym != 0 && versym->sh_entsize == sizeof(Elf64_Half) && versym->sh_offset <= bytes.length &&
                          versym->sh_size <= bytes.length - versym->sh_offset && versym->sh_size / sizeof(Elf64_Half) >= count;
    uint32_t found = 0;
    for (uint64_t i = 0; table && i < count; i += 1)
    {
        Elf64_Sym symbol;
        memcpy(&symbol, bytes.pointer + dynsym->sh_offset + i * sizeof(symbol), sizeof(symbol));
        if (symbol.st_name < dynstr->sh_size && bytes.pointer[dynstr->sh_offset + symbol.st_name] != 0 &&
            strcmp(bytes.pointer + dynstr->sh_offset + symbol.st_name, name) == 0)
        {
            uint16_t version = VER_NDX_GLOBAL;
            if (versions)
            {
                memcpy(&version, bytes.pointer + versym->sh_offset + i * sizeof(version), sizeof(version));
            }
            if (matches != 0 && found < capacity)
            {
                matches[found].symbol = symbol;
                matches[found].version = version;
                matches[found].index = (uint32_t)i;
            }
            found += 1;
        }
    }
    return found;
}

// Whether `bytes`' .rela.dyn holds a relocation of `rtype` against `symbol` (UINT32_MAX for any), and with `check_addend`
// an addend equal to `addend`.
static bool foreign_driver_test_rela_dyn_has(String8 bytes, uint16_t type, uint32_t rtype, uint32_t symbol, bool check_addend, int64_t addend)
{
    const ExecutableTestImage image = executable_test_image_of(bytes, type);
    const Elf64_Shdr* rela = image.valid ? executable_test_section(&image, ".rela.dyn") : 0;
    const bool table = rela != 0 && rela->sh_entsize == sizeof(Elf64_Rela) && rela->sh_offset <= bytes.length && rela->sh_size <= bytes.length - rela->sh_offset;
    const uint64_t count = table ? rela->sh_size / sizeof(Elf64_Rela) : 0;
    bool found = false;
    for (uint64_t i = 0; table && !found && i < count; i += 1)
    {
        Elf64_Rela relocation;
        memcpy(&relocation, bytes.pointer + rela->sh_offset + i * sizeof(relocation), sizeof(relocation));
        found = ELF64_R_TYPE(relocation.r_info) == rtype && (symbol == UINT32_MAX || ELF64_R_SYM(relocation.r_info) == symbol) &&
                (!check_addend || relocation.r_addend == addend);
    }
    return found;
}

// Whether `bytes`' .eh_frame_hdr indexes an FDE whose initial location is `location`: version 1, GNU ld's encodings,
// a pointer to .eh_frame, and every table entry an FDE inside it.
static bool foreign_driver_test_eh_frame_hdr_indexes(String8 bytes, uint16_t type, uint64_t location)
{
    const ExecutableTestImage image = executable_test_image_of(bytes, type);
    const Elf64_Shdr* header = image.valid ? executable_test_section(&image, ".eh_frame_hdr") : 0;
    const Elf64_Shdr* frames = image.valid ? executable_test_section(&image, ".eh_frame") : 0;
    const Elf64_Phdr* segment = image.valid ? executable_test_segment(&image, PT_GNU_EH_FRAME) : 0;
    bool result = header != 0 && frames != 0 && segment != 0 && header->sh_type == SHT_PROGBITS && header->sh_offset <= bytes.length &&
                  header->sh_size <= bytes.length - header->sh_offset && header->sh_size >= 12 && frames->sh_offset <= bytes.length &&
                  frames->sh_size <= bytes.length - frames->sh_offset && segment->p_vaddr == header->sh_addr && segment->p_offset == header->sh_offset &&
                  segment->p_filesz == header->sh_size && segment->p_memsz == header->sh_size;
    const uint8_t* table = result ? (const uint8_t*)bytes.pointer + header->sh_offset : 0;
    int32_t pointer = 0;
    uint32_t entries = 0;
    if (result)
    {
        memcpy(&pointer, table + 4, sizeof(pointer));
        memcpy(&entries, table + 8, sizeof(entries));
        result = table[0] == 1 && table[1] == 0x1b && table[2] == 0x03 && table[3] == 0x3b &&
                 header->sh_addr + 4 + (uint64_t)(int64_t)pointer == frames->sh_addr && entries != 0 &&
                 header->sh_size >= 12 + 8 * (uint64_t)entries;
    }
    bool found = false;
    for (uint32_t i = 0; result && i < entries; i += 1)
    {
        int32_t initial = 0;
        int32_t fde = 0;
        memcpy(&initial, table + 12 + 8 * (uint64_t)i, sizeof(initial));
        memcpy(&fde, table + 16 + 8 * (uint64_t)i, sizeof(fde));
        const uint64_t fde_address = header->sh_addr + (uint64_t)(int64_t)fde;
        result = fde_address >= frames->sh_addr && fde_address + 4 <= frames->sh_addr + frames->sh_size;
        found = found || (uint64_t)(int64_t)(header->sh_addr + (uint64_t)(int64_t)initial) == location;
    }
    return result && found;
}

// Whether the function named `name` in `bytes` starts with `needle` somewhere in its first `limit` bytes.
static bool foreign_driver_test_symbol_contains(String8 bytes, uint16_t type, const char* name, const uint8_t* needle, uint64_t needle_length, uint64_t limit)
{
    ForeignDriverSymbolsTable symbols = foreign_driver_symbols_table(bytes);
    Elf64_Sym symbol;
    const uint32_t found = foreign_driver_symbols_find(&symbols, name, &symbol);
    const ExecutableTestImage image = executable_test_image_of(bytes, type);
    const Elf64_Shdr* text = image.valid ? executable_test_section(&image, ".text") : 0;
    const bool inside = found != 0 && text != 0 && symbol.st_value >= text->sh_addr &&
                        symbol.st_value - text->sh_addr < text->sh_size && text->sh_offset <= bytes.length &&
                        text->sh_size <= bytes.length - text->sh_offset;
    const uint64_t span = symbol.st_size != 0 && symbol.st_size < limit ? symbol.st_size : limit;
    bool result = false;
    if (inside && span >= needle_length && symbol.st_value - text->sh_addr + span <= text->sh_size)
    {
        const uint8_t* start = (const uint8_t*)bytes.pointer + text->sh_offset + (symbol.st_value - text->sh_addr);
        for (uint64_t at = 0; !result && at + needle_length <= span; at += 1)
        {
            result = memcmp(start + at, needle, needle_length) == 0;
        }
    }
    return result;
}

// Compiles `text` into `object` with clang and the `flags`, writing the source to `source`.
static bool foreign_driver_test_compile_c(ForeignTestTally* tally, const char* what, const char* source, const char* object, const char* text,
                                          const char* const* flags, uint32_t flag_count)
{
    char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    char errors[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    snprintf(output, sizeof(output), "%s.compile.out", object);
    snprintf(errors, sizeof(errors), "%s.compile.err", object);
    char* arguments[24];
    uint32_t count = 0;
    const bool room = flag_count <= 16;
    arguments[count++] = (char*)BUSTER_TEST_CC;
    arguments[count++] = (char*)"-c";
    for (uint32_t i = 0; i < flag_count && count < 20; i += 1)
    {
        arguments[count++] = (char*)flags[i];
    }
    arguments[count++] = (char*)source;
    arguments[count++] = (char*)"-o";
    arguments[count++] = (char*)object;
    arguments[count] = 0;
    const bool made = room && foreign_test_write(source, text, strlen(text)) && test_run(arguments, output, errors) == 0;
    foreign_test_expect(tally, made, what, source);
    return made;
}

// Links a shared library from `inputs` with the foreign driver's raw command.
static bool foreign_driver_test_link_shared(ForeignTestTally* tally, const char* directory, const char* name, const char* library, char* const* inputs,
                                            uint32_t input_count)
{
    char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    char errors[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    snprintf(output, sizeof(output), "%s/fdriver_%s.out", directory, name);
    snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
    char* arguments[32];
    uint32_t count = 0;
    const bool room = input_count <= 24;
    arguments[count++] = (char*)"/proc/self/exe";
    arguments[count++] = (char*)"link-foreign";
    arguments[count++] = (char*)"-shared";
    arguments[count++] = (char*)"-o";
    arguments[count++] = (char*)library;
    for (uint32_t i = 0; i < input_count && count < 30; i += 1)
    {
        arguments[count++] = inputs[i];
    }
    arguments[count] = 0;
    const bool linked = room && test_run(arguments, output, errors) == 0;
    foreign_test_expect(tally, linked, "link issue shared library", name);
    return linked;
}

// Which of `names` a library exports, in their order and each with its version, as "one@@V1 two ", from .dynsym,
// .gnu.version and .gnu.version_d.
static void foreign_driver_test_exports(String8 bytes, const char* const* names, uint32_t count, bool sizes, char* text, uint64_t capacity)
{
    const DynamicTestImage image = dynamic_test_image(bytes);
    const Elf64_Shdr* table = dynamic_test_section(&image, ".dynsym");
    const Elf64_Shdr* strings = dynamic_test_section(&image, ".dynstr");
    const Elf64_Shdr* definitions = dynamic_test_section(&image, ".gnu.version_d");
    const Elf64_Sym* symbols = (const Elf64_Sym*)dynamic_test_bytes(&image, table);
    const char* text_of = (const char*)dynamic_test_bytes(&image, strings);
    const Elf64_Half* versions = (const Elf64_Half*)dynamic_test_bytes(&image, dynamic_test_section(&image, ".gnu.version"));
    text[0] = 0;
    for (uint32_t n = 0; symbols != 0 && text_of != 0 && n < count; n += 1)
    {
        for (uint64_t i = 1; i < table->sh_size / sizeof(Elf64_Sym); i += 1)
        {
            if (symbols[i].st_shndx != SHN_UNDEF && strcmp(text_of + symbols[i].st_name, names[n]) == 0)
            {
                const Elf64_Half version = versions != 0 ? versions[i] : VER_NDX_GLOBAL;
                const char* named = "";
                uint64_t offset = 0;
                for (uint32_t d = 0; definitions != 0 && d < definitions->sh_info; d += 1)
                {
                    const Elf64_Verdef* definition = (const Elf64_Verdef*)(dynamic_test_bytes(&image, definitions) + offset);
                    const Elf64_Verdaux* name = (const Elf64_Verdaux*)((const char*)definition + definition->vd_aux);
                    named = definition->vd_ndx == (version & 0x7fff) && version > VER_NDX_GLOBAL ? text_of + name->vda_name : named;
                    offset += definition->vd_next;
                }
                const uint64_t used = strlen(text);
                char size[32] = "";
                snprintf(size, sizes ? sizeof(size) : 1, " of %u", (uint32_t)symbols[i].st_size);
                snprintf(text + used, capacity - used, "%s%s%s%s ", names[n], named[0] == 0 ? "" : (version & 0x8000) != 0 ? "@" : "@@", named, size);
            }
        }
    }
}

#include <tests/linker/driver_versions.c>

// Definitions of `f` in one object or in two, by .symver at a version or plainly, on one lane and on three. Two strong ones
// of one version, or for the bare name, are refused as GNU ld, lld and mold refuse them, but not the plain one beside its
// default version in one object, which lld and mold take (GNU ld doesn't). With --allow-multiple-definition the first one in the link wins,
// and each version is exported once. Which definition an export is shows by its size: 4 bytes for the first in the table, 8 for the second.
static void foreign_driver_test_version_duplicates(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const struct
    {
        const char* first;
        const char* second;
        // Whether both are in one object, and the names with which they are refused without --allow-multiple-definition, in the
        // two orders below: the later one's.
        bool together;
        const char* refused[2];
        // The exports with the first one's object first, and with the second one's. The dynamic symbols of one name are in the
        // order of the link.
        const char* exports[2];
    } cases[] = {
        { "f@V1", "f@V1", false, { "f@V1", "f@V1" }, { "f@V1 of 4 ", "f@V1 of 8 " } },
        { "f@@V1", "f@@V1", false, { "f", "f" }, { "f@@V1 of 4 ", "f@@V1 of 8 " } },
        { "f@@V1", "f@V1", false, { "f@V1", "f" }, { "f@@V1 of 4 ", "f@@V1 of 4 " } },
        { "f@@V1", "f@@V2", false, { "f", "f" }, { "f@@V1 of 4 f@@V2 of 8 ", "f@@V2 of 8 f@@V1 of 4 " } },
        { "f@@V1", "f", false, { "f", "f" }, { "f@@V1 of 4 ", "f@@V1 of 8 " } },
        { "f@V1", "f@V2", false, { 0 }, { "f@V1 of 4 f@V2 of 8 ", "f@V2 of 8 f@V1 of 4 " } },
        { "f@@V1", "f@V2", false, { 0 }, { "f@@V1 of 4 f@V2 of 8 ", "f@V2 of 8 f@@V1 of 4 " } },
        { "f", "f@V1", false, { 0 }, { "f of 4 f@V1 of 8 ", "f@V1 of 8 f of 4 " } },
        { "f@@V1", "weak f", false, { 0 }, { "f@@V1 of 4 ", "f@@V1 of 4 " } },
        { "f@@V1", "weak f@@V1", false, { 0 }, { "f@@V1 of 4 ", "f@@V1 of 4 " } },
        { "weak f@V1", "f@V1", false, { 0 }, { "f@V1 of 8 ", "f@V1 of 8 " } },
        { "f", "f@@V1", true, { 0 }, { "f@@V1 of 4 ", 0 } },
        { "f", "f@V1", true, { 0 }, { "f of 4 f@V1 of 8 ", 0 } },
    };
    static const char* const names[] = { "f" };
    ForeignTestPath script;
    snprintf(script, sizeof(script), "%s/fdriver_duplicates.map", directory);
    static const char nodes[] = "V1 { }; V2 { } V1;\n";
    bool ready = foreign_test_write(script, nodes, sizeof(nodes) - 1);
    for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        ForeignTestPath objects[2];
        char text[512] = "";
        for (uint32_t o = 0; o < 2; o += 1)
        {
            const char* definition = o == 0 ? cases[c].first : cases[c].second;
            const bool weak = strncmp(definition, "weak ", 5) == 0;
            const char* name = definition + (weak ? 5 : 0);
            const bool versioned = strchr(name, '@') != 0;
            char variable[16];
            snprintf(variable, sizeof(variable), versioned ? "defined%u" : "f", o);
            const uint64_t used = cases[c].together ? strlen(text) : 0;
            snprintf(text + used, sizeof(text) - used, "%sint %s[%u] = { 1 };\n%s%s%s%s%s", weak ? "__attribute__((weak)) " : "", variable, o + 1, versioned ? "__asm__(\".symver " : "",
                     versioned ? variable : "", versioned ? "," : "", versioned ? name : "", versioned ? ",remove\");\n" : "");
            ForeignTestPath source;
            snprintf(source, sizeof(source), "%s/fdriver_duplicate_%u_%u.c", directory, c, o);
            snprintf(objects[o], sizeof(objects[o]), "%s/fdriver_duplicate_%u_%u.o", directory, c, o);
            ready = ((cases[c].together && o == 0) || foreign_driver_test_compile_c(tally, "compile a definition at a version", source, objects[o], text, (const char*[]){ "-fPIC" }, 1)) && ready;
        }
        static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
        for (uint32_t run = 0; ready && run < (cases[c].together ? 2u : 4u); run += 1)
        {
            // In the second order the second one's object comes first. One object with both is the second path alone.
            const uint32_t order = run >> 1;
            char detail[256];
            snprintf(detail, sizeof(detail), "%s and %s%s, %s", cases[c].first, cases[c].second, cases[c].together ? " in one object" : order != 0 ? ", turned round" : "", lanes[run & 1]);
            ForeignTestPath library;
            snprintf(library, sizeof(library), "%s/libfdriver_duplicate_%u_%u.so", directory, c, run);
            char* arguments[] = {
                (char*)"-shared", (char*)lanes[run & 1], (char*)"--version-script", script, objects[cases[c].together ? 1 : order], cases[c].together ? (char*)"--as-needed" : objects[1 - order],
                (char*)"--allow-multiple-definition",
            };
            const char* refused = cases[c].refused[order];
            if (refused != 0)
            {
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "version_duplicate", arguments, 6, arena);
                char message[64];
                snprintf(message, sizeof(message), "multiple definitions: %s in ", refused);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, message), "two definitions of one name and version are refused", detail);
            }
            if (foreign_driver_test_link_shared(tally, directory, "version_duplicate", library, arguments + 1, refused != 0 ? 6 : 5))
            {
                char exports[256];
                foreign_driver_test_exports(foreign_test_read(arena, library), names, BUSTER_ARRAY_LENGTH(names), true, exports, sizeof(exports));
                char what[512];
                snprintf(what, sizeof(what), "%s: %s, expected %s", detail, exports, cases[c].exports[order]);
                foreign_test_expect(tally, strcmp(exports, cases[c].exports[order]) == 0, "the first definition of a version is its one export", what);
            }
        }
    }
}

// What version scripts and dynamic lists export and at which version, on one lane and on several. The expected exports
// are those that GNU ld 2.42, lld 23 and mold 3.0 all give for these scripts: an exact name counts before a wildcard and
// that before a bare `*`, a global wildcard before a local one, of equal wildcards the last, and a name that no pattern
// has is exported.
static void foreign_driver_test_version_scripts(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const char* const names[] = { "a_one", "a_two", "b_one", "b_two", "ab", "c" };
    static const struct
    {
        const char* script;
        const char* exports;
    } cases[] = {
        { "{ global: a?; ab; [ab]_one; local: *_two; };", "a_one b_one ab c " },
        { "{ global: a_one; [ab]_one; *; local: b_*; *_two; };", "a_one b_one ab c " },
        { "V1 { global: *_two; };", "a_one a_two@@V1 b_one b_two@@V1 ab c " },
        { "V1 { global: *_one; local: c; b_*; };", "a_one@@V1 a_two b_one@@V1 ab " },
        { "V1 { global: b_*; local: *_two; };", "a_one b_one@@V1 b_two@@V1 ab c " },
        { "V1 { global: a_two; *_one; local: a_one; };", "a_two@@V1 b_one@@V1 b_two ab c " },
        { "V1 { local: b_*; };", "a_one a_two ab c " },
        { "V1 { global: a_one; b_*; local: *; };", "a_one@@V1 b_one@@V1 b_two@@V1 " },
        { "V1 { local: ab; a_one; }; V2 { global: c; local: a_*; };", "b_one b_two c@@V2 " },
        { "V1 { global: *b*; }; V2 { global: *_one; local: b_one; ab; };", "a_one@@V2 a_two b_two@@V1 c " },
        { "V1 { global: a_*; }; V2 { global: *_two; } V1;", "a_one@@V1 a_two@@V2 b_one b_two@@V2 ab c " },
        { "V1 { global: *; a_*; }; V2 { local: *; };", "a_one@@V1 a_two@@V1 " },
        { "V1 { global: a_*; local: *; }; V2 { global: *; };", "a_one@@V1 a_two@@V1 b_one@@V2 b_two@@V2 ab@@V2 c@@V2 " },
        { "{ global: *; local: *; };", "a_one a_two b_one b_two ab c " },
        { "V1 { global: *a_o*; *b*o*; local: *; }; V2 { global: *_on*; local: b_t*; };", "a_one@@V2 b_one@@V2 b_two@@V1 " },
        { "V1 { global: a_one; *a_t*; local: *; }; V2 { global: a_one; *one*; local: a_two; };", "a_one@@V1 b_one@@V2 " },
        { "V1 { global: *a*two; a?; local: *; }; V2 { global: *b*tw?; *n[e]*; };", "a_one@@V2 a_two@@V1 b_one@@V2 b_two@@V2 ab@@V1 " },
    };
    ForeignTestPath source;
    ForeignTestPath object;
    ForeignTestPath script;
    snprintf(source, sizeof(source), "%s/fdriver_scripted.c", directory);
    snprintf(object, sizeof(object), "%s/fdriver_scripted.o", directory);
    snprintf(script, sizeof(script), "%s/fdriver_scripted.map", directory);
    bool ready = foreign_driver_test_compile_c(tally, "compile the names of the version scripts", source, object,
                                               "int a_one(void) { return 1; }\nint a_two(void) { return 2; }\nint b_one(void) { return 3; }\n"
                                               "int b_two(void) { return 4; }\nint ab(void) { return 5; }\nint c(void) { return 6; }\n",
                                               0, 0);
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        ready = foreign_test_write(script, cases[c].script, strlen(cases[c].script));
        for (uint32_t l = 0; ready && l < BUSTER_ARRAY_LENGTH(lanes); l += 1)
        {
            ForeignTestPath library;
            snprintf(library, sizeof(library), "%s/libfdriver_scripted_%u_%u.so", directory, c, l);
            char* arguments[] = { (char*)lanes[l], (char*)"--version-script", script, object };
            const bool linked = foreign_driver_test_link_shared(tally, directory, "scripted", library, arguments, BUSTER_ARRAY_LENGTH(arguments));
            char exports[256];
            foreign_driver_test_exports(linked ? foreign_test_read(arena, library) : (String8){ 0 }, names, BUSTER_ARRAY_LENGTH(names), false, exports, sizeof(exports));
            char detail[768];
            snprintf(detail, sizeof(detail), "%s, %s: %s, expected %s", cases[c].script, lanes[l], exports, cases[c].exports);
            foreign_test_expect(tally, strcmp(exports, cases[c].exports) == 0, "a version script exports what the other linkers do", detail);
        }
    }
    // Wildcards that only add exports, to a static PIE and through the options that name them.
    static const char* const lists[] = { "--dynamic-list", "--export-dynamic-symbol" };
    static const char list[] = "{ *_two; b_*; c; };\n";
    ready = ready && foreign_test_write(script, list, sizeof(list) - 1);
    for (uint32_t o = 0; ready && o < BUSTER_ARRAY_LENGTH(lists); o += 1)
    {
        char texts[2][256];
        for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(lanes); l += 1)
        {
            ForeignTestPath program;
            ForeignTestPath output;
            snprintf(program, sizeof(program), "%s/fdriver_listed_%u_%u", directory, o, l);
            snprintf(output, sizeof(output), "%s/fdriver_listed.out", directory);
            char* arguments[] = {
                (char*)"/proc/self/exe", (char*)"link-foreign", (char*)lanes[l], (char*)"-pie", (char*)"-dynamic-linker", (char*)"/lib64/ld-linux-x86-64.so.2",
                (char*)"-e", (char*)"a_one", (char*)lists[o], o == 0 ? script : (char*)"*_two", object, (char*)"-o", program, 0,
            };
            const bool linked = test_run(arguments, output, output) == 0;
            foreign_test_expect(tally, linked, "link a program with a list of exports", lists[o]);
            foreign_driver_test_exports(linked ? foreign_test_read(arena, program) : (String8){ 0 }, names, BUSTER_ARRAY_LENGTH(names), false, texts[l], sizeof(texts[l]));
        }
        const char* expected = o == 0 ? "a_two b_one b_two c " : "a_two b_two ";
        foreign_test_expect(tally, strcmp(texts[0], expected) == 0 && strcmp(texts[1], expected) == 0, "a list's wildcards export on every lane count", texts[1]);
    }
}

// A name with several versions has an entry for each, all with the bare name's text: a script's exact name is about every one
// of them, also in an executable, whose exports have no other source than the script (#6372).
static void foreign_driver_test_scripted_versions(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const char* const names[] = { "v_many", "v_hidden", "v_plain" };
    static const struct
    {
        const char* script;
        const char* exports;
    } cases[] = {
        { "V1 { global: v_many; v_hidden; local: *; }; V2 { global: v_many; }; V3 { global: v_many; };", "v_many@V1 v_many@V2 v_many@@V3 v_hidden@V1 " },
        { "V1 { global: v_many; local: v_*; }; V2 { local: v_plain; }; V3 { global: v_hidden; };", "v_many@V1 v_many@V2 v_many@@V3 " },
        { "V1 { global: *_hid*; }; V2 { global: *; }; V3 { local: v_many; };", "v_hidden@V1 v_plain@@V2 " },
    };
    ForeignTestPath source;
    ForeignTestPath object;
    ForeignTestPath script;
    snprintf(source, sizeof(source), "%s/fdriver_scripted_versions.c", directory);
    snprintf(object, sizeof(object), "%s/fdriver_scripted_versions.o", directory);
    snprintf(script, sizeof(script), "%s/fdriver_scripted_versions.map", directory);
    bool ready = foreign_driver_test_compile_c(tally, "compile names with several versions", source, object,
                                               "int v_1(void) { return 1; }\nint v_2(void) { return 2; }\nint v_3(void) { return 3; }\nint v_4(void) { return 4; }\n"
                                               "int v_plain(void) { return 5; }\n"
                                               "__asm__(\".symver v_1,v_many@V1\\n.symver v_2,v_many@V2\\n.symver v_3,v_many@@V3\\n.symver v_4,v_hidden@V1\\n\");\n",
                                               0, 0);
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        ready = foreign_test_write(script, cases[c].script, strlen(cases[c].script));
        for (uint32_t l = 0; ready && l < BUSTER_ARRAY_LENGTH(lanes); l += 1)
        {
            ForeignTestPath program;
            ForeignTestPath output;
            snprintf(program, sizeof(program), "%s/fdriver_scripted_versions_%u_%u", directory, c, l);
            snprintf(output, sizeof(output), "%s/fdriver_scripted_versions.out", directory);
            char* arguments[] = {
                (char*)"/proc/self/exe", (char*)"link-foreign", (char*)lanes[l], (char*)"-pie", (char*)"-dynamic-linker", (char*)"/lib64/ld-linux-x86-64.so.2",
                (char*)"-e", (char*)"v_plain", (char*)"--version-script", script, object, (char*)"-o", program, 0,
            };
            const bool linked = test_run(arguments, output, output) == 0;
            foreign_test_expect(tally, linked, "link a program with a version script", cases[c].script);
            char exports[256];
            foreign_driver_test_exports(linked ? foreign_test_read(arena, program) : (String8){ 0 }, names, BUSTER_ARRAY_LENGTH(names), false, exports, sizeof(exports));
            char detail[768];
            snprintf(detail, sizeof(detail), "%s, %s: %s, expected %s", cases[c].script, lanes[l], exports, cases[c].exports);
            foreign_test_expect(tally, strcmp(exports, cases[c].exports) == 0, "a version script's exact name is about each version", detail);
        }
    }
}

// A name with a hidden and a default version (.symver's name@VER and name@@VER): a reference to the bare name, in the
// library itself too, reaches the default one, whichever comes first.
static void foreign_driver_test_default_version(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, char* start_object)
{
    static const char* const flags[] = { "-O2", "-fPIC" };
    static const char main_text[] = "int fdriver_through(int);\nint fdriver_twice(int);\nint main(void) { return fdriver_through(10) + fdriver_twice(1) + 20; }\n";
    static const char* const texts[] = {
        "int fdriver_twice_old(int x) { return x + x + 1; }\nint fdriver_twice_new(int x) { return x + x; }\n"
        "__asm__(\".symver fdriver_twice_old,fdriver_twice@V1\\n.symver fdriver_twice_new,fdriver_twice@@V2\\n\");\n",
        "int fdriver_twice(int);\nint fdriver_through(int x) { return fdriver_twice(x); }\n",
    };
    static const char script_text[] = "V1 { global: fdriver_twice; }; V2 { global: fdriver_twice; fdriver_through; } V1;\n";
    ForeignTestPath objects[2];
    ForeignTestPath script;
    snprintf(script, sizeof(script), "%s/fdriver_default_version.map", directory);
    bool ready = foreign_test_write(script, script_text, sizeof(script_text) - 1);
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(texts); i += 1)
    {
        ForeignTestPath source;
        snprintf(source, sizeof(source), "%s/fdriver_default_version_%u.c", directory, i);
        snprintf(objects[i], sizeof(objects[i]), "%s/fdriver_default_version_%u.o", directory, i);
        ready = foreign_driver_test_compile_c(tally, "compile a name with two versions", source, objects[i], texts[i], flags, BUSTER_ARRAY_LENGTH(flags)) && ready;
    }
    ForeignTestPath main_source;
    ForeignTestPath main_object;
    snprintf(main_source, sizeof(main_source), "%s/fdriver_default_version_main.c", directory);
    snprintf(main_object, sizeof(main_object), "%s/fdriver_default_version_main.o", directory);
    ready = foreign_driver_test_compile_c(tally, "compile a caller of the default version", main_source, main_object, main_text, flags, BUSTER_ARRAY_LENGTH(flags)) && ready;
    static const char* const names[] = { "fdriver_twice", "fdriver_through" };
    for (uint32_t c = 0; ready && c < 8; c += 1)
    {
        ForeignTestPath library;
        snprintf(library, sizeof(library), "%s/libfdriver_default_version_%u.so", directory, c);
        char* arguments[] = {
            (char*)((c & 1) != 0 ? "--lanes=3" : "--lanes=1"),
            (char*)((c & 2) != 0 ? "-Bsymbolic" : "-z"),
            (char*)((c & 2) != 0 ? "--version-script" : "now"),
            (c & 2) != 0 ? script : (char*)"--version-script",
            (c & 2) != 0 ? objects[(c >> 2) & 1] : script,
            (c & 2) != 0 ? objects[~(c >> 2) & 1] : objects[(c >> 2) & 1],
            objects[~(c >> 2) & 1],
        };
        const bool linked = foreign_driver_test_link_shared(tally, directory, "default_version", library, arguments, (c & 2) != 0 ? 6 : 7);
        char exports[256];
        foreign_driver_test_exports(linked ? foreign_test_read(arena, library) : (String8){ 0 }, names, BUSTER_ARRAY_LENGTH(names), false, exports, sizeof(exports));
        const bool both = strstr(exports, "fdriver_twice@V1 ") != 0 && strstr(exports, "fdriver_twice@@V2 ") != 0 && strstr(exports, "fdriver_through@@V2 ") != 0;
        foreign_test_expect(tally, both && strlen(exports) == strlen("fdriver_twice@V1 fdriver_twice@@V2 fdriver_through@@V2 "), "each version is exported once", exports);
        char* program[] = {
            (char*)"-pie",
            (char*)"-dynamic-linker",
            interpreter.pointer,
            start_object,
            main_object,
            library,
        };
        char name[32];
        snprintf(name, sizeof(name), "default_version_%u", c);
        if (linked)
        {
            foreign_driver_test_invoke(tally, directory, name, "-o", program, BUSTER_ARRAY_LENGTH(program), true, 42, arena);
        }
    }
}

// A library that refers to __data_start, as a garbage collector's does: the startup object defines the name and the linker
// places it, so the program has to export it. Without that the program doesn't start.
static void foreign_driver_test_data_start(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter)
{
    static const char* const flags[] = { "-O2", "-fPIC" };
    // Its name has "crt1" in it, as a startup object's, whose definitions of the two names the linker places.
    static const char* const names[] = { "fdriver_data_crt1", "fdriver_data_library", "fdriver_data_main" };
    static const char* const texts[] = {
        "int main(void);\nint __data_start;\nextern int data_start __attribute__((weak, alias(\"__data_start\")));\n"
        "__asm__(\".globl _start\\n_start: call main\\nmov %eax,%edi\\nmov $60,%eax\\nsyscall\\n\");\n",
        "extern char __data_start[];\nvoid* fdriver_data_where(void) { return __data_start; }\n",
        "extern char __data_start[];\nvoid* fdriver_data_where(void);\nint fdriver_data_value = 7;\nint main(void) { return fdriver_data_where() == __data_start ? 42 : 1; }\n",
    };
    ForeignTestPath objects[3];
    bool ready = true;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(texts); i += 1)
    {
        ForeignTestPath source;
        snprintf(source, sizeof(source), "%s/%s.c", directory, names[i]);
        snprintf(objects[i], sizeof(objects[i]), "%s/%s.o", directory, names[i]);
        ready = foreign_driver_test_compile_c(tally, "compile a library that refers to __data_start", source, objects[i], texts[i], flags, BUSTER_ARRAY_LENGTH(flags)) && ready;
    }
    ForeignTestPath library;
    snprintf(library, sizeof(library), "%s/libfdriver_data.so", directory);
    ready = ready && foreign_driver_test_link_shared(tally, directory, "data_start", library, (char*[]){ objects[1] }, 1);
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    for (uint32_t c = 0; ready && c < 4; c += 1)
    {
        char* arguments[] = {
            (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)lanes[c & 1], objects[0], objects[2], library, (char*)"-E",
        };
        const uint32_t count = BUSTER_ARRAY_LENGTH(arguments) - (c < 2 ? 1 : 0);
        const String8 bytes = foreign_driver_test_invoke(tally, directory, "data_start_program", "-o", arguments, count, true, 42, arena);
        foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "__data_start"), "a name that the linker places is exported for a library", lanes[c & 1]);
        foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "data_start") == (c >= 2), "-E exports it too", lanes[c & 1]);
        const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
        Elf64_Sym symbols[2] = { 0 };
        const bool found = foreign_driver_symbols_find(&table, "data_start", &symbols[0]) == 1 && foreign_driver_symbols_find(&table, "__data_start", &symbols[1]) == 1;
        foreign_test_expect(tally, found && ELF64_ST_BIND(symbols[0].st_info) == STB_WEAK && ELF64_ST_BIND(symbols[1].st_info) == STB_GLOBAL, "each keeps the startup object's binding", lanes[c & 1]);
    }
}

// What the release links of mold's benchmark suite found (#6363): a version script makes an executable's names local in
// .symtab too, garbage collection keeps a note outside a group, a shared library's own libraries may refer to a name that
// nothing on the line defines, unless --no-allow-shlib-undefined is given, __dso_handle is the image's start where no
// startup object defines it, and a 32-bit load of a GOT slot is relaxed as a 64-bit one is.
static void foreign_driver_test_suite_links(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, char* start_object)
{
    static const char* const names[] = { "fdriver_links_main", "fdriver_links_library", "fdriver_links_user" };
    static const char* const texts[] = {
        "__asm__(\".pushsection .note.fdriver_kept,\\\"a\\\",@note\\n.long 4,8,1\\n.asciz \\\"FDN\\\"\\n.ascii \\\"FDRVKEPT\\\"\\n.popsection\\n\"\n"
        "        \".pushsection .note.fdriver_gone,\\\"aG\\\",@note,fdriver_group,comdat\\n.long 4,8,1\\n.asciz \\\"FDN\\\"\\n.ascii \\\"FDRVGONE\\\"\\n.popsection\\n\");\n"
        "int fdriver_links_global(void) { return 40; }\n"
        "int fdriver_links_local(void) { return 1; }\n"
        "__attribute__((weak)) int fdriver_links_weak(void) { return 1; }\n"
        "__attribute__((section(\"fdriver_set\"), used)) int fdriver_links_item = 1;\nextern int __start_fdriver_set[];\nint* fdriver_links_items = __start_fdriver_set;\n"
        "extern char _end[];\nextern char __bss_start[];\nextern char __ehdr_start[];\nextern char __dso_handle[] __attribute__((visibility(\"hidden\")));\n"
        "char* fdriver_links_ends[] = { _end, __bss_start, __dso_handle, __ehdr_start };\n"
        "static unsigned fdriver_links_low(void) { unsigned low; __asm__(\"movl fdriver_links_global@GOTPCREL(%%rip), %%r11d\\n\\tmovl %%r11d, %0\" : \"=r\"(low) : : \"r11\"); return low; }\n"
        "int main(void) { return fdriver_links_global() + fdriver_links_local() + fdriver_links_weak() * *fdriver_links_items - (fdriver_links_low() != (unsigned)(unsigned long)fdriver_links_global) - (fdriver_links_ends[0] < fdriver_links_ends[1]) - (fdriver_links_ends[2] != fdriver_links_ends[3]); }\n",
        "extern char __dso_handle[] __attribute__((visibility(\"hidden\")));\nvoid* fdriver_links_self = __dso_handle;\nint fdriver_links_nowhere(void);\nint fdriver_links_used(void) { return fdriver_links_nowhere(); }\n",
        "int fdriver_links_used(void);\nint fdriver_links_user(void) { return fdriver_links_used(); }\n",
    };
    static const char* const flags[] = { "-O0", "-fPIC" };
    ForeignTestPath objects[3];
    bool ready = true;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(texts); i += 1)
    {
        ForeignTestPath source;
        snprintf(source, sizeof(source), "%s/%s.c", directory, names[i]);
        snprintf(objects[i], sizeof(objects[i]), "%s/%s.o", directory, names[i]);
        ready = foreign_driver_test_compile_c(tally, "compile what the suite's links found", source, objects[i], texts[i], flags, BUSTER_ARRAY_LENGTH(flags)) && ready;
    }
    ForeignTestPath script;
    snprintf(script, sizeof(script), "%s/fdriver_links.map", directory);
    static const char* const scripts[] = { "{ global: *_global; main; _end; local: *; };\n", "V1 { global: *_global; main; _end; local: *; };\n" };
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    for (uint32_t c = 0; ready && c < 4; c += 1)
    {
        ready = foreign_test_write(script, scripts[c >> 1], strlen(scripts[c >> 1]));
        foreign_test_expect(tally, ready, "write the version script", script);
        char* arguments[] = {
            (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)lanes[c & 1], start_object, objects[0], (char*)"--version-script", script, (char*)"--gc-sections",
        };
        // The last without garbage collection, where the group's note is there too.
        const uint32_t count = BUSTER_ARRAY_LENGTH(arguments) - (c == 3 ? 1 : 0);
        const String8 bytes = foreign_driver_test_invoke(tally, directory, "suite_links", "-o", arguments, count, true, 42, arena);
        const uint32_t global = ELF64_ST_BIND(foreign_driver_test_symbol(bytes, "fdriver_links_global").st_info);
        const uint32_t local = ELF64_ST_BIND(foreign_driver_test_symbol(bytes, "fdriver_links_local").st_info);
        const uint32_t weak = ELF64_ST_BIND(foreign_driver_test_symbol(bytes, "fdriver_links_weak").st_info);
        foreign_test_expect(tally, global == STB_GLOBAL && local == STB_LOCAL && weak == STB_LOCAL, "a version script's local names are local in an executable", lanes[c & 1]);
        const uint32_t end = ELF64_ST_BIND(foreign_driver_test_symbol(bytes, "_end").st_info);
        const uint32_t bss_start = ELF64_ST_BIND(foreign_driver_test_symbol(bytes, "__bss_start").st_info);
        const uint32_t set_start = ELF64_ST_BIND(foreign_driver_test_symbol(bytes, "__start_fdriver_set").st_info);
        foreign_test_expect(tally, end == STB_GLOBAL && bss_start == STB_LOCAL && set_start == STB_LOCAL, "a version script's local names include those that the linker places", lanes[c & 1]);
        // mov r11d, [rip + slot] and the lea that it becomes.
        static const uint8_t loads[] = { 0x44, 0x8b, 0x1d };
        static const uint8_t computes[] = { 0x44, 0x8d, 0x1d };
        const bool relaxed = bytes.pointer != 0 && memmem(bytes.pointer, bytes.length, loads, sizeof(loads)) == 0 && memmem(bytes.pointer, bytes.length, computes, sizeof(computes)) != 0;
        foreign_test_expect(tally, relaxed, "a load of a GOT slot's low half needs no slot", lanes[c & 1]);
        const bool kept = bytes.pointer != 0 && memmem(bytes.pointer, bytes.length, "FDRVKEPT", 8) != 0;
        const bool grouped = bytes.pointer != 0 && memmem(bytes.pointer, bytes.length, "FDRVGONE", 8) != 0;
        foreign_test_expect(tally, kept, "a note is in the output", lanes[c & 1]);
        foreign_test_expect(tally, grouped == (c == 3), "garbage collection drops a note with its group", lanes[c & 1]);
    }
    ForeignTestPath library;
    ForeignTestPath user;
    snprintf(library, sizeof(library), "%s/libfdriver_links.so", directory);
    snprintf(user, sizeof(user), "%s/libfdriver_links_user.so", directory);
    ready = ready && foreign_driver_test_link_shared(tally, directory, "suite_links_library", library, (char*[]){ objects[1] }, 1);
    if (ready)
    {
        const Elf64_Sym self = foreign_driver_test_symbol(foreign_test_read(arena, library), "__dso_handle");
        foreign_test_expect(tally, self.st_name != 0 && self.st_value == 0 && self.st_shndx != SHN_UNDEF && ELF64_ST_BIND(self.st_info) == STB_LOCAL,
                            "a library's __dso_handle is its own start", 0);
        char* arguments[] = { objects[2], library, (char*)"-z", (char*)"defs", (char*)"--no-allow-shlib-undefined" };
        foreign_driver_test_link_shared(tally, directory, "suite_links_user", user, arguments, 2);
        foreign_driver_test_link_shared(tally, directory, "suite_links_user_defs", user, arguments, 4);
        char* refused[] = { (char*)"-shared", objects[2], library, (char*)"--no-allow-shlib-undefined" };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "suite_links_refused", refused, BUSTER_ARRAY_LENGTH(refused), arena);
        foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "undefined reference to 'fdriver_links_nowhere'"),
                            "--no-allow-shlib-undefined checks a shared library's libraries", diagnostic.pointer);
    }
}

// The options that the links of mold's benchmark suite have (#6365): those that change nothing here give the same bytes as
// the line without them, the last of -E and --no-export-dynamic counts, and what isn't supported is refused.
static void foreign_driver_test_suite_options(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, char* start_object, char* object)
{
    char* plain[] = { (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, start_object, object, (char*)"--build-id" };
    char* given[] = {
        (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, start_object, object, (char*)"--build-id=fast", (char*)"--fatal-warnings",
        (char*)"-z", (char*)"combreloc", (char*)"--no-call-graph-profile-sort", (char*)"-no-call-graph-profile-sort", (char*)"--call-graph-profile-sort=none",
        (char*)"-EL", (char*)"-mllvm", (char*)"-import-instr-limit=5", (char*)"-mllvm=-x", (char*)"--mllvm=-x", (char*)"-E", (char*)"-no-export-dynamic",
    };
    const String8 without = foreign_driver_test_invoke(tally, directory, "suite_plain", "-o", plain, BUSTER_ARRAY_LENGTH(plain), true, 42, arena);
    const String8 with = foreign_driver_test_invoke(tally, directory, "suite_options", "-o", given, BUSTER_ARRAY_LENGTH(given), true, 42, arena);
    foreign_test_expect(tally, foreign_driver_test_same(without, with), "the suite's options that change nothing leave the output as it is", 0);
    static const char* const orders[2][2] = { { "-E", "--no-export-dynamic" }, { "--no-export-dynamic", "--export-dynamic" } };
    for (uint32_t o = 0; o < 2; o += 1)
    {
        char* arguments[] = { (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, start_object, object, (char*)orders[o][0], (char*)orders[o][1] };
        const String8 bytes = foreign_driver_test_invoke(tally, directory, "suite_exports", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        foreign_test_expect(tally, foreign_driver_test_dynamic_exported(bytes, "main") == (o == 1), "the last of -E and --no-export-dynamic counts", orders[o][1]);
    }
    static const char* const refused[][2] = { { "-z", "nocombreloc" }, { "-EB", "--build-id" }, { "--build-id", "-mllvm" } };
    for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(refused); r += 1)
    {
        char* arguments[] = { (char*)"-pie", start_object, object, (char*)refused[r][0], (char*)refused[r][1] };
        foreign_driver_test_diagnostic(tally, directory, "suite_refused", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
    }
}

// The search for a library's DT_NEEDED below --sysroot (#6365): in the default directories, ld.so.conf's and those of a file
// that it includes, -rpath's and the library's own run path's, all below the sysroot, but in -rpath-link's as written.
// Without the needed library the reference to it is undefined, and the link fails with that message.
static void foreign_driver_test_sysroot_needed(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const char* const texts[] = {
        "int fdriver_sr_b(void) { return 40; }\n",
        "int fdriver_sr_b(void);\nint fdriver_sr_a(void) { return fdriver_sr_b() + 2; }\n",
        "int fdriver_sr_a(void);\nvoid _start(void) { fdriver_sr_a(); }\n",
    };
    static const char* const flags[] = { "-O2", "-fPIC" };
    // The place is a folder below the sysroot, or 0 for one outside it, whose path then follows the option.
    static const struct
    {
        const char* place;
        const char* option;
        bool run_path;
        bool found;
    } cases[] = {
        { "usr/lib/x86_64-linux-gnu", 0, false, true },
        { "lib64", 0, false, true },
        { "opt/conf", 0, false, true },
        { "opt/included", 0, false, true },
        { "opt/other", 0, false, false },
        { "opt/run", 0, true, true },
        { "opt/run", 0, false, false },
        { "opt/other", "-rpath=/opt/other", false, true },
        { "opt/other", "-rpath-link=/opt/other", false, false },
        { 0, "-rpath-link=", false, true },
        { 0, "-rpath=", false, false },
    };
    char root[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char outside[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char path[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
    ForeignTestPath objects[3];
    snprintf(root, sizeof(root), "%s/fdriver_sysroot", directory);
    snprintf(outside, sizeof(outside), "%s/fdriver_outside", directory);
    bool ready = mkdir(root, 0755) == 0 && mkdir(outside, 0755) == 0;
    static const char* const folders[] = { "usr", "usr/lib", "usr/lib/x86_64-linux-gnu", "lib64", "etc", "etc/conf.d", "opt", "opt/conf", "opt/included", "opt/other", "opt/run" };
    for (uint32_t f = 0; ready && f < BUSTER_ARRAY_LENGTH(folders); f += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", root, folders[f]);
        ready = mkdir(path, 0755) == 0;
    }
    static const char conf[] = "include /etc/conf.d/*.conf\n/opt/conf\n";
    static const char included[] = "# one more\n/opt/included\n";
    snprintf(path, sizeof(path), "%s/etc/ld.so.conf", root);
    ready = ready && foreign_test_write(path, conf, sizeof(conf) - 1);
    snprintf(path, sizeof(path), "%s/etc/conf.d/one.conf", root);
    ready = ready && foreign_test_write(path, included, sizeof(included) - 1);
    foreign_test_expect(tally, ready, "make the sysroot's folders and configuration", root);
    for (uint32_t i = 0; ready && i < BUSTER_ARRAY_LENGTH(texts); i += 1)
    {
        ForeignTestPath source;
        snprintf(source, sizeof(source), "%s/fdriver_sr_%u.c", directory, i);
        snprintf(objects[i], sizeof(objects[i]), "%s/fdriver_sr_%u.o", directory, i);
        ready = foreign_driver_test_compile_c(tally, "compile the sysroot's fixtures", source, objects[i], texts[i], flags, BUSTER_ARRAY_LENGTH(flags));
    }
    ForeignTestPath needed;
    ForeignTestPath libraries[2];
    snprintf(needed, sizeof(needed), "%s/libfdriver_sr_b.so", directory);
    char* needed_inputs[] = { (char*)"-soname", (char*)"libfdriver_sr_b.so", objects[0] };
    ready = ready && foreign_driver_test_link_shared(tally, directory, "sysroot_b", needed, needed_inputs, BUSTER_ARRAY_LENGTH(needed_inputs));
    for (uint32_t l = 0; ready && l < 2; l += 1)
    {
        snprintf(libraries[l], sizeof(libraries[l]), "%s/libfdriver_sr_a%u.so", directory, l);
        char* inputs[] = { objects[1], needed, (char*)(l == 1 ? "-rpath=/opt/run" : "--as-needed") };
        ready = foreign_driver_test_link_shared(tally, directory, "sysroot_a", libraries[l], inputs, BUSTER_ARRAY_LENGTH(inputs));
    }
    const String8 bytes = foreign_test_read(arena, needed);
    char sysroot[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    snprintf(sysroot, sizeof(sysroot), "--sysroot=%s/", root);
    for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        ForeignTestPath program;
        ForeignTestPath errors;
        const bool below = cases[c].place != 0;
        char option[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
        snprintf(option, sizeof(option), "%s%s", cases[c].option != 0 ? cases[c].option : "--build-id", below ? "" : outside);
        snprintf(path, sizeof(path), "%s/%s/libfdriver_sr_b.so", below ? root : outside, below ? cases[c].place : ".");
        snprintf(program, sizeof(program), "%s/fdriver_sr_program", directory);
        snprintf(errors, sizeof(errors), "%s/fdriver_sr_program.err", directory);
        char* arguments[] = {
            (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-pie", (char*)"-dynamic-linker", (char*)"/lib64/ld-linux-x86-64.so.2", sysroot, objects[2],
            libraries[cases[c].run_path ? 1 : 0], (char*)"-o", program, option, 0,
        };
        const bool placed = bytes.pointer != 0 && foreign_test_write(path, bytes.pointer, bytes.length);
        const bool linked = test_run(arguments, "/dev/null", errors) == 0;
        const bool undefined = foreign_driver_test_contains(foreign_test_read(arena, errors), "undefined reference to 'fdriver_sr_b'");
        const char* what = cases[c].found ? "a needed library is found where the search with a sysroot looks" : "a needed library isn't found elsewhere, and its name is undefined";
        foreign_test_expect(tally, placed && linked == cases[c].found && undefined != cases[c].found, what, below ? cases[c].place : option);
        foreign_test_expect(tally, unlink(path) == 0, "remove the needed library after its case", path);
    }
}

// Covers issues #5553, #5554, #5555, #5581 and #5579 against ordinary compiled fixtures.
static void foreign_driver_test_regressions_cases(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, char* start_object)
{
    // #5553 and #5555: a -no-pie executable taking an imported function's address, at -O2 (PC32/32S) and at -O0
    // (ABS64), keeps one canonical stub: symbol UND with its stub value and no size, its slot JUMP_SLOT, direct and
    // pointer calls working, and the library's own reference binding to the same address.
    {
        static const char library_text[] =
            "int fdriver_cc_fn(int x) { return x + 1; }\n"
            "int (*fdriver_cc_get(void))(int) { return fdriver_cc_fn; }\n";
        static const char main_text[] =
            "int fdriver_cc_fn(int);\n"
            "int (*fdriver_cc_get(void))(int);\n"
            "int main(void)\n"
            "{\n"
            "    int (*fp)(int) = fdriver_cc_fn;\n"
            "    if (fp != fdriver_cc_get()) return 5;\n"
            "    if (fdriver_cc_fn(1) != 2) return 6;\n"
            "    if (fp(5) != 6) return 7;\n"
            "    return 42;\n"
            "}\n";
        static const char* const lib_flags[] = { "-O2", "-fPIC" };
        ForeignTestPath library_source;
        ForeignTestPath library_object;
        ForeignTestPath library;
        snprintf(library_source, sizeof(library_source), "%s/fdriver_cc_lib.c", directory);
        snprintf(library_object, sizeof(library_object), "%s/fdriver_cc_lib.o", directory);
        snprintf(library, sizeof(library), "%s/libfdriver_cc.so", directory);
        const bool lib_made = foreign_driver_test_compile_c(tally, "compile canonical PLT library", library_source, library_object, library_text, lib_flags, 2);
        char* lib_inputs[] = { (char*)"-soname", (char*)"libfdriver_cc.so", library_object };
        const bool shared = lib_made && foreign_driver_test_link_shared(tally, directory, "issue_canonical_lib", library, lib_inputs, 3);
        for (uint32_t mode = 0; shared && mode < 2; mode += 1)
        {
            const char* const main_flags[] = { mode == 0 ? "-O2" : "-O0", "-fno-pie" };
            ForeignTestPath main_source;
            ForeignTestPath main_object;
            snprintf(main_source, sizeof(main_source), "%s/fdriver_cc_%s.c", directory, mode == 0 ? "o2" : "o0");
            snprintf(main_object, sizeof(main_object), "%s/fdriver_cc_%s.o", directory, mode == 0 ? "o2" : "o0");
            const bool main_made = foreign_driver_test_compile_c(tally, "compile canonical PLT caller", main_source, main_object, main_text, main_flags, 2);
            const char* name = mode == 0 ? "issue_canonical_o2" : "issue_canonical_o0";
            char* arguments[24];
            uint32_t used = 0;
            arguments[used++] = (char*)"-no-pie";
            arguments[used++] = (char*)"-dynamic-linker";
            arguments[used++] = interpreter.pointer;
            arguments[used++] = (char*)"-rpath";
            arguments[used++] = (char*)"$ORIGIN";
            if (mode == 1)
            {
                arguments[used++] = (char*)"--lanes";
                arguments[used++] = (char*)"2";
            }
            arguments[used++] = start_object;
            arguments[used++] = main_object;
            arguments[used++] = (char*)"-L";
            arguments[used++] = (char*)directory;
            arguments[used++] = (char*)"-l";
            arguments[used++] = (char*)"fdriver_cc";
            arguments[used] = 0;
            const String8 bytes = main_made ? foreign_driver_test_invoke(tally, directory, name, "-o", arguments, used, true, 42, arena) : (String8){ 0 };
            ForeignDriverDynsymMatch match = { 0 };
            const uint32_t matches = foreign_driver_test_dynsym_matches(bytes, ET_EXEC, "fdriver_cc_fn", &match, 1);
            ForeignDriverSymbolsTable symbols = foreign_driver_symbols_table(bytes);
            Elf64_Sym symtab_symbol;
            const uint32_t symtab_matches = foreign_driver_symbols_find(&symbols, "fdriver_cc_fn", &symtab_symbol);
            const bool canonical = matches == 1 && match.symbol.st_shndx == SHN_UNDEF && match.symbol.st_value != 0 && match.symbol.st_size == 0 &&
                                   ELF64_ST_BIND(match.symbol.st_info) == STB_GLOBAL && ELF64_ST_TYPE(match.symbol.st_info) == STT_FUNC &&
                                   foreign_driver_test_rela_dyn_has(bytes, ET_EXEC, R_X86_64_JUMP_SLOT, match.index, true, 0) &&
                                   !foreign_driver_test_rela_dyn_has(bytes, ET_EXEC, R_X86_64_GLOB_DAT, match.index, false, 0) &&
                                   symtab_matches != 0 && symtab_symbol.st_shndx == SHN_UNDEF && symtab_symbol.st_size == 0 &&
                                   symtab_symbol.st_value == match.symbol.st_value;
            foreign_test_expect(tally, bytes.pointer != 0 && canonical,
                                "a -no-pie canonical PLT symbol is UND at its stub with a JUMP_SLOT and calls run", name);
            if (mode == 1 && main_made)
            {
                char* refused[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-rpath",
                    (char*)"$ORIGIN",
                    main_object,
                    start_object,
                    (char*)"-L",
                    (char*)directory,
                    (char*)"-l",
                    (char*)"fdriver_cc",
                };
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "issue_abs64_pie_refused", refused, BUSTER_ARRAY_LENGTH(refused), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "text relocation") &&
                                                foreign_driver_test_contains(diagnostic, "fdriver_cc_fn") &&
                                                foreign_driver_test_contains(diagnostic, main_object) &&
                                                foreign_driver_test_contains(diagnostic, "section .text"),
                                    "an ABS64 text relocation refusal names its symbol, object and section", "issue_abs64_pie_refused");
            }
        }
    }
    // #5554: a .symver library with both a hidden @VER_1 and default @@VER_2 exports two versioned entries, one default,
    // and a program linked against it calls the @@VER_2 body.
    {
        static const char library_text[] =
            "__asm__(\".symver fdriver_sv_old, fdriver_vers_fn@VER_1\");\n"
            "__asm__(\".symver fdriver_sv_new, fdriver_vers_fn@@VER_2\");\n"
            "int fdriver_sv_old(void) { return 1; }\n"
            "int fdriver_sv_new(void) { return 2; }\n";
        static const char map_text[] = "VER_1 { global: *; };\nVER_2 { global: fdriver_vers_fn; } VER_1;\n";
        static const char main_text[] = "int fdriver_vers_fn(void);\nint main(void) { return fdriver_vers_fn() == 2 ? 42 : 5; }\n";
        static const char* const lib_flags[] = { "-O2", "-fPIC" };
        static const char* const main_flags[] = { "-O2", "-fPIE" };
        ForeignTestPath library_source;
        ForeignTestPath library_object;
        ForeignTestPath map_path;
        ForeignTestPath library;
        ForeignTestPath main_source;
        ForeignTestPath main_object;
        snprintf(library_source, sizeof(library_source), "%s/fdriver_symver_issue_lib.c", directory);
        snprintf(library_object, sizeof(library_object), "%s/fdriver_symver_issue_lib.o", directory);
        snprintf(map_path, sizeof(map_path), "%s/fdriver_symver_issue.map", directory);
        snprintf(library, sizeof(library), "%s/libfdriver_symver_issue.so", directory);
        snprintf(main_source, sizeof(main_source), "%s/fdriver_symver_issue_main.c", directory);
        snprintf(main_object, sizeof(main_object), "%s/fdriver_symver_issue_main.o", directory);
        const bool lib_made = foreign_driver_test_compile_c(tally, "compile .symver issue library", library_source, library_object, library_text, lib_flags, 2) &&
                              foreign_test_write(map_path, map_text, strlen(map_text));
        char* lib_inputs[] = { (char*)"-soname", (char*)"libfdriver_symver_issue.so", (char*)"--version-script", map_path, library_object };
        const bool shared = lib_made && foreign_driver_test_link_shared(tally, directory, "issue_symver_lib", library, lib_inputs, 5);
        if (shared)
        {
            const String8 library_bytes = foreign_test_read(arena, library);
            ForeignDriverDynsymMatch matches[4] = { 0 };
            const uint32_t count = foreign_driver_test_dynsym_matches(library_bytes, ET_DYN, "fdriver_vers_fn", matches, 4);
            uint32_t hidden = 0;
            uint32_t defaults = 0;
            for (uint32_t i = 0; count <= 4 && i < count; i += 1)
            {
                hidden += (matches[i].version & 0x8000) != 0 ? 1 : 0;
                defaults += (matches[i].version & 0x8000) == 0 ? 1 : 0;
            }
            foreign_test_expect(tally, count == 2 && hidden == 1 && defaults == 1 && matches[0].symbol.st_value != matches[1].symbol.st_value &&
                                            matches[0].version != matches[1].version,
                                "a .symver shared library exports its versioned aliases once each", "issue_symver_lib");
        }
        const bool main_made = shared && foreign_driver_test_compile_c(tally, "compile .symver issue caller", main_source, main_object, main_text, main_flags, 2);
        if (main_made)
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                (char*)"-rpath",
                (char*)"$ORIGIN",
                start_object,
                main_object,
                (char*)"-L",
                (char*)directory,
                (char*)"-l",
                (char*)"fdriver_symver_issue",
            };
            foreign_driver_test_invoke(tally, directory, "issue_symver_run", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
    }
    // #5581: the large code model's FDEs with 8-byte pc-relative pointers index in .eh_frame_hdr, and GOT64/GOTPC64
    // calls to an import link and run without a text relocation.
    {
        static const char unwind_text[] = "int fdriver_large_data = 5;\nint main(void) { return fdriver_large_data == 5 ? 42 : 5; }\n";
        static const char* const unwind_flags[] = { "-O1", "-mcmodel=large", "-fPIE" };
        ForeignTestPath unwind_source;
        ForeignTestPath unwind_object;
        snprintf(unwind_source, sizeof(unwind_source), "%s/fdriver_large_unwind.c", directory);
        snprintf(unwind_object, sizeof(unwind_object), "%s/fdriver_large_unwind.o", directory);
        const bool unwind_made = foreign_driver_test_compile_c(tally, "compile large-model unwind fixture", unwind_source, unwind_object, unwind_text, unwind_flags, 3);
        if (unwind_made)
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                start_object,
                unwind_object,
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "issue_large_unwind", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            ForeignDriverSymbolsTable symbols = foreign_driver_symbols_table(bytes);
            Elf64_Sym main_symbol;
            const bool main_found = foreign_driver_symbols_find(&symbols, "main", &main_symbol) == 1;
            foreign_test_expect(tally, bytes.pointer != 0 && main_found &&
                                            foreign_driver_test_eh_frame_hdr_indexes(bytes, ET_DYN, main_symbol.st_value),
                                "a large-model FDE indexes in .eh_frame_hdr", "issue_large_unwind");
        }
        static const char got_lib_text[] = "int fdriver_got_fn(int x) { return x + 45; }\n";
        static const char got_main_text[] = "int fdriver_got_fn(int);\nint main(void) { return fdriver_got_fn(-3); }\n";
        static const char* const got_lib_flags[] = { "-O1", "-fPIC", "-mcmodel=large" };
        static const char* const got_main_flags[] = { "-O1", "-mcmodel=large", "-fPIE", "-fno-asynchronous-unwind-tables" };
        ForeignTestPath got_lib_source;
        ForeignTestPath got_lib_object;
        ForeignTestPath got_lib;
        ForeignTestPath got_main_source;
        ForeignTestPath got_main_object;
        snprintf(got_lib_source, sizeof(got_lib_source), "%s/fdriver_got_lib.c", directory);
        snprintf(got_lib_object, sizeof(got_lib_object), "%s/fdriver_got_lib.o", directory);
        snprintf(got_lib, sizeof(got_lib), "%s/libfdriver_got.so", directory);
        snprintf(got_main_source, sizeof(got_main_source), "%s/fdriver_got_main.c", directory);
        snprintf(got_main_object, sizeof(got_main_object), "%s/fdriver_got_main.o", directory);
        const bool got_lib_made = foreign_driver_test_compile_c(tally, "compile large-model GOT64 library", got_lib_source, got_lib_object, got_lib_text, got_lib_flags, 3);
        char* got_lib_inputs[] = { (char*)"-soname", (char*)"libfdriver_got.so", got_lib_object };
        const bool got_shared = got_lib_made && foreign_driver_test_link_shared(tally, directory, "issue_got64_lib", got_lib, got_lib_inputs, 3);
        const bool got_main_made = got_shared && foreign_driver_test_compile_c(tally, "compile large-model GOT64 caller", got_main_source, got_main_object, got_main_text,
                                                                                got_main_flags, 4);
        if (got_main_made)
        {
            char* arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                (char*)"-rpath",
                (char*)"$ORIGIN",
                start_object,
                got_main_object,
                (char*)"-L",
                (char*)directory,
                (char*)"-l",
                (char*)"fdriver_got",
            };
            foreign_driver_test_invoke(tally, directory, "issue_large_got64", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        }
    }
    // #5579: a gnu2 object with a static thread-local uses _TLS_MODULE_BASE_: the shared library defines the name
    // locally and writes a symbol-less TLSDESC relocation with addend 0, and an executable relaxes its descriptor
    // access to local-exec with immediate 0.
    {
        static const char tls_text[] =
            "static __thread int fdriver_tls_a = 4;\n"
            "static __thread int fdriver_tls_b = 5;\n"
            "int fdriver_tls_get(void) { fdriver_tls_a++; return fdriver_tls_a + fdriver_tls_b; }\n";
        static const char main_text[] = "int fdriver_tls_get(void);\nint main(void) { return fdriver_tls_get() == 10 ? 42 : 5; }\n";
        static const char* const tls_flags[] = { "-O1", "-fPIC", "-mtls-dialect=gnu2" };
        static const char* const main_flags[] = { "-O1", "-fPIE" };
        ForeignTestPath tls_source;
        ForeignTestPath tls_object;
        ForeignTestPath main_source;
        ForeignTestPath main_object;
        ForeignTestPath library;
        snprintf(tls_source, sizeof(tls_source), "%s/fdriver_module_base.c", directory);
        snprintf(tls_object, sizeof(tls_object), "%s/fdriver_module_base.o", directory);
        snprintf(main_source, sizeof(main_source), "%s/fdriver_module_base_main.c", directory);
        snprintf(main_object, sizeof(main_object), "%s/fdriver_module_base_main.o", directory);
        snprintf(library, sizeof(library), "%s/libfdriver_module_base.so", directory);
        const bool tls_made = foreign_driver_test_compile_c(tally, "compile gnu2 module-base fixture", tls_source, tls_object, tls_text, tls_flags, 3);
        char* lib_inputs[] = { (char*)"-soname", (char*)"libfdriver_module_base.so", tls_object };
        const bool shared = tls_made && foreign_driver_test_link_shared(tally, directory, "issue_module_base_lib", library, lib_inputs, 3);
        if (shared)
        {
            const String8 library_bytes = foreign_test_read(arena, library);
            ForeignDriverSymbolsTable symbols = foreign_driver_symbols_table(library_bytes);
            Elf64_Sym base;
            const uint32_t base_count = foreign_driver_symbols_find(&symbols, "_TLS_MODULE_BASE_", &base);
            const uint32_t dynamic_base = foreign_driver_test_dynsym_matches(library_bytes, ET_DYN, "_TLS_MODULE_BASE_", 0, 0);
            foreign_test_expect(tally, dynamic_base == 0 && base_count == 1 && base.st_shndx == SHN_ABS && base.st_value == 0 &&
                                            ELF64_ST_TYPE(base.st_info) == STT_TLS && ELF64_ST_BIND(base.st_info) == STB_LOCAL &&
                                            base.st_other == STV_HIDDEN &&
                                            foreign_driver_test_rela_dyn_has(library_bytes, ET_DYN, R_X86_64_TLSDESC, 0, true, 0),
                                "a gnu2 shared library defines _TLS_MODULE_BASE_ locally with a symbol-less TLSDESC", "issue_module_base_lib");
        }
        const bool main_made = shared && foreign_driver_test_compile_c(tally, "compile gnu2 module-base caller", main_source, main_object, main_text, main_flags, 2);
        if (main_made)
        {
            char* lib_arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                (char*)"-rpath",
                (char*)"$ORIGIN",
                start_object,
                main_object,
                (char*)"-L",
                (char*)directory,
                (char*)"-l",
                (char*)"fdriver_module_base",
            };
            foreign_driver_test_invoke(tally, directory, "issue_module_base_shared_run", "-o", lib_arguments, BUSTER_ARRAY_LENGTH(lib_arguments), true, 42, arena);
            char* direct_arguments[] = {
                (char*)"-pie",
                (char*)"-dynamic-linker",
                interpreter.pointer,
                start_object,
                main_object,
                tls_object,
            };
            const String8 bytes = foreign_driver_test_invoke(tally, directory, "issue_module_base_exec", "-o", direct_arguments, BUSTER_ARRAY_LENGTH(direct_arguments), true, 42,
                                                             arena);
            static const uint8_t local_exec[] = { 0x48, 0xc7, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x66, 0x90 };
            foreign_test_expect(tally, bytes.pointer != 0 && foreign_driver_test_dynsym_matches(bytes, ET_DYN, "_TLS_MODULE_BASE_", 0, 0) == 0 &&
                                            !foreign_driver_test_rela_dyn_has(bytes, ET_DYN, R_X86_64_TLSDESC, UINT32_MAX, false, 0) &&
                                            foreign_driver_test_symbol_contains(bytes, ET_DYN, "fdriver_tls_get", local_exec, sizeof(local_exec), 32),
                                "an executable relaxes a gnu2 TLS descriptor access to local-exec", "issue_module_base_exec");
        }
    }
}

// A -T script's output section without a :phdr list goes where the last list before it says, as GNU ld and lld place it:
// also where the layout drops the empty section that has the list, and in the first list's segments where none comes
// before. By address alone, writable data after an empty .data joined the read-only text segment.
static void foreign_driver_test_script_phdrs(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const char text[] = "__attribute__((section(\"own\"))) int fdriver_phdrs_value = 7;\n"
                               "int fdriver_phdrs_zero;\n"
                               "void _start(void)\n{\n"
                               "    *(volatile int*)&fdriver_phdrs_value += 30;\n"
                               "    *(volatile int*)&fdriver_phdrs_zero += 5;\n"
                               "    __asm__ volatile(\"syscall\" : : \"a\"(60), \"D\"(*(volatile int*)&fdriver_phdrs_value + *(volatile int*)&fdriver_phdrs_zero));\n}\n";
    typedef struct PhdrsCase PhdrsCase;
    struct PhdrsCase
    {
        const char* name;
        const char* script;
        // The PT_LOADs' flags, in address order, and their physical addresses where they aren't the virtual ones.
        uint32_t flags[2];
        uint64_t physical[2];
        uint32_t loads;
        // The segments that hold the output section `own`, or 0 to leave them; and a section in the file that none loads.
        uint32_t own_segments;
        const char* unloaded;
        // An option beside the script, or null; the script's bytes in its note section `.n`, or 0 for none; and whether the
        // build-id note follows them there.
        const char* option;
        uint64_t note_bytes;
        bool build_id;
    };
    static const PhdrsCase cases[] = {
        {
            .name = "script_phdrs_dropped",
            .script = "PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }\n"
                      "SECTIONS { . = 0x400000; .text : { *(.text) } :text . = 0x401000; .data : { *(.data) } :data own : { *(own) } .bss : { *(.bss) } }\n",
            .flags = { PF_R | PF_X, PF_R | PF_W },
            .loads = 2,
        },
        {
            .name = "script_phdrs_first",
            .script = "PHDRS { all PT_LOAD FLAGS(7); }\n"
                      "SECTIONS { . = 0x400000; .text : { *(.text) } own : { *(own) } .bss : { *(.bss) } :all }\n",
            .flags = { PF_R | PF_W | PF_X },
            .loads = 1,
        },
        {
            // An AT that breaks the segment's delta: the bytes stay where the loader maps them.
            .name = "script_phdrs_at",
            .script = "PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }\n"
                      "SECTIONS { . = 0x400000; .text : { *(.text) } :text . = 0x401000; .keep : { LONG(1) } :data own : AT(0x900000) { *(own) } :data .bss : { *(.bss) } }\n",
            .flags = { PF_R | PF_X, PF_R | PF_W },
            .loads = 2,
            .own_segments = 1,
        },
        {
            // The physical address is the first section's of the segment, whatever a later one's AT says.
            .name = "script_phdrs_physical",
            .script = "PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }\n"
                      "SECTIONS { . = 0x400000; .text : AT(0x100000) { *(.text) } :text . = 0x401000; .keep : AT(0x800000) { LONG(1) } :data own : AT(0x700000) { *(own) } :data .bss : { *(.bss) } }\n",
            .flags = { PF_R | PF_X, PF_R | PF_W },
            .physical = { 0x100000, 0x800000 },
            .loads = 2,
            .own_segments = 1,
        },
        {
            // A section in a PT_LOAD and a PT_NOTE, at an address inside a page, and one that inherits both.
            .name = "script_phdrs_note",
            .script = "PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); note PT_NOTE FLAGS(4); }\n"
                      "SECTIONS { . = 0x400000; .text : { *(.text) } :text . = 0x401024; .keep : { LONG(9) } :data "
                      ".n : { LONG(4) LONG(4) LONG(1) LONG(0x554e47) LONG(7) } :data :note own : { *(own) } .bss : { *(.bss) } :data }\n",
            .flags = { PF_R | PF_X, PF_R | PF_W },
            .loads = 2,
            .own_segments = 2,
            .note_bytes = 20,
            .build_id = true,
        },
        {
            .name = "script_phdrs_note_alone",
            .script = "PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); note PT_NOTE FLAGS(4); }\n"
                      "SECTIONS { . = 0x400000; .text : { *(.text) } :text . = 0x401024; .keep : { LONG(9) } :data "
                      ".n : { LONG(4) LONG(4) LONG(1) LONG(0x554e47) LONG(7) } :data :note own : { *(own) } .bss : { *(.bss) } :data }\n",
            .flags = { PF_R | PF_X, PF_R | PF_W },
            .loads = 2,
            .own_segments = 2,
            .option = "--build-id=none",
            .note_bytes = 20,
        },
        {
            // The build-id note is aligned after contents of any size, and `own` starts after it.
            .name = "script_phdrs_note_uneven",
            .script = "PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); note PT_NOTE FLAGS(4); }\n"
                      "SECTIONS { . = 0x400000; .text : { *(.text) } :text . = 0x401024; "
                      ".n : { LONG(4) LONG(4) LONG(1) LONG(0x554e47) LONG(7) BYTE(1) } :data :note own : { *(own) } :data .bss : { *(.bss) } }\n",
            .flags = { PF_R | PF_X, PF_R | PF_W },
            .loads = 2,
            .own_segments = 1,
            .note_bytes = 21,
            .build_id = true,
        },
        {
            // A section in two PT_LOADs.
            .name = "script_phdrs_shared",
            .script = "PHDRS { one PT_LOAD FLAGS(7); two PT_LOAD FLAGS(7); }\n"
                      "SECTIONS { . = 0x400000; .text : { *(.text) } :one own : { *(own) } :one :two .last : { LONG(9) } :two .bss : { *(.bss) } }\n",
            .flags = { PF_R | PF_W | PF_X, PF_R | PF_W | PF_X },
            .loads = 2,
            .own_segments = 2,
        },
        {
            // :NONE keeps a section and the ones that inherit it out of every segment, and the next list ends that.
            .name = "script_phdrs_none",
            .script = "PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }\n"
                      "SECTIONS { . = 0x400000; .text : { *(.text) } :text . = 0x401000; .first : { LONG(1) } :NONE .after : { LONG(2) } "
                      ". = 0x402000; own : { *(own) } :data .bss : { *(.bss) } }\n",
            .flags = { PF_R | PF_X, PF_R | PF_W },
            .loads = 2,
            .own_segments = 1,
            .unloaded = ".after",
        },
    };
    static const char* const flags[3] = { "-O1", "-ffreestanding", "-fno-pic" };
    ForeignTestPath source;
    ForeignTestPath object;
    snprintf(source, sizeof(source), "%s/fdriver_script_phdrs.c", directory);
    snprintf(object, sizeof(object), "%s/fdriver_script_phdrs.o", directory);
    const bool ready = foreign_driver_test_compile_c(tally, "compile script headers fixture", source, object, text, flags, 3);
    for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const PhdrsCase* test = &cases[c];
        ForeignTestPath script;
        snprintf(script, sizeof(script), "%s/fdriver_%s.lds", directory, test->name);
        const bool written = foreign_test_write(script, test->script, strlen(test->script));
        foreign_test_expect(tally, written, "write script headers script", test->name);
        if (written)
        {
            char* arguments[] = { (char*)"-static", (char*)"-T", script, object, (char*)test->option };
            const uint32_t argument_count = BUSTER_ARRAY_LENGTH(arguments) - (test->option == 0 ? 1 : 0);
            const String8 bytes = foreign_driver_test_invoke(tally, directory, test->name, "-o", arguments, argument_count, true, 42, arena);
            const ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
            const Elf64_Shdr* own = executable_test_section(&image, "own");
            const Elf64_Shdr* unloaded = test->unloaded != 0 ? executable_test_section(&image, test->unloaded) : 0;
            uint32_t loads = 0;
            uint32_t owners = 0;
            bool same = image.valid && own != 0;
            bool consistent = image.valid && (test->unloaded == 0 || (unloaded != 0 && unloaded->sh_offset + unloaded->sh_size <= bytes.length));
            for (uint32_t p = 0; same && p < image.header->e_phnum; p += 1)
            {
                const Elf64_Phdr* segment = &image.program_headers[p];
                if (segment->p_type == PT_LOAD)
                {
                    const uint64_t physical = loads < test->loads && test->physical[loads] != 0 ? test->physical[loads] : segment->p_vaddr;
                    same = loads < test->loads && segment->p_flags == test->flags[loads] && segment->p_paddr == physical;
                    loads += 1;
                }
                owners += own->sh_addr >= segment->p_vaddr && own->sh_addr + own->sh_size <= segment->p_vaddr + segment->p_memsz;
                // What the loader needs of a segment: its offset and address are the same in their page, no more bytes in
                // the file than in memory, and each section's bytes where the segment puts its address.
                consistent = consistent && segment->p_filesz <= segment->p_memsz && segment->p_offset + segment->p_filesz <= bytes.length &&
                             (segment->p_align < 2 || segment->p_offset % segment->p_align == segment->p_vaddr % segment->p_align);
                for (uint32_t i = 1; i < image.header->e_shnum; i += 1)
                {
                    const Elf64_Shdr* section = &image.section_headers[i];
                    const bool within = (section->sh_flags & SHF_ALLOC) != 0 && section->sh_type != SHT_NOBITS && section->sh_addr >= segment->p_vaddr &&
                                        section->sh_addr + section->sh_size <= segment->p_vaddr + segment->p_memsz;
                    consistent = consistent && (!within || (section != unloaded && section->sh_offset - segment->p_offset == section->sh_addr - segment->p_vaddr &&
                                                            section->sh_offset + section->sh_size <= segment->p_offset + segment->p_filesz));
                }
            }
            for (uint32_t i = 1; image.valid && i < image.header->e_shnum; i += 1)
            {
                for (uint32_t j = 1; j < i; j += 1)
                {
                    const Elf64_Shdr* left = &image.section_headers[i];
                    const Elf64_Shdr* right = &image.section_headers[j];
                    consistent = consistent && ((left->sh_flags & right->sh_flags & SHF_ALLOC) == 0 || left->sh_addr >= right->sh_addr + right->sh_size ||
                                                right->sh_addr >= left->sh_addr + left->sh_size);
                }
            }
            foreign_test_expect(tally, consistent, "a script's segments map their sections' bytes, no two at one address", test->name);
            if (test->note_bytes != 0)
            {
                // The note: its header, "GNU" and a digest of 16 bytes that isn't all zeros.
                enum
                {
                    NOTE_BYTES = sizeof(Elf64_Nhdr) + 4 + 16
                };
                const Elf64_Shdr* notes = image.valid ? executable_test_section(&image, ".n") : 0;
                const uint64_t contents = test->build_id ? (test->note_bytes + 3) & ~UINT64_C(3) : test->note_bytes;
                const bool sized = notes != 0 && own != 0 && notes->sh_size == contents + (test->build_id ? NOTE_BYTES : 0) && notes->sh_offset + notes->sh_size <= bytes.length;
                foreign_test_expect(tally, sized && own->sh_addr == ((notes->sh_addr + notes->sh_size + 3) & ~UINT64_C(3)),
                                    "a script's note section has room for the build-id note alone, and the next section follows it", test->name);
                bool found = false;
                if (sized && test->build_id)
                {
                    static const uint8_t none[16] = { 0 };
                    Elf64_Nhdr header;
                    const char* note = bytes.pointer + notes->sh_offset + contents;
                    memcpy(&header, note, sizeof(header));
                    found = (notes->sh_addr + contents) % 4 == 0 && header.n_namesz == 4 && header.n_descsz == 16 && header.n_type == NT_GNU_BUILD_ID &&
                            memcmp(note + sizeof(header), "GNU", 4) == 0 && memcmp(note + sizeof(header) + 4, none, sizeof(none)) != 0;
                }
                foreign_test_expect(tally, found == test->build_id && foreign_driver_test_segments(bytes, PT_NOTE) == 1 && executable_test_section(&image, ".note.gnu.build-id") == 0,
                                    "a script's build-id note is whole, once and aligned, or not there", test->name);
            }
            foreign_test_expect(tally, test->own_segments == 0 || owners == test->own_segments, "a script's section is in every segment of its list", test->name);
            foreign_test_expect(tally, same && loads == test->loads, "a script's sections are in the segments of the last list before them", test->name);
        }
    }
}

// -Map names an archive member's object by its own member (#5910): every member of a three-member archive is taken,
// the first and the last included, and each is listed under its name at its function's address.
static void foreign_driver_test_map_members(ForeignTestTally* tally, const char* directory, Arena* arena, char* start_object)
{
    static const char* const texts[4] = {
        "int fdriver_map_f(void); int main(void) { return fdriver_map_f(); }\n",
        "int fdriver_map_g(void); int fdriver_map_f(void) { return fdriver_map_g(); }\n",
        "int fdriver_map_h(void); int fdriver_map_g(void) { return fdriver_map_h(); }\n",
        "int fdriver_map_h(void) { return 42; }\n",
    };
    static const char* const names[4] = { "main", "first", "middle", "last" };
    ForeignTestPath objects[4];
    bool ready = true;
    for (uint32_t i = 0; i < 4; i += 1)
    {
        ForeignTestPath source;
        snprintf(source, sizeof(source), "%s/fdriver_map_%s.c", directory, names[i]);
        snprintf(objects[i], sizeof(objects[i]), "%s/fdriver_map_%s.o", directory, names[i]);
        ready = foreign_driver_test_compile_c(tally, "compile map member fixture", source, objects[i], texts[i], 0, 0) && ready;
    }
    ForeignTestPath archive;
    ForeignTestPath map_path;
    snprintf(archive, sizeof(archive), "%s/libfdriver_map.a", directory);
    snprintf(map_path, sizeof(map_path), "%s/fdriver_map_members.map", directory);
    char* members[3] = { objects[1], objects[2], objects[3] };
    ready = ready && foreign_test_write_archive(archive, members, 3, false, arena);
    foreign_test_expect(tally, ready, "write map member archive", archive);
    if (ready)
    {
        char* arguments[] = { (char*)"-static", start_object, objects[0], archive, (char*)"-Map", map_path };
        const String8 bytes = foreign_driver_test_invoke(tally, directory, "map_members", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        const String8 map = foreign_test_read(arena, map_path);
        static const char* const functions[3] = { "fdriver_map_f", "fdriver_map_g", "fdriver_map_h" };
        for (uint32_t m = 0; bytes.pointer != 0 && m < 3; m += 1)
        {
            const Elf64_Sym symbol = foreign_driver_test_symbol(bytes, functions[m]);
            char row[128];
            snprintf(row, sizeof(row), "libfdriver_map.a(fdriver_map_%s.o)(.text) 0x%016llx ", names[m + 1], (unsigned long long)symbol.st_value);
            foreign_test_expect(tally, symbol.st_value != 0 && foreign_driver_test_contains(map, row), "the map names each archive member at its address", row);
        }
        // --trace: what the link loads, a line each, and nothing else.
        const char* const main_only[2] = { "int main(void) { return 42; }\n", "main_only" };
        ForeignTestPath source;
        ForeignTestPath alone;
        snprintf(source, sizeof(source), "%s/fdriver_map_%s.c", directory, main_only[1]);
        snprintf(alone, sizeof(alone), "%s/fdriver_map_%s.o", directory, main_only[1]);
        const bool made = foreign_driver_test_compile_c(tally, "compile trace fixture", source, alone, main_only[0], 0, 0);
        for (uint32_t t = 0; made && t < 4; t += 1)
        {
            const bool used = (t & 1) == 0;
            ForeignTestPath program;
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(program, sizeof(program), "%s/fdriver_trace_%u", directory, t);
            snprintf(output, sizeof(output), "%s.out", program);
            snprintf(errors, sizeof(errors), "%s.err", program);
            char* traced[] = {
                (char*)"/proc/self/exe", (char*)"link-foreign", (char*)(t < 2 ? "--trace" : "-t"), (char*)(t < 2 ? "--lanes=1" : "--lanes=3"),
                start_object, used ? objects[0] : alone, archive, (char*)"-o", program, 0,
            };
            char expected[5 * BUSTER_FOREIGN_TEST_PATH_BYTES];
            snprintf(expected, sizeof(expected), "%s\n%s\n", start_object, used ? objects[0] : alone);
            for (uint32_t m = 1; used && m < 4; m += 1)
            {
                const uint64_t length = strlen(expected);
                snprintf(expected + length, sizeof(expected) - length, "%s(fdriver_map_%s.o)\n", archive, names[m]);
            }
            const bool linked = test_run(traced, output, errors) == 0;
            const String8 trace = foreign_test_read(arena, output);
            foreign_test_expect(tally, linked && trace.length == strlen(expected) && memcmp(trace.pointer, expected, trace.length) == 0, "--trace names what the link loads",
                                trace.pointer);
        }
    }
}

// -Map lists an input only under an output section that holds it (#6017). A section that isn't loaded has address 0,
// and .tbss takes no addresses of its own: by address alone they repeated other sections' inputs. A long name makes
// .strtab and the debug strings reach past the loaded sections' addresses.
static void foreign_driver_test_map_sections(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, char* start_object)
{
    enum
    {
        NAME_LENGTH = 16000
    };
    static char name[NAME_LENGTH + 1];
    static char text[2 * NAME_LENGTH + 512];
    memset(name, 'n', NAME_LENGTH);
    snprintf(text, sizeof(text), "__thread int fdriver_map_tls[64];\n"
                                 "__thread int fdriver_map_tdata = 7;\n"
                                 "__attribute__((used, section(\".init_array\"))) static void* fdriver_map_slot = 0;\n"
                                 "int %s = 42;\nint main(void) { return %s; }\n", name, name);
    ForeignTestPath source;
    ForeignTestPath object;
    ForeignTestPath map_path;
    snprintf(source, sizeof(source), "%s/fdriver_map_sections.c", directory);
    snprintf(object, sizeof(object), "%s/fdriver_map_sections.o", directory);
    snprintf(map_path, sizeof(map_path), "%s/fdriver_map_sections.map", directory);
    static const char* const flags[2] = { "-g", "-fPIE" };
    if (foreign_driver_test_compile_c(tally, "compile map section fixture", source, object, text, flags, 2))
    {
        char* arguments[] = { (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, start_object, object, (char*)"-Map", map_path };
        const String8 bytes = foreign_driver_test_invoke(tally, directory, "map_sections", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
        const String8 map = foreign_test_read(arena, map_path);
        if (bytes.pointer != 0 && map.pointer != 0)
        {
            const ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
            const Elf64_Shdr* section = 0;
            uint32_t loaded = 0;
            uint32_t unloaded = 0;
            uint32_t misplaced = 0;
            static const char* const held[3] = { ".tdata", ".tbss", ".init_array" };
            uint32_t rows[3] = { 0 };
            char section_name[128] = { 0 };
            for (const char* line = map.pointer; line != 0 && *line != 0;)
            {
                const char* end = strchr(line, '\n');
                const size_t length = end != 0 ? (size_t)(end - line) : strlen(line);
                if (line[0] == '.')
                {
                    snprintf(section_name, sizeof(section_name), "%.*s", (int)strcspn(line, " \n"), line);
                    section = executable_test_section(&image, section_name);
                }
                else if (line[0] == ' ' && section != 0)
                {
                    const bool tbss_input = memmem(line, length, "(.tbss", 6) != 0;
                    const bool tbss_section = (section->sh_flags & SHF_TLS) != 0 && section->sh_type == SHT_NOBITS;
                    loaded += (section->sh_flags & SHF_ALLOC) != 0;
                    unloaded += (section->sh_flags & SHF_ALLOC) == 0;
                    misplaced += tbss_input != tbss_section;
                    for (uint32_t h = 0; h < 3; h += 1)
                    {
                        char input[64];
                        snprintf(input, sizeof(input), "fdriver_map_sections.o(%s) ", held[h]);
                        rows[h] += strcmp(section_name, held[h]) == 0 && memmem(line, length, input, strlen(input)) != 0;
                    }
                }
                else
                {
                    section = 0;
                }
                line = end != 0 ? end + 1 : 0;
            }
            foreign_test_expect(tally, executable_test_section(&image, ".debug_str") != 0 && executable_test_section(&image, ".strtab") != 0 &&
                                             executable_test_section(&image, ".tbss") != 0 && executable_test_section(&image, ".init_array") != 0,
                                "the map section fixture has its sections", map_path);
            foreign_test_expect(tally, loaded != 0 && unloaded == 0, "the map lists no input under an unloaded section", map.pointer);
            foreign_test_expect(tally, misplaced == 0, "the map lists .tbss inputs under .tbss alone", map.pointer);
            foreign_test_expect(tally, rows[0] == 1 && rows[1] == 1 && rows[2] == 1, "the map lists the fixture's .tdata, .tbss and .init_array once each", map.pointer);
        }
    }
}

// A -T script's __start_NAME and __stop_NAME (#6309), which the scripted layout defines for an output section NAME, a C
// identifier, that holds the input sections NAME, as GNU ld does: an orphan's and one that the script names. An object's
// definition, a --defsym and a script's assignment come before them, of 0 too, and a PROVIDE doesn't. Expressions that
// read them wait until that section is placed, but keep the dot where they stand, and so read the symbols' final
// values. Every output's sections and symbols must have their names: the orphans' bounds were left out of the tables'
// sizes, and .strtab's end was written over .shstrtab. The names are the linkers' extension, not C's: the fixtures
// subtract their addresses as integers, which is defined for an undefined weak one's 0 too.
#define BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT ".text : { *(.text) } "
#define BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA ".data : { *(.data) } .bss : { *(.bss) } "
static void foreign_driver_test_script_bounds(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    typedef enum BoundsObject
    {
        BOUNDS_STRONG,
        BOUNDS_WEAK,
        BOUNDS_OWN,
        BOUNDS_EMPTY,
        BOUNDS_ZERO,
        BOUNDS_NOBITS,
        BOUNDS_PROVIDED,
        BOUNDS_OBJECTS,
    } BoundsObject;
    // Each exits with 39 and the number of ints between the bounds, or in the address of fdriver_provided, except the one
    // that defines __start_bounds as an array.
    static const char* const texts[BOUNDS_OBJECTS] = {
        [BOUNDS_STRONG] = "__attribute__((section(\"bounds\"), used)) int fdriver_bounds_values[3] = { 5, 6, 7 };\n"
                          "__attribute__((section(\"filler\"), used)) int fdriver_bounds_filler[2] = { 1, 2 };\n"
                          "extern int __start_bounds[], __stop_bounds[];\n"
                          "int fdriver_name_after_the_bounds;\n"
                          "void _start(void) { __asm__ volatile(\"syscall\" : : \"a\"(60), \"D\"(((unsigned long)__stop_bounds - (unsigned long)__start_bounds) / 4 + 39)); }\n",
        [BOUNDS_WEAK] = "__attribute__((section(\"bounds\"), used)) int fdriver_bounds_values[3] = { 5, 6, 7 };\n"
                        "extern int __start_bounds[] __attribute__((weak)), __stop_bounds[] __attribute__((weak));\n"
                        "int fdriver_name_after_the_bounds;\n"
                        "void _start(void) { __asm__ volatile(\"syscall\" : : \"a\"(60), \"D\"(((unsigned long)__stop_bounds - (unsigned long)__start_bounds) / 4 + 39)); }\n",
        [BOUNDS_OWN] = "__attribute__((section(\"bounds\"), used)) int fdriver_bounds_values[3] = { 5, 6, 7 };\n"
                       "int __start_bounds[2] = { 42, 1 };\n"
                       "int fdriver_name_after_the_bounds;\n"
                       "void _start(void) { __asm__ volatile(\"syscall\" : : \"a\"(60), \"D\"(*(volatile int*)__start_bounds)); }\n",
        [BOUNDS_EMPTY] = "__asm__(\".section bounds,\\\"aw\\\",@progbits\\n.previous\\n\");\n"
                         "extern int __start_bounds[], __stop_bounds[];\n"
                         "int fdriver_name_after_the_bounds;\n"
                         "void _start(void) { __asm__ volatile(\"syscall\" : : \"a\"(60), \"D\"(((unsigned long)__stop_bounds - (unsigned long)__start_bounds) / 4 + 39)); }\n",
        [BOUNDS_ZERO] = "__asm__(\".globl __start_bounds\\n.set __start_bounds, 0\\n\");\n"
                        "__attribute__((section(\"bounds\"), used)) int fdriver_bounds_values[3] = { 5, 6, 7 };\n"
                        "extern int __start_bounds[], __stop_bounds[];\n"
                        "int fdriver_name_after_the_bounds;\n"
                        "void _start(void) { __asm__ volatile(\"syscall\" : : \"a\"(60), \"D\"(((unsigned long)__stop_bounds - (unsigned long)__start_bounds) / 4 + 39)); }\n",
        [BOUNDS_NOBITS] = "__asm__(\".section bounds,\\\"aw\\\",@nobits\\n.zero 12\\n.previous\\n\");\n"
                          "__attribute__((section(\"filler\"), used)) int fdriver_bounds_filler[2] = { 1, 2 };\n"
                          "extern int __start_bounds[], __stop_bounds[];\n"
                          "int fdriver_name_after_the_bounds;\n"
                          "void _start(void) { __asm__ volatile(\"syscall\" : : \"a\"(60), \"D\"(((unsigned long)__stop_bounds - (unsigned long)__start_bounds) / 4 + 39)); }\n",
        [BOUNDS_PROVIDED] = "extern int fdriver_provided[];\n"
                            "int fdriver_name_after_the_bounds;\n"
                            "void _start(void) { __asm__ volatile(\"syscall\" : : \"a\"(60), \"D\"((unsigned long)fdriver_provided / 4 + 39)); }\n",
    };
    typedef struct BoundsCase BoundsCase;
    struct BoundsCase
    {
        const char* name;
        // The statements of the script's SECTIONS, after the dot is set to 0x400000.
        const char* statements;
        BoundsObject object;
        int exit_status;
        // The diagnostic of a link that must be refused, or null.
        const char* refusal;
        // Whether the bounds are the output section's, in it, global and protected.
        bool bounded;
        // A symbol with a value of its own to check, or null, and whether that is .text's end.
        const char* symbol;
        uint64_t value;
        bool text_end;
        // An option beside the script, or null.
        const char* option;
        // The script's commands before SECTIONS, or null, and the flags of the segment that then holds the bounds.
        const char* headers;
        uint32_t segment_flags;
    };
    static const BoundsCase cases[] = {
        {
            .name = "script_bounds_orphan",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .exit_status = 42,
            .bounded = true,
        },
        {
            .name = "script_bounds_named",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds : { *(bounds) } " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .exit_status = 42,
            .bounded = true,
        },
        {
            .name = "script_bounds_filled",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds : { LONG(1) *(bounds) LONG(2) } " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .exit_status = 44,
            .bounded = true,
        },
        {
            .name = "script_bounds_weak",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .object = BOUNDS_WEAK,
            .exit_status = 42,
            .bounded = true,
        },
        {
            .name = "script_bounds_weak_discarded",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "/DISCARD/ : { *(bounds) } ",
            .object = BOUNDS_WEAK,
            .exit_status = 39,
        },
        {
            .name = "script_bounds_discarded",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "/DISCARD/ : { *(bounds) } ",
            .refusal = "undefined symbol: __st",
        },
        {
            .name = "script_bounds_renamed",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "other : { *(bounds) } " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .refusal = "undefined symbol: __st",
        },
        {
            .name = "script_bounds_own",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .object = BOUNDS_OWN,
            .exit_status = 42,
        },
        {
            .name = "script_bounds_assigned",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "__start_bounds = 0x1000; __stop_bounds = 0x1014; ",
            .exit_status = 44,
            .symbol = "__start_bounds",
            .value = 0x1000,
        },
        {
            .name = "script_bounds_provided",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "PROVIDE(__start_bounds = 0x1000); PROVIDE(__stop_bounds = 0x1014); ",
            .exit_status = 42,
            .bounded = true,
        },
        {
            .name = "script_bounds_empty",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .object = BOUNDS_EMPTY,
            .exit_status = 39,
        },
        {
            .name = "script_bounds_read_first",
            .statements = "total = __stop_bounds - __start_bounds; " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .exit_status = 42,
            .bounded = true,
            .symbol = "total",
            .value = 12,
        },
        {
            .name = "script_bounds_assert",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "ASSERT(__stop_bounds - __start_bounds == 12, \"size\") ",
            .exit_status = 42,
            .bounded = true,
        },
        {
            .name = "script_bounds_assert_false",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "ASSERT(__stop_bounds - __start_bounds <= 8, \"size\") ",
            .refusal = "executable writing failed: unsupported layout",
        },
        {
            .name = "script_bounds_dot",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "mark = . + (__stop_bounds - __start_bounds - 12); " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .exit_status = 42,
            .bounded = true,
            .symbol = "mark",
            .text_end = true,
        },
        // Two output sections of the name: the bounds are of the one with the input sections of the name, for the symbols
        // and for what the script reads between the two.
        {
            .name = "script_bounds_after_data",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds : { LONG(1) } between = __stop_bounds - __start_bounds; " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA
                          "ASSERT(__stop_bounds - __start_bounds == 12, \"size\") ",
            .exit_status = 42,
            .bounded = true,
            .symbol = "between",
            .value = 12,
        },
        {
            .name = "script_bounds_after_others",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds : { *(filler) } between = __stop_bounds - __start_bounds; bounds : { *(bounds) } "
                          BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "ASSERT(between == __stop_bounds - __start_bounds, \"size\") ",
            .exit_status = 42,
            .bounded = true,
            .symbol = "between",
            .value = 12,
        },
        {
            .name = "script_bounds_before_others",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds : { *(bounds) } between = __stop_bounds - __start_bounds; bounds : { *(filler) } "
                          BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "ASSERT(between == __stop_bounds - __start_bounds, \"size\") ",
            .exit_status = 42,
            .bounded = true,
            .symbol = "between",
            .value = 12,
        },
        // Orphans go into the script's section of their name, which its bounds span, at its address: 6 ints with the two of
        // `filler` and the LONG.
        {
            .name = "script_bounds_joined",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds 0x500000 : { *(filler) LONG(1) } between = __stop_bounds - __start_bounds; " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .exit_status = 45,
            .bounded = true,
            .symbol = "between",
            .value = 24,
        },
        {
            .name = "script_bounds_joined_address",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds 0x500000 : { *(none) } " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .exit_status = 42,
            .bounded = true,
            .symbol = "__start_bounds",
            .value = 0x500000,
        },
        {
            .name = "script_bounds_joined_header",
            .headers = "PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }\n",
            .statements = ".text : { *(.text) } :text bounds 0x500000 : { *(none) } :data .bss : { *(.bss) } :data ",
            .exit_status = 42,
            .bounded = true,
            .symbol = "__start_bounds",
            .value = 0x500000,
            .segment_flags = PF_R | PF_W,
        },
        // As in GNU ld, they don't go into a section that isn't loaded, holds another type, or has data alone; and
        // --orphan-handling=error refuses them wherever they would go.
        {
            .name = "script_bounds_apart_noload",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds (NOLOAD) : { *(filler) } " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .exit_status = 42,
            .bounded = true,
        },
        {
            .name = "script_bounds_apart_type",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds : { *(filler) } " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .object = BOUNDS_NOBITS,
            .exit_status = 42,
            .bounded = true,
        },
        {
            .name = "script_bounds_apart_data",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds : { LONG(1) *(none) } " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .exit_status = 42,
            .bounded = true,
        },
        {
            .name = "script_bounds_orphan_error",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds : { *(filler) } " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .refusal = "executable writing failed: unsupported layout",
            .option = "--orphan-handling=error",
        },
        {
            .name = "script_bounds_others_alone",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT "bounds : { *(filler) } other : { *(bounds) } " BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA,
            .refusal = "undefined symbol: __st",
        },
        // An absolute 0 is a definition, not a PROVIDE that has no value yet.
        {
            .name = "script_bounds_defsym_zero",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA
                          "PROVIDE(__start_bounds = 0x1000); __stop_bounds = 12; ",
            .exit_status = 42,
            .symbol = "__start_bounds",
            .option = "--defsym=__start_bounds=0",
        },
        {
            .name = "script_bounds_object_zero",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "PROVIDE(__start_bounds = 0x1000); __stop_bounds = 12; ",
            .object = BOUNDS_ZERO,
            .exit_status = 42,
            .symbol = "__start_bounds",
        },
        {
            .name = "script_provide_defsym_zero",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "PROVIDE(fdriver_provided = 0x1000); ",
            .object = BOUNDS_PROVIDED,
            .exit_status = 39,
            .symbol = "fdriver_provided",
            .option = "--defsym=fdriver_provided=0",
        },
        {
            .name = "script_provide_undefined",
            .statements = BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_TEXT BUSTER_FOREIGN_DRIVER_TEST_BOUNDS_DATA "PROVIDE(fdriver_provided = 12); ",
            .object = BOUNDS_PROVIDED,
            .exit_status = 42,
            .symbol = "fdriver_provided",
            .value = 12,
        },
    };
    static const char* const flags[3] = { "-O1", "-ffreestanding", "-fno-pic" };
    ForeignTestPath objects[BOUNDS_OBJECTS];
    bool ready = true;
    for (uint32_t i = 0; i < BOUNDS_OBJECTS; i += 1)
    {
        ForeignTestPath source;
        snprintf(source, sizeof(source), "%s/fdriver_script_bounds_%u.c", directory, i);
        snprintf(objects[i], sizeof(objects[i]), "%s/fdriver_script_bounds_%u.o", directory, i);
        ready = foreign_driver_test_compile_c(tally, "compile script bounds fixture", source, objects[i], texts[i], flags, 3) && ready;
    }
    for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const BoundsCase* test = &cases[c];
        ForeignTestPath script;
        char text[512];
        snprintf(script, sizeof(script), "%s/fdriver_%s.lds", directory, test->name);
        const int length = snprintf(text, sizeof(text), "%sSECTIONS { . = 0x400000; %s}\n", test->headers != 0 ? test->headers : "", test->statements);
        const bool written = length > 0 && (uint64_t)length < sizeof(text) && foreign_test_write(script, text, (uint64_t)length);
        foreign_test_expect(tally, written, "write script bounds script", test->name);
        char* arguments[] = { (char*)"-static", (char*)"-T", script, objects[test->object], (char*)test->option };
        const uint32_t argument_count = BUSTER_ARRAY_LENGTH(arguments) - (test->option == 0 ? 1 : 0);
        if (written && test->refusal != 0)
        {
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, test->name, arguments, argument_count, arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, test->refusal), "a script without the bounds' section is refused by name", test->name);
        }
        else if (written)
        {
            const String8 bytes = foreign_driver_test_invoke(tally, directory, test->name, "-o", arguments, argument_count, true, test->exit_status, arena);
            const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
            Elf64_Shdr code = { 0 };
            Elf64_Sym after = { 0 };
            const uint32_t code_index = foreign_driver_symbols_section(&table.image, ".text", &code);
            foreign_test_expect(tally, table.valid && bytes.pointer[table.image.section_names.sh_offset] == 0 && code_index != 0 && code_index != UINT32_MAX &&
                                             foreign_driver_symbols_find(&table, "fdriver_name_after_the_bounds", &after) == 1,
                                "a script's output has its sections' and symbols' names", test->name);
            if (test->bounded)
            {
                Elf64_Shdr section = { 0 };
                Elf64_Sym start = { 0 };
                Elf64_Sym stop = { 0 };
                const bool found = foreign_driver_symbols_find(&table, "__start_bounds", &start) == 1 && foreign_driver_symbols_find(&table, "__stop_bounds", &stop) == 1 &&
                                   start.st_shndx != SHN_UNDEF && start.st_shndx < table.image.elf.e_shnum;
                if (found)
                {
                    memcpy(&section, bytes.pointer + table.image.elf.e_shoff + (uint64_t)start.st_shndx * sizeof(section), sizeof(section));
                }
                foreign_test_expect(tally, found && strcmp(bytes.pointer + table.image.section_names.sh_offset + section.sh_name, "bounds") == 0 &&
                                                 stop.st_shndx == start.st_shndx && start.st_value == section.sh_addr &&
                                                 stop.st_value == section.sh_addr + section.sh_size &&
                                                 section.sh_type == (test->object == BOUNDS_NOBITS ? SHT_NOBITS : SHT_PROGBITS),
                                    "a script's section bounds are its section's start and end", test->name);
                if (test->headers != 0)
                {
                    const ExecutableTestImage image = executable_test_image_of(bytes, ET_EXEC);
                    bool held = false;
                    for (uint32_t p = 0; image.valid && p < image.header->e_phnum; p += 1)
                    {
                        const Elf64_Phdr* segment = &image.program_headers[p];
                        held = held || (segment->p_type == PT_LOAD && segment->p_flags == test->segment_flags && start.st_value >= segment->p_vaddr &&
                                        stop.st_value <= segment->p_vaddr + segment->p_filesz);
                    }
                    foreign_test_expect(tally, held, "a script's section has the orphans of its name in its segment", test->name);
                }
                const uint8_t info = ELF64_ST_INFO(STB_GLOBAL, STT_NOTYPE);
                foreign_test_expect(tally, start.st_info == info && stop.st_info == info && start.st_other == STV_PROTECTED && stop.st_other == STV_PROTECTED,
                                    "a script's section bounds are global and protected", test->name);
            }
            if (test->symbol != 0)
            {
                const uint64_t expected = test->text_end ? code.sh_addr + code.sh_size : test->value;
                Elf64_Sym symbol = { 0 };
                foreign_test_expect(tally, foreign_driver_symbols_find(&table, test->symbol, &symbol) == 1 && symbol.st_value == expected,
                                    "a script's assignment has its value", test->name);
            }
        }
    }
}

// Issue fixtures from ordinary compiled C: canonical PLT entries (#5553, #5555), .symver aliases in a versioned shared
// library (#5554), the large code model's sdata8 FDEs and GOT64 slots (#5581), and gnu2 TLS descriptors' module base
// (#5579).
// Fixups that no relocation makes right, each behind 300 other symbols, since the walk that names them once kept their
// targets in a byte (#5885), and valid ones beside a field that asks for that walk. The diagnostic must give the cause,
// the symbol and its number; a linked program must exit with 42.
typedef struct ForeignDriverRefusal ForeignDriverRefusal;
struct ForeignDriverRefusal
{
    const char* name;
    const char* options[2];
    // The assembly after the 300 symbols, from main on, and the diagnostic's cause and symbol, or 0 for a link that
    // succeeds.
    const char* text;
    const char* cause;
    // --defsym's symbol comes before the inputs'.
    bool first;
};

static const ForeignDriverRefusal foreign_driver_refusals[] = {
    {
        .name = "shared_pc32",
        .options = { "-shared" },
        .text = ".data\n.globl fdriver_g\nfdriver_g: .quad 5\n.text\nmovq fdriver_g(%rip), %rax\n",
        .cause = "(dynamic relocation): fdriver_g in ",
    },
    {
        .name = "pie_abs32",
        .options = { "-pie" },
        .text = ".data\n.globl fdriver_g\nfdriver_g: .quad 5\n.text\nmovl $fdriver_g, %eax\n",
        .cause = "(absolute 32-bit relocation): fdriver_g in ",
    },
    {
        .name = "pie_zero",
        .options = { "-pie" },
        .text = ".weak fdriver_g\n.hidden fdriver_g\nleaq fdriver_g(%rip), %rax\n",
        .cause = "(relocation to address 0): fdriver_g in ",
    },
    // The counts refused these and the walk didn't, whatever the number.
    {
        .name = "shared_pc16",
        .options = { "-shared" },
        .text = ".globl fdriver_g\nfdriver_g: ret\n.data\n.reloc ., R_X86_64_PC16, fdriver_g\n.value 0\n",
        .cause = "(dynamic relocation): fdriver_g in ",
    },
    {
        .name = "pie_pc16",
        .options = { "-pie" },
        .text = ".weak fdriver_g\n.data\n.reloc ., R_X86_64_PC16, fdriver_g\n.value 0\n",
        .cause = "(dynamic relocation): fdriver_g in ",
    },
    {
        .name = "symbolic_pc32",
        .options = { "-shared", "-Bsymbolic" },
        .text = "movq fdriver_g(%rip), %rax\n",
        .cause = "(dynamic relocation): fdriver_g in ",
    },
    {
        .name = "shared_absent_descriptor",
        .options = { "-shared" },
        .text = ".weak fdriver_g\n.hidden fdriver_g\nleaq fdriver_g@tlsdesc(%rip), %rax\ncall *fdriver_g@tlscall(%rax)\n",
        .cause = "(shared-library relocation): fdriver_g in ",
    },
    // Neither did: the GOT moves, and an absolute symbol doesn't.
    {
        .name = "pie_gotoff64",
        .options = { "-pie", "--defsym=fdriver_g=16" },
        .text = ".reloc ., R_X86_64_GOTOFF64, fdriver_g\n.quad 0\n",
        .cause = "(absolute relocation): fdriver_g in ",
        .first = true,
    },
    // The walk refused these, once a 32-bit field that takes address 0 asked for it.
    {
        .name = "shared_pltoff64",
        .options = { "-shared" },
        .text = ".globl fdriver_g\nfdriver_g: ret\n.reloc ., R_X86_64_PLTOFF64, fdriver_g\n.quad 0\n"
                ".weak fdriver_a\n.hidden fdriver_a\n.data\n.long fdriver_a\n",
    },
    {
        .name = "symbolic_tlsgd",
        .options = { "-shared", "-Bsymbolic" },
        .text = ".byte 0x66\nleaq fdriver_g@tlsgd(%rip), %rdi\n.value 0x6666\nrex64\ncall __tls_get_addr@PLT\n"
                ".weak fdriver_a\n.hidden fdriver_a\n.data\n.long fdriver_a\n",
    },
    // A weak thread-local that nothing defines is at the thread pointer in every executable, through a descriptor too.
    {
        .name = "static_absent_descriptor",
        .options = { "-static" },
        .text = ".weak fdriver_g\nleaq fdriver_g@tlsdesc(%rip), %rax\ncall *fdriver_g@tlscall(%rax)\naddl $42, %eax\nret\n",
    },
    {
        .name = "pie_absent_descriptor",
        .options = { "-pie" },
        .text = ".weak fdriver_g\nleaq fdriver_g@tlsdesc(%rip), %rax\ncall *fdriver_g@tlscall(%rax)\naddl $42, %eax\nret\n",
    },
};

static void foreign_driver_test_refusals(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, char* start_object)
{
    static const char before[] =
        ".macro fdriver_before\n"
        ".globl fdriver_before\\@\n"
        ".hidden fdriver_before\\@\n"
        "fdriver_before\\@: .byte 0\n"
        ".endm\n"
        ".section .note.GNU-stack,\"\",@progbits\n"
        ".data\n"
        ".rept 300\n"
        "fdriver_before\n"
        ".endr\n"
        ".text\n"
        ".globl main\n"
        "main:\n";
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(foreign_driver_refusals); i += 1)
    {
        const ForeignDriverRefusal* refusal = &foreign_driver_refusals[i];
        const bool library = strcmp(refusal->options[0], "-shared") == 0;
        ForeignTestPath source;
        ForeignTestPath object;
        char name[64];
        char text[2048];
        snprintf(name, sizeof(name), "refusal_%s", refusal->name);
        snprintf(source, sizeof(source), "%s/fdriver_%s.S", directory, name);
        snprintf(object, sizeof(object), "%s/fdriver_%s.o", directory, name);
        const int length = snprintf(text, sizeof(text), "%s%s", before, refusal->text);
        const bool made = length > 0 && (uint64_t)length < sizeof(text) && foreign_driver_test_compile_c(tally, "assemble a refusal's object", source, object, text, 0, 0);
        char* arguments[8];
        uint32_t count = 0;
        for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(refusal->options) && refusal->options[o] != 0; o += 1)
        {
            arguments[count++] = (char*)refusal->options[o];
        }
        if (strcmp(refusal->options[0], "-pie") == 0)
        {
            arguments[count++] = (char*)"-dynamic-linker";
            arguments[count++] = interpreter.pointer;
        }
        if (!library)
        {
            arguments[count++] = start_object;
        }
        arguments[count++] = object;
        if (made && refusal->cause != 0)
        {
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, name, arguments, count, arena);
            const char* number = diagnostic.pointer != 0 ? strstr(diagnostic.pointer, "symbol ") : 0;
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, refusal->cause), "a refusal gives its cause and its symbol", diagnostic.pointer);
            foreign_test_expect(tally, number != 0 && (strtoul(number + 7, 0, 10) > 255) != refusal->first, "a refused symbol's number is past a byte", diagnostic.pointer);
        }
        else if (made && library)
        {
            ForeignTestPath output;
            snprintf(output, sizeof(output), "%s/libfdriver_%s.so", directory, name);
            foreign_driver_test_link_shared(tally, directory, name, output, arguments, count);
        }
        else if (made)
        {
            foreign_driver_test_invoke(tally, directory, name, "-o", arguments, count, true, 42, arena);
        }
    }
}

// The names that a program and a needed library both define are the program's exports, whichever has fewer names and so
// is asked for the other's (foreign_link_dynamic_mark_library): one library of three exports, and the same with 64 more.
// One of the names is the library's at a version that isn't its default.
static void foreign_driver_test_shared_names(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter)
{
    static const char library_text[] =
        "#ifdef MORE\n"
        "#define ONE(n) int fdriver_sn_more_##n(void) { return n; }\n"
        "#define EIGHT(n) ONE(n##0) ONE(n##1) ONE(n##2) ONE(n##3) ONE(n##4) ONE(n##5) ONE(n##6) ONE(n##7)\n"
        "EIGHT(1) EIGHT(2) EIGHT(3) EIGHT(4) EIGHT(5) EIGHT(6) EIGHT(7) EIGHT(8)\n"
        "#endif\n"
        "int fdriver_sn_old_1(void) { return 1; }\n"
        "__asm__(\".symver fdriver_sn_old_1, fdriver_sn_old@V1\");\n"
        "int fdriver_sn_both(void) { return 2; }\n"
        "int fdriver_sn_used(void) { return 30; }\n";
    static const char version_text[] = "V1 { global: fdriver_sn_old; fdriver_sn_both; fdriver_sn_used; fdriver_sn_more_*; local: *; };\n";
    static const char main_text[] =
        "int fdriver_sn_used(void);\n"
        "int fdriver_sn_old(void) { return 3; }\n"
        "int fdriver_sn_both(void) { return 4; }\n"
        "int fdriver_sn_own(void) { return 5; }\n"
        "void _start(void)\n"
        "{\n"
        "    int status = fdriver_sn_used() + fdriver_sn_old() + fdriver_sn_both() + fdriver_sn_own();\n"
        "    __asm__ volatile(\"syscall\" : : \"a\"(231), \"D\"(status) : \"rcx\", \"r11\", \"memory\");\n"
        "}\n";
    static const char* const flags[] = { "-O2", "-fPIC", "-fno-stack-protector", "-DMORE" };
    ForeignTestPath source;
    ForeignTestPath object;
    ForeignTestPath versions;
    snprintf(source, sizeof(source), "%s/fdriver_sn_main.c", directory);
    snprintf(object, sizeof(object), "%s/fdriver_sn_main.o", directory);
    snprintf(versions, sizeof(versions), "%s/fdriver_sn.map", directory);
    const bool made = foreign_driver_test_compile_c(tally, "compile the shared names' program", source, object, main_text, flags, 3) &&
                      foreign_test_write(versions, version_text, strlen(version_text));
    for (uint32_t more = 0; made && more < 2; more += 1)
    {
        const char* const name = more != 0 ? "sn_large" : "sn_small";
        ForeignTestPath library_source;
        ForeignTestPath library_object;
        ForeignTestPath library;
        snprintf(library_source, sizeof(library_source), "%s/fdriver_%s.c", directory, name);
        snprintf(library_object, sizeof(library_object), "%s/fdriver_%s.o", directory, name);
        snprintf(library, sizeof(library), "%s/libfdriver_%s.so", directory, name);
        char* library_inputs[] = { (char*)"--version-script", versions, library_object };
        const bool shared = foreign_driver_test_compile_c(tally, "compile the shared names' library", library_source, library_object, library_text, flags, 3 + more) &&
                            foreign_driver_test_link_shared(tally, directory, name, library, library_inputs, BUSTER_ARRAY_LENGTH(library_inputs));
        for (uint32_t lanes = 1; shared && lanes <= 3; lanes += 1)
        {
            char lane_option[] = "--lanes=1";
            lane_option[sizeof(lane_option) - 2] = (char)('0' + lanes);
            char* inputs[] = { lane_option, (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, object, library };
            const String8 output = foreign_driver_test_invoke(tally, directory, name, "-o", inputs, BUSTER_ARRAY_LENGTH(inputs), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(output, "fdriver_sn_both"), "export a name that the library defines", name);
            foreign_test_expect(tally, foreign_driver_test_dynamic_exported(output, "fdriver_sn_old"), "export a name that the library defines at an old version", name);
            foreign_test_expect(tally, !foreign_driver_test_dynamic_exported(output, "fdriver_sn_own"), "keep a name that the library doesn't have", name);
        }
    }
}

// -shared --dynamic-list (#6639): all defined symbols bind locally except STV_DEFAULT exported symbols matching
// the list, overriding -Bsymbolic* regardless of option order and without emitting DT_SYMBOLIC/DF_SYMBOLIC.
// --export-dynamic-symbol(-list) alone keeps unlisted symbols preemptible, and with -Bsymbolic* exempts listed
// symbols. Protected, hidden and version-script-localized definitions always bind locally even when listed.
static void foreign_driver_test_shared_dynamic_list(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter)
{
    static const char library_text[] =
        "__attribute__((noinline)) int dl_fn_listed(void) { return 0; }\n"
        "__attribute__((noinline)) int dl_fn_unlisted(void) { return 0; }\n"
        "__attribute__((noinline, weak)) int dl_fn_weak_listed(void) { return 0; }\n"
        "__attribute__((noinline, weak)) int dl_fn_weak_unlisted(void) { return 0; }\n"
        "__attribute__((noinline, visibility(\"protected\"))) int dl_fn_protected(void) { return 0; }\n"
        "__attribute__((noinline, visibility(\"hidden\"))) int dl_fn_hidden(void) { return 0; }\n"
        "int dl_data_listed = 0;\n"
        "int dl_data_unlisted = 0;\n"
        "__attribute__((visibility(\"protected\"))) int dl_data_protected = 0;\n"
        "__attribute__((visibility(\"hidden\"))) int dl_data_hidden = 0;\n"
        "int (*dl_fp_listed)(void) = dl_fn_listed;\n"
        "int (*dl_fp_unlisted)(void) = dl_fn_unlisted;\n"
        "int* dl_dp_listed = &dl_data_listed;\n"
        "int* dl_dp_unlisted = &dl_data_unlisted;\n"
        "__attribute__((noinline)) int dl_probe(void)\n"
        "{\n"
        "    int fn_l = dl_fn_listed();\n"
        "    int fn_u = dl_fn_unlisted();\n"
        "    int fn_wl = dl_fn_weak_listed();\n"
        "    int fn_wu = dl_fn_weak_unlisted();\n"
        "    int da_l = dl_data_listed;\n"
        "    int da_u = dl_data_unlisted;\n"
        "    int prot_hid = dl_fn_protected() | dl_fn_hidden() | dl_data_protected | dl_data_hidden;\n"
        "    int ptr_bad = (dl_fp_listed() != fn_l) || (dl_fp_unlisted() != fn_u) || (*dl_dp_listed != da_l) || (*dl_dp_unlisted != da_u);\n"
        "    return (fn_l & 1) | ((fn_u & 1) << 1) | ((fn_wl & 1) << 2) | ((fn_wu & 1) << 3) |\n"
        "           ((da_l & 1) << 4) | ((da_u & 1) << 5) | ((prot_hid ? 1 : 0) << 6) | ((ptr_bad ? 1 : 0) << 7);\n"
        "}\n";
    static const char main_text[] =
        "int dl_fn_listed(void) { return 1; }\n"
        "int dl_fn_unlisted(void) { return 1; }\n"
        "int dl_fn_weak_listed(void) { return 1; }\n"
        "int dl_fn_weak_unlisted(void) { return 1; }\n"
        "int dl_fn_protected(void) { return 1; }\n"
        "int dl_fn_hidden(void) { return 1; }\n"
        "int dl_data_listed = 1;\n"
        "int dl_data_unlisted = 1;\n"
        "int dl_data_protected = 1;\n"
        "int dl_data_hidden = 1;\n"
        "extern int dl_probe(void);\n"
        "void _start(void)\n"
        "{\n"
        "    int status = dl_probe();\n"
        "    __asm__ volatile(\"syscall\" : : \"a\"(231), \"D\"(status) : \"rcx\", \"r11\", \"memory\");\n"
        "}\n";
    static const char list_text[] =
        "{ dl_fn_listed; dl_fn_weak_listed; dl_data_listed; dl_fn_protected; dl_fn_hidden; dl_data_protected; dl_data_hidden; };\n";
    static const char wild_text[] = "{ dl_*_listed; };\n";
    static const char part1_text[] = "{ dl_fn_listed; dl_fn_weak_listed; };\n";
    static const char part2_text[] = "{ dl_data_listed; };\n";
    static const char version_text[] =
        "VER_1 { global: dl_probe; dl_fn_weak_listed; dl_fn_unlisted; dl_data_unlisted; local: dl_fn_listed; dl_data_listed; *; };\n";
    static const char* const flags[] = { "-O2", "-fPIC", "-fno-stack-protector", "-fsemantic-interposition", "-ffunction-sections", "-fdata-sections" };
    ForeignTestPath lib_source;
    ForeignTestPath lib_object;
    ForeignTestPath main_source;
    ForeignTestPath main_object;
    ForeignTestPath list_path;
    ForeignTestPath wild_path;
    ForeignTestPath part1_path;
    ForeignTestPath part2_path;
    ForeignTestPath version_path;
    snprintf(lib_source, sizeof(lib_source), "%s/fdriver_sdl_lib.c", directory);
    snprintf(lib_object, sizeof(lib_object), "%s/fdriver_sdl_lib.o", directory);
    snprintf(main_source, sizeof(main_source), "%s/fdriver_sdl_main.c", directory);
    snprintf(main_object, sizeof(main_object), "%s/fdriver_sdl_main.o", directory);
    snprintf(list_path, sizeof(list_path), "%s/fdriver_sdl.list", directory);
    snprintf(wild_path, sizeof(wild_path), "%s/fdriver_sdl_wild.list", directory);
    snprintf(part1_path, sizeof(part1_path), "%s/fdriver_sdl_p1.list", directory);
    snprintf(part2_path, sizeof(part2_path), "%s/fdriver_sdl_p2.list", directory);
    snprintf(version_path, sizeof(version_path), "%s/fdriver_sdl.map", directory);
    const bool ready = foreign_driver_test_compile_c(tally, "compile shared dynamic-list library", lib_source, lib_object, library_text, flags, BUSTER_ARRAY_LENGTH(flags)) &&
                       foreign_driver_test_compile_c(tally, "compile shared dynamic-list program", main_source, main_object, main_text, flags, 3) &&
                       foreign_test_write(list_path, list_text, strlen(list_text)) &&
                       foreign_test_write(wild_path, wild_text, strlen(wild_text)) &&
                       foreign_test_write(part1_path, part1_text, strlen(part1_text)) &&
                       foreign_test_write(part2_path, part2_text, strlen(part2_text)) &&
                       foreign_test_write(version_path, version_text, strlen(version_text));
    if (ready)
    {
        typedef struct SharedDynamicListCase SharedDynamicListCase;
        struct SharedDynamicListCase
        {
            const char* name;
            char* const* extra;
            uint32_t extra_count;
            int expected_exit;
            bool version_localized;
            bool expect_fn_listed_reloc;
            bool expect_fn_unlisted_reloc;
            bool expect_data_listed_reloc;
            bool expect_data_unlisted_reloc;
        };
        char* const args_default[] = { 0 };
        char* const args_dl[] = { (char*)"--dynamic-list", list_path };
        char* const args_bsym_dl[] = { (char*)"-Bsymbolic", (char*)"--dynamic-list", list_path };
        char* const args_dl_bsym[] = { (char*)"--dynamic-list", list_path, (char*)"-Bsymbolic" };
        char* const args_bsymfn_dl[] = { (char*)"-Bsymbolic-functions", (char*)"--dynamic-list", list_path };
        char* const args_dl_bsymfn[] = { (char*)"--dynamic-list", list_path, (char*)"-Bsymbolic-functions" };
        char* const args_bsymnw_dl[] = { (char*)"-Bsymbolic-non-weak-functions", (char*)"--dynamic-list", list_path };
        char* const args_wild[] = { (char*)"--dynamic-list", wild_path };
        char* const args_two[] = { (char*)"--dynamic-list", part1_path, (char*)"--dynamic-list", part2_path };
        char* const args_vs_dl[] = { (char*)"--version-script", version_path, (char*)"--dynamic-list", list_path };
        char* const args_eds_only[] = { (char*)"--export-dynamic-symbol=dl_fn_listed" };
        char* const args_edsl_only[] = { (char*)"--export-dynamic-symbol-list", list_path };
        char* const args_bsym_eds[] = { (char*)"-Bsymbolic", (char*)"--export-dynamic-symbol=dl_fn_listed" };
        char* const args_bsymfn_eds[] = { (char*)"-Bsymbolic-functions", (char*)"--export-dynamic-symbol=dl_fn_listed" };
        char* const args_gc_icf[] = { (char*)"--dynamic-list", list_path, (char*)"--gc-sections", (char*)"--icf=all" };
        const SharedDynamicListCase cases[] = {
            {
                .name = "sdl_default",
                .extra = args_default,
                .extra_count = 0,
                .expected_exit = 63,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = true,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = true,
            },
            {
                .name = "sdl_dl",
                .extra = args_dl,
                .extra_count = BUSTER_ARRAY_LENGTH(args_dl),
                .expected_exit = 21,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = false,
            },
            {
                .name = "sdl_bsym_dl",
                .extra = args_bsym_dl,
                .extra_count = BUSTER_ARRAY_LENGTH(args_bsym_dl),
                .expected_exit = 21,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = false,
            },
            {
                .name = "sdl_dl_bsym",
                .extra = args_dl_bsym,
                .extra_count = BUSTER_ARRAY_LENGTH(args_dl_bsym),
                .expected_exit = 21,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = false,
            },
            {
                .name = "sdl_bsymfn_dl",
                .extra = args_bsymfn_dl,
                .extra_count = BUSTER_ARRAY_LENGTH(args_bsymfn_dl),
                .expected_exit = 21,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = false,
            },
            {
                .name = "sdl_dl_bsymfn",
                .extra = args_dl_bsymfn,
                .extra_count = BUSTER_ARRAY_LENGTH(args_dl_bsymfn),
                .expected_exit = 21,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = false,
            },
            {
                .name = "sdl_bsymnw_dl",
                .extra = args_bsymnw_dl,
                .extra_count = BUSTER_ARRAY_LENGTH(args_bsymnw_dl),
                .expected_exit = 21,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = false,
            },
            {
                .name = "sdl_wild",
                .extra = args_wild,
                .extra_count = BUSTER_ARRAY_LENGTH(args_wild),
                .expected_exit = 21,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = false,
            },
            {
                .name = "sdl_two",
                .extra = args_two,
                .extra_count = BUSTER_ARRAY_LENGTH(args_two),
                .expected_exit = 21,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = false,
            },
            {
                .name = "sdl_vs_dl",
                .extra = args_vs_dl,
                .extra_count = BUSTER_ARRAY_LENGTH(args_vs_dl),
                .expected_exit = 4,
                .version_localized = true,
                .expect_fn_listed_reloc = false,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = false,
                .expect_data_unlisted_reloc = false,
            },
            {
                .name = "sdl_eds_only",
                .extra = args_eds_only,
                .extra_count = BUSTER_ARRAY_LENGTH(args_eds_only),
                .expected_exit = 63,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = true,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = true,
            },
            {
                .name = "sdl_edsl_only",
                .extra = args_edsl_only,
                .extra_count = BUSTER_ARRAY_LENGTH(args_edsl_only),
                .expected_exit = 63,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = true,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = true,
            },
            {
                .name = "sdl_bsym_eds",
                .extra = args_bsym_eds,
                .extra_count = BUSTER_ARRAY_LENGTH(args_bsym_eds),
                .expected_exit = 1,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = false,
                .expect_data_unlisted_reloc = false,
            },
            {
                .name = "sdl_bsymfn_eds",
                .extra = args_bsymfn_eds,
                .extra_count = BUSTER_ARRAY_LENGTH(args_bsymfn_eds),
                .expected_exit = 49,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = true,
            },
            {
                .name = "sdl_gc_icf",
                .extra = args_gc_icf,
                .extra_count = BUSTER_ARRAY_LENGTH(args_gc_icf),
                .expected_exit = 21,
                .version_localized = false,
                .expect_fn_listed_reloc = true,
                .expect_fn_unlisted_reloc = false,
                .expect_data_listed_reloc = true,
                .expect_data_unlisted_reloc = false,
            },
        };
        String8 single_lane_bytes = { 0 };
        for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
        {
            const SharedDynamicListCase* entry = &cases[c];
            ForeignTestPath library;
            snprintf(library, sizeof(library), "%s/libfdriver_%s.so", directory, entry->name);
            char* lib_inputs[16];
            uint32_t count = 0;
            lib_inputs[count++] = (char*)"--lanes=1";
            for (uint32_t e = 0; e < entry->extra_count; e += 1)
            {
                lib_inputs[count++] = entry->extra[e];
            }
            lib_inputs[count++] = lib_object;
            const bool linked = foreign_driver_test_link_shared(tally, directory, entry->name, library, lib_inputs, count);
            if (linked)
            {
                const String8 bytes = foreign_test_read(arena, library);
                const DynamicTestImage image = dynamic_test_image(bytes);
                uint64_t dyn_flags = 0;
                uint64_t sym_tag = 0;
                const bool has_df_symbolic = image.valid && dynamic_test_tag(&image, DT_FLAGS, &dyn_flags) && (dyn_flags & DF_SYMBOLIC) != 0;
                const bool has_dt_symbolic = image.valid && dynamic_test_tag(&image, DT_SYMBOLIC, &sym_tag);
                foreign_test_expect(tally, image.valid && !has_df_symbolic && !has_dt_symbolic,
                                    "shared dynamic-list outputs omit DT_SYMBOLIC and DF_SYMBOLIC", entry->name);
                const bool fn_listed_exp = foreign_driver_test_dynsym_visibility(bytes, "dl_fn_listed") == STV_DEFAULT;
                const bool fn_unlisted_exp = foreign_driver_test_dynsym_visibility(bytes, "dl_fn_unlisted") == STV_DEFAULT;
                const bool data_listed_exp = foreign_driver_test_dynsym_visibility(bytes, "dl_data_listed") == STV_DEFAULT;
                const bool data_unlisted_exp = foreign_driver_test_dynsym_visibility(bytes, "dl_data_unlisted") == STV_DEFAULT;
                const bool prot_exp = foreign_driver_test_dynsym_visibility(bytes, "dl_fn_protected") == STV_PROTECTED &&
                                      foreign_driver_test_dynsym_visibility(bytes, "dl_data_protected") == STV_PROTECTED;
                const bool hid_absent = !foreign_driver_test_dynamic_exported(bytes, "dl_fn_hidden") &&
                                        !foreign_driver_test_dynamic_exported(bytes, "dl_data_hidden");
                const bool exports_ok = entry->version_localized
                                            ? (!foreign_driver_test_dynamic_exported(bytes, "dl_fn_listed") &&
                                               !foreign_driver_test_dynamic_exported(bytes, "dl_data_listed") &&
                                               fn_unlisted_exp && data_unlisted_exp && hid_absent)
                                            : (fn_listed_exp && fn_unlisted_exp && data_listed_exp && data_unlisted_exp && prot_exp && hid_absent);
                foreign_test_expect(tally, exports_ok, "shared dynamic-list preserves .dynsym exports and visibility", entry->name);
                const bool relocs_ok =
                    foreign_dynamic_test_relocation(&image, "dl_fn_listed", R_X86_64_GLOB_DAT) == entry->expect_fn_listed_reloc &&
                    foreign_dynamic_test_relocation(&image, "dl_fn_listed", R_X86_64_64) == entry->expect_fn_listed_reloc &&
                    foreign_dynamic_test_relocation(&image, "dl_fn_unlisted", R_X86_64_GLOB_DAT) == entry->expect_fn_unlisted_reloc &&
                    foreign_dynamic_test_relocation(&image, "dl_fn_unlisted", R_X86_64_64) == entry->expect_fn_unlisted_reloc &&
                    foreign_dynamic_test_relocation(&image, "dl_data_listed", R_X86_64_GLOB_DAT) == entry->expect_data_listed_reloc &&
                    foreign_dynamic_test_relocation(&image, "dl_data_listed", R_X86_64_64) == entry->expect_data_listed_reloc &&
                    foreign_dynamic_test_relocation(&image, "dl_data_unlisted", R_X86_64_GLOB_DAT) == entry->expect_data_unlisted_reloc &&
                    foreign_dynamic_test_relocation(&image, "dl_data_unlisted", R_X86_64_64) == entry->expect_data_unlisted_reloc &&
                    !foreign_dynamic_test_relocation(&image, "dl_fn_protected", R_X86_64_GLOB_DAT) &&
                    !foreign_dynamic_test_relocation(&image, "dl_data_protected", R_X86_64_GLOB_DAT);
                foreign_test_expect(tally, relocs_ok, "shared dynamic-list emits dynamic relocations only for preemptible symbols", entry->name);
                char* exe_inputs[] = {
                    (char*)"-pie",
                    (char*)"-dynamic-linker",
                    interpreter.pointer,
                    (char*)"-E",
                    main_object,
                    library,
                };
                foreign_driver_test_invoke(tally, directory, entry->name, "-o", exe_inputs, BUSTER_ARRAY_LENGTH(exe_inputs), true, entry->expected_exit, arena);
                if (c == 1)
                {
                    single_lane_bytes = bytes;
                }
            }
        }
        // Multi-lane byte identity for -shared --dynamic-list.
        ForeignTestPath multi_library;
        snprintf(multi_library, sizeof(multi_library), "%s/libfdriver_sdl_dl_lanes3.so", directory);
        char* multi_inputs[] = { (char*)"--lanes=3", (char*)"--dynamic-list", list_path, lib_object };
        if (single_lane_bytes.length != 0 && foreign_driver_test_link_shared(tally, directory, "sdl_dl_lanes3", multi_library, multi_inputs, BUSTER_ARRAY_LENGTH(multi_inputs)))
        {
            const String8 multi_bytes = foreign_test_read(arena, multi_library);
            foreign_test_expect(tally, multi_bytes.length == single_lane_bytes.length &&
                                           memcmp(multi_bytes.pointer, single_lane_bytes.pointer, single_lane_bytes.length) == 0,
                                "shared --dynamic-list output is byte-identical across lane counts", "sdl_dl_lanes3");
        }
    }
}

// Whether `bytes` (ET_DYN or ET_EXEC) has an R_X86_64_COPY relocation in .rela.dyn (for `name`, or any when `name` is 0).
static bool foreign_driver_test_has_copy_reloc(String8 bytes, const char* name)
{
    ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
    if (!image.valid)
    {
        image = executable_test_image_of(bytes, ET_EXEC);
    }
    const Elf64_Shdr* rela = image.valid ? executable_test_section(&image, ".rela.dyn") : 0;
    const Elf64_Shdr* dynsym = image.valid ? executable_test_section(&image, ".dynsym") : 0;
    const Elf64_Shdr* dynstr = image.valid ? executable_test_section(&image, ".dynstr") : 0;
    const uint64_t rela_count = rela != 0 && rela->sh_entsize == sizeof(Elf64_Rela) ? rela->sh_size / sizeof(Elf64_Rela) : 0;
    const uint64_t sym_count = dynsym != 0 && dynsym->sh_entsize == sizeof(Elf64_Sym) ? dynsym->sh_size / sizeof(Elf64_Sym) : 0;
    bool found = false;
    for (uint64_t i = 0; !found && dynsym != 0 && dynstr != 0 && i < rela_count; i += 1)
    {
        Elf64_Rela entry;
        memcpy(&entry, bytes.pointer + rela->sh_offset + i * sizeof(entry), sizeof(entry));
        if (ELF64_R_TYPE(entry.r_info) == R_X86_64_COPY)
        {
            const uint64_t sym_idx = ELF64_R_SYM(entry.r_info);
            if (name == 0)
            {
                found = true;
            }
            else if (sym_idx < sym_count)
            {
                Elf64_Sym sym;
                memcpy(&sym, bytes.pointer + dynsym->sh_offset + sym_idx * sizeof(sym), sizeof(sym));
                found = sym.st_name < dynstr->sh_size && strcmp(bytes.pointer + dynstr->sh_offset + sym.st_name, name) == 0;
            }
        }
    }
    return found;
}

// --gc-sections defers copy relocations and -no-pie canonical PLT exports until after section GC marks surviving
// fixups (#6627): dropped references never trigger copy relocations, bogus canonical PLT entries, or protected /
// zero-size / -z nocopyreloc refusals, while live references still create copies (with DSO aliases) or refuse by name.
static void foreign_driver_test_gc_copies(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter)
{
    static const char library_text[] =
        "__attribute__((visibility(\"protected\"))) int gc_protected = 5;\n"
        "int gc_copied = 6;\n"
        "extern int gc_copied_alias __attribute__((alias(\"gc_copied\")));\n"
        "int gc_live = 11;\n"
        "extern int gc_live_alias __attribute__((alias(\"gc_live\")));\n"
        "__attribute__((noinline)) int gc_func(void) { return 17; }\n"
        "__attribute__((noinline)) int gc_live_func(void) { return 23; }\n"
        "int gc_lib_inc_copied(void) { gc_copied += 10; return gc_copied; }\n"
        "__asm__(\".data\\n.globl gc_empty\\n.type gc_empty, @object\\n.size gc_empty, 0\\ngc_empty: .long 0\\n\");\n";
    static const char got_reader_text[] =
        "extern int gc_copied;\n"
        "extern int gc_lib_inc_copied(void);\n"
        "int gc_read_via_got(void)\n"
        "{\n"
        "    int lib_val = gc_lib_inc_copied();\n"
        "    return lib_val == gc_copied && lib_val == 16;\n"
        "}\n";
    static const char dropped_only_text[] =
        "extern int gc_protected, gc_copied, gc_empty;\n"
        "extern int gc_func(void);\n"
        "extern int gc_read_via_got(void);\n"
        "int unused_protected(void) { return gc_protected; }\n"
        "int unused_copied(void) { return gc_copied; }\n"
        "int unused_empty(void) { return gc_empty; }\n"
        "void* unused_func_ptr(void) { return (void*)&gc_func; }\n"
        "void _start(void)\n"
        "{\n"
        "    int status = gc_read_via_got() ? 42 : 1;\n"
        "    __asm__ volatile(\"syscall\" : : \"a\"(231), \"D\"(status) : \"rcx\", \"r11\", \"memory\");\n"
        "}\n";
    static const char live_copy_text[] =
        "extern int gc_protected, gc_copied, gc_empty, gc_live, gc_live_alias;\n"
        "extern int gc_func(void), gc_live_func(void);\n"
        "int unused_protected(void) { return gc_protected; }\n"
        "int unused_copied(void) { return gc_copied; }\n"
        "int unused_empty(void) { return gc_empty; }\n"
        "void* unused_func_ptr(void) { return (void*)&gc_func; }\n"
        "int (*volatile live_fp)(void) = gc_live_func;\n"
        "void _start(void)\n"
        "{\n"
        "    int ok = gc_live == 11 && gc_live_alias == 11 && live_fp() == 23;\n"
        "    int status = ok ? 42 : 1;\n"
        "    __asm__ volatile(\"syscall\" : : \"a\"(231), \"D\"(status) : \"rcx\", \"r11\", \"memory\");\n"
        "}\n";
    static const char live_protected_text[] =
        "extern int gc_protected;\n"
        "void _start(void)\n"
        "{\n"
        "    int status = gc_protected;\n"
        "    __asm__ volatile(\"syscall\" : : \"a\"(231), \"D\"(status) : \"rcx\", \"r11\", \"memory\");\n"
        "}\n";
    static const char live_empty_text[] =
        "extern int gc_empty;\n"
        "void _start(void)\n"
        "{\n"
        "    int status = gc_empty;\n"
        "    __asm__ volatile(\"syscall\" : : \"a\"(231), \"D\"(status) : \"rcx\", \"r11\", \"memory\");\n"
        "}\n";
    static const char* const pic_flags[] = { "-O1", "-fPIC", "-fno-stack-protector", "-ffunction-sections", "-fdata-sections" };
    static const char* const nopie_flags[] = { "-O1", "-fno-pie", "-fno-stack-protector", "-ffunction-sections", "-fdata-sections" };
    static const char* const pie_flags[] = { "-O1", "-fPIE", "-fno-stack-protector", "-ffunction-sections", "-fdata-sections" };
    ForeignTestPath lib_src;
    ForeignTestPath lib_obj;
    ForeignTestPath lib_so;
    ForeignTestPath got_src;
    ForeignTestPath got_obj;
    ForeignTestPath dropped_nopie_src;
    ForeignTestPath dropped_nopie_obj;
    ForeignTestPath dropped_pie_src;
    ForeignTestPath dropped_pie_obj;
    ForeignTestPath live_src;
    ForeignTestPath live_obj;
    ForeignTestPath prot_src;
    ForeignTestPath prot_obj;
    ForeignTestPath empty_src;
    ForeignTestPath empty_obj;
    snprintf(lib_src, sizeof(lib_src), "%s/fdriver_gccopy_lib.c", directory);
    snprintf(lib_obj, sizeof(lib_obj), "%s/fdriver_gccopy_lib.o", directory);
    snprintf(lib_so, sizeof(lib_so), "%s/libfdriver_gccopy.so", directory);
    snprintf(got_src, sizeof(got_src), "%s/fdriver_gccopy_got.c", directory);
    snprintf(got_obj, sizeof(got_obj), "%s/fdriver_gccopy_got.o", directory);
    snprintf(dropped_nopie_src, sizeof(dropped_nopie_src), "%s/fdriver_gccopy_drop_nopie.c", directory);
    snprintf(dropped_nopie_obj, sizeof(dropped_nopie_obj), "%s/fdriver_gccopy_drop_nopie.o", directory);
    snprintf(dropped_pie_src, sizeof(dropped_pie_src), "%s/fdriver_gccopy_drop_pie.c", directory);
    snprintf(dropped_pie_obj, sizeof(dropped_pie_obj), "%s/fdriver_gccopy_drop_pie.o", directory);
    snprintf(live_src, sizeof(live_src), "%s/fdriver_gccopy_live.c", directory);
    snprintf(live_obj, sizeof(live_obj), "%s/fdriver_gccopy_live.o", directory);
    snprintf(prot_src, sizeof(prot_src), "%s/fdriver_gccopy_prot.c", directory);
    snprintf(prot_obj, sizeof(prot_obj), "%s/fdriver_gccopy_prot.o", directory);
    snprintf(empty_src, sizeof(empty_src), "%s/fdriver_gccopy_empty.c", directory);
    snprintf(empty_obj, sizeof(empty_obj), "%s/fdriver_gccopy_empty.o", directory);
    char* lib_inputs[] = { (char*)"-Bsymbolic", lib_obj };
    const bool ready =
        foreign_driver_test_compile_c(tally, "compile gc-copy library", lib_src, lib_obj, library_text, pic_flags, BUSTER_ARRAY_LENGTH(pic_flags)) &&
        foreign_driver_test_link_shared(tally, directory, "gccopy_lib", lib_so, lib_inputs, BUSTER_ARRAY_LENGTH(lib_inputs)) &&
        foreign_driver_test_compile_c(tally, "compile gc-copy GOT reader", got_src, got_obj, got_reader_text, pic_flags, BUSTER_ARRAY_LENGTH(pic_flags)) &&
        foreign_driver_test_compile_c(tally, "compile gc-copy dropped no-pie", dropped_nopie_src, dropped_nopie_obj, dropped_only_text, nopie_flags, BUSTER_ARRAY_LENGTH(nopie_flags)) &&
        foreign_driver_test_compile_c(tally, "compile gc-copy dropped pie", dropped_pie_src, dropped_pie_obj, dropped_only_text, pie_flags, BUSTER_ARRAY_LENGTH(pie_flags)) &&
        foreign_driver_test_compile_c(tally, "compile gc-copy live", live_src, live_obj, live_copy_text, nopie_flags, BUSTER_ARRAY_LENGTH(nopie_flags)) &&
        foreign_driver_test_compile_c(tally, "compile gc-copy live protected", prot_src, prot_obj, live_protected_text, nopie_flags, BUSTER_ARRAY_LENGTH(nopie_flags)) &&
        foreign_driver_test_compile_c(tally, "compile gc-copy live empty", empty_src, empty_obj, live_empty_text, nopie_flags, BUSTER_ARRAY_LENGTH(nopie_flags));
    if (ready)
    {
        // Dropped protected/copied/empty/canonical-PLT in -no-pie (with and without -z nocopyreloc) and -pie, on 1 & 3 lanes.
        String8 nopie_lane1 = { 0 };
        String8 live_lane1 = { 0 };
        for (uint32_t lanes = 1; lanes <= 3; lanes += 2)
        {
            char lane_opt[] = "--lanes=1";
            lane_opt[sizeof(lane_opt) - 2] = (char)('0' + lanes);
            char name[48];
            snprintf(name, sizeof(name), "gccopy_drop_nopie_l%u", lanes);
            char* args_nopie[] = { lane_opt, (char*)"-no-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)"--gc-sections", dropped_nopie_obj, got_obj, lib_so };
            const String8 nopie_bytes = foreign_driver_test_invoke(tally, directory, name, "-o", args_nopie, BUSTER_ARRAY_LENGTH(args_nopie), true, 42, arena);
            foreign_test_expect(tally, !foreign_driver_test_has_copy_reloc(nopie_bytes, 0) && !foreign_driver_test_dynamic_exported(nopie_bytes, "gc_func"),
                                "--gc-sections -no-pie drops unused copies and unused canonical PLT exports", name);
            if (lanes == 1)
            {
                nopie_lane1 = nopie_bytes;
            }
            else
            {
                foreign_test_expect(tally, nopie_bytes.length == nopie_lane1.length && memcmp(nopie_bytes.pointer, nopie_lane1.pointer, nopie_lane1.length) == 0,
                                    "--gc-sections deferred-copy output is byte-identical across lane counts", name);
            }
            snprintf(name, sizeof(name), "gccopy_drop_nocopy_l%u", lanes);
            char* args_nocopy[] = { lane_opt, (char*)"-no-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)"--gc-sections", (char*)"-z", (char*)"nocopyreloc", dropped_nopie_obj, got_obj, lib_so };
            const String8 nocopy_bytes = foreign_driver_test_invoke(tally, directory, name, "-o", args_nocopy, BUSTER_ARRAY_LENGTH(args_nocopy), true, 42, arena);
            foreign_test_expect(tally, !foreign_driver_test_has_copy_reloc(nocopy_bytes, 0),
                                "--gc-sections -z nocopyreloc allows dropped direct references", name);
            snprintf(name, sizeof(name), "gccopy_drop_pie_l%u", lanes);
            char* args_pie[] = { lane_opt, (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)"--gc-sections", dropped_pie_obj, got_obj, lib_so };
            const String8 pie_bytes = foreign_driver_test_invoke(tally, directory, name, "-o", args_pie, BUSTER_ARRAY_LENGTH(args_pie), true, 42, arena);
            foreign_test_expect(tally, !foreign_driver_test_has_copy_reloc(pie_bytes, 0),
                                "--gc-sections -pie drops unused PC32 copy references", name);
            snprintf(name, sizeof(name), "gccopy_live_l%u", lanes);
            char* args_live[] = { lane_opt, (char*)"-no-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)"--gc-sections", (char*)"--icf=all", live_obj, lib_so };
            const String8 live_bytes = foreign_driver_test_invoke(tally, directory, name, "-o", args_live, BUSTER_ARRAY_LENGTH(args_live), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_has_copy_reloc(live_bytes, "gc_live") &&
                                           !foreign_driver_test_has_copy_reloc(live_bytes, "gc_copied") &&
                                           foreign_driver_test_dynamic_exported(live_bytes, "gc_live_alias") &&
                                           foreign_driver_test_dynamic_exported(live_bytes, "gc_live_func") &&
                                           !foreign_driver_test_dynamic_exported(live_bytes, "gc_func"),
                                "--gc-sections keeps live copies, DSO aliases and canonical PLTs while dropping dead ones", name);
            if (lanes == 1)
            {
                live_lane1 = live_bytes;
            }
            else
            {
                foreign_test_expect(tally, live_bytes.length == live_lane1.length && memcmp(live_bytes.pointer, live_lane1.pointer, live_lane1.length) == 0,
                                    "--gc-sections live-copy output is byte-identical across lane counts", name);
            }
        }
        // Live protected, zero-size, and -z nocopyreloc references are still refused, naming the symbol.
        char* refuse_prot[] = { (char*)"-no-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)"--gc-sections", prot_obj, lib_so };
        const String8 diag_prot = foreign_driver_test_diagnostic(tally, directory, "gccopy_refuse_prot", refuse_prot, BUSTER_ARRAY_LENGTH(refuse_prot), arena);
        foreign_test_expect(tally, diag_prot.pointer != 0 && strstr(diag_prot.pointer, "gc_protected") != 0,
                            "--gc-sections still refuses live protected copy by name", diag_prot.pointer);
        char* refuse_empty[] = { (char*)"-no-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)"--gc-sections", empty_obj, lib_so };
        const String8 diag_empty = foreign_driver_test_diagnostic(tally, directory, "gccopy_refuse_empty", refuse_empty, BUSTER_ARRAY_LENGTH(refuse_empty), arena);
        foreign_test_expect(tally, diag_empty.pointer != 0 && strstr(diag_empty.pointer, "gc_empty") != 0,
                            "--gc-sections still refuses live zero-size copy by name", diag_empty.pointer);
        char* refuse_nocopy[] = { (char*)"-no-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)"--gc-sections", (char*)"-z", (char*)"nocopyreloc", live_obj, lib_so };
        const String8 diag_nocopy = foreign_driver_test_diagnostic(tally, directory, "gccopy_refuse_nocopy", refuse_nocopy, BUSTER_ARRAY_LENGTH(refuse_nocopy), arena);
        foreign_test_expect(tally, diag_nocopy.pointer != 0 && strstr(diag_nocopy.pointer, "gc_live") != 0,
                            "--gc-sections -z nocopyreloc still refuses live copy by name", diag_nocopy.pointer);
    }
}

// Both dialects of TLS access in one link, to the same symbols and to others: __tls_get_addr's relax in an executable
// whose descriptor for an import doesn't, a shared library gives a symbol that both reach a pair for each, and its
// descriptor for a symbol that nothing preempts (hidden, or any with -Bsymbolic) has the symbol's offset. The dialects
// are in two objects and, joined by -r, in one; they reach default, hidden, local and imported symbols; and each output
// has the same bytes on every count of lanes. The programs need the system's libc, without which the loader can't
// allocate a library's thread-locals.
static void foreign_driver_test_tls_dialects(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, char* start_object, const ForeignTestSystem* system)
{
    static const char library_text[] = "__thread int fdriver_td_import = 5;\n";
    static const char own_text[] =
        "__thread int fdriver_td_a = 1, fdriver_td_b = 2, fdriver_td_c = 3, fdriver_td_d = 4;\n"
        "__attribute__((visibility(\"hidden\"))) __thread int fdriver_td_h = 6;\n";
    // Each function returns an address, so that both dialects' can be compared. The descriptor of the hidden one is
    // spelled out, since clang reaches it from the module's base.
    static const char access_text[] =
        "#define JOIN2(a, b) a##b\n"
        "#define JOIN(a, b) JOIN2(a, b)\n"
        "#define ACCESS(name) int* JOIN(BY, name)(void) { return &name; }\n"
        "extern __thread int fdriver_td_a, ONLY, fdriver_td_d, fdriver_td_import;\n"
        "ACCESS(fdriver_td_a)\n"
        "ACCESS(ONLY)\n"
        "ACCESS(fdriver_td_d)\n"
        "ACCESS(fdriver_td_import)\n"
        "static __thread int local = LOCAL, other = 1;\n"
        "int JOIN(BY, local)(void) { other += 1; return local * other; }\n"
        "#ifdef DESCRIBED\n"
        "__asm__(\".hidden fdriver_td_h\\n.globl gnu2_fdriver_td_h\\n.type gnu2_fdriver_td_h, @function\\ngnu2_fdriver_td_h: subq $8, %rsp\\n\"\n"
        "        \"leaq fdriver_td_h@tlsdesc(%rip), %rax\\ncall *fdriver_td_h@tlscall(%rax)\\naddq %fs:0, %rax\\naddq $8, %rsp\\nret\\n\");\n"
        "#else\n"
        "extern __attribute__((visibility(\"hidden\"))) __thread int fdriver_td_h;\n"
        "ACCESS(fdriver_td_h)\n"
        "#endif\n";
    static const char main_text[] =
        "int *gnu_fdriver_td_a(void), *gnu_fdriver_td_b(void), *gnu_fdriver_td_d(void), *gnu_fdriver_td_import(void), *gnu_fdriver_td_h(void);\n"
        "int *gnu2_fdriver_td_a(void), *gnu2_fdriver_td_c(void), *gnu2_fdriver_td_d(void), *gnu2_fdriver_td_import(void), *gnu2_fdriver_td_h(void);\n"
        "int gnu_local(void), gnu2_local(void);\n"
        "int main(void)\n"
        "{\n"
        "    if (*gnu_fdriver_td_a() != 1 || *gnu_fdriver_td_b() != 2 || *gnu_fdriver_td_d() != 4 || *gnu_fdriver_td_import() != 5) return 1;\n"
        "    if (*gnu2_fdriver_td_a() != 1 || *gnu2_fdriver_td_c() != 3 || *gnu2_fdriver_td_d() != 4 || *gnu2_fdriver_td_import() != 5) return 2;\n"
        "    if (gnu_fdriver_td_a() != gnu2_fdriver_td_a() || gnu_fdriver_td_d() != gnu2_fdriver_td_d()) return 3;\n"
        "    if (*gnu_fdriver_td_h() != 6 || gnu_fdriver_td_h() != gnu2_fdriver_td_h()) return 4;\n"
        "    if (gnu_local() != 14 || gnu2_local() != 16) return 5;\n"
        "    return gnu_fdriver_td_import() == gnu2_fdriver_td_import() ? 42 : 6;\n"
        "}\n";
    static const struct
    {
        const char* name;
        const char* text;
        const char* flags[7];
        uint32_t count;
    } sources[] = {
        { "library", library_text, { "-O2", "-fPIC" }, 2 },
        { "own", own_text, { "-O2", "-fPIC" }, 2 },
        { "gnu", access_text, { "-O2", "-fPIC", "-mtls-dialect=gnu", "-DBY=gnu_", "-DONLY=fdriver_td_b", "-DLOCAL=7" }, 6 },
        { "gnu2", access_text, { "-O2", "-fPIC", "-mtls-dialect=gnu2", "-DBY=gnu2_", "-DONLY=fdriver_td_c", "-DLOCAL=8", "-DDESCRIBED" }, 7 },
        { "main", main_text, { "-O2", "-fPIC" }, 2 },
    };
    static const struct
    {
        const char* name;
        const char* kind;
        // The library's -Bsymbolic, or an option that is the default.
        const char* option;
    } kinds[] = {
        { "pie", "-pie", "-Bdynamic" },
        { "no_pie", "-no-pie", "-Bdynamic" },
        { "shared", "-shared", "-Bdynamic" },
        { "symbolic", "-shared", "-Bsymbolic" },
    };
    ForeignTestPath objects[BUSTER_ARRAY_LENGTH(sources)];
    ForeignTestPath library;
    ForeignTestPath joined;
    bool made = system->found;
    foreign_test_expect(tally, made, "find system libraries for the TLS dialects", 0);
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(sources); i += 1)
    {
        ForeignTestPath source;
        snprintf(source, sizeof(source), "%s/fdriver_td_%s.c", directory, sources[i].name);
        snprintf(objects[i], sizeof(objects[i]), "%s/fdriver_td_%s.o", directory, sources[i].name);
        made = foreign_driver_test_compile_c(tally, "compile a TLS dialect's fixture", source, objects[i], sources[i].text, sources[i].flags, sources[i].count) && made;
    }
    snprintf(library, sizeof(library), "%s/libfdriver_td.so", directory);
    snprintf(joined, sizeof(joined), "%s/fdriver_td_joined.o", directory);
    char* library_inputs[] = { (char*)"-soname", (char*)"libfdriver_td.so", objects[0] };
    made = made && foreign_driver_test_link_shared(tally, directory, "td_library", library, library_inputs, BUSTER_ARRAY_LENGTH(library_inputs));
    if (made)
    {
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(output, sizeof(output), "%s/fdriver_td_joined.out", directory);
        snprintf(errors, sizeof(errors), "%s/fdriver_td_joined.err", directory);
        char* arguments[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-r", objects[2], objects[3], (char*)"-o", joined, 0 };
        made = test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, made, "join both TLS dialects in one object", joined);
    }
    for (uint32_t c = 0; made && c < 2 * BUSTER_ARRAY_LENGTH(kinds); c += 1)
    {
        const uint32_t k = c / 2;
        const bool together = c % 2 != 0;
        const bool shared = strcmp(kinds[k].kind, "-shared") == 0;
        const uint64_t saved = arena->length;
        String8 first = { 0 };
        for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
        {
            char name[64];
            char soname[80];
            char lanes[16];
            ForeignTestPath accesses;
            snprintf(name, sizeof(name), "td_%s_%s_%u", kinds[k].name, together ? "one" : "two", foreign_test_lanes[l]);
            snprintf(soname, sizeof(soname), "libfdriver_%s.so", name);
            snprintf(lanes, sizeof(lanes), "%u", foreign_test_lanes[l]);
            snprintf(accesses, sizeof(accesses), "%s/%s", directory, soname);
            char* inputs[] = {
                (char*)"--lanes",
                lanes,
                (char*)kinds[k].option,
                together ? joined : objects[2],
                together ? (char*)"-Bdynamic" : objects[3],
                objects[1],
                library,
            };
            char* program[24] = {
                shared ? (char*)"-pie" : (char*)kinds[k].kind,
                (char*)"-dynamic-linker",
                interpreter.pointer,
                (char*)"-rpath",
                (char*)"$ORIGIN",
                start_object,
                objects[4],
                (char*)system->directories[0],
                (char*)system->directories[1],
                (char*)system->directories[2],
            };
            uint32_t count = 10;
            if (shared)
            {
                program[count++] = accesses;
                program[count++] = library;
            }
            else
            {
                memcpy(program + count, inputs, sizeof(inputs));
                count += BUSTER_ARRAY_LENGTH(inputs);
            }
            program[count++] = (char*)"-lc";
            // A library's program is linked and run once, on its first count of lanes.
            const bool linked = !shared || foreign_driver_test_link_shared(tally, directory, name, accesses, inputs, BUSTER_ARRAY_LENGTH(inputs));
            String8 bytes = { 0 };
            if (linked && (!shared || l == 0))
            {
                bytes = foreign_driver_test_invoke(tally, directory, name, "-o", program, count, true, 42, arena);
            }
            bytes = shared && linked ? foreign_test_read(arena, accesses) : bytes;
            first = l == 0 ? bytes : first;
            foreign_test_expect(tally, bytes.length != 0 && foreign_driver_test_same(first, bytes), "both TLS dialects' output is the same on every count of lanes", name);
        }
        arena_pop_to(arena, saved);
    }
}

// Checks that every SHF_ALLOC section header in `bytes` is disjoint, precedes all non-alloc sections, and stands in
// ascending address (and file-offset) order, and that --emit-relocs SHT_RELA sections match their target sections.
static bool foreign_driver_test_alloc_ordered(String8 bytes, uint16_t elf_type)
{
    const ExecutableTestImage image = executable_test_image_of(bytes, elf_type);
    bool ok = image.valid;
    uint64_t prev_end = 0;
    uint64_t prev_off = 0;
    bool seen_nonalloc = false;
    const Elf64_Shdr* symtab = executable_test_section(&image, ".symtab");
    const uint32_t symtab_ndx = symtab != 0 ? (uint32_t)(symtab - image.section_headers) : 0;
    const uint64_t sym_count = symtab != 0 ? symtab->sh_size / sizeof(Elf64_Sym) : 0;
    for (uint32_t i = 1; ok && i < image.header->e_shnum; i += 1)
    {
        const Elf64_Shdr* s = &image.section_headers[i];
        const bool alloc = (s->sh_flags & SHF_ALLOC) != 0;
        const bool tls = (s->sh_flags & SHF_TLS) != 0;
        const bool nobits = s->sh_type == SHT_NOBITS;
        if (alloc)
        {
            ok = !seen_nonalloc;
            if (!(tls && nobits))
            {
                ok = ok && s->sh_addr >= prev_end;
                prev_end = s->sh_addr + s->sh_size;
                if (!nobits)
                {
                    ok = ok && s->sh_offset >= prev_off && s->sh_offset <= bytes.length && s->sh_size <= bytes.length - s->sh_offset;
                    prev_off = s->sh_offset + s->sh_size;
                }
            }
        }
        else
        {
            seen_nonalloc = true;
            if (s->sh_type == SHT_RELA && (s->sh_flags & SHF_INFO_LINK) != 0)
            {
                ok = symtab != 0 && s->sh_link == symtab_ndx && s->sh_info != 0 && s->sh_info < image.header->e_shnum &&
                     s->sh_offset <= bytes.length && s->sh_size <= bytes.length - s->sh_offset && s->sh_size % sizeof(Elf64_Rela) == 0;
                const Elf64_Shdr* target = ok ? &image.section_headers[s->sh_info] : 0;
                const uint64_t count = s->sh_size / sizeof(Elf64_Rela);
                uint64_t previous = 0;
                for (uint64_t r = 0; ok && r < count; r += 1)
                {
                    Elf64_Rela entry;
                    memcpy(&entry, bytes.pointer + s->sh_offset + r * sizeof(entry), sizeof(entry));
                    const uint64_t base = (target->sh_flags & SHF_ALLOC) != 0 ? target->sh_addr : 0;
                    ok = (r == 0 || entry.r_offset > previous) && ELF64_R_SYM(entry.r_info) < sym_count &&
                         ELF64_R_TYPE(entry.r_info) != R_X86_64_NONE && entry.r_offset >= base && entry.r_offset - base < target->sh_size;
                    previous = entry.r_offset;
                }
            }
        }
    }
    return ok;
}

// Runs GNU strip, strip -g, and objcopy on `input_path`, expecting exit 0 and empty stderr (no lma-adjusted warnings),
// and when `run_binary` is true executes each transformed binary expecting exit code `expected_exit`.
static void foreign_driver_test_strip_tools(ForeignTestTally* tally, const char* directory, const char* input_path, const char* label, bool run_binary,
                                            int expected_exit, Arena* arena)
{
    static const char* const suffixes[] = { "strip", "strip_g", "objcopy" };
    for (uint32_t t = 0; t < BUSTER_ARRAY_LENGTH(suffixes); t += 1)
    {
        ForeignTestPath transformed;
        ForeignTestPath tool_out;
        ForeignTestPath tool_err;
        ForeignTestPath run_out;
        ForeignTestPath run_err;
        snprintf(transformed, sizeof(transformed), "%s/fdriver_%s.%s", directory, label, suffixes[t]);
        snprintf(tool_out, sizeof(tool_out), "%s.out", transformed);
        snprintf(tool_err, sizeof(tool_err), "%s.err", transformed);
        snprintf(run_out, sizeof(run_out), "%s.run.out", transformed);
        snprintf(run_err, sizeof(run_err), "%s.run.err", transformed);
        char* strip_args[] = { (char*)"strip", (char*)"-o", transformed, (char*)input_path, 0 };
        char* stripg_args[] = { (char*)"strip", (char*)"-g", (char*)"-o", transformed, (char*)input_path, 0 };
        char* objcopy_args[] = { (char*)"objcopy", (char*)input_path, transformed, 0 };
        char** argv = t == 0 ? strip_args : t == 1 ? stripg_args : objcopy_args;
        const int rc = test_run(argv, tool_out, tool_err);
        const String8 stderr_bytes = foreign_test_read(arena, tool_err);
        char detail[128];
        snprintf(detail, sizeof(detail), "%s (%s)", label, suffixes[t]);
        foreign_test_expect(tally, rc == 0 && stderr_bytes.length == 0, "GNU strip/objcopy succeeds without lma warnings", detail);
        if (rc == 0 && run_binary)
        {
            char* run_args[] = { transformed, 0 };
            const int exit_code = test_run(run_args, run_out, run_err);
            foreign_test_expect(tally, exit_code == expected_exit, "stripped/copied executable runs with expected status", detail);
        }
    }
}

// #6760: allocated non-dot sections (like glibc's rodata.cst32) and __start_/__stop_ sets across RO/RW/BSS/CODE/RELRO
// must have disjoint, address-ordered section headers, right symbol st_shndx, valid --emit-relocs, and survive GNU
// strip, strip -g, and objcopy without lma adjustments or runtime crashes (including static glibc C and C++ with EH).
static void foreign_driver_test_disjoint_sections(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, const ForeignTestSystem* system)
{
    const uint64_t saved = arena->length;
    Runtime static_runtime = { 0 };
    const bool have_static = system->found && runtime_discover(&static_runtime, RUNTIME_KIND_STATIC) == RUNTIME_ERROR_NONE;
    foreign_test_expect(tally, have_static, "find static runtime for #6760 strip/objcopy test", 0);
    if (have_static)
    {
        ForeignTestPath startup[RUNTIME_OBJECTS];
        for (uint32_t i = 0; i < RUNTIME_OBJECTS; i += 1)
        {
            snprintf(startup[i], sizeof(startup[i]), "%.*s", (int)static_runtime.object_paths[i].length, static_runtime.object_paths[i].pointer);
        }
        // 1. Static glibc C program (links libc.a's rodata.cst32) and static glibc C++ program throwing an exception.
        static const char c_text[] =
            "#include <stdio.h>\n"
            "int main(void) { char buf[64]; return snprintf(buf, sizeof(buf), \"%s-%d\", \"ok-c\", 42) == 7 ? 42 : 1; }\n";
        static const char cpp_text[] =
            "#include <cstdio>\n"
            "#include <stdexcept>\n"
            "int main() { try { throw std::runtime_error(\"boom\"); } catch (const std::exception& e) { char buf[64]; return std::snprintf(buf, sizeof(buf), \"%s\", e.what()) == 4 && buf[0] == 'b' ? 42 : 1; } return 2; }\n";
        ForeignTestPath c_src;
        ForeignTestPath c_obj;
        ForeignTestPath cpp_src;
        ForeignTestPath cpp_obj;
        ForeignTestPath cpp_out;
        ForeignTestPath cpp_err;
        snprintf(c_src, sizeof(c_src), "%s/fdriver_6760_c.c", directory);
        snprintf(c_obj, sizeof(c_obj), "%s/fdriver_6760_c.o", directory);
        snprintf(cpp_src, sizeof(cpp_src), "%s/fdriver_6760_cpp.cpp", directory);
        snprintf(cpp_obj, sizeof(cpp_obj), "%s/fdriver_6760_cpp.o", directory);
        snprintf(cpp_out, sizeof(cpp_out), "%s/fdriver_6760_cpp.compile.out", directory);
        snprintf(cpp_err, sizeof(cpp_err), "%s/fdriver_6760_cpp.compile.err", directory);
        static const char* const c_flags[] = { "-O2" };
        const bool c_made = foreign_driver_test_compile_c(tally, "compile #6760 static C fixture", c_src, c_obj, c_text, c_flags, 1);
        char* gxx[] = { (char*)"g++", (char*)"-c", (char*)"-O2", cpp_src, (char*)"-o", cpp_obj, 0 };
        const bool cpp_made = foreign_test_write(cpp_src, cpp_text, sizeof(cpp_text) - 1) && test_run(gxx, cpp_out, cpp_err) == 0;
        foreign_test_expect(tally, cpp_made, "compile #6760 static C++ EH fixture", cpp_err);
        for (uint32_t kind = 0; kind < 2; kind += 1)
        {
            if ((kind == 0 && !c_made) || (kind == 1 && !cpp_made))
            {
                continue;
            }
            const char* const label = kind == 0 ? "static_glibc_c_6760" : "static_glibc_cpp_6760";
            char* args[32];
            uint32_t n = 0;
            args[n++] = (char*)"-static";
            for (uint32_t i = 0; i < RUNTIME_OBJECT_END; i += 1)
            {
                args[n++] = startup[i];
            }
            args[n++] = kind == 0 ? c_obj : cpp_obj;
            args[n++] = (char*)system->directories[0];
            args[n++] = (char*)system->directories[1];
            if (kind == 1)
            {
                args[n++] = (char*)"-lstdc++";
                args[n++] = (char*)"-lm";
            }
            args[n++] = (char*)"--start-group";
            args[n++] = (char*)"-lgcc";
            args[n++] = (char*)"-lgcc_eh";
            args[n++] = (char*)"-lc";
            args[n++] = (char*)"--end-group";
            for (uint32_t i = RUNTIME_OBJECT_END; i < RUNTIME_OBJECTS; i += 1)
            {
                args[n++] = startup[i];
            }
            const String8 bytes = foreign_driver_test_invoke(tally, directory, label, "-o", args, n, true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_alloc_ordered(bytes, ET_EXEC),
                                "static glibc binary has disjoint, address-ordered allocated sections", label);
            const ExecutableTestImage static_img = executable_test_image_of(bytes, ET_EXEC);
            foreign_test_expect(tally, static_img.valid && executable_test_section(&static_img, "rodata.cst32") != 0,
                                "static glibc binary retains disjoint rodata.cst32 section", label);
            ForeignTestPath bin_path;
            snprintf(bin_path, sizeof(bin_path), "%s/fdriver_%s", directory, label);
            if (bytes.pointer != 0)
            {
                foreign_driver_test_strip_tools(tally, directory, bin_path, label, true, 42, arena);
            }
        }
        runtime_release(&static_runtime);
    }
    // 2. __start_/__stop_ sets in RO, RW, BSS, CODE (with .data.rel.ro alongside and RELRO in -T script) across
    // -static, -pie, -shared, --emit-relocs (1 and 3 lanes), and -T script.
    static const char sets_asm[] =
        ".section .text,\"ax\",@progbits\n"
        ".globl _start\n"
        ".type _start,@function\n"
        "_start:\n"
        "lea __start_s_ro(%rip),%rax\n"
        "lea __stop_s_ro(%rip),%rcx\n"
        "sub %rax,%rcx\n"
        "cmp $8,%rcx\n"
        "jne 1f\n"
        "lea __start_s_rw(%rip),%rax\n"
        "lea __stop_s_rw(%rip),%rcx\n"
        "sub %rax,%rcx\n"
        "cmp $8,%rcx\n"
        "jne 1f\n"
        "lea __start_s_bss(%rip),%rax\n"
        "lea __stop_s_bss(%rip),%rcx\n"
        "sub %rax,%rcx\n"
        "cmp $16,%rcx\n"
        "jne 1f\n"
        "lea __start_s_code(%rip),%rax\n"
        "lea __stop_s_code(%rip),%rcx\n"
        "cmp %rax,%rcx\n"
        "jbe 1f\n"
        "call s_code_fn\n"
        "mov %eax,%edi\n"
        "mov $60,%eax\n"
        "syscall\n"
        "1: mov $1,%edi\n"
        "mov $60,%eax\n"
        "syscall\n"
        ".type local_helper,@function\n"
        "local_helper: mov $42,%eax\nret\n"
        ".section .rodata,\"a\",@progbits\n"
        "plain_ro: .quad 1\n"
        ".section s_ro,\"a\",@progbits\n"
        ".globl s_ro_sym\n"
        "s_ro_sym: .quad 11\n"
        ".section .data.rel.ro,\"aw\",@progbits\n"
        "plain_relro: .quad local_helper\n"
        ".section .data,\"aw\",@progbits\n"
        "plain_rw: .quad 2\n"
        ".section s_rw,\"aw\",@progbits\n"
        ".globl s_rw_sym\n"
        "s_rw_sym: .quad local_helper\n"
        ".section s_bss,\"aw\",@nobits\n"
        ".globl s_bss_sym\n"
        "s_bss_sym: .zero 16\n"
        ".section s_code,\"ax\",@progbits\n"
        ".globl s_code_fn\n"
        ".type s_code_fn,@function\n"
        "s_code_fn: call local_helper\nret\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    ForeignTestPath sets_src;
    ForeignTestPath sets_obj;
    snprintf(sets_src, sizeof(sets_src), "%s/fdriver_6760_sets.S", directory);
    snprintf(sets_obj, sizeof(sets_obj), "%s/fdriver_6760_sets.o", directory);
    const bool sets_made = foreign_driver_test_compile_c(tally, "compile #6760 sets fixture", sets_src, sets_obj, sets_asm, 0, 0);
    if (sets_made)
    {
        static const struct
        {
            const char* name;
            const char* mode;
            bool emit_relocs;
            bool dynamic;
            bool shared;
            const char* lanes;
        } cases[] = {
            { "sets_static_6760", "-static", false, false, false, "1" },
            { "sets_static_emit1_6760", "-static", true, false, false, "1" },
            { "sets_static_emit3_6760", "-static", true, false, false, "3" },
            { "sets_pie_emit1_6760", "-pie", true, true, false, "1" },
            { "sets_pie_emit3_6760", "-pie", true, true, false, "3" },
            { "sets_shared_emit1_6760", "-shared", true, true, true, "1" },
            { "sets_shared_emit3_6760", "-shared", true, true, true, "3" },
        };
        String8 static_emit_ref = { 0 };
        String8 pie_emit_ref = { 0 };
        String8 shared_emit_ref = { 0 };
        static const char* const check_sections[] = { "s_ro", "s_rw", "s_bss", "s_code" };
        static const char* const check_defs[] = { "s_ro_sym", "s_rw_sym", "s_bss_sym", "s_code_fn" };
        for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
        {
            char* args[16];
            uint32_t n = 0;
            args[n++] = (char*)cases[c].mode;
            if (!cases[c].shared)
            {
                args[n++] = (char*)"-e";
                args[n++] = (char*)"_start";
            }
            if (cases[c].dynamic && !cases[c].shared)
            {
                args[n++] = (char*)"-dynamic-linker";
                args[n++] = interpreter.pointer;
            }
            if (cases[c].emit_relocs)
            {
                args[n++] = (char*)"--emit-relocs";
            }
            args[n++] = (char*)"--lanes";
            args[n++] = (char*)cases[c].lanes;
            args[n++] = sets_obj;
            String8 bytes = { 0 };
            if (cases[c].shared)
            {
                ForeignTestPath out_bin;
                ForeignTestPath out_log;
                ForeignTestPath err_log;
                snprintf(out_bin, sizeof(out_bin), "%s/fdriver_%s", directory, cases[c].name);
                snprintf(out_log, sizeof(out_log), "%s/fdriver_%s.out", directory, cases[c].name);
                snprintf(err_log, sizeof(err_log), "%s/fdriver_%s.err", directory, cases[c].name);
                char* cmd[24];
                cmd[0] = (char*)"/proc/self/exe";
                cmd[1] = (char*)"link-foreign";
                cmd[2] = (char*)"-o";
                cmd[3] = out_bin;
                memcpy(cmd + 4, args, n * sizeof(char*));
                cmd[4 + n] = 0;
                const int rc = test_run(cmd, out_log, err_log);
                foreign_test_expect(tally, rc == 0, "driver links shared sets fixture", cases[c].name);
                bytes = rc == 0 ? foreign_test_read(arena, out_bin) : (String8){ 0 };
            }
            else
            {
                bytes = foreign_driver_test_invoke(tally, directory, cases[c].name, "-o", args, n, true, 42, arena);
            }
            const uint16_t etype = cases[c].dynamic ? ET_DYN : ET_EXEC;
            foreign_test_expect(tally, foreign_driver_test_alloc_ordered(bytes, etype),
                                "sets output has disjoint, address-ordered allocated sections and valid relas", cases[c].name);
            const ForeignDriverSymbolsTable table = foreign_driver_symbols_table(bytes);
            const ExecutableTestImage image = executable_test_image_of(bytes, etype);
            for (uint32_t s = 0; table.valid && image.valid && s < BUSTER_ARRAY_LENGTH(check_sections); s += 1)
            {
                Elf64_Shdr hdr;
                const uint32_t ndx = foreign_driver_symbols_section(&table.image, check_sections[s], &hdr);
                Elf64_Sym def = { 0 };
                Elf64_Sym start = { 0 };
                Elf64_Sym stop = { 0 };
                char start_name[32];
                char stop_name[32];
                snprintf(start_name, sizeof(start_name), "__start_%s", check_sections[s]);
                snprintf(stop_name, sizeof(stop_name), "__stop_%s", check_sections[s]);
                const bool sym_ok = ndx != 0 && foreign_driver_symbols_find(&table, check_defs[s], &def) == 1 && def.st_shndx == ndx &&
                                    foreign_driver_symbols_find(&table, start_name, &start) == 1 && start.st_shndx == ndx &&
                                    foreign_driver_symbols_find(&table, stop_name, &stop) == 1 && stop.st_shndx == ndx;
                foreign_test_expect(tally, sym_ok, "defined and __start_/__stop_ symbols keep the named section st_shndx", cases[c].name);
                if (cases[c].shared)
                {
                    Elf64_Sym d_def = { 0 };
                    Elf64_Sym d_start = { 0 };
                    Elf64_Sym d_stop = { 0 };
                    const bool dyn_ok = ndx != 0 &&
                                        executable_test_find_sym(&image, bytes, ".dynsym", check_defs[s], &d_def) && d_def.st_shndx == ndx &&
                                        executable_test_find_sym(&image, bytes, ".dynsym", start_name, &d_start) && d_start.st_shndx == ndx &&
                                        executable_test_find_sym(&image, bytes, ".dynsym", stop_name, &d_stop) && d_stop.st_shndx == ndx;
                    foreign_test_expect(tally, dyn_ok, "shared library .dynsym keeps the named section st_shndx", cases[c].name);
                }
            }
            if (cases[c].emit_relocs && image.valid)
            {
                const Elf64_Shdr* rela_rw = executable_test_section(&image, ".relas_rw");
                const Elf64_Shdr* s_rw = executable_test_section(&image, "s_rw");
                const Elf64_Shdr* rela_code = executable_test_section(&image, ".relas_code");
                const Elf64_Shdr* s_code = executable_test_section(&image, "s_code");
                foreign_test_expect(tally, rela_rw != 0 && s_rw != 0 && rela_rw->sh_info == (uint32_t)(s_rw - image.section_headers) &&
                                               rela_code != 0 && s_code != 0 && rela_code->sh_info == (uint32_t)(s_code - image.section_headers),
                                    "--emit-relocs writes .relas_rw and .relas_code targeting their own sections", cases[c].name);
            }
            if (c == 1)
            {
                static_emit_ref = bytes;
            }
            else if (c == 2)
            {
                foreign_test_expect(tally, foreign_driver_test_same(static_emit_ref, bytes), "static --emit-relocs matches across 1 and 3 lanes", cases[c].name);
            }
            else if (c == 3)
            {
                pie_emit_ref = bytes;
            }
            else if (c == 4)
            {
                foreign_test_expect(tally, foreign_driver_test_same(pie_emit_ref, bytes), "pie --emit-relocs matches across 1 and 3 lanes", cases[c].name);
            }
            else if (c == 5)
            {
                shared_emit_ref = bytes;
            }
            else if (c == 6)
            {
                foreign_test_expect(tally, foreign_driver_test_same(shared_emit_ref, bytes), "shared --emit-relocs matches across 1 and 3 lanes", cases[c].name);
            }
            if (strcmp(cases[c].lanes, "1") == 0 && bytes.pointer != 0)
            {
                ForeignTestPath bin_path;
                snprintf(bin_path, sizeof(bin_path), "%s/fdriver_%s", directory, cases[c].name);
                foreign_driver_test_strip_tools(tally, directory, bin_path, cases[c].name, !cases[c].shared, 42, arena);
            }
        }
        // 3. Full -T linker script with explicit s_ro/s_code/s_rw + orphan s_bss and .data.rel.ro.
        ForeignTestPath script_path;
        snprintf(script_path, sizeof(script_path), "%s/fdriver_6760_sets.ld", directory);
        static const char script_text[] =
            "ENTRY(_start)\n"
            "SECTIONS {\n"
            "  . = 0x400000 + SIZEOF_HEADERS;\n"
            "  .text : { *(.text*) }\n"
            "  s_code : { *(s_code) }\n"
            "  .rodata : { *(.rodata*) }\n"
            "  s_ro : { *(s_ro) }\n"
            "  . = ALIGN(0x1000);\n"
            "  .data.rel.ro : { *(.data.rel.ro*) }\n"
            "  .data : { *(.data*) }\n"
            "  s_rw : { *(s_rw) }\n"
            "  .bss : { *(.bss*) }\n"
            "}\n";
        if (foreign_test_write(script_path, script_text, sizeof(script_text) - 1))
        {
            char* script_args[] = { (char*)"-static", (char*)"-T", script_path, sets_obj };
            const String8 sbytes = foreign_driver_test_invoke(tally, directory, "sets_script_6760", "-o", script_args, BUSTER_ARRAY_LENGTH(script_args), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_alloc_ordered(sbytes, ET_EXEC),
                                "scripted link has disjoint, address-ordered allocated sections", "sets_script_6760");
            const ForeignDriverSymbolsTable stable = foreign_driver_symbols_table(sbytes);
            for (uint32_t s = 0; stable.valid && s < BUSTER_ARRAY_LENGTH(check_sections); s += 1)
            {
                Elf64_Shdr hdr;
                const uint32_t ndx = foreign_driver_symbols_section(&stable.image, check_sections[s], &hdr);
                Elf64_Sym def = { 0 };
                Elf64_Sym start = { 0 };
                Elf64_Sym stop = { 0 };
                char start_name[32];
                char stop_name[32];
                snprintf(start_name, sizeof(start_name), "__start_%s", check_sections[s]);
                snprintf(stop_name, sizeof(stop_name), "__stop_%s", check_sections[s]);
                const bool sym_ok = ndx != 0 && foreign_driver_symbols_find(&stable, check_defs[s], &def) == 1 && def.st_shndx == ndx &&
                                    foreign_driver_symbols_find(&stable, start_name, &start) == 1 && start.st_shndx == ndx &&
                                    foreign_driver_symbols_find(&stable, stop_name, &stop) == 1 && stop.st_shndx == ndx;
                foreign_test_expect(tally, sym_ok, "scripted defined and __start_/__stop_ symbols keep the named section st_shndx", "sets_script_6760");
            }
            if (sbytes.pointer != 0)
            {
                ForeignTestPath bin_path;
                snprintf(bin_path, sizeof(bin_path), "%s/fdriver_sets_script_6760", directory);
                foreign_driver_test_strip_tools(tally, directory, bin_path, "sets_script_6760", true, 42, arena);
            }
        }
        // 4. INSERT script placing a C-identifier __start_/__stop_ section (s_rw) after .data.
        ForeignTestPath ins_path;
        snprintf(ins_path, sizeof(ins_path), "%s/fdriver_6760_ins.ld", directory);
        static const char ins_text[] = "SECTIONS { s_rw : { *(s_rw) } } INSERT AFTER .data;\n";
        if (foreign_test_write(ins_path, ins_text, sizeof(ins_text) - 1))
        {
            char* ins_args[] = { (char*)"-static", (char*)"-e", (char*)"_start", (char*)"-T", ins_path, sets_obj };
            const String8 ibytes = foreign_driver_test_invoke(tally, directory, "sets_insert_6760", "-o", ins_args, BUSTER_ARRAY_LENGTH(ins_args), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_test_alloc_ordered(ibytes, ET_EXEC),
                                "INSERT-scripted link has disjoint, address-ordered allocated sections", "sets_insert_6760");
            const ForeignDriverSymbolsTable itable = foreign_driver_symbols_table(ibytes);
            for (uint32_t s = 0; itable.valid && s < BUSTER_ARRAY_LENGTH(check_sections); s += 1)
            {
                Elf64_Shdr hdr;
                const uint32_t ndx = foreign_driver_symbols_section(&itable.image, check_sections[s], &hdr);
                Elf64_Sym def = { 0 };
                Elf64_Sym start = { 0 };
                Elf64_Sym stop = { 0 };
                char start_name[32];
                char stop_name[32];
                snprintf(start_name, sizeof(start_name), "__start_%s", check_sections[s]);
                snprintf(stop_name, sizeof(stop_name), "__stop_%s", check_sections[s]);
                const bool sym_ok = ndx != 0 && foreign_driver_symbols_find(&itable, check_defs[s], &def) == 1 && def.st_shndx == ndx &&
                                    foreign_driver_symbols_find(&itable, start_name, &start) == 1 && start.st_shndx == ndx &&
                                    foreign_driver_symbols_find(&itable, stop_name, &stop) == 1 && stop.st_shndx == ndx;
                foreign_test_expect(tally, sym_ok, "INSERT-scripted defined and __start_/__stop_ symbols keep st_shndx", "sets_insert_6760");
            }
            if (ibytes.pointer != 0)
            {
                ForeignTestPath bin_path;
                snprintf(bin_path, sizeof(bin_path), "%s/fdriver_sets_insert_6760", directory);
                foreign_driver_test_strip_tools(tally, directory, bin_path, "sets_insert_6760", true, 42, arena);
            }
        }
    }
    // 5. --gc-sections + --emit-relocs when .data/.bss end up empty (#6760): folded local relocations targeting an
    // empty section fall back to the nearest written neighbour section's STT_SECTION symbol with the difference in
    // r_addend, on 1 and 3 lanes across static, -no-pie, and PIE; an unrepresentable fill reports its own cause.
    {
        static const char empty_c[] = "int main(void) { return 0; }\n";
        static const char named_c[] =
            "__attribute__((section(\"s0\"), used)) int v0 = 1;\n"
            "extern int __start_s0[];\n"
            "int main(void) { return __start_s0[0] & 1; }\n";
        ForeignTestPath srcs[2];
        ForeignTestPath objs_nopie[2];
        ForeignTestPath objs_pie[2];
        snprintf(srcs[0], sizeof(srcs[0]), "%s/fdriver_6760_gc_empty.c", directory);
        snprintf(srcs[1], sizeof(srcs[1]), "%s/fdriver_6760_gc_named.c", directory);
        snprintf(objs_nopie[0], sizeof(objs_nopie[0]), "%s/fdriver_6760_gc_empty_np.o", directory);
        snprintf(objs_nopie[1], sizeof(objs_nopie[1]), "%s/fdriver_6760_gc_named_np.o", directory);
        snprintf(objs_pie[0], sizeof(objs_pie[0]), "%s/fdriver_6760_gc_empty_pie.o", directory);
        snprintf(objs_pie[1], sizeof(objs_pie[1]), "%s/fdriver_6760_gc_named_pie.o", directory);
        static const char* const np_flags[] = { "-O2", "-fno-pie" };
        static const char* const pie_flags[] = { "-O2", "-fPIE" };
        const bool compiled = foreign_driver_test_compile_c(tally, "compile #6760 gc+emit-relocs empty (-no-pie)", srcs[0], objs_nopie[0], empty_c, np_flags, 2) &&
                              foreign_driver_test_compile_c(tally, "compile #6760 gc+emit-relocs named (-no-pie)", srcs[1], objs_nopie[1], named_c, np_flags, 2) &&
                              foreign_driver_test_compile_c(tally, "compile #6760 gc+emit-relocs empty (-fPIE)", srcs[0], objs_pie[0], empty_c, pie_flags, 2) &&
                              foreign_driver_test_compile_c(tally, "compile #6760 gc+emit-relocs named (-fPIE)", srcs[1], objs_pie[1], named_c, pie_flags, 2);
        Runtime rt_nopie = { 0 };
        Runtime rt_static = { 0 };
        const bool have_rts = compiled && system->found &&
                              runtime_discover(&rt_nopie, RUNTIME_KIND_NO_PIE) == RUNTIME_ERROR_NONE &&
                              runtime_discover(&rt_static, RUNTIME_KIND_STATIC) == RUNTIME_ERROR_NONE;
        foreign_test_expect(tally, have_rts, "discover runtimes for #6760 --gc-sections --emit-relocs tests", 0);
        if (have_rts)
        {
            ForeignTestPath np_objs[RUNTIME_OBJECTS];
            ForeignTestPath st_objs[RUNTIME_OBJECTS];
            for (uint32_t i = 0; i < RUNTIME_OBJECTS; i += 1)
            {
                snprintf(np_objs[i], sizeof(np_objs[i]), "%.*s", (int)rt_nopie.object_paths[i].length, rt_nopie.object_paths[i].pointer);
                snprintf(st_objs[i], sizeof(st_objs[i]), "%.*s", (int)rt_static.object_paths[i].length, rt_static.object_paths[i].pointer);
            }
            for (uint32_t prog = 0; prog < 2; prog += 1)
            {
                const int want_exit = prog == 0 ? 0 : 1;
                for (uint32_t mode = 0; mode < 3; mode += 1)
                {
                    // mode 0 = -no-pie dynamic, mode 1 = -pie dynamic, mode 2 = -static
                    const uint16_t etype = mode == 1 ? ET_DYN : ET_EXEC;
                    String8 lane_bytes[2] = { 0 };
                    for (uint32_t l = 0; l < 2; l += 1)
                    {
                        char label[64];
                        snprintf(label, sizeof(label), "gc_emit_%s_%s_l%u", prog == 0 ? "empty" : "named",
                                 mode == 0 ? "nopie" : mode == 1 ? "pie" : "static", l == 0 ? 1u : 3u);
                        char* args[40];
                        uint32_t n = 0;
                        if (mode == 2)
                        {
                            args[n++] = (char*)"-static";
                        }
                        else
                        {
                            if (mode == 1)
                            {
                                args[n++] = (char*)"-pie";
                            }
                            args[n++] = (char*)"-dynamic-linker";
                            args[n++] = (char*)interpreter.pointer;
                        }
                        args[n++] = (char*)"--gc-sections";
                        args[n++] = (char*)"--emit-relocs";
                        args[n++] = (char*)(l == 0 ? "--lanes=1" : "--lanes=3");
                        for (uint32_t i = 0; i < RUNTIME_OBJECT_END; i += 1)
                        {
                            args[n++] = mode == 0 ? np_objs[i] : mode == 1 ? (char*)system->objects[i] : st_objs[i];
                        }
                        args[n++] = mode == 1 ? objs_pie[prog] : objs_nopie[prog];
                        args[n++] = (char*)system->directories[0];
                        args[n++] = (char*)system->directories[1];
                        if (mode == 2)
                        {
                            args[n++] = (char*)"--start-group";
                            args[n++] = (char*)"-lgcc";
                            args[n++] = (char*)"-lgcc_eh";
                            args[n++] = (char*)"-lc";
                            args[n++] = (char*)"--end-group";
                        }
                        else
                        {
                            args[n++] = (char*)"-lc";
                        }
                        for (uint32_t i = RUNTIME_OBJECT_END; i < RUNTIME_OBJECTS; i += 1)
                        {
                            args[n++] = mode == 0 ? np_objs[i] : mode == 1 ? (char*)system->objects[i] : st_objs[i];
                        }
                        lane_bytes[l] = foreign_driver_test_invoke(tally, directory, label, "-o", args, n, true, want_exit, arena);
                        const bool ordered = foreign_driver_test_alloc_ordered(lane_bytes[l], etype);
                        const ExecutableTestImage img = executable_test_image_of(lane_bytes[l], etype);
                        const Elf64_Shdr* symtab = img.valid ? executable_test_section(&img, ".symtab") : 0;
                        const Elf64_Shdr* text = img.valid ? executable_test_section(&img, ".text") : 0;
                        const Elf64_Shdr* rela_text = img.valid ? executable_test_section(&img, ".rela.text") : 0;
                        bool relas_ok = ordered && symtab != 0 && text != 0 && rela_text != 0 &&
                                        symtab->sh_entsize == sizeof(Elf64_Sym) && (symtab->sh_size % sizeof(Elf64_Sym)) == 0 &&
                                        rela_text->sh_size > 0 && (rela_text->sh_size % sizeof(Elf64_Rela)) == 0 &&
                                        symtab->sh_offset + symtab->sh_size <= lane_bytes[l].length &&
                                        text->sh_offset + text->sh_size <= lane_bytes[l].length &&
                                        rela_text->sh_offset + rela_text->sh_size <= lane_bytes[l].length;
                        const uint32_t sym_count = relas_ok ? (uint32_t)(symtab->sh_size / sizeof(Elf64_Sym)) : 0;
                        for (uint64_t off = 0; relas_ok && off < rela_text->sh_size; off += sizeof(Elf64_Rela))
                        {
                            Elf64_Rela rela = { 0 };
                            memcpy(&rela, lane_bytes[l].pointer + rela_text->sh_offset + off, sizeof(rela));
                            const uint32_t rsym = (uint32_t)ELF64_R_SYM(rela.r_info);
                            const uint32_t rtype = (uint32_t)ELF64_R_TYPE(rela.r_info);
                            relas_ok = rsym != 0 && rsym < sym_count && rela.r_offset >= text->sh_addr && rela.r_offset < text->sh_addr + text->sh_size;
                            if (relas_ok)
                            {
                                Elf64_Sym sym = { 0 };
                                memcpy(&sym, lane_bytes[l].pointer + symtab->sh_offset + (uint64_t)rsym * sizeof(Elf64_Sym), sizeof(sym));
                                if (ELF64_ST_TYPE(sym.st_info) == STT_SECTION)
                                {
                                    const uint64_t foff = text->sh_offset + (rela.r_offset - text->sh_addr);
                                    if (rtype == R_X86_64_PC32 && foff + 4 <= lane_bytes[l].length)
                                    {
                                        uint32_t got = 0;
                                        memcpy(&got, lane_bytes[l].pointer + foff, 4);
                                        const uint32_t want = (uint32_t)(int32_t)((int64_t)sym.st_value + rela.r_addend - (int64_t)rela.r_offset);
                                        relas_ok = got == want;
                                    }
                                    else if ((rtype == R_X86_64_32 || rtype == R_X86_64_32S) && foff + 4 <= lane_bytes[l].length)
                                    {
                                        uint32_t got = 0;
                                        memcpy(&got, lane_bytes[l].pointer + foff, 4);
                                        const uint32_t want = (uint32_t)((int64_t)sym.st_value + rela.r_addend);
                                        relas_ok = got == want;
                                    }
                                    else if (rtype == R_X86_64_64 && foff + 8 <= lane_bytes[l].length)
                                    {
                                        uint64_t got = 0;
                                        memcpy(&got, lane_bytes[l].pointer + foff, 8);
                                        const uint64_t want = (uint64_t)((int64_t)sym.st_value + rela.r_addend);
                                        relas_ok = got == want;
                                    }
                                }
                            }
                        }
                        foreign_test_expect(tally, relas_ok, "--gc-sections --emit-relocs keeps exact folded section-symbol relocations (#6760)", label);
                    }
                    const bool same = lane_bytes[0].length != 0 && lane_bytes[0].length == lane_bytes[1].length &&
                                      memcmp(lane_bytes[0].pointer, lane_bytes[1].pointer, lane_bytes[0].length) == 0;
                    foreign_test_expect(tally, same, "--gc-sections --emit-relocs output is byte-identical across 1 and 3 lanes (#6760)",
                                        prog == 0 ? "empty" : "named");
                }
            }
        }
        runtime_release(&rt_nopie);
        runtime_release(&rt_static);
        // Freestanding explicit empty-.bss local target in both -static and -pie (1 and 3 lanes) plus unrepresentable
        // empty-.tbss fill failure diagnostic check (must report emit-relocs relocation fill, never memory exhaustion).
        ForeignTestPath ebss_src;
        ForeignTestPath ebss_obj;
        ForeignTestPath etbss_src;
        ForeignTestPath etbss_obj;
        ForeignTestPath e_err;
        snprintf(ebss_src, sizeof(ebss_src), "%s/fdriver_6760_empty_bss.s", directory);
        snprintf(ebss_obj, sizeof(ebss_obj), "%s/fdriver_6760_empty_bss.o", directory);
        snprintf(etbss_src, sizeof(etbss_src), "%s/fdriver_6760_empty_tbss.s", directory);
        snprintf(etbss_obj, sizeof(etbss_obj), "%s/fdriver_6760_empty_tbss.o", directory);
        snprintf(e_err, sizeof(e_err), "%s/fdriver_6760_empty_sec.err", directory);
        static const char ebss_asm[] =
            ".text\n"
            ".globl _start\n"
            "_start:\n"
            "lea .Lempty_bss(%rip), %rax\n"
            "lea _start(%rip), %rcx\n"
            "cmp %rcx, %rax\n"
            "setae %dil\n"
            "movzbl %dil, %edi\n"
            "mov $60, %eax\n"
            "syscall\n"
            ".bss\n"
            ".Lempty_bss:\n";
        static const char etbss_asm[] =
            ".text\n"
            ".globl _start\n"
            "_start:\n"
            "mov $.Lempty_tbss@tpoff, %edi\n"
            "mov $60, %eax\n"
            "syscall\n"
            ".section .tbss,\"awT\",@nobits\n"
            ".Lempty_tbss:\n";
        char* asm_ebss[] = { (char*)BUSTER_TEST_CC, (char*)"-c", ebss_src, (char*)"-o", ebss_obj, 0 };
        char* asm_etbss[] = { (char*)BUSTER_TEST_CC, (char*)"-c", etbss_src, (char*)"-o", etbss_obj, 0 };
        const bool e_ready = foreign_test_write(ebss_src, ebss_asm, sizeof(ebss_asm) - 1) &&
                             foreign_test_write(etbss_src, etbss_asm, sizeof(etbss_asm) - 1) &&
                             test_run(asm_ebss, "/dev/null", e_err) == 0 && test_run(asm_etbss, "/dev/null", e_err) == 0;
        foreign_test_expect(tally, e_ready, "assemble empty-section --emit-relocs fixtures (#6760)", e_err);
        if (e_ready)
        {
            for (uint32_t pie = 0; pie < 2; pie += 1)
            {
                String8 out_b[2] = { 0 };
                for (uint32_t l = 0; l < 2; l += 1)
                {
                    char label[48];
                    snprintf(label, sizeof(label), "empty_bss_%s_l%u", pie == 0 ? "static" : "pie", l == 0 ? 1u : 3u);
                    char* args[6];
                    uint32_t n = 0;
                    args[n++] = (char*)(pie == 0 ? "-static" : "-pie");
                    args[n++] = (char*)"--emit-relocs";
                    args[n++] = (char*)(l == 0 ? "--lanes=1" : "--lanes=3");
                    args[n++] = ebss_obj;
                    out_b[l] = foreign_driver_test_invoke(tally, directory, label, "-o", args, n, true, 1, arena);
                    const ExecutableTestImage img = executable_test_image_of(out_b[l], pie == 0 ? ET_EXEC : ET_DYN);
                    const Elf64_Shdr* bss = img.valid ? executable_test_section(&img, ".bss") : 0;
                    const Elf64_Shdr* symtab = img.valid ? executable_test_section(&img, ".symtab") : 0;
                    const Elf64_Shdr* text = img.valid ? executable_test_section(&img, ".text") : 0;
                    const Elf64_Shdr* rela_text = img.valid ? executable_test_section(&img, ".rela.text") : 0;
                    bool exact = img.valid && bss == 0 && symtab != 0 && text != 0 && rela_text != 0 && rela_text->sh_size >= sizeof(Elf64_Rela);
                    uint32_t saw_sec_pc32 = 0;
                    const uint32_t sym_count = exact ? (uint32_t)(symtab->sh_size / sizeof(Elf64_Sym)) : 0;
                    for (uint64_t off = 0; exact && off < rela_text->sh_size; off += sizeof(Elf64_Rela))
                    {
                        Elf64_Rela rela = { 0 };
                        memcpy(&rela, out_b[l].pointer + rela_text->sh_offset + off, sizeof(rela));
                        const uint32_t rsym = (uint32_t)ELF64_R_SYM(rela.r_info);
                        const uint32_t rtype = (uint32_t)ELF64_R_TYPE(rela.r_info);
                        exact = rsym != 0 && rsym < sym_count;
                        if (exact && rtype == R_X86_64_PC32)
                        {
                            Elf64_Sym sym = { 0 };
                            memcpy(&sym, out_b[l].pointer + symtab->sh_offset + (uint64_t)rsym * sizeof(Elf64_Sym), sizeof(sym));
                            if (ELF64_ST_TYPE(sym.st_info) == STT_SECTION)
                            {
                                const uint64_t foff = text->sh_offset + (rela.r_offset - text->sh_addr);
                                uint32_t got = 0;
                                memcpy(&got, out_b[l].pointer + foff, 4);
                                const uint32_t want = (uint32_t)(int32_t)((int64_t)sym.st_value + rela.r_addend - (int64_t)rela.r_offset);
                                exact = got == want;
                                saw_sec_pc32 += 1;
                            }
                        }
                    }
                    foreign_test_expect(tally, exact && saw_sec_pc32 > 0,
                                        "empty .bss folded local relocation uses written neighbour section symbol with exact addend (#6760)", label);
                }
                const bool same = out_b[0].length != 0 && out_b[0].length == out_b[1].length &&
                                  memcmp(out_b[0].pointer, out_b[1].pointer, out_b[0].length) == 0;
                foreign_test_expect(tally, same, "empty .bss --emit-relocs output is byte-identical across 1 and 3 lanes (#6760)",
                                    pie == 0 ? "static" : "pie");
            }
            char* fail_args[] = { (char*)"-static", (char*)"--emit-relocs", etbss_obj };
            const String8 diag = foreign_driver_test_diagnostic(tally, directory, "empty_tbss_emit_relocs", fail_args, BUSTER_ARRAY_LENGTH(fail_args), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diag, "emit-relocs relocation fill") && !foreign_driver_test_contains(diag, "scratch memory exhausted"),
                                "unrepresentable --emit-relocs fill reports its own cause instead of memory exhaustion (#6760)", diag.pointer);
        }
    }
    arena_pop_to(arena, saved);
}

typedef struct ForeignTestAbs64 ForeignTestAbs64;
struct ForeignTestAbs64
{
    const char* name;
    uint64_t value;
};

static bool foreign_driver_test_abs64_table(String8 bytes, uint16_t type, const char* table_name, const char* strings_name,
                                            const ForeignTestAbs64* expected, uint32_t expected_count)
{
    const ExecutableTestImage image = executable_test_image_of(bytes, type);
    const Elf64_Shdr* symtab = image.valid ? executable_test_section(&image, table_name) : 0;
    const Elf64_Shdr* strtab = image.valid ? executable_test_section(&image, strings_name) : 0;
    bool ok = symtab != 0 && strtab != 0 && symtab->sh_entsize == sizeof(Elf64_Sym) &&
              symtab->sh_offset + symtab->sh_size <= bytes.length &&
              strtab->sh_offset + strtab->sh_size <= bytes.length;
    const uint64_t count = ok ? symtab->sh_size / sizeof(Elf64_Sym) : 0;
    const char* strings = ok ? bytes.pointer + strtab->sh_offset : 0;
    for (uint32_t e = 0; ok && e < expected_count; e += 1)
    {
        bool matched = false;
        for (uint64_t i = 1; !matched && i < count; i += 1)
        {
            Elf64_Sym sym = { 0 };
            memcpy(&sym, bytes.pointer + symtab->sh_offset + i * sizeof(Elf64_Sym), sizeof(sym));
            if (sym.st_name < strtab->sh_size && strcmp(strings + sym.st_name, expected[e].name) == 0)
            {
                matched = sym.st_shndx == SHN_ABS && sym.st_value == expected[e].value;
            }
        }
        ok = matched;
    }
    return ok;
}

static bool foreign_driver_test_abs32_check(String8 bytes, uint16_t type, bool check_dynsym, bool check_data,
                                            const ForeignTestAbs64* expected, uint32_t expected_count)
{
    Elf32_Ehdr header = { 0 };
    bool ok = bytes.length >= sizeof(header);
    if (ok)
    {
        memcpy(&header, bytes.pointer, sizeof(header));
        ok = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_ident[EI_CLASS] == ELFCLASS32 &&
             header.e_type == type && header.e_machine == EM_386 && header.e_shstrndx < header.e_shnum &&
             (uint64_t)header.e_shoff + (uint64_t)header.e_shnum * sizeof(Elf32_Shdr) <= bytes.length;
    }
    Elf32_Shdr shstr = { 0 };
    if (ok)
    {
        memcpy(&shstr, bytes.pointer + header.e_shoff + (uint64_t)header.e_shstrndx * sizeof(Elf32_Shdr), sizeof(shstr));
        ok = (uint64_t)shstr.sh_offset + (uint64_t)shstr.sh_size <= bytes.length;
    }
    const char* shnames = ok ? bytes.pointer + shstr.sh_offset : 0;
    const uint32_t passes = check_dynsym ? 2u : 1u;
    for (uint32_t pass = 0; ok && pass < passes; pass += 1)
    {
        const char* tname = pass == 0 ? ".symtab" : ".dynsym";
        const char* sname = pass == 0 ? ".strtab" : ".dynstr";
        Elf32_Shdr symtab = { 0 };
        Elf32_Shdr strtab = { 0 };
        bool found_sym = false;
        bool found_str = false;
        for (uint32_t i = 1; i < header.e_shnum; i += 1)
        {
            Elf32_Shdr sec = { 0 };
            memcpy(&sec, bytes.pointer + header.e_shoff + (uint64_t)i * sizeof(Elf32_Shdr), sizeof(sec));
            if (sec.sh_name < shstr.sh_size)
            {
                if (strcmp(shnames + sec.sh_name, tname) == 0)
                {
                    symtab = sec;
                    found_sym = true;
                }
                else if (strcmp(shnames + sec.sh_name, sname) == 0)
                {
                    strtab = sec;
                    found_str = true;
                }
            }
        }
        ok = found_sym && found_str && symtab.sh_entsize == sizeof(Elf32_Sym) &&
             (uint64_t)symtab.sh_offset + (uint64_t)symtab.sh_size <= bytes.length &&
             (uint64_t)strtab.sh_offset + (uint64_t)strtab.sh_size <= bytes.length;
        const uint32_t count = ok ? symtab.sh_size / sizeof(Elf32_Sym) : 0;
        const char* strings = ok ? bytes.pointer + strtab.sh_offset : 0;
        for (uint32_t e = 0; ok && e < expected_count; e += 1)
        {
            bool matched = false;
            for (uint32_t i = 1; !matched && i < count; i += 1)
            {
                Elf32_Sym sym = { 0 };
                memcpy(&sym, bytes.pointer + symtab.sh_offset + (uint64_t)i * sizeof(Elf32_Sym), sizeof(sym));
                if (sym.st_name < strtab.sh_size && strcmp(strings + sym.st_name, expected[e].name) == 0)
                {
                    matched = sym.st_shndx == SHN_ABS && sym.st_value == (uint32_t)expected[e].value;
                }
            }
            ok = matched;
        }
    }
    if (ok && check_data)
    {
        bool found_data = false;
        Elf32_Shdr data = { 0 };
        for (uint32_t i = 1; i < header.e_shnum; i += 1)
        {
            Elf32_Shdr sec = { 0 };
            memcpy(&sec, bytes.pointer + header.e_shoff + (uint64_t)i * sizeof(Elf32_Shdr), sizeof(sec));
            if (sec.sh_name < shstr.sh_size && strcmp(shnames + sec.sh_name, ".data") == 0)
            {
                data = sec;
                found_data = true;
            }
        }
        ok = found_data && data.sh_size >= expected_count * 4u &&
             (uint64_t)data.sh_offset + (uint64_t)data.sh_size <= bytes.length;
        for (uint32_t e = 0; ok && e < expected_count; e += 1)
        {
            uint32_t word = 0;
            memcpy(&word, bytes.pointer + data.sh_offset + (uint64_t)e * 4u, sizeof(word));
            ok = word == (uint32_t)expected[e].value;
        }
    }
    return ok;
}

// 64-bit, high, and negative SHN_ABS symbols (#6921) across -shared, -shared -Bsymbolic, -pie, -no-pie, -static,
// --emit-relocs, -r, scripted -T / -shared -T, and 32-bit -m elf_i386 -T / -shared -T.
static void foreign_driver_test_absolute_symbols(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter)
{
    const uint64_t saved = arena->length;
    static const ForeignTestAbs64 values64[] = {
        { .name = "abs6921_zero", .value = 0x0ull },
        { .name = "abs6921_txt", .value = 0x1004ull },
        { .name = "abs6921_i32max", .value = 0x7fffffffull },
        { .name = "abs6921_2g", .value = 0x80000000ull },
        { .name = "abs6921_u32hi", .value = 0x80001234ull },
        { .name = "abs6921_u32max", .value = 0xffffffffull },
        { .name = "abs6921_big", .value = 0x123456789abcull },
        { .name = "abs6921_msb", .value = 0x8000000000000000ull },
        { .name = "abs6921_neg4k", .value = 0xfffffffffffff000ull },
        { .name = "abs6921_neg1", .value = 0xffffffffffffffffull },
        { .name = "abs6921_i32min", .value = 0xffffffff80000000ull },
        { .name = "abs6921_hineg", .value = 0xfedcba9876543210ull },
    };
    static const char abs64_asm[] =
        ".globl abs6921_zero, abs6921_txt, abs6921_i32max, abs6921_2g\n"
        ".globl abs6921_u32hi, abs6921_u32max, abs6921_big, abs6921_msb\n"
        ".globl abs6921_neg4k, abs6921_neg1, abs6921_i32min, abs6921_hineg\n"
        ".set abs6921_zero, 0x0\n"
        ".set abs6921_txt, 0x1004\n"
        ".set abs6921_i32max, 0x7fffffff\n"
        ".set abs6921_2g, 0x80000000\n"
        ".set abs6921_u32hi, 0x80001234\n"
        ".set abs6921_u32max, 0xffffffff\n"
        ".set abs6921_big, 0x123456789abc\n"
        ".set abs6921_msb, 0x8000000000000000\n"
        ".set abs6921_neg4k, -4096\n"
        ".set abs6921_neg1, -1\n"
        ".set abs6921_i32min, -0x80000000\n"
        ".set abs6921_hineg, 0xfedcba9876543210\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char use64_asm[] =
        ".data\n"
        ".Lquads6921:\n"
        "  .quad abs6921_zero, abs6921_txt, abs6921_i32max, abs6921_2g\n"
        "  .quad abs6921_u32hi, abs6921_u32max, abs6921_big, abs6921_msb\n"
        "  .quad abs6921_neg4k, abs6921_neg1, abs6921_i32min, abs6921_hineg\n"
        ".rodata\n"
        ".Lwant6921:\n"
        "  .quad 0x0, 0x1004, 0x7fffffff, 0x80000000\n"
        "  .quad 0x80001234, 0xffffffff, 0x123456789abc, 0x8000000000000000\n"
        "  .quad 0xfffffffffffff000, 0xffffffffffffffff, 0xffffffff80000000, 0xfedcba9876543210\n"
        ".text\n"
        ".globl check6921\n"
        ".type check6921, @function\n"
        "check6921:\n"
        "  leaq .Lquads6921(%rip), %rsi\n"
        "  leaq .Lwant6921(%rip), %rdi\n"
        "  xorl %ecx, %ecx\n"
        "1:\n"
        "  movq (%rsi,%rcx,8), %rax\n"
        "  cmpq (%rdi,%rcx,8), %rax\n"
        "  jne 2f\n"
        "  incq %rcx\n"
        "  cmpq $12, %rcx\n"
        "  jb 1b\n"
        "  movq abs6921_zero@GOTPCREL(%rip), %rax\n  cmpq 0(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_txt@GOTPCREL(%rip), %rax\n  cmpq 8(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_i32max@GOTPCREL(%rip), %rax\n  cmpq 16(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_2g@GOTPCREL(%rip), %rax\n  cmpq 24(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_u32hi@GOTPCREL(%rip), %rax\n  cmpq 32(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_u32max@GOTPCREL(%rip), %rax\n  cmpq 40(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_big@GOTPCREL(%rip), %rax\n  cmpq 48(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_msb@GOTPCREL(%rip), %rax\n  cmpq 56(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_neg4k@GOTPCREL(%rip), %rax\n  cmpq 64(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_neg1@GOTPCREL(%rip), %rax\n  cmpq 72(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_i32min@GOTPCREL(%rip), %rax\n  cmpq 80(%rdi), %rax\n  jne 2f\n"
        "  movq abs6921_hineg@GOTPCREL(%rip), %rax\n  cmpq 88(%rdi), %rax\n  jne 2f\n"
        "  movl $42, %eax\n"
        "  ret\n"
        "2:\n"
        "  movl $1, %eax\n"
        "  ret\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char runner_asm[] =
        ".text\n"
        ".globl _start\n"
        ".type _start, @function\n"
        "_start:\n"
        "  call check6921@PLT\n"
        "  movl %eax, %edi\n"
        "  movl $231, %eax\n"
        "  syscall\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char* const pic_flags[] = { "-fPIC" };
    ForeignTestPath abs64_src;
    ForeignTestPath abs64_obj;
    ForeignTestPath use64_src;
    ForeignTestPath use64_obj;
    ForeignTestPath run_src;
    ForeignTestPath run_obj;
    snprintf(abs64_src, sizeof(abs64_src), "%s/fdriver_6921_abs.S", directory);
    snprintf(abs64_obj, sizeof(abs64_obj), "%s/fdriver_6921_abs.o", directory);
    snprintf(use64_src, sizeof(use64_src), "%s/fdriver_6921_use.S", directory);
    snprintf(use64_obj, sizeof(use64_obj), "%s/fdriver_6921_use.o", directory);
    snprintf(run_src, sizeof(run_src), "%s/fdriver_6921_run.S", directory);
    snprintf(run_obj, sizeof(run_obj), "%s/fdriver_6921_run.o", directory);
    const bool ready =
        foreign_driver_test_compile_c(tally, "assemble #6921 abs64", abs64_src, abs64_obj, abs64_asm, pic_flags, 1) &&
        foreign_driver_test_compile_c(tally, "assemble #6921 use64", use64_src, use64_obj, use64_asm, pic_flags, 1) &&
        foreign_driver_test_compile_c(tally, "assemble #6921 runner", run_src, run_obj, runner_asm, pic_flags, 1);
    if (ready)
    {
        // 1. -shared, -shared -Bsymbolic, and -shared --emit-relocs: exact .dynsym, .symtab, and runtime reads.
        static const struct
        {
            const char* name;
            const char* flag;
        } shared_cases[] = {
            { .name = "abs6921_shared", .flag = 0 },
            { .name = "abs6921_shared_bsym", .flag = "-Bsymbolic" },
            { .name = "abs6921_shared_emit", .flag = "--emit-relocs" },
        };
        for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(shared_cases); c += 1)
        {
            ForeignTestPath lib_so;
            snprintf(lib_so, sizeof(lib_so), "%s/lib%s.so", directory, shared_cases[c].name);
            char* lib_args[4];
            uint32_t n = 0;
            if (shared_cases[c].flag != 0)
            {
                lib_args[n++] = (char*)shared_cases[c].flag;
            }
            lib_args[n++] = abs64_obj;
            lib_args[n++] = use64_obj;
            if (foreign_driver_test_link_shared(tally, directory, shared_cases[c].name, lib_so, lib_args, n))
            {
                const String8 so_bytes = foreign_test_read(arena, lib_so);
                foreign_test_expect(tally,
                                    foreign_driver_test_abs64_table(so_bytes, ET_DYN, ".dynsym", ".dynstr", values64, BUSTER_ARRAY_LENGTH(values64)) &&
                                    foreign_driver_test_abs64_table(so_bytes, ET_DYN, ".symtab", ".strtab", values64, BUSTER_ARRAY_LENGTH(values64)),
                                    "shared .dynsym and .symtab keep full 64-bit SHN_ABS values (#6921)", shared_cases[c].name);
                char exe_name[64];
                snprintf(exe_name, sizeof(exe_name), "%s_exe", shared_cases[c].name);
                char* exe_args[] = { (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)"-rpath", (char*)directory, run_obj, lib_so };
                foreign_driver_test_invoke(tally, directory, exe_name, "-o", exe_args, BUSTER_ARRAY_LENGTH(exe_args), true, 42, arena);
            }
        }
        // 2. -pie --export-dynamic, -no-pie --export-dynamic, and -static (with and without --emit-relocs).
        static const struct
        {
            const char* name;
            const char* mode;
            uint16_t type;
            bool dynamic;
            bool emit_relocs;
        } exec_cases[] = {
            { .name = "abs6921_pie", .mode = "-pie", .type = ET_DYN, .dynamic = true, .emit_relocs = false },
            { .name = "abs6921_pie_emit", .mode = "-pie", .type = ET_DYN, .dynamic = true, .emit_relocs = true },
            { .name = "abs6921_nopie", .mode = "-no-pie", .type = ET_EXEC, .dynamic = true, .emit_relocs = false },
            { .name = "abs6921_nopie_emit", .mode = "-no-pie", .type = ET_EXEC, .dynamic = true, .emit_relocs = true },
            { .name = "abs6921_static", .mode = "-static", .type = ET_EXEC, .dynamic = false, .emit_relocs = false },
            { .name = "abs6921_static_emit", .mode = "-static", .type = ET_EXEC, .dynamic = false, .emit_relocs = true },
        };
        for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(exec_cases); c += 1)
        {
            char* args[10];
            uint32_t n = 0;
            args[n++] = (char*)exec_cases[c].mode;
            if (exec_cases[c].dynamic)
            {
                args[n++] = (char*)"-dynamic-linker";
                args[n++] = interpreter.pointer;
                args[n++] = (char*)"--export-dynamic";
            }
            if (exec_cases[c].emit_relocs)
            {
                args[n++] = (char*)"--emit-relocs";
            }
            args[n++] = run_obj;
            args[n++] = abs64_obj;
            args[n++] = use64_obj;
            const String8 bytes = foreign_driver_test_invoke(tally, directory, exec_cases[c].name, "-o", args, n, true, 42, arena);
            const bool dyn_ok = !exec_cases[c].dynamic ||
                                foreign_driver_test_abs64_table(bytes, exec_cases[c].type, ".dynsym", ".dynstr", values64, BUSTER_ARRAY_LENGTH(values64));
            const bool sym_ok = foreign_driver_test_abs64_table(bytes, exec_cases[c].type, ".symtab", ".strtab", values64, BUSTER_ARRAY_LENGTH(values64));
            foreign_test_expect(tally, dyn_ok && sym_ok, "executable keeps full 64-bit SHN_ABS values (#6921)", exec_cases[c].name);
        }
        // 3. -r relocatable link -> relink into -shared.
        ForeignTestPath rel_obj;
        ForeignTestPath rel_err;
        ForeignTestPath rel_so;
        snprintf(rel_obj, sizeof(rel_obj), "%s/fdriver_6921_rel.o", directory);
        snprintf(rel_err, sizeof(rel_err), "%s/fdriver_6921_rel.err", directory);
        snprintf(rel_so, sizeof(rel_so), "%s/libabs6921_rel.so", directory);
        char* rel_cmd[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-r", abs64_obj, use64_obj, (char*)"-o", rel_obj, 0 };
        const bool rel_linked = test_run(rel_cmd, "/dev/null", rel_err) == 0;
        const String8 rel_bytes = rel_linked ? foreign_test_read(arena, rel_obj) : (String8){ 0 };
        foreign_test_expect(tally, rel_linked && foreign_driver_test_abs64_table(rel_bytes, ET_REL, ".symtab", ".strtab", values64, BUSTER_ARRAY_LENGTH(values64)),
                            "-r preserves full 64-bit SHN_ABS values (#6921)", 0);
        char* rel_so_args[] = { rel_obj };
        if (rel_linked && foreign_driver_test_link_shared(tally, directory, "abs6921_from_rel", rel_so, rel_so_args, 1))
        {
            const String8 so_bytes = foreign_test_read(arena, rel_so);
            foreign_test_expect(tally, foreign_driver_test_abs64_table(so_bytes, ET_DYN, ".dynsym", ".dynstr", values64, BUSTER_ARRAY_LENGTH(values64)),
                                "-r output relinked -shared keeps full 64-bit SHN_ABS values (#6921)", 0);
            char* exe_args[] = { (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)"-rpath", (char*)directory, run_obj, rel_so };
            foreign_driver_test_invoke(tally, directory, "abs6921_from_rel_exe", "-o", exe_args, BUSTER_ARRAY_LENGTH(exe_args), true, 42, arena);
        }
        // 4. Scripted -shared -T: input SHN_ABS whose value overlaps .text VMA (0x1004 in [0x1000..]) stays SHN_ABS
        // with its full VMA in both .dynsym and .symtab.
        ForeignTestPath lds64;
        ForeignTestPath so64_t;
        snprintf(lds64, sizeof(lds64), "%s/fdriver_6921_64.lds", directory);
        snprintf(so64_t, sizeof(so64_t), "%s/libabs6921_script.so", directory);
        static const char lds64_text[] =
            "SECTIONS {\n"
            "  . = 0x1000;\n"
            "  .text : { *(.text) }\n"
            "  .dynamic : { *(.dynamic) }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .gnu.hash : { *(.gnu.hash) }\n"
            "  .hash : { *(.hash) }\n"
            "}\n";
        char* so64_args[] = { (char*)"-T", lds64, abs64_obj };
        if (foreign_test_write(lds64, lds64_text, sizeof(lds64_text) - 1) &&
            foreign_driver_test_link_shared(tally, directory, "abs6921_script64", so64_t, so64_args, BUSTER_ARRAY_LENGTH(so64_args)))
        {
            const String8 bytes = foreign_test_read(arena, so64_t);
            foreign_test_expect(tally,
                                foreign_driver_test_abs64_table(bytes, ET_DYN, ".dynsym", ".dynstr", values64, BUSTER_ARRAY_LENGTH(values64)) &&
                                foreign_driver_test_abs64_table(bytes, ET_DYN, ".symtab", ".strtab", values64, BUSTER_ARRAY_LENGTH(values64)),
                                "scripted -shared -T preserves SHN_ABS values even when overlapping .text VMA (#6921)", 0);
        }
    }
    // 5. 32-bit -m elf_i386 -T and -shared -T: unsigned high 32-bit absolutes (0x80001234, 0xffffffff) and negatives.
    static const ForeignTestAbs64 values32[] = {
        { .name = "a32_zero", .value = 0x0u },
        { .name = "a32_txt", .value = 0x1004u },
        { .name = "a32_hi", .value = 0x80001234u },
        { .name = "a32_max", .value = 0xffffffffu },
        { .name = "a32_neg", .value = 0xfffff000u },
    };
    static const char abs32_asm[] =
        ".globl a32_zero, a32_txt, a32_hi, a32_max, a32_neg\n"
        ".set a32_zero, 0\n"
        ".set a32_txt, 0x1004\n"
        ".set a32_hi, 0x80001234\n"
        ".set a32_max, 0xffffffff\n"
        ".set a32_neg, -4096\n";
    static const char use32_asm[] =
        ".text\n.globl _start\n_start:\n  ret\n"
        ".data\n  .long a32_zero, a32_txt, a32_hi, a32_max, a32_neg\n";
    static const char lds32_text[] =
        "SECTIONS {\n"
        "  . = 0x1000;\n"
        "  .text : { *(.text) }\n"
        "  .data : { *(.data) }\n"
        "  .dynamic : { *(.dynamic) }\n"
        "  .dynsym : { *(.dynsym) }\n"
        "  .dynstr : { *(.dynstr) }\n"
        "  .gnu.hash : { *(.gnu.hash) }\n"
        "  .hash : { *(.hash) }\n"
        "}\n";
    ForeignTestPath abs32_src;
    ForeignTestPath abs32_obj;
    ForeignTestPath use32_src;
    ForeignTestPath use32_obj;
    ForeignTestPath lds32;
    ForeignTestPath err32;
    ForeignTestPath out32_exec;
    ForeignTestPath out32_so;
    snprintf(abs32_src, sizeof(abs32_src), "%s/fdriver_6921_abs32.s", directory);
    snprintf(abs32_obj, sizeof(abs32_obj), "%s/fdriver_6921_abs32.o", directory);
    snprintf(use32_src, sizeof(use32_src), "%s/fdriver_6921_use32.s", directory);
    snprintf(use32_obj, sizeof(use32_obj), "%s/fdriver_6921_use32.o", directory);
    snprintf(lds32, sizeof(lds32), "%s/fdriver_6921_32.lds", directory);
    snprintf(err32, sizeof(err32), "%s/fdriver_6921_32.err", directory);
    snprintf(out32_exec, sizeof(out32_exec), "%s/fdriver_6921_32_exec", directory);
    snprintf(out32_so, sizeof(out32_so), "%s/libabs6921_32.so", directory);
    char* asm32_a[] = { (char*)BUSTER_TEST_CC, (char*)"-m32", (char*)"-c", abs32_src, (char*)"-o", abs32_obj, 0 };
    char* asm32_u[] = { (char*)BUSTER_TEST_CC, (char*)"-m32", (char*)"-c", use32_src, (char*)"-o", use32_obj, 0 };
    const bool ready32 =
        foreign_test_write(abs32_src, abs32_asm, sizeof(abs32_asm) - 1) &&
        foreign_test_write(use32_src, use32_asm, sizeof(use32_asm) - 1) &&
        foreign_test_write(lds32, lds32_text, sizeof(lds32_text) - 1) &&
        test_run(asm32_a, "/dev/null", err32) == 0 && test_run(asm32_u, "/dev/null", err32) == 0;
    foreign_test_expect(tally, ready32, "assemble #6921 32-bit fixtures", err32);
    if (ready32)
    {
        char* link32_exec[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-m", (char*)"elf_i386", (char*)"-T", lds32, abs32_obj, use32_obj, (char*)"-o", out32_exec, 0 };
        const bool ok_exec = test_run(link32_exec, "/dev/null", err32) == 0;
        const String8 exec_bytes = ok_exec ? foreign_test_read(arena, out32_exec) : (String8){ 0 };
        foreign_test_expect(tally, ok_exec && foreign_driver_test_abs32_check(exec_bytes, ET_EXEC, false, true, values32, BUSTER_ARRAY_LENGTH(values32)),
                            "-m elf_i386 -T accepts unsigned high 32-bit SHN_ABS in .symtab and R_386_32 (#6921)", 0);
        char* link32_so[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-m", (char*)"elf_i386", (char*)"-shared", (char*)"-T", lds32, abs32_obj, use32_obj, (char*)"-o", out32_so, 0 };
        const bool ok_so = test_run(link32_so, "/dev/null", err32) == 0;
        const String8 so_bytes = ok_so ? foreign_test_read(arena, out32_so) : (String8){ 0 };
        foreign_test_expect(tally, ok_so && foreign_driver_test_abs32_check(so_bytes, ET_DYN, true, true, values32, BUSTER_ARRAY_LENGTH(values32)),
                            "-m elf_i386 -shared -T accepts unsigned high 32-bit SHN_ABS in .dynsym and .symtab (#6921)", 0);
    }
    arena_pop_to(arena, saved);
}

// #6626: in a -no-pie executable, an imported function whose address is taken directly (canonical PLT) and also
// loaded/compared/pushed through the GOT must keep a GLOB_DAT slot at the canonical stub address separate from the
// PLT stub's own JUMP_SLOT, so every pointer source agrees (at -O0/-O2, with/without --gc-sections, across 1/3 lanes).
static void foreign_driver_test_canonical_got(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, char* start_object)
{
    const uint64_t saved = arena->length;
    static const char lib_text[] =
        "int fdriver_6626_fn(int x) { return x + 10; }\n"
        "int (*fdriver_6626_lib_get(void))(int) { return fdriver_6626_fn; }\n";
    static const char pic_asm_text[] =
        ".text\n"
        ".globl fdriver_6626_mov\n"
        ".type fdriver_6626_mov, @function\n"
        "fdriver_6626_mov:\n"
        "  movq fdriver_6626_fn@GOTPCREL(%rip), %rax\n"
        "  ret\n"
        ".globl fdriver_6626_cmp\n"
        ".type fdriver_6626_cmp, @function\n"
        "fdriver_6626_cmp:\n"
        "  xorl %eax, %eax\n"
        "  cmpq fdriver_6626_fn@GOTPCREL(%rip), %rdi\n"
        "  sete %al\n"
        "  ret\n"
        ".globl fdriver_6626_push\n"
        ".type fdriver_6626_push, @function\n"
        "fdriver_6626_push:\n"
        "  pushq fdriver_6626_fn@GOTPCREL(%rip)\n"
        "  popq %rax\n"
        "  ret\n"
        ".globl fdriver_6626_call_got\n"
        ".type fdriver_6626_call_got, @function\n"
        "fdriver_6626_call_got:\n"
        "  jmp *fdriver_6626_fn@GOTPCREL(%rip)\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char pic_c_text[] =
        "extern int fdriver_6626_fn(int);\n"
        "int (*fdriver_6626_pic_c(void))(int) { return fdriver_6626_fn; }\n"
        "int fdriver_6626_pic_cmp(int (*p)(int)) { return p == fdriver_6626_fn; }\n";
    static const char main_text[] =
        "extern int fdriver_6626_fn(int);\n"
        "extern int (*fdriver_6626_lib_get(void))(int);\n"
        "extern int (*fdriver_6626_mov(void))(int);\n"
        "extern int fdriver_6626_cmp(int (*p)(int));\n"
        "extern int (*fdriver_6626_push(void))(int);\n"
        "extern int fdriver_6626_call_got(int);\n"
        "extern int (*fdriver_6626_pic_c(void))(int);\n"
        "extern int fdriver_6626_pic_cmp(int (*p)(int));\n"
        "int (*fdriver_6626_g)(int) = fdriver_6626_fn;\n"
        "static int (*fdriver_6626_s)(int) = fdriver_6626_fn;\n"
        "int (*const fdriver_6626_ro)(int) = fdriver_6626_fn;\n"
        "int main(void)\n"
        "{\n"
        "    int (*volatile v)(int) = fdriver_6626_fn;\n"
        "    int (*own)(int) = v;\n"
        "    if (own != fdriver_6626_g || own != fdriver_6626_s || own != fdriver_6626_ro) return 1;\n"
        "    if (own != fdriver_6626_lib_get()) return 2;\n"
        "    if (own != fdriver_6626_mov()) return 3;\n"
        "    if (fdriver_6626_cmp(own) != 1) return 4;\n"
        "    if (own != fdriver_6626_push()) return 5;\n"
        "    if (own != fdriver_6626_pic_c() || fdriver_6626_pic_cmp(own) != 1) return 6;\n"
        "    if (own(5) != 15 || fdriver_6626_fn(5) != 15 || fdriver_6626_call_got(5) != 15) return 7;\n"
        "    return 42;\n"
        "}\n";
    static const char* const pic_flags[] = { "-O2", "-fPIC" };
    ForeignTestPath lib_src, lib_obj, lib_so, asm_src, asm_obj, pic_src, pic_obj;
    snprintf(lib_src, sizeof(lib_src), "%s/fdriver_6626_lib.c", directory);
    snprintf(lib_obj, sizeof(lib_obj), "%s/fdriver_6626_lib.o", directory);
    snprintf(lib_so, sizeof(lib_so), "%s/libfdriver_6626.so", directory);
    snprintf(asm_src, sizeof(asm_src), "%s/fdriver_6626_pic.S", directory);
    snprintf(asm_obj, sizeof(asm_obj), "%s/fdriver_6626_pic.o", directory);
    snprintf(pic_src, sizeof(pic_src), "%s/fdriver_6626_pic.c", directory);
    snprintf(pic_obj, sizeof(pic_obj), "%s/fdriver_6626_pic_c.o", directory);
    const bool lib_made = foreign_driver_test_compile_c(tally, "compile #6626 library", lib_src, lib_obj, lib_text, pic_flags, 2);
    char* lib_inputs[] = { (char*)"-soname", (char*)"libfdriver_6626.so", lib_obj };
    const bool ready = lib_made && foreign_driver_test_link_shared(tally, directory, "issue_6626_lib", lib_so, lib_inputs, 3) &&
                       foreign_driver_test_compile_c(tally, "assemble #6626 PIC asm", asm_src, asm_obj, pic_asm_text, 0, 0) &&
                       foreign_driver_test_compile_c(tally, "compile #6626 PIC C", pic_src, pic_obj, pic_c_text, pic_flags, 2);
    for (uint32_t mode = 0; ready && mode < 4; mode += 1)
    {
        const bool opt2 = (mode & 1) != 0;
        const bool gc = (mode & 2) != 0;
        const char* const main_flags[] = { opt2 ? "-O2" : "-O0", "-fno-pie" };
        ForeignTestPath main_src, main_obj;
        snprintf(main_src, sizeof(main_src), "%s/fdriver_6626_main_%u.c", directory, mode);
        snprintf(main_obj, sizeof(main_obj), "%s/fdriver_6626_main_%u.o", directory, mode);
        const bool main_made = foreign_driver_test_compile_c(tally, "compile #6626 main", main_src, main_obj, main_text, main_flags, 2);
        char name_l1[64], name_l3[64];
        snprintf(name_l1, sizeof(name_l1), "issue_6626_%s%s_l1", opt2 ? "o2" : "o0", gc ? "_gc" : "");
        snprintf(name_l3, sizeof(name_l3), "issue_6626_%s%s_l3", opt2 ? "o2" : "o0", gc ? "_gc" : "");
        char* args_l1[24];
        char* args_l3[24];
        uint32_t n1 = 0;
        uint32_t n3 = 0;
        args_l1[n1++] = (char*)"-no-pie";
        args_l1[n1++] = (char*)"-dynamic-linker";
        args_l1[n1++] = interpreter.pointer;
        args_l1[n1++] = (char*)"-rpath";
        args_l1[n1++] = (char*)"$ORIGIN";
        args_l1[n1++] = (char*)"--lanes=1";
        if (gc)
        {
            args_l1[n1++] = (char*)"--gc-sections";
        }
        args_l1[n1++] = start_object;
        args_l1[n1++] = main_obj;
        args_l1[n1++] = pic_obj;
        args_l1[n1++] = asm_obj;
        args_l1[n1++] = (char*)"-L";
        args_l1[n1++] = (char*)directory;
        args_l1[n1++] = (char*)"-l";
        args_l1[n1++] = (char*)"fdriver_6626";
        for (uint32_t i = 0; i < n1; i += 1)
        {
            args_l3[n3++] = i == 5 ? (char*)"--lanes=3" : args_l1[i];
        }
        const String8 b1 = main_made ? foreign_driver_test_invoke(tally, directory, name_l1, "-o", args_l1, n1, true, 42, arena) : (String8){ 0 };
        const String8 b3 = main_made ? foreign_driver_test_invoke(tally, directory, name_l3, "-o", args_l3, n3, true, 42, arena) : (String8){ 0 };
        ForeignDriverDynsymMatch match = { 0 };
        const uint32_t matches = foreign_driver_test_dynsym_matches(b1, ET_EXEC, "fdriver_6626_fn", &match, 1);
        const bool same_lanes = b1.pointer != 0 && b3.pointer != 0 && b1.length == b3.length && memcmp(b1.pointer, b3.pointer, b1.length) == 0;
        const bool has_both = matches == 1 && match.symbol.st_shndx == SHN_UNDEF && match.symbol.st_value != 0 &&
                              foreign_driver_test_rela_dyn_has(b1, ET_EXEC, R_X86_64_GLOB_DAT, match.index, true, 0) &&
                              foreign_driver_test_rela_dyn_has(b1, ET_EXEC, R_X86_64_JUMP_SLOT, match.index, true, 0);
        foreign_test_expect(tally, same_lanes && has_both,
                            "-no-pie canonical PLT + GOT read emits separate GLOB_DAT and JUMP_SLOT and matches across lanes (#6626)", name_l1);
    }
    arena_pop_to(arena, saved);
}

// #6947: -shared -T exports script-defined global symbols into .dynsym (respecting HIDDEN, PROVIDE_HIDDEN,
// unreferenced PROVIDE and version scripts), places unplaced dynamic sections cleanly instead of at VMA 0,
// keeps constant/ABSOLUTE/difference script symbols as SHN_ABS, and emits PT_DYNAMIC + PT_GNU_STACK without PHDRS.
static void foreign_driver_test_shared_script_dynsym(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    const uint64_t saved = arena->length;
    static const char asm_text[] =
        ".text\n"
        ".globl f6947_pad\n"
        ".type f6947_pad, @function\n"
        "f6947_pad:\n"
        "  nop\n"
        "  ret\n"
        ".globl f6947_fn\n"
        ".type f6947_fn, @function\n"
        "f6947_fn:\n"
        "  .reloc ., R_X86_64_NONE, f6947_p_ref\n"
        "  .reloc ., R_X86_64_NONE, f6947_ph_ref\n"
        "  .reloc ., R_X86_64_NONE, f6947_h_ref\n"
        "  movl $42, %eax\n"
        "  ret\n"
        ".size f6947_fn, . - f6947_fn\n"
        ".data\n"
        ".globl f6947_d\n"
        ".type f6947_d, @object\n"
        ".size f6947_d, 8\n"
        "f6947_d:\n"
        "  .quad 1234\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char script_exact[] =
        "SECTIONS {\n"
        "  . = SIZEOF_HEADERS;\n"
        "  .dynsym : { *(.dynsym) }\n"
        "  .dynstr : { *(.dynstr) }\n"
        "  .hash : { *(.hash) }\n"
        "  .text : { f6947_t = .; *(.text*) f6947_t_abs = ABSOLUTE(.); }\n"
        "  . = ALIGN(4096);\n"
        "  .data : { f6947_in = .; *(.data*) f6947_in_end = .; }\n"
        "  .dynamic : { *(.dynamic) }\n"
        "  f6947_five = 5;\n"
        "  f6947_diff = f6947_in_end - f6947_in;\n"
        "  PROVIDE(f6947_p_unref = 77);\n"
        "  PROVIDE(f6947_p_ref = 78);\n"
        "  HIDDEN(f6947_h_unref = 87);\n"
        "  HIDDEN(f6947_h_ref = 88);\n"
        "  PROVIDE_HIDDEN(f6947_ph_ref = 99);\n"
        "}\n";
    static const char script_vma0[] =
        "SECTIONS {\n"
        "  . = 0;\n"
        "  .text : { *(.text*) }\n"
        "  . = ALIGN(4096);\n"
        "  .data : { f6947_in = .; *(.data*) }\n"
        "  f6947_five = 5;\n"
        "  PROVIDE(f6947_p_ref = 78);\n"
        "  HIDDEN(f6947_h_ref = 88);\n"
        "  PROVIDE_HIDDEN(f6947_ph_ref = 99);\n"
        "}\n";
    static const char dl_text[] =
        "#include <dlfcn.h>\n"
        "#include <stdint.h>\n"
        "int main(int argc, char** argv)\n"
        "{\n"
        "    if (argc < 2) return 1;\n"
        "    void* h = dlopen(argv[1], RTLD_NOW);\n"
        "    if (!h) return 2;\n"
        "    void* p_d = dlsym(h, \"f6947_d\");\n"
        "    void* p_in = dlsym(h, \"f6947_in\");\n"
        "    void* p_five = dlsym(h, \"f6947_five\");\n"
        "    void* p_pref = dlsym(h, \"f6947_p_ref\");\n"
        "    int (*fn)(void) = (int (*)(void))dlsym(h, \"f6947_fn\");\n"
        "    if (!p_d || p_in != p_d) return 3;\n"
        "    if ((uintptr_t)p_five != 5 || (uintptr_t)p_pref != 78) return 4;\n"
        "    if (!fn || fn() != 42) return 5;\n"
        "    if (dlsym(h, \"f6947_p_unref\") || dlsym(h, \"f6947_h_unref\") || dlsym(h, \"f6947_h_ref\") || dlsym(h, \"f6947_ph_ref\")) return 6;\n"
        "    if (argc > 2)\n"
        "    {\n"
        "        if ((uintptr_t)dlsym(h, \"f6947_diff\") != 8) return 7;\n"
        "    }\n"
        "    dlclose(h);\n"
        "    return 42;\n"
        "}\n";
    static const char consumer_text[] =
        "#include <stdint.h>\n"
        "extern char f6947_five[];\n"
        "extern long f6947_d;\n"
        "extern long f6947_in;\n"
        "extern int f6947_fn(void);\n"
        "int main(void)\n"
        "{\n"
        "    void* volatile p_in = &f6947_in;\n"
        "    void* volatile p_d = &f6947_d;\n"
        "    void* volatile p_five = f6947_five;\n"
        "    if ((uintptr_t)p_five != 5 || p_in != p_d || f6947_d != 1234 || f6947_fn() != 42) return 1;\n"
        "    return 42;\n"
        "}\n";
    ForeignTestPath obj_src, obj_file, lds1, lds2, so1_l1, so1_l3, so2, dl_src, dl_bin, cons_src, cons_obj, cons_bin, err_path;
    snprintf(obj_src, sizeof(obj_src), "%s/fdriver_6947.S", directory);
    snprintf(obj_file, sizeof(obj_file), "%s/fdriver_6947.o", directory);
    snprintf(lds1, sizeof(lds1), "%s/fdriver_6947_exact.lds", directory);
    snprintf(lds2, sizeof(lds2), "%s/fdriver_6947_vma0.lds", directory);
    snprintf(so1_l1, sizeof(so1_l1), "%s/libf6947_exact_l1.so", directory);
    snprintf(so1_l3, sizeof(so1_l3), "%s/libf6947_exact_l3.so", directory);
    snprintf(so2, sizeof(so2), "%s/libf6947_vma0.so", directory);
    snprintf(dl_src, sizeof(dl_src), "%s/fdriver_6947_dl.c", directory);
    snprintf(dl_bin, sizeof(dl_bin), "%s/fdriver_6947_dl", directory);
    snprintf(cons_src, sizeof(cons_src), "%s/fdriver_6947_cons.c", directory);
    snprintf(cons_obj, sizeof(cons_obj), "%s/fdriver_6947_cons.o", directory);
    snprintf(cons_bin, sizeof(cons_bin), "%s/fdriver_6947_cons", directory);
    snprintf(err_path, sizeof(err_path), "%s/fdriver_6947.err", directory);
    char* build_dl[] = { (char*)BUSTER_TEST_CC, (char*)"-O2", dl_src, (char*)"-ldl", (char*)"-o", dl_bin, 0 };
    static const char* const pie_flags[] = { "-O2", "-fPIE" };
    const bool ready = foreign_driver_test_compile_c(tally, "assemble #6947 fixture", obj_src, obj_file, asm_text, 0, 0) &&
                       foreign_test_write(lds1, script_exact, sizeof(script_exact) - 1) &&
                       foreign_test_write(lds2, script_vma0, sizeof(script_vma0) - 1) &&
                       foreign_test_write(dl_src, dl_text, sizeof(dl_text) - 1) &&
                       test_run(build_dl, "/dev/null", err_path) == 0 &&
                       foreign_driver_test_compile_c(tally, "compile #6947 consumer", cons_src, cons_obj, consumer_text, pie_flags, 2);
    foreign_test_expect(tally, ready, "prepare #6947 fixtures", err_path);
    if (ready)
    {
        char* link1_l1[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds1, (char*)"--lanes=1", obj_file, (char*)"-o", so1_l1, 0 };
        char* link1_l3[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds1, (char*)"--lanes=3", obj_file, (char*)"-o", so1_l3, 0 };
        char* link2[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds2, (char*)"--lanes=1", obj_file, (char*)"-o", so2, 0 };
        const bool ok1 = test_run(link1_l1, "/dev/null", err_path) == 0 && test_run(link1_l3, "/dev/null", err_path) == 0;
        const bool ok2 = test_run(link2, "/dev/null", err_path) == 0;
        const String8 b1 = ok1 ? foreign_test_read(arena, so1_l1) : (String8){ 0 };
        const String8 b3 = ok1 ? foreign_test_read(arena, so1_l3) : (String8){ 0 };
        const String8 bv0 = ok2 ? foreign_test_read(arena, so2) : (String8){ 0 };
        const bool same_lanes = b1.pointer != 0 && b3.pointer != 0 && b1.length == b3.length && memcmp(b1.pointer, b3.pointer, b1.length) == 0;
        const ExecutableTestImage img1 = executable_test_image_of(b1, ET_DYN);
        const ExecutableTestImage img2 = executable_test_image_of(bv0, ET_DYN);
        const bool phdrs1 = img1.valid && executable_test_segment(&img1, PT_DYNAMIC) != 0 && executable_test_segment(&img1, PT_GNU_STACK) != 0;
        const bool phdrs2 = img2.valid && executable_test_segment(&img2, PT_DYNAMIC) != 0 && executable_test_segment(&img2, PT_GNU_STACK) != 0;
        ForeignDriverDynsymMatch m_five = { 0 };
        ForeignDriverDynsymMatch m_in = { 0 };
        ForeignDriverDynsymMatch m_five0 = { 0 };
        const bool syms1 = foreign_driver_test_dynsym_matches(b1, ET_DYN, "f6947_five", &m_five, 1) == 1 && m_five.symbol.st_shndx == SHN_ABS &&
                           m_five.symbol.st_value == 5 && foreign_driver_test_dynsym_matches(b1, ET_DYN, "f6947_in", &m_in, 1) == 1 &&
                           m_in.symbol.st_shndx != SHN_ABS && m_in.symbol.st_shndx != SHN_UNDEF &&
                           foreign_driver_test_dynsym_matches(b1, ET_DYN, "f6947_p_unref", 0, 0) == 0 &&
                           foreign_driver_test_dynsym_matches(b1, ET_DYN, "f6947_h_unref", 0, 0) == 0 &&
                           foreign_driver_test_dynsym_matches(b1, ET_DYN, "f6947_h_ref", 0, 0) == 0 &&
                           foreign_driver_test_dynsym_matches(b1, ET_DYN, "f6947_ph_ref", 0, 0) == 0;
        const bool syms2 = foreign_driver_test_dynsym_matches(bv0, ET_DYN, "f6947_five", &m_five0, 1) == 1 && m_five0.symbol.st_shndx == SHN_ABS &&
                           m_five0.symbol.st_value == 5;
        char* run_dl1[] = { dl_bin, so1_l1, (char*)"1", 0 };
        char* run_dl2[] = { dl_bin, so2, 0 };
        const bool dl_ok = ok1 && ok2 && test_run(run_dl1, "/dev/null", err_path) == 42 && test_run(run_dl2, "/dev/null", err_path) == 42;
        foreign_test_expect(tally, same_lanes && phdrs1 && phdrs2 && syms1 && syms2 && dl_ok,
                            "-shared -T exports script symbols as SHN_ABS/section-relative and emits PT_DYNAMIC for dlopen (#6947)", err_path);
        // Link a consumer executable against the -shared -T library and verify runtime values.
        ForeignTestPath rpath_flag;
        snprintf(rpath_flag, sizeof(rpath_flag), "-Wl,-rpath,%s", directory);
        char* link_cons[] = { (char*)BUSTER_TEST_CC, (char*)"-pie", (char*)"-fuse-ld=bfd", cons_obj, so1_l1, rpath_flag, (char*)"-o", cons_bin, 0 };
        char* run_cons[] = { cons_bin, 0 };
        const bool cons_ok = ok1 && test_run(link_cons, "/dev/null", err_path) == 0 && test_run(run_cons, "/dev/null", err_path) == 42;
        foreign_test_expect(tally, cons_ok, "a consumer program links against -shared -T script symbols and runs (#6947)", err_path);
    }
    arena_pop_to(arena, saved);
}

// #6947 follow-up: -shared -T emits .rela.dyn (script-placed or orphan) with DT_RELA/DT_RELASZ/DT_RELAENT/DT_RELACOUNT
// so 64-bit data pointers work under dlopen, refuses read-only ABS64 without -z notext by name, matches GNU ld's
// expression section provenance (sum/mask/comp SHN_ABS, MAX/MIN/ternary section-relative, LOADADDR SHN_ABS, dot copy
// SHN_ABS), and honors mixed exact/wildcard/global/local --version-script precedence on script-defined symbols.
static void foreign_driver_test_shared_script_relocs_and_exprs(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    const uint64_t saved = arena->length;
    static const char reloc_c[] =
        "extern char f6947r_in[];\n"
        "extern char f6947r_five[];\n"
        "int f6947r_d[4] = { 7, 8, 9, 10 };\n"
        "static int f6947r_helper(int x) { return x * 3; }\n"
        "int* f6947r_pp = &f6947r_d[1];\n"
        "int (*f6947r_fp)(int) = f6947r_helper;\n"
        "const char* f6947r_msg = \"hello\";\n"
        "void* f6947r_p_in = f6947r_in;\n"
        "void* f6947r_p_five = f6947r_five;\n"
        "int f6947r_call(int x) { return x + *f6947r_pp + f6947r_fp(2) + (int)(unsigned char)f6947r_msg[0]; }\n"
        "void* f6947r_get_p_in(void) { return f6947r_p_in; }\n"
        "void* f6947r_get_p_five(void) { return f6947r_p_five; }\n";
    static const char preempt_c[] =
        "int f6947r_pub[4] = { 11, 22, 33, 44 };\n"
        "static int* volatile f6947r_p_pub = &f6947r_pub[1];\n"
        "int f6947r_read_pub(void) { return *f6947r_p_pub; }\n";
    static const char ro_asm[] =
        ".data\n"
        ".globl f6947r_ro_target\n"
        ".protected f6947r_ro_target\n"
        "f6947r_ro_target: .long 42\n"
        ".rodata\n"
        ".globl f6947r_ro_ptr\n"
        ".protected f6947r_ro_ptr\n"
        "f6947r_ro_ptr: .quad f6947r_ro_target\n"
        ".text\n"
        ".globl f6947r_ro_fn\n"
        ".protected f6947r_ro_fn\n"
        "f6947r_ro_fn: movq f6947r_ro_ptr(%rip), %rax\n"
        "  movl (%rax), %eax\n"
        "  ret\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char ro_abs_asm[] =
        ".hidden f6947r_five\n"
        ".section .rodata,\"a\"\n"
        ".quad f6947r_five\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char script_explicit[] =
        "SECTIONS {\n"
        "  . = 0x1000;\n"
        "  .dynsym : { *(.dynsym) }\n"
        "  .dynstr : { *(.dynstr) }\n"
        "  .rela.dyn : { *(.rela*) }\n"
        "  .text : { f6947r_t = .; *(.text*) }\n"
        "  .rodata : { *(.rodata*) }\n"
        "  . = ALIGN(0x1000);\n"
        "  .dynamic : { *(.dynamic) }\n"
        "  .data : { f6947r_in = .; *(.data.rel.ro*) *(.data*) f6947r_in_end = .; f6947r_in_la = LOADADDR(.text); }\n"
        "  .bss : { *(.bss*) }\n"
        "  f6947r_five = 5;\n"
        "  f6947r_sum = f6947r_in + 8;\n"
        "  f6947r_mask = f6947r_in_end & ~15;\n"
        "  f6947r_mx = MAX(f6947r_in, f6947r_in_end);\n"
        "  f6947r_mn = MIN(f6947r_in, f6947r_in_end);\n"
        "  f6947r_tern_r = 1 ? f6947r_in : 5;\n"
        "  f6947r_tern_a = 0 ? f6947r_in : 5;\n"
        "  f6947r_comp = f6947r_in; f6947r_comp += 8;\n"
        "  f6947r_odot = .;\n"
        "  f6947r_copy_odot = f6947r_odot;\n"
        "}\n";
    static const char script_orphan[] =
        "SECTIONS {\n"
        "  . = 0x1000;\n"
        "  .text : { f6947r_t = .; *(.text*) }\n"
        "  .rodata : { *(.rodata*) }\n"
        "  . = ALIGN(0x1000);\n"
        "  .data : { f6947r_in = .; *(.data.rel.ro*) *(.data*) f6947r_in_end = .; f6947r_in_la = LOADADDR(.text); }\n"
        "  .bss : { *(.bss*) }\n"
        "  .dynsym : { *(.dynsym) }\n"
        "  .dynstr : { *(.dynstr) }\n"
        "  .dynamic : { *(.dynamic) }\n"
        "  f6947r_five = 5;\n"
        "  f6947r_sum = f6947r_in + 8;\n"
        "  f6947r_mask = f6947r_in_end & ~15;\n"
        "  f6947r_mx = MAX(f6947r_in, f6947r_in_end);\n"
        "  f6947r_mn = MIN(f6947r_in, f6947r_in_end);\n"
        "  f6947r_tern_r = 1 ? f6947r_in : 5;\n"
        "  f6947r_tern_a = 0 ? f6947r_in : 5;\n"
        "  f6947r_comp = f6947r_in; f6947r_comp += 8;\n"
        "  f6947r_odot = .;\n"
        "  f6947r_copy_odot = f6947r_odot;\n"
        "}\n";
    static const char vs_script[] =
        "SECTIONS {\n"
        "  . = 0x1000;\n"
        "  .text : { *(.text*) }\n"
        "  . = ALIGN(0x1000);\n"
        "  .data : { f6947v_exact = .; f6947v_glob_a = .; f6947v_loc_a = .; f6947v_both_a = .; f6947v_hide_a = .; *(.data*) }\n"
        "  .dynsym : { *(.dynsym) }\n"
        "  .dynstr : { *(.dynstr) }\n"
        "  .dynamic : { *(.dynamic) }\n"
        "}\n";
    static const char vs_ver[] =
        "V1 {\n"
        "  global: f6947v_exact; f6947v_glob_*;\n"
        "  local: f6947v_loc_*;\n"
        "};\n"
        "V2 {\n"
        "  global: f6947v_exact; f6947v_glob_*; f6947v_both_*;\n"
        "  local: f6947v_both_*; *;\n"
        "};\n";
    static const char runner_c[] =
        "#include <dlfcn.h>\n"
        "#include <stdint.h>\n"
        "int main(int argc, char** argv)\n"
        "{\n"
        "    if (argc < 3) return 1;\n"
        "    void* h = dlopen(argv[1], RTLD_NOW);\n"
        "    if (!h) return 2;\n"
        "    int mode = argv[2][0] - '0';\n"
        "    if (mode == 0)\n"
        "    {\n"
        "        int (*fn)(int) = (int (*)(int))dlsym(h, \"f6947r_call\");\n"
        "        void* (*get_in)(void) = (void* (*)(void))dlsym(h, \"f6947r_get_p_in\");\n"
        "        void* (*get_five)(void) = (void* (*)(void))dlsym(h, \"f6947r_get_p_five\");\n"
        "        uintptr_t p_in = (uintptr_t)dlsym(h, \"f6947r_in\");\n"
        "        uintptr_t p_end = (uintptr_t)dlsym(h, \"f6947r_in_end\");\n"
        "        uintptr_t p_mx = (uintptr_t)dlsym(h, \"f6947r_mx\");\n"
        "        uintptr_t p_mn = (uintptr_t)dlsym(h, \"f6947r_mn\");\n"
        "        uintptr_t p_tern_r = (uintptr_t)dlsym(h, \"f6947r_tern_r\");\n"
        "        uintptr_t p_tern_a = (uintptr_t)dlsym(h, \"f6947r_tern_a\");\n"
        "        uintptr_t p_sum = (uintptr_t)dlsym(h, \"f6947r_sum\");\n"
        "        uintptr_t p_mask = (uintptr_t)dlsym(h, \"f6947r_mask\");\n"
        "        uintptr_t p_comp = (uintptr_t)dlsym(h, \"f6947r_comp\");\n"
        "        uintptr_t p_la = (uintptr_t)dlsym(h, \"f6947r_in_la\");\n"
        "        uintptr_t p_odot = (uintptr_t)dlsym(h, \"f6947r_odot\");\n"
        "        uintptr_t p_copy = (uintptr_t)dlsym(h, \"f6947r_copy_odot\");\n"
        "        if (!fn || !get_in || !get_five || !p_in || !p_end) return 3;\n"
        "        if (fn(10) != 10 + 8 + 6 + (int)(unsigned char)'h') return 4;\n"
        "        if ((uintptr_t)get_in() != p_in || (uintptr_t)get_five() != 5) return 5;\n"
        "        if (p_mx != p_end || p_mn != p_in || p_tern_r != p_in || p_tern_a != 5) return 6;\n"
        "        if (p_sum >= 0x100000 || p_mask >= 0x100000 || p_comp >= 0x100000 || p_la >= 0x100000) return 7;\n"
        "        if (p_odot < 0x100000 || p_copy >= 0x100000) return 8;\n"
        "    }\n"
        "    else\n"
        "    {\n"
        "        int (*fn)(void) = (int (*)(void))dlsym(h, \"f6947r_read_pub\");\n"
        "        if (!fn || fn() != 22) return 9;\n"
        "    }\n"
        "    dlclose(h);\n"
        "    return 42;\n"
        "}\n";
    ForeignTestPath reloc_src, reloc_obj, preempt_src, preempt_obj, ro_src, ro_obj, ro_abs_src, ro_abs_obj, so_ro_abs, lds_exp, lds_orp, so_exp_l1, so_exp_l3, so_orp, so_pre, so_ro_bad, so_ro_ok,
        vs_lds_path, vs_ver_path, so_vs, runner_src, runner_bin, err_path;
    snprintf(reloc_src, sizeof(reloc_src), "%s/fdriver_6947r.c", directory);
    snprintf(reloc_obj, sizeof(reloc_obj), "%s/fdriver_6947r.o", directory);
    snprintf(preempt_src, sizeof(preempt_src), "%s/fdriver_6947r_pre.c", directory);
    snprintf(preempt_obj, sizeof(preempt_obj), "%s/fdriver_6947r_pre.o", directory);
    snprintf(ro_src, sizeof(ro_src), "%s/fdriver_6947r_ro.S", directory);
    snprintf(ro_obj, sizeof(ro_obj), "%s/fdriver_6947r_ro.o", directory);
    snprintf(ro_abs_src, sizeof(ro_abs_src), "%s/fdriver_6947r_ro_abs.S", directory);
    snprintf(ro_abs_obj, sizeof(ro_abs_obj), "%s/fdriver_6947r_ro_abs.o", directory);
    snprintf(so_ro_abs, sizeof(so_ro_abs), "%s/libf6947r_ro_abs.so", directory);
    snprintf(lds_exp, sizeof(lds_exp), "%s/fdriver_6947r_exp.lds", directory);
    snprintf(lds_orp, sizeof(lds_orp), "%s/fdriver_6947r_orp.lds", directory);
    snprintf(so_exp_l1, sizeof(so_exp_l1), "%s/libf6947r_exp_l1.so", directory);
    snprintf(so_exp_l3, sizeof(so_exp_l3), "%s/libf6947r_exp_l3.so", directory);
    snprintf(so_orp, sizeof(so_orp), "%s/libf6947r_orp.so", directory);
    snprintf(so_pre, sizeof(so_pre), "%s/libf6947r_pre.so", directory);
    snprintf(so_ro_bad, sizeof(so_ro_bad), "%s/libf6947r_ro_bad.so", directory);
    snprintf(so_ro_ok, sizeof(so_ro_ok), "%s/libf6947r_ro_ok.so", directory);
    snprintf(vs_lds_path, sizeof(vs_lds_path), "%s/fdriver_6947v.lds", directory);
    snprintf(vs_ver_path, sizeof(vs_ver_path), "%s/fdriver_6947v.ver", directory);
    snprintf(so_vs, sizeof(so_vs), "%s/libf6947v.so", directory);
    snprintf(runner_src, sizeof(runner_src), "%s/fdriver_6947r_run.c", directory);
    snprintf(runner_bin, sizeof(runner_bin), "%s/fdriver_6947r_run", directory);
    snprintf(err_path, sizeof(err_path), "%s/fdriver_6947r.err", directory);
    static const char* const prot_flags[] = { "-O2", "-fPIC", "-fvisibility=protected" };
    static const char* const pic_flags[] = { "-O2", "-fPIC" };
    char* build_run[] = { (char*)BUSTER_TEST_CC, (char*)"-O2", runner_src, (char*)"-ldl", (char*)"-o", runner_bin, 0 };
    const bool ready = foreign_driver_test_compile_c(tally, "compile #6947 reloc fixture", reloc_src, reloc_obj, reloc_c, prot_flags, 3) &&
                       foreign_driver_test_compile_c(tally, "compile #6947 preempt fixture", preempt_src, preempt_obj, preempt_c, pic_flags, 2) &&
                       foreign_driver_test_compile_c(tally, "assemble #6947 ro fixture", ro_src, ro_obj, ro_asm, 0, 0) &&
                       foreign_driver_test_compile_c(tally, "assemble #6947 absolute ro fixture", ro_abs_src, ro_abs_obj, ro_abs_asm, 0, 0) &&
                       foreign_test_write(lds_exp, script_explicit, sizeof(script_explicit) - 1) &&
                       foreign_test_write(lds_orp, script_orphan, sizeof(script_orphan) - 1) &&
                       foreign_test_write(vs_lds_path, vs_script, sizeof(vs_script) - 1) &&
                       foreign_test_write(vs_ver_path, vs_ver, sizeof(vs_ver) - 1) &&
                       foreign_test_write(runner_src, runner_c, sizeof(runner_c) - 1) &&
                       test_run(build_run, "/dev/null", err_path) == 0;
    foreign_test_expect(tally, ready, "prepare #6947 reloc/expr/version fixtures", err_path);
    if (ready)
    {
        char* link_exp_l1[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_exp, (char*)"--lanes=1", reloc_obj, (char*)"-o", so_exp_l1, 0 };
        char* link_exp_l3[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_exp, (char*)"--lanes=3", reloc_obj, (char*)"-o", so_exp_l3, 0 };
        char* link_orp[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_orp, (char*)"--lanes=1", reloc_obj, (char*)"-o", so_orp, 0 };
        char* link_pre[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_orp, (char*)"--lanes=1", preempt_obj, (char*)"-o", so_pre, 0 };
        const bool ok_exp = test_run(link_exp_l1, "/dev/null", err_path) == 0 && test_run(link_exp_l3, "/dev/null", err_path) == 0;
        const bool ok_orp = test_run(link_orp, "/dev/null", err_path) == 0;
        const bool ok_pre = test_run(link_pre, "/dev/null", err_path) == 0;
        const String8 be1 = ok_exp ? foreign_test_read(arena, so_exp_l1) : (String8){ 0 };
        const String8 be3 = ok_exp ? foreign_test_read(arena, so_exp_l3) : (String8){ 0 };
        const String8 bo = ok_orp ? foreign_test_read(arena, so_orp) : (String8){ 0 };
        const String8 bp = ok_pre ? foreign_test_read(arena, so_pre) : (String8){ 0 };
        const bool same_lanes = be1.pointer != 0 && be3.pointer != 0 && be1.length == be3.length && memcmp(be1.pointer, be3.pointer, be1.length) == 0;
        const DynamicTestImage ie = dynamic_test_image(be1);
        const DynamicTestImage io = dynamic_test_image(bo);
        const DynamicTestImage ip = dynamic_test_image(bp);
        uint64_t tag_val = 0;
        const bool has_rela_e = ie.valid && dynamic_test_section(&ie, ".rela.dyn") != 0 && dynamic_test_tag(&ie, DT_RELA, &tag_val) &&
                                dynamic_test_tag(&ie, DT_RELASZ, &tag_val) && dynamic_test_tag(&ie, DT_RELAENT, &tag_val);
        const bool has_rela_o = io.valid && dynamic_test_section(&io, ".rela.dyn") != 0 && dynamic_test_tag(&io, DT_RELA, &tag_val) &&
                                dynamic_test_tag(&io, DT_RELASZ, &tag_val) && dynamic_test_tag(&io, DT_RELAENT, &tag_val);
        const bool has_rela_p = ip.valid && dynamic_test_section(&ip, ".rela.dyn") != 0 && dynamic_test_tag(&ip, DT_RELA, &tag_val) &&
                                dynamic_test_tag(&ip, DT_RELASZ, &tag_val) && dynamic_test_tag(&ip, DT_RELAENT, &tag_val);
        ForeignDriverDynsymMatch m_sum = { 0 };
        ForeignDriverDynsymMatch m_mask = { 0 };
        ForeignDriverDynsymMatch m_mx = { 0 };
        ForeignDriverDynsymMatch m_mn = { 0 };
        ForeignDriverDynsymMatch m_comp = { 0 };
        ForeignDriverDynsymMatch m_la = { 0 };
        ForeignDriverDynsymMatch m_odot = { 0 };
        ForeignDriverDynsymMatch m_copy = { 0 };
        const bool exprs_ok = foreign_driver_test_dynsym_matches(be1, ET_DYN, "f6947r_sum", &m_sum, 1) == 1 && m_sum.symbol.st_shndx == SHN_ABS &&
                              foreign_driver_test_dynsym_matches(be1, ET_DYN, "f6947r_mask", &m_mask, 1) == 1 && m_mask.symbol.st_shndx == SHN_ABS &&
                              foreign_driver_test_dynsym_matches(be1, ET_DYN, "f6947r_comp", &m_comp, 1) == 1 && m_comp.symbol.st_shndx == SHN_ABS &&
                              foreign_driver_test_dynsym_matches(be1, ET_DYN, "f6947r_in_la", &m_la, 1) == 1 && m_la.symbol.st_shndx == SHN_ABS &&
                              foreign_driver_test_dynsym_matches(be1, ET_DYN, "f6947r_copy_odot", &m_copy, 1) == 1 && m_copy.symbol.st_shndx == SHN_ABS &&
                              foreign_driver_test_dynsym_matches(be1, ET_DYN, "f6947r_mx", &m_mx, 1) == 1 && m_mx.symbol.st_shndx != SHN_ABS &&
                              m_mx.symbol.st_shndx != SHN_UNDEF && foreign_driver_test_dynsym_matches(be1, ET_DYN, "f6947r_mn", &m_mn, 1) == 1 &&
                              m_mn.symbol.st_shndx != SHN_ABS && m_mn.symbol.st_shndx != SHN_UNDEF &&
                              foreign_driver_test_dynsym_matches(be1, ET_DYN, "f6947r_odot", &m_odot, 1) == 1 && m_odot.symbol.st_shndx != SHN_ABS &&
                              m_odot.symbol.st_shndx != SHN_UNDEF;
        char* run_exp[] = { runner_bin, so_exp_l1, (char*)"0", 0 };
        char* run_orp[] = { runner_bin, so_orp, (char*)"0", 0 };
        char* run_pre[] = { runner_bin, so_pre, (char*)"1", 0 };
        const bool ran_ok = ok_exp && ok_orp && ok_pre && test_run(run_exp, "/dev/null", err_path) == 42 &&
                            test_run(run_orp, "/dev/null", err_path) == 42 && test_run(run_pre, "/dev/null", err_path) == 42;
        foreign_test_expect(tally, same_lanes && has_rela_e && has_rela_o && has_rela_p && exprs_ok && ran_ok,
                            "-shared -T emits .rela.dyn (explicit/orphan, RELATIVE+64), matches GNU ld expr SHN_ABS, and loads/derefs pointers (#6947)",
                            err_path);
        // Read-only ABS64 is refused naming target without -z notext, and links with DT_TEXTREL under -z notext.
        char* link_ro_bad[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_orp, ro_obj, (char*)"-o", so_ro_bad, 0 };
        const bool ro_refused = test_run(link_ro_bad, "/dev/null", err_path) != 0;
        const String8 ro_err = foreign_test_read(arena, err_path);
        foreign_test_expect(tally, ro_refused && foreign_driver_test_contains(ro_err, "f6947r_ro_target"),
                            "-shared -T refuses read-only ABS64 without -z notext naming the target symbol (#6947)", ro_err.pointer);
        char* link_ro_ok[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-z", (char*)"notext", (char*)"-T", lds_orp, ro_obj, (char*)"-o", so_ro_ok, 0 };
        const bool ro_linked = test_run(link_ro_ok, "/dev/null", err_path) == 0;
        const String8 bro = ro_linked ? foreign_test_read(arena, so_ro_ok) : (String8){ 0 };
        const DynamicTestImage iro = dynamic_test_image(bro);
        foreign_test_expect(tally, ro_linked && iro.valid && dynamic_test_tag(&iro, DT_TEXTREL, &tag_val) && dynamic_test_tag(&iro, DT_RELA, &tag_val),
                            "-shared -T -z notext emits DT_TEXTREL and DT_RELA for read-only ABS64 (#6947)", err_path);
        // A read-only reference to an absolute name of the script needs no relocation, so it isn't refused
        // and no empty .rela.dyn section is emitted (#6947, #6974).
        char* link_ro_abs[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_orp, ro_abs_obj, (char*)"-o", so_ro_abs, 0 };
        const bool abs_linked = test_run(link_ro_abs, "/dev/null", err_path) == 0;
        const DynamicTestImage iabs = dynamic_test_image(abs_linked ? foreign_test_read(arena, so_ro_abs) : (String8){ 0 });
        foreign_test_expect(tally, abs_linked && iabs.valid && dynamic_test_section(&iabs, ".rela.dyn") == 0 && !dynamic_test_tag(&iabs, DT_RELA, &tag_val) &&
                                       !dynamic_test_tag(&iabs, DT_TEXTREL, &tag_val),
                            "-shared -T links a read-only ABS64 against an absolute script name without a relocation or empty .rela.dyn (#6947, #6974)",
                            err_path);
        // Mixed exact/wildcard/global/local --version-script precedence for script-defined symbols.
        char* link_vs[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", vs_lds_path, (char*)"--version-script", vs_ver_path, preempt_obj, (char*)"-o", so_vs, 0 };
        const bool vs_linked = test_run(link_vs, "/dev/null", err_path) == 0;
        const String8 bvs = vs_linked ? foreign_test_read(arena, so_vs) : (String8){ 0 };
        ForeignDriverDynsymMatch mv_exact = { 0 };
        ForeignDriverDynsymMatch mv_glob = { 0 };
        ForeignDriverDynsymMatch mv_both = { 0 };
        const bool vs_ok = vs_linked && foreign_driver_test_dynsym_matches(bvs, ET_DYN, "f6947v_exact", &mv_exact, 1) == 1 && mv_exact.version == 2 &&
                           foreign_driver_test_dynsym_matches(bvs, ET_DYN, "f6947v_glob_a", &mv_glob, 1) == 1 && mv_glob.version == 3 &&
                           foreign_driver_test_dynsym_matches(bvs, ET_DYN, "f6947v_both_a", &mv_both, 1) == 1 && mv_both.version == 3 &&
                           foreign_driver_test_dynsym_matches(bvs, ET_DYN, "f6947v_loc_a", 0, 0) == 0 &&
                           foreign_driver_test_dynsym_matches(bvs, ET_DYN, "f6947v_hide_a", 0, 0) == 0;
        foreign_test_expect(tally, vs_ok, "-shared -T script-defined symbols honor exact/wildcard/global/local --version-script precedence (#6947)", err_path);
    }
    arena_pop_to(arena, saved);
}

// Scripted links naming linker-synthesized and optional sections that are absent (#6974):
// omits empty synthetic sections across -shared, -static -pie, and -static fixed links, never drops
// sections that have user or input content, wires DT_INIT_ARRAY/DT_FINI_ARRAY/PT_TLS/PT_NOTE/PT_INTERP,
// honors --build-id styles and /DISCARD/ of .eh_frame or .note.gnu.build-id, and gives clear refusal
// diagnostics instead of "failed: none".
static void foreign_driver_test_script_empty_synthetic_sections(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter)
{
    const uint64_t saved = arena->length;
    ForeignTestPath sh_src;
    ForeignTestPath sh_obj;
    ForeignTestPath init_src;
    ForeignTestPath init_obj;
    ForeignTestPath tls_src;
    ForeignTestPath tls_obj;
    ForeignTestPath tls32_src;
    ForeignTestPath tls32_obj;
    ForeignTestPath conv_src;
    ForeignTestPath conv_obj;
    ForeignTestPath exe_src;
    ForeignTestPath exe_obj;
    ForeignTestPath got_src;
    ForeignTestPath got_obj;
    ForeignTestPath ifunc_src;
    ForeignTestPath ifunc_obj;
    ForeignTestPath dep_src;
    ForeignTestPath dep_so;
    ForeignTestPath usedep_src;
    ForeignTestPath usedep_obj;
    ForeignTestPath runner_src;
    ForeignTestPath runner_bin;
    ForeignTestPath err_path;
    snprintf(sh_src, sizeof(sh_src), "%s/f6974_sh.c", directory);
    snprintf(sh_obj, sizeof(sh_obj), "%s/f6974_sh.o", directory);
    snprintf(init_src, sizeof(init_src), "%s/f6974_init.c", directory);
    snprintf(init_obj, sizeof(init_obj), "%s/f6974_init.o", directory);
    snprintf(tls_src, sizeof(tls_src), "%s/f6974_tls.S", directory);
    snprintf(tls_obj, sizeof(tls_obj), "%s/f6974_tls.o", directory);
    snprintf(tls32_src, sizeof(tls32_src), "%s/f6974_tls32.S", directory);
    snprintf(tls32_obj, sizeof(tls32_obj), "%s/f6974_tls32.o", directory);
    snprintf(conv_src, sizeof(conv_src), "%s/f6974_conv.S", directory);
    snprintf(conv_obj, sizeof(conv_obj), "%s/f6974_conv.o", directory);
    snprintf(exe_src, sizeof(exe_src), "%s/f6974_exe.S", directory);
    snprintf(exe_obj, sizeof(exe_obj), "%s/f6974_exe.o", directory);
    snprintf(got_src, sizeof(got_src), "%s/f6974_got.S", directory);
    snprintf(got_obj, sizeof(got_obj), "%s/f6974_got.o", directory);
    snprintf(ifunc_src, sizeof(ifunc_src), "%s/f6974_ifunc.S", directory);
    snprintf(ifunc_obj, sizeof(ifunc_obj), "%s/f6974_ifunc.o", directory);
    snprintf(dep_src, sizeof(dep_src), "%s/f6974_dep.c", directory);
    snprintf(dep_so, sizeof(dep_so), "%s/libf6974dep.so", directory);
    snprintf(usedep_src, sizeof(usedep_src), "%s/f6974_usedep.c", directory);
    snprintf(usedep_obj, sizeof(usedep_obj), "%s/f6974_usedep.o", directory);
    snprintf(runner_src, sizeof(runner_src), "%s/f6974_runner.c", directory);
    snprintf(runner_bin, sizeof(runner_bin), "%s/f6974_runner", directory);
    snprintf(err_path, sizeof(err_path), "%s/f6974_err.txt", directory);

    static const char* const pic_flags[3] = { "-O2", "-fPIC", "-fvisibility=protected" };
    static const char* const pic_plain[2] = { "-O2", "-fPIC" };
    static const char* const m32_flag[1] = { "-m32" };
    static const char sh_text[] = "int f6974_fn(void) { return 42; }\n";
    static const char init_text[] =
        "static volatile int f6974_g = 1;\n"
        "static volatile int* f6974_fini_out = 0;\n"
        "__attribute__((constructor)) static void f6974_ctor(void) { f6974_g = 42; }\n"
        "__attribute__((destructor)) static void f6974_dtor(void) { if (f6974_fini_out) *f6974_fini_out = 77; }\n"
        "void f6974_set_fini(volatile int* p) { f6974_fini_out = p; }\n"
        "int f6974_fn(void) { return f6974_g; }\n";
    static const char tls_text[] =
        ".text\n"
        ".globl f6974_fn\n.type f6974_fn,@function\n"
        "f6974_fn: movl $42, %eax; ret\n"
        ".section .tdata,\"awT\",@progbits\n.p2align 3\n.quad 0x1122334455667788\n"
        ".section .tbss,\"awT\",@nobits\n.p2align 5\n.zero 64\n"
        ".data\n.p2align 3\n.globl f6974_data\nf6974_data: .quad 99\n"
        ".section .interp,\"a\",@progbits\n.asciz \"/lib64/ld-linux-x86-64.so.2\"\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char tls32_text[] =
        ".text\n"
        ".globl f6974_fn\n.type f6974_fn,@function\n"
        "f6974_fn: movl $42, %eax; ret\n"
        ".section .interp,\"a\",@progbits\n.asciz \"/lib/ld-linux.so.2\"\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char conv_text[] =
        ".text\n"
        ".globl f6974_fn\n.type f6974_fn,@function\n"
        "f6974_fn: movl f6974_cflag(%rip), %eax; ret\n"
        ".type f6974_cctor,@function\n"
        "f6974_cctor: movl $42, f6974_cflag(%rip); ret\n"
        ".section .init_array,\"aw\",@init_array\n.p2align 3\n.quad f6974_cctor\n"
        ".data\n.p2align 3\n"
        "f6974_cflag: .long 1\n.p2align 3\n"
        ".hidden f6974_dep_sym\n"
        ".globl f6974_dep_ptr\nf6974_dep_ptr: .quad f6974_dep_sym\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char exe_text[] =
        ".text\n"
        ".globl _start\n.type _start,@function\n"
        "_start: movl $42, %edi; movl $60, %eax; syscall\n"
        ".size _start, .-_start\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char got_text[] =
        ".data\n.globl f6974_ext\nf6974_ext: .long 9\n"
        ".text\n.globl f6974_fn\n.type f6974_fn,@function\n"
        "f6974_fn: movq f6974_ext@GOTPCREL(%rip), %rax; movl (%rax), %eax; ret\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char ifunc_text[] =
        ".text\n.globl f6974_impl\nf6974_impl: movl $42, %eax; ret\n"
        ".globl f6974_if\n.type f6974_if,@gnu_indirect_function\nf6974_if: leaq f6974_impl(%rip), %rax; ret\n"
        ".globl f6974_fn\n.type f6974_fn,@function\nf6974_fn: call f6974_if; ret\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char runner_text[] =
        "#include <dlfcn.h>\n"
        "int main(int argc, char** argv)\n"
        "{\n"
        "    if (argc < 2) return 1;\n"
        "    void* h = dlopen(argv[1], RTLD_NOW);\n"
        "    if (!h) return 2;\n"
        "    int (*fn)(void) = (int (*)(void))dlsym(h, \"f6974_fn\");\n"
        "    if (!fn) { dlclose(h); return 3; }\n"
        "    int fini_seen = 0;\n"
        "    void (*set_fini)(volatile int*) = (void (*)(volatile int*))dlsym(h, \"f6974_set_fini\");\n"
        "    if (set_fini) set_fini(&fini_seen);\n"
        "    int r = fn();\n"
        "    dlclose(h);\n"
        "    if (set_fini && fini_seen != 77) return 4;\n"
        "    return r;\n"
        "}\n";

    bool ready = foreign_driver_test_compile_c(tally, "compile #6974 shared fixture", sh_src, sh_obj, sh_text, pic_plain, 2) &&
                 foreign_driver_test_compile_c(tally, "compile #6974 init_array fixture", init_src, init_obj, init_text, pic_flags, 3) &&
                 foreign_driver_test_compile_c(tally, "compile #6974 tls/interp fixture", tls_src, tls_obj, tls_text, 0, 0) &&
                 foreign_driver_test_compile_c(tally, "compile #6974 32-bit interp fixture", tls32_src, tls32_obj, tls32_text, m32_flag, 1) &&
                 foreign_driver_test_compile_c(tally, "compile #6974 dyn-plan convergence fixture", conv_src, conv_obj, conv_text, 0, 0) &&
                 foreign_driver_test_compile_c(tally, "compile #6974 exe fixture", exe_src, exe_obj, exe_text, 0, 0) &&
                 foreign_driver_test_compile_c(tally, "compile #6974 got refusal fixture", got_src, got_obj, got_text, 0, 0) &&
                 foreign_driver_test_compile_c(tally, "compile #6974 ifunc refusal fixture", ifunc_src, ifunc_obj, ifunc_text, 0, 0) &&
                 foreign_driver_test_compile_c(tally, "compile #6974 needed-lib caller", usedep_src, usedep_obj,
                                               "int f6974_dep_fn(void); int f6974_fn(void) { return f6974_dep_fn(); }\n", pic_plain, 2) &&
                 foreign_test_write(dep_src, "int f6974_dep_fn(void) { return 7; }\n", 37) &&
                 foreign_test_write(runner_src, runner_text, sizeof(runner_text) - 1);
    if (ready)
    {
        char* build_dep[] = { (char*)"cc", (char*)"-O2", (char*)"-shared", (char*)"-fPIC", dep_src, (char*)"-o", dep_so, 0 };
        char* build_runner[] = { (char*)"cc", (char*)"-O2", runner_src, (char*)"-ldl", (char*)"-o", runner_bin, 0 };
        ready = test_run(build_dep, "/dev/null", err_path) == 0 && test_run(build_runner, "/dev/null", err_path) == 0;
        foreign_test_expect(tally, ready, "compile #6974 dep library and dlopen runner", err_path);
    }
    if (ready)
    {
        ForeignTestPath anon_vs;
        ForeignTestPath named_vs;
        ForeignTestPath lds_all_sh;
        ForeignTestPath lds_ver_only;
        ForeignTestPath lds_inline_anon;
        ForeignTestPath lds_inline_named;
        ForeignTestPath lds_all_exe;
        ForeignTestPath lds_quad;
        ForeignTestPath lds_discard_eh;
        ForeignTestPath lds_fold_eh;
        ForeignTestPath lds_bid_orphan;
        ForeignTestPath lds_bid_discard;
        ForeignTestPath lds_tls;
        ForeignTestPath lds_phdr_interp;
        ForeignTestPath lds_conv_stable;
        ForeignTestPath lds_conv_flip;
        ForeignTestPath lds_conv_osc;
        ForeignTestPath lds_assert;
        ForeignTestPath lds_bad_phdr;
        ForeignTestPath lds_mix_ver;
        snprintf(anon_vs, sizeof(anon_vs), "%s/f6974_anon.map", directory);
        snprintf(named_vs, sizeof(named_vs), "%s/f6974_named.map", directory);
        snprintf(lds_all_sh, sizeof(lds_all_sh), "%s/f6974_all_sh.lds", directory);
        snprintf(lds_ver_only, sizeof(lds_ver_only), "%s/f6974_ver_only.lds", directory);
        snprintf(lds_inline_anon, sizeof(lds_inline_anon), "%s/f6974_inline_anon.lds", directory);
        snprintf(lds_inline_named, sizeof(lds_inline_named), "%s/f6974_inline_named.lds", directory);
        snprintf(lds_all_exe, sizeof(lds_all_exe), "%s/f6974_all_exe.lds", directory);
        snprintf(lds_quad, sizeof(lds_quad), "%s/f6974_quad.lds", directory);
        snprintf(lds_discard_eh, sizeof(lds_discard_eh), "%s/f6974_discard_eh.lds", directory);
        snprintf(lds_fold_eh, sizeof(lds_fold_eh), "%s/f6974_fold_eh.lds", directory);
        snprintf(lds_bid_orphan, sizeof(lds_bid_orphan), "%s/f6974_bid_orphan.lds", directory);
        snprintf(lds_bid_discard, sizeof(lds_bid_discard), "%s/f6974_bid_discard.lds", directory);
        snprintf(lds_tls, sizeof(lds_tls), "%s/f6974_tls.lds", directory);
        snprintf(lds_phdr_interp, sizeof(lds_phdr_interp), "%s/f6974_phdr_interp.lds", directory);
        snprintf(lds_conv_stable, sizeof(lds_conv_stable), "%s/f6974_conv_stable.lds", directory);
        snprintf(lds_conv_flip, sizeof(lds_conv_flip), "%s/f6974_conv_flip.lds", directory);
        snprintf(lds_conv_osc, sizeof(lds_conv_osc), "%s/f6974_conv_osc.lds", directory);
        snprintf(lds_assert, sizeof(lds_assert), "%s/f6974_assert.lds", directory);
        snprintf(lds_bad_phdr, sizeof(lds_bad_phdr), "%s/f6974_bad_phdr.lds", directory);
        snprintf(lds_mix_ver, sizeof(lds_mix_ver), "%s/f6974_mix_ver.lds", directory);

        static const char anon_vs_text[] = "{ global: *; };\n";
        static const char named_vs_text[] = "V1 { global: f6974_fn; local: *; };\n";
        static const char all_sh_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .note.gnu.build-id : { *(.note.gnu.build-id) }\n"
            "  .note.ABI-tag : { *(.note.ABI-tag) }\n"
            "  .interp : { *(.interp) }\n"
            "  .hash : { *(.hash) }\n"
            "  .gnu.hash : { *(.gnu.hash) }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .gnu.version : { *(.gnu.version) }\n"
            "  .gnu.version_d : { *(.gnu.version_d) }\n"
            "  .gnu.version_r : { *(.gnu.version_r) }\n"
            "  .rela.dyn : { *(.rela.dyn) }\n"
            "  .rela.plt : { *(.rela.plt) }\n"
            "  .plt : { *(.plt) }\n"
            "  .text : { *(.text*) }\n"
            "  .eh_frame_hdr : { *(.eh_frame_hdr) }\n"
            "  .eh_frame : { *(.eh_frame) }\n"
            "  . = ALIGN(4096);\n"
            "  .init_array : { *(.init_array*) }\n"
            "  .fini_array : { *(.fini_array*) }\n"
            "  .tdata : { *(.tdata*) }\n"
            "  .tbss : { *(.tbss*) }\n"
            "  .got : { *(.got) }\n"
            "  .got.plt : { *(.got.plt) }\n"
            "  .data : { *(.data*) }\n"
            "  .dynamic : { *(.dynamic) }\n"
            "  /DISCARD/ : { *(.note.*) }\n" // the build-id note's own section comes first and keeps it
            "}\n";
        static const char ver_only_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .gnu.version : { *(.gnu.version) }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .dynamic : { *(.dynamic) }\n"
            "}\n";
        static const char inline_anon_text[] =
            "VERSION { { global: *; }; }\n"
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .gnu.version : { *(.gnu.version) }\n"
            "  .gnu.version_d : { *(.gnu.version_d) }\n"
            "  .gnu.version_r : { *(.gnu.version_r) }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .dynamic : { *(.dynamic) }\n"
            "}\n";
        static const char inline_named_text[] =
            "VERSION { V1 { global: f6974_fn; local: *; }; }\n"
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .gnu.version : { *(.gnu.version) }\n"
            "  .gnu.version_d : { *(.gnu.version_d) }\n"
            "  .gnu.version_r : { *(.gnu.version_r) }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .dynamic : { *(.dynamic) }\n"
            "}\n";
        static const char all_exe_text[] =
            "SECTIONS {\n"
            "  . = 0x400000 + SIZEOF_HEADERS;\n"
            "  .interp : { *(.interp) }\n"
            "  .note.gnu.build-id : { *(.note.gnu.build-id) }\n"
            "  .hash : { *(.hash) }\n"
            "  .gnu.hash : { *(.gnu.hash) }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .gnu.version : { *(.gnu.version) }\n"
            "  .gnu.version_d : { *(.gnu.version_d) }\n"
            "  .gnu.version_r : { *(.gnu.version_r) }\n"
            "  .rela.dyn : { *(.rela.dyn) }\n"
            "  .rela.plt : { *(.rela.plt) }\n"
            "  .plt : { *(.plt) }\n"
            "  .eh_frame_hdr : { *(.eh_frame_hdr) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .init_array : { *(.init_array*) }\n"
            "  .tdata : { *(.tdata*) }\n"
            "  .tbss : { *(.tbss*) }\n"
            "  .got : { *(.got) }\n"
            "  .got.plt : { *(.got.plt) }\n"
            "  .dynamic : { *(.dynamic) }\n"
            "}\n";
        static const char quad_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .gnu.hash : { QUAD(0x1122334455667788); *(.gnu.hash); QUAD(0x8877665544332211); }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .gnu.version : { QUAD(0x1122334455667788); *(.gnu.version) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .init_array : { QUAD(0x1122334455667788); *(.init_array*) }\n"
            "  .dynamic : { *(.dynamic); QUAD(0x1122334455667788); }\n"
            "}\n";
        static const char discard_eh_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .eh_frame_hdr : { *(.eh_frame_hdr) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .dynamic : { *(.dynamic) }\n"
            "  /DISCARD/ : { *(.eh_frame*) }\n"
            "}\n";
        static const char fold_eh_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .eh_frame_hdr : { *(.eh_frame_hdr) }\n"
            "  .rodata : { *(.rodata*) *(.eh_frame*) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .dynamic : { *(.dynamic) }\n"
            "}\n";
        static const char bid_orphan_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .dynamic : { *(.dynamic) }\n"
            "}\n";
        static const char bid_discard_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .dynamic : { *(.dynamic) }\n"
            "  /DISCARD/ : { *(.note.gnu.build-id) }\n"
            "}\n";
        static const char tls_lds_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .interp : { *(.interp) }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .tdata : { *(.tdata*) }\n"
            "  .tbss : { *(.tbss*) }\n"
            "  .data : { *(.data*) }\n"
            "  .dynamic : { *(.dynamic) }\n"
            "}\n";
        static const char phdr_interp_text[] =
            "PHDRS {\n"
            "  text PT_LOAD FILEHDR PHDRS;\n"
            "  interp PT_INTERP;\n"
            "  data PT_LOAD;\n"
            "  dynamic PT_DYNAMIC;\n"
            "  stack PT_GNU_STACK FLAGS(6);\n"
            "}\n"
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .interp : { *(.interp) } :text :interp\n"
            "  .dynsym : { *(.dynsym) } :text\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .data : { *(.data*) } :data\n"
            "  .dynamic : { *(.dynamic) } :data :dynamic\n"
            "}\n";
        static const char conv_stable_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .gnu.hash : { *(.gnu.hash) }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .rela.dyn : { *(.rela.dyn) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .init_array : { *(.init_array*) }\n"
            "  .data : { *(.data*) }\n"
            "  .dynamic : { *(.dynamic) }\n"
            "  f6974_dep_sym = (SIZEOF(.dynamic) >= 192) ? 0x5678 : 0x1234;\n"
            "}\n";
        static const char conv_flip_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .gnu.hash : { *(.gnu.hash) }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .rela.dyn : { *(.rela.dyn) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .init_array : { *(.init_array*) }\n"
            "  .data : { *(.data*) }\n"
            "  .dynamic : { *(.dynamic) }\n"
            "  f6974_dep_sym = (SIZEOF(.dynamic) == 160) ? 0x1234 : ADDR(.text);\n"
            "}\n";
        static const char conv_osc_text[] =
            "SECTIONS {\n"
            "  . = SIZEOF_HEADERS;\n"
            "  .gnu.hash : { *(.gnu.hash) }\n"
            "  .dynsym : { *(.dynsym) }\n"
            "  .dynstr : { *(.dynstr) }\n"
            "  .rela.dyn : { *(.rela.dyn) }\n"
            "  .text : { *(.text*) }\n"
            "  . = ALIGN(4096);\n"
            "  .init_array : { *(.init_array*) }\n"
            "  .data : { *(.data*) }\n"
            "  .dynamic : { *(.dynamic) }\n"
            "  f6974_dep_sym = (SIZEOF(.rela.dyn) <= 24) ? ADDR(.text) : 0x1234;\n"
            "}\n";
        static const char assert_text[] = "SECTIONS { . = 0x400000; .text : { *(.text*) } ASSERT(0, \"boom\"); }\n";
        static const char bad_phdr_text[] = "PHDRS { text PT_LOAD; }\nSECTIONS { . = 0x400000; .text : { *(.text*) } :bogus }\n";
        static const char mix_ver_text[] =
            "VERSION { { global: *; }; V1 { global: f6974_fn; }; }\n"
            "SECTIONS { . = SIZEOF_HEADERS; .text : { *(.text*) } .dynamic : { *(.dynamic) } }\n";

        const bool wrote = foreign_test_write(anon_vs, anon_vs_text, sizeof(anon_vs_text) - 1) &&
                           foreign_test_write(named_vs, named_vs_text, sizeof(named_vs_text) - 1) &&
                           foreign_test_write(lds_all_sh, all_sh_text, sizeof(all_sh_text) - 1) &&
                           foreign_test_write(lds_ver_only, ver_only_text, sizeof(ver_only_text) - 1) &&
                           foreign_test_write(lds_inline_anon, inline_anon_text, sizeof(inline_anon_text) - 1) &&
                           foreign_test_write(lds_inline_named, inline_named_text, sizeof(inline_named_text) - 1) &&
                           foreign_test_write(lds_all_exe, all_exe_text, sizeof(all_exe_text) - 1) &&
                           foreign_test_write(lds_quad, quad_text, sizeof(quad_text) - 1) &&
                           foreign_test_write(lds_discard_eh, discard_eh_text, sizeof(discard_eh_text) - 1) &&
                           foreign_test_write(lds_fold_eh, fold_eh_text, sizeof(fold_eh_text) - 1) &&
                           foreign_test_write(lds_bid_orphan, bid_orphan_text, sizeof(bid_orphan_text) - 1) &&
                           foreign_test_write(lds_bid_discard, bid_discard_text, sizeof(bid_discard_text) - 1) &&
                           foreign_test_write(lds_tls, tls_lds_text, sizeof(tls_lds_text) - 1) &&
                           foreign_test_write(lds_phdr_interp, phdr_interp_text, sizeof(phdr_interp_text) - 1) &&
                           foreign_test_write(lds_conv_stable, conv_stable_text, sizeof(conv_stable_text) - 1) &&
                           foreign_test_write(lds_conv_flip, conv_flip_text, sizeof(conv_flip_text) - 1) &&
                           foreign_test_write(lds_conv_osc, conv_osc_text, sizeof(conv_osc_text) - 1) &&
                           foreign_test_write(lds_assert, assert_text, sizeof(assert_text) - 1) &&
                           foreign_test_write(lds_bad_phdr, bad_phdr_text, sizeof(bad_phdr_text) - 1) &&
                           foreign_test_write(lds_mix_ver, mix_ver_text, sizeof(mix_ver_text) - 1);
        foreign_test_expect(tally, wrote, "write #6974 linker and version scripts", 0);
        if (wrote)
        {
            ForeignTestPath out_anon_l1;
            ForeignTestPath out_anon_l3;
            ForeignTestPath out_ver_only;
            ForeignTestPath out_in_anon;
            ForeignTestPath out_in_named;
            ForeignTestPath out_sysv;
            ForeignTestPath out_both;
            ForeignTestPath out_pie;
            ForeignTestPath out_fix;
            ForeignTestPath out_quad;
            ForeignTestPath out_init;
            ForeignTestPath out_disc_eh;
            ForeignTestPath out_fold_eh;
            ForeignTestPath out_bid_named;
            ForeignTestPath out_bid_orphan;
            ForeignTestPath out_bid_disc;
            ForeignTestPath out_tls;
            ForeignTestPath out_tls32;
            ForeignTestPath out_phdr_interp;
            ForeignTestPath out_conv_stable;
            ForeignTestPath out_conv_flip;
            ForeignTestPath out_ref;
            snprintf(out_anon_l1, sizeof(out_anon_l1), "%s/f6974_anon_l1.so", directory);
            snprintf(out_anon_l3, sizeof(out_anon_l3), "%s/f6974_anon_l3.so", directory);
            snprintf(out_ver_only, sizeof(out_ver_only), "%s/f6974_ver_only.so", directory);
            snprintf(out_in_anon, sizeof(out_in_anon), "%s/f6974_in_anon.so", directory);
            snprintf(out_in_named, sizeof(out_in_named), "%s/f6974_in_named.so", directory);
            snprintf(out_sysv, sizeof(out_sysv), "%s/f6974_sysv.so", directory);
            snprintf(out_both, sizeof(out_both), "%s/f6974_both.so", directory);
            snprintf(out_pie, sizeof(out_pie), "%s/f6974_pie", directory);
            snprintf(out_fix, sizeof(out_fix), "%s/f6974_fix", directory);
            snprintf(out_quad, sizeof(out_quad), "%s/f6974_quad.so", directory);
            snprintf(out_init, sizeof(out_init), "%s/f6974_init.so", directory);
            snprintf(out_disc_eh, sizeof(out_disc_eh), "%s/f6974_disc_eh.so", directory);
            snprintf(out_fold_eh, sizeof(out_fold_eh), "%s/f6974_fold_eh.so", directory);
            snprintf(out_bid_named, sizeof(out_bid_named), "%s/f6974_bid_named.so", directory);
            snprintf(out_bid_orphan, sizeof(out_bid_orphan), "%s/f6974_bid_orphan.so", directory);
            snprintf(out_bid_disc, sizeof(out_bid_disc), "%s/f6974_bid_disc.so", directory);
            snprintf(out_tls, sizeof(out_tls), "%s/f6974_tls.so", directory);
            snprintf(out_tls32, sizeof(out_tls32), "%s/f6974_tls32.so", directory);
            snprintf(out_phdr_interp, sizeof(out_phdr_interp), "%s/f6974_phdr_interp.so", directory);
            snprintf(out_conv_stable, sizeof(out_conv_stable), "%s/f6974_conv_stable.so", directory);
            snprintf(out_conv_flip, sizeof(out_conv_flip), "%s/f6974_conv_flip.so", directory);
            snprintf(out_ref, sizeof(out_ref), "%s/f6974_ref.out", directory);

            // 1. Direct #6974 cases: empty .gnu.version / .gnu.version_d / .gnu.version_r and absent synthetic sections.
            char* cmd_anon_l1[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"--lanes", (char*)"1", (char*)"-shared", (char*)"-T", lds_all_sh,
                                    (char*)"--version-script", anon_vs, sh_obj, (char*)"-o", out_anon_l1, 0 };
            char* cmd_anon_l3[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"--lanes", (char*)"3", (char*)"-shared", (char*)"-T", lds_all_sh,
                                    (char*)"--version-script", anon_vs, sh_obj, (char*)"-o", out_anon_l3, 0 };
            char* cmd_ver_only[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_ver_only, sh_obj, (char*)"-o",
                                     out_ver_only, 0 };
            char* cmd_in_anon[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_inline_anon, sh_obj, (char*)"-o",
                                    out_in_anon, 0 };
            char* cmd_in_named[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_inline_named, sh_obj, (char*)"-o",
                                     out_in_named, 0 };
            const bool ok_anon = test_run(cmd_anon_l1, "/dev/null", err_path) == 0 && test_run(cmd_anon_l3, "/dev/null", err_path) == 0;
            const bool ok_ver_only = test_run(cmd_ver_only, "/dev/null", err_path) == 0;
            const bool ok_in_anon = test_run(cmd_in_anon, "/dev/null", err_path) == 0;
            const bool ok_in_named = test_run(cmd_in_named, "/dev/null", err_path) == 0;
            const String8 b_l1 = ok_anon ? foreign_test_read(arena, out_anon_l1) : (String8){ 0 };
            const String8 b_l3 = ok_anon ? foreign_test_read(arena, out_anon_l3) : (String8){ 0 };
            const String8 b_vo = ok_ver_only ? foreign_test_read(arena, out_ver_only) : (String8){ 0 };
            const String8 b_ia = ok_in_anon ? foreign_test_read(arena, out_in_anon) : (String8){ 0 };
            const String8 b_in = ok_in_named ? foreign_test_read(arena, out_in_named) : (String8){ 0 };
            const DynamicTestImage i_anon = dynamic_test_image(b_l1);
            const DynamicTestImage i_vo = dynamic_test_image(b_vo);
            const DynamicTestImage i_ia = dynamic_test_image(b_ia);
            const DynamicTestImage i_in = dynamic_test_image(b_in);
            uint64_t tv = 0;
            const bool anon_clean =
                ok_anon && b_l1.length == b_l3.length && memcmp(b_l1.pointer, b_l3.pointer, b_l1.length) == 0 && i_anon.valid &&
                dynamic_test_section(&i_anon, ".gnu.version") == 0 && dynamic_test_section(&i_anon, ".gnu.version_d") == 0 &&
                dynamic_test_section(&i_anon, ".gnu.version_r") == 0 && dynamic_test_section(&i_anon, ".hash") == 0 &&
                dynamic_test_section(&i_anon, ".rela.dyn") == 0 && dynamic_test_section(&i_anon, ".rela.plt") == 0 &&
                dynamic_test_section(&i_anon, ".plt") == 0 && dynamic_test_section(&i_anon, ".got") == 0 &&
                dynamic_test_section(&i_anon, ".got.plt") == 0 && dynamic_test_section(&i_anon, ".interp") == 0 &&
                dynamic_test_section(&i_anon, ".init_array") == 0 && dynamic_test_section(&i_anon, ".fini_array") == 0 &&
                dynamic_test_section(&i_anon, ".tdata") == 0 && dynamic_test_section(&i_anon, ".tbss") == 0 &&
                dynamic_test_section(&i_anon, ".note.gnu.build-id") == 0 && dynamic_test_section(&i_anon, ".gnu.hash") != 0 &&
                !dynamic_test_tag(&i_anon, DT_VERSYM, &tv) && !dynamic_test_tag(&i_anon, DT_VERDEF, &tv) && !dynamic_test_tag(&i_anon, DT_HASH, &tv) &&
                !dynamic_test_tag(&i_anon, DT_RELA, &tv);
            const bool ver_variants_ok =
                ok_ver_only && i_vo.valid && dynamic_test_section(&i_vo, ".gnu.version") == 0 && !dynamic_test_tag(&i_vo, DT_VERSYM, &tv) &&
                ok_in_anon && i_ia.valid && dynamic_test_section(&i_ia, ".gnu.version") == 0 && dynamic_test_section(&i_ia, ".gnu.version_d") == 0 &&
                !dynamic_test_tag(&i_ia, DT_VERSYM, &tv) && ok_in_named && i_in.valid && dynamic_test_section(&i_in, ".gnu.version") != 0 &&
                dynamic_test_section(&i_in, ".gnu.version_d") != 0 && dynamic_test_section(&i_in, ".gnu.version_r") == 0 &&
                dynamic_test_tag(&i_in, DT_VERSYM, &tv) && dynamic_test_tag(&i_in, DT_VERDEF, &tv);
            char* run_anon[] = { runner_bin, out_anon_l1, 0 };
            char* run_vo[] = { runner_bin, out_ver_only, 0 };
            char* run_ia[] = { runner_bin, out_in_anon, 0 };
            char* run_in[] = { runner_bin, out_in_named, 0 };
            const bool dl_ver_ok = test_run(run_anon, "/dev/null", err_path) == 42 && test_run(run_vo, "/dev/null", err_path) == 42 &&
                                   test_run(run_ia, "/dev/null", err_path) == 42 && test_run(run_in, "/dev/null", err_path) == 42;
            foreign_test_expect(tally, anon_clean && ver_variants_ok && dl_ver_ok,
                                "-shared -T omits absent version and optional synthetic sections (anon/inline/alone) and keeps named versions (#6974)",
                                err_path);

            // 2. Hash styles, -static -pie, and -static fixed links with all optional synthetic sections named.
            char* cmd_sysv[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"--hash-style=sysv", (char*)"-T", lds_all_sh, sh_obj,
                                 (char*)"-o", out_sysv, 0 };
            char* cmd_both[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"--hash-style=both", (char*)"-T", lds_all_sh, sh_obj,
                                 (char*)"-o", out_both, 0 };
            char* cmd_pie[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-static", (char*)"-pie", (char*)"--no-dynamic-linker", (char*)"-T",
                                lds_all_exe, exe_obj, (char*)"-o", out_pie, 0 };
            char* cmd_fix[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-static", (char*)"-T", lds_all_exe, exe_obj, (char*)"-o", out_fix, 0 };
            const bool ok_styles = test_run(cmd_sysv, "/dev/null", err_path) == 0 && test_run(cmd_both, "/dev/null", err_path) == 0 &&
                                   test_run(cmd_pie, "/dev/null", err_path) == 0 && test_run(cmd_fix, "/dev/null", err_path) == 0;
            const DynamicTestImage i_sysv = dynamic_test_image(ok_styles ? foreign_test_read(arena, out_sysv) : (String8){ 0 });
            const DynamicTestImage i_both = dynamic_test_image(ok_styles ? foreign_test_read(arena, out_both) : (String8){ 0 });
            const ExecutableTestImage i_pie = executable_test_image_of(ok_styles ? foreign_test_read(arena, out_pie) : (String8){ 0 }, ET_DYN);
            const ExecutableTestImage i_fix = executable_test_image_of(ok_styles ? foreign_test_read(arena, out_fix) : (String8){ 0 }, ET_EXEC);
            char* run_sysv[] = { runner_bin, out_sysv, 0 };
            char* run_both[] = { runner_bin, out_both, 0 };
            char* run_pie[] = { out_pie, 0 };
            char* run_fix[] = { out_fix, 0 };
            const bool styles_ok =
                ok_styles && i_sysv.valid && dynamic_test_section(&i_sysv, ".hash") != 0 && dynamic_test_section(&i_sysv, ".gnu.hash") == 0 && i_both.valid &&
                dynamic_test_section(&i_both, ".hash") != 0 && dynamic_test_section(&i_both, ".gnu.hash") != 0 && i_pie.valid &&
                executable_test_section(&i_pie, ".dynamic") == 0 && executable_test_section(&i_pie, ".gnu.version") == 0 &&
                executable_test_section(&i_pie, ".eh_frame_hdr") == 0 && i_fix.valid && executable_test_section(&i_fix, ".dynamic") == 0 &&
                executable_test_section(&i_fix, ".gnu.version") == 0 && executable_test_section(&i_fix, ".eh_frame_hdr") == 0 &&
                test_run(run_sysv, "/dev/null", err_path) == 42 && test_run(run_both, "/dev/null", err_path) == 42 &&
                test_run(run_pie, "/dev/null", err_path) == 42 && test_run(run_fix, "/dev/null", err_path) == 42;
            foreign_test_expect(tally, styles_ok,
                                "scripted -shared (--hash-style=sysv/both), -static -pie, and -static fixed omit absent synthetic sections and run (#6974)",
                                err_path);

            // 3. Content preservation: QUAD inside empty and active synthetic sections is never dropped, and QUAD-only .init_array does not emit DT_INIT_ARRAY.
            char* cmd_quad[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_quad, sh_obj, (char*)"-o", out_quad, 0 };
            const bool ok_quad = test_run(cmd_quad, "/dev/null", err_path) == 0;
            const String8 b_quad = ok_quad ? foreign_test_read(arena, out_quad) : (String8){ 0 };
            const DynamicTestImage i_quad = dynamic_test_image(b_quad);
            const Elf64_Shdr* q_gh = i_quad.valid ? dynamic_test_section(&i_quad, ".gnu.hash") : 0;
            const Elf64_Shdr* q_ver = i_quad.valid ? dynamic_test_section(&i_quad, ".gnu.version") : 0;
            const Elf64_Shdr* q_ini = i_quad.valid ? dynamic_test_section(&i_quad, ".init_array") : 0;
            const Elf64_Shdr* q_dyn = i_quad.valid ? dynamic_test_section(&i_quad, ".dynamic") : 0;
            const uint64_t marker_a = 0x1122334455667788ull;
            const uint64_t marker_b = 0x8877665544332211ull;
            uint64_t gh_tag = 0;
            char* run_quad[] = { runner_bin, out_quad, 0 };
            const bool quad_ok =
                ok_quad && q_gh != 0 && q_ver != 0 && q_ini != 0 && q_dyn != 0 && q_gh->sh_size > 16 && q_ver->sh_size == 8 && q_ini->sh_size == 8 &&
                q_dyn->sh_size > 8 && memcmp(b_quad.pointer + q_gh->sh_offset, &marker_a, 8) == 0 &&
                memcmp(b_quad.pointer + q_gh->sh_offset + q_gh->sh_size - 8, &marker_b, 8) == 0 &&
                memcmp(b_quad.pointer + q_ver->sh_offset, &marker_a, 8) == 0 && memcmp(b_quad.pointer + q_ini->sh_offset, &marker_a, 8) == 0 &&
                memcmp(b_quad.pointer + q_dyn->sh_offset + q_dyn->sh_size - 8, &marker_a, 8) == 0 && dynamic_test_tag(&i_quad, DT_GNU_HASH, &gh_tag) &&
                gh_tag == q_gh->sh_addr + 8 && !dynamic_test_tag(&i_quad, DT_INIT_ARRAY, &tv) && test_run(run_quad, "/dev/null", err_path) == 42;
            foreign_test_expect(tally, quad_ok,
                                "-shared -T preserves QUAD data inside both absent and active synthetic sections without emitting bogus DT_INIT_ARRAY (#6974)",
                                err_path);

            // 4. Active .init_array/.fini_array, discarded/folded .eh_frame, --build-id=sha1 (named/orphan/discarded), .tdata+.tbss+PT_TLS and .interp+PT_INTERP.
            char* cmd_init[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_all_sh, init_obj, (char*)"-o", out_init, 0 };
            char* cmd_disc_eh[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"--eh-frame-hdr", (char*)"-T", lds_discard_eh,
                                    sh_obj, (char*)"-o", out_disc_eh, 0 };
            char* cmd_fold_eh[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"--eh-frame-hdr", (char*)"-T", lds_fold_eh,
                                    sh_obj, (char*)"-o", out_fold_eh, 0 };
            char* cmd_bid_n[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"--build-id=sha1", (char*)"-T", lds_all_sh, sh_obj,
                                  (char*)"-o", out_bid_named, 0 };
            char* cmd_bid_o[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"--build-id=sha1", (char*)"-T", lds_bid_orphan,
                                  sh_obj, (char*)"-o", out_bid_orphan, 0 };
            char* cmd_bid_d[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"--build-id=sha1", (char*)"-T", lds_bid_discard,
                                  sh_obj, (char*)"-o", out_bid_disc, 0 };
            char* cmd_tls[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_tls, tls_obj, (char*)"-o", out_tls, 0 };
            const bool ok_active = test_run(cmd_init, "/dev/null", err_path) == 0 && test_run(cmd_disc_eh, "/dev/null", err_path) == 0 &&
                                   test_run(cmd_fold_eh, "/dev/null", err_path) == 0 && test_run(cmd_bid_n, "/dev/null", err_path) == 0 &&
                                   test_run(cmd_bid_o, "/dev/null", err_path) == 0 && test_run(cmd_bid_d, "/dev/null", err_path) == 0 &&
                                   test_run(cmd_tls, "/dev/null", err_path) == 0;
            const String8 b_init = ok_active ? foreign_test_read(arena, out_init) : (String8){ 0 };
            const String8 b_deh = ok_active ? foreign_test_read(arena, out_disc_eh) : (String8){ 0 };
            const String8 b_feh = ok_active ? foreign_test_read(arena, out_fold_eh) : (String8){ 0 };
            const String8 b_bn = ok_active ? foreign_test_read(arena, out_bid_named) : (String8){ 0 };
            const String8 b_bo = ok_active ? foreign_test_read(arena, out_bid_orphan) : (String8){ 0 };
            const String8 b_bd = ok_active ? foreign_test_read(arena, out_bid_disc) : (String8){ 0 };
            const String8 b_tls = ok_active ? foreign_test_read(arena, out_tls) : (String8){ 0 };
            const DynamicTestImage i_init = dynamic_test_image(b_init);
            const DynamicTestImage i_deh = dynamic_test_image(b_deh);
            const DynamicTestImage i_feh = dynamic_test_image(b_feh);
            const DynamicTestImage i_bn = dynamic_test_image(b_bn);
            const DynamicTestImage i_bo = dynamic_test_image(b_bo);
            const DynamicTestImage i_bd = dynamic_test_image(b_bd);
            const DynamicTestImage i_tls = dynamic_test_image(b_tls);
            char* run_init[] = { runner_bin, out_init, 0 };
            char* run_tls[] = { runner_bin, out_tls, 0 };
            const Elf64_Shdr* s_bn = i_bn.valid ? dynamic_test_section(&i_bn, ".note.gnu.build-id") : 0;
            const Elf64_Shdr* s_bo = i_bo.valid ? dynamic_test_section(&i_bo, ".note.gnu.build-id") : 0;
            const Elf64_Shdr* s_tdata = i_tls.valid ? dynamic_test_section(&i_tls, ".tdata") : 0;
            const Elf64_Shdr* s_tbss = i_tls.valid ? dynamic_test_section(&i_tls, ".tbss") : 0;
            const Elf64_Shdr* s_data = i_tls.valid ? dynamic_test_section(&i_tls, ".data") : 0;
            const Elf64_Shdr* s_interp = i_tls.valid ? dynamic_test_section(&i_tls, ".interp") : 0;
            uint32_t auto_interp_idx = UINT32_MAX;
            uint32_t auto_first_load = UINT32_MAX;
            bool auto_interp_match = false;
            if (i_tls.valid && s_interp != 0)
            {
                for (uint32_t p = 0; p < i_tls.header->e_phnum; p += 1)
                {
                    const Elf64_Phdr* ph = &i_tls.program_headers[p];
                    if (ph->p_type == PT_INTERP && auto_interp_idx == UINT32_MAX)
                    {
                        auto_interp_idx = p;
                        static const char want_interp[] = "/lib64/ld-linux-x86-64.so.2";
                        auto_interp_match = ph->p_vaddr == s_interp->sh_addr && ph->p_offset == s_interp->sh_offset &&
                                            ph->p_filesz == s_interp->sh_size && ph->p_memsz == s_interp->sh_size && ph->p_flags == PF_R &&
                                            ph->p_filesz == sizeof(want_interp) && ph->p_offset + ph->p_filesz <= b_tls.length &&
                                            memcmp(b_tls.pointer + ph->p_offset, want_interp, sizeof(want_interp)) == 0;
                    }
                    if (ph->p_type == PT_LOAD && auto_first_load == UINT32_MAX)
                    {
                        auto_first_load = p;
                    }
                }
            }
            const bool active_ok =
                ok_active && i_init.valid && dynamic_test_tag(&i_init, DT_INIT_ARRAY, &tv) && dynamic_test_tag(&i_init, DT_INIT_ARRAYSZ, &tv) &&
                dynamic_test_tag(&i_init, DT_FINI_ARRAY, &tv) && dynamic_test_tag(&i_init, DT_FINI_ARRAYSZ, &tv) &&
                test_run(run_init, "/dev/null", err_path) == 42 && i_deh.valid && dynamic_test_section(&i_deh, ".eh_frame_hdr") == 0 &&
                foreign_driver_test_segments(b_deh, PT_GNU_EH_FRAME) == 0 && i_feh.valid && dynamic_test_section(&i_feh, ".eh_frame_hdr") == 0 &&
                foreign_driver_test_segments(b_feh, PT_GNU_EH_FRAME) == 0 && s_bn != 0 && s_bn->sh_type == SHT_NOTE && s_bn->sh_size == 36 &&
                foreign_driver_test_segments(b_bn, PT_NOTE) == 1 && s_bo != 0 && s_bo->sh_type == SHT_NOTE && s_bo->sh_size == 36 &&
                foreign_driver_test_segments(b_bo, PT_NOTE) == 1 && i_bd.valid && dynamic_test_section(&i_bd, ".note.gnu.build-id") == 0 &&
                foreign_driver_test_segments(b_bd, PT_NOTE) == 0 && s_tdata != 0 && s_tbss != 0 && s_data != 0 && s_data->sh_addr == s_tbss->sh_addr &&
                foreign_driver_test_segments(b_tls, PT_TLS) == 1 && foreign_driver_test_segments(b_tls, PT_INTERP) == 1 &&
                auto_interp_idx < auto_first_load && auto_interp_match && test_run(run_tls, "/dev/null", err_path) == 42;
            foreign_test_expect(tally, active_ok,
                                "-shared -T runs init/fini arrays, omits .eh_frame_hdr without .eh_frame, honors --build-id, and emits PT_INTERP<PT_LOAD & PT_TLS (#6974)",
                                err_path);

            // 4b. Verify ELF32 automatic PT_INTERP precedes every PT_LOAD, while explicit PHDRS keeps authored order.
            char* cmd_tls32[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-m", (char*)"elf_i386", (char*)"-shared", (char*)"-T", lds_tls,
                                  tls32_obj, (char*)"-o", out_tls32, 0 };
            char* cmd_phdr_interp[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_phdr_interp, tls_obj, (char*)"-o",
                                        out_phdr_interp, 0 };
            const bool ok_order_links = test_run(cmd_tls32, "/dev/null", err_path) == 0 && test_run(cmd_phdr_interp, "/dev/null", err_path) == 0;
            const String8 b_tls32 = ok_order_links ? foreign_test_read(arena, out_tls32) : (String8){ 0 };
            const String8 b_phdr_i = ok_order_links ? foreign_test_read(arena, out_phdr_interp) : (String8){ 0 };
            bool elf32_interp_first = false;
            if (b_tls32.length >= sizeof(Elf32_Ehdr))
            {
                Elf32_Ehdr eh32;
                memcpy(&eh32, b_tls32.pointer, sizeof(eh32));
                uint32_t i32 = UINT32_MAX;
                uint32_t l32 = UINT32_MAX;
                for (uint32_t p = 0; p < eh32.e_phnum && eh32.e_phoff + (uint64_t)(p + 1) * sizeof(Elf32_Phdr) <= b_tls32.length; p += 1)
                {
                    Elf32_Phdr ph32;
                    memcpy(&ph32, b_tls32.pointer + eh32.e_phoff + (uint64_t)p * sizeof(Elf32_Phdr), sizeof(ph32));
                    if (ph32.p_type == PT_INTERP && i32 == UINT32_MAX)
                    {
                        i32 = p;
                    }
                    if (ph32.p_type == PT_LOAD && l32 == UINT32_MAX)
                    {
                        l32 = p;
                    }
                }
                elf32_interp_first = i32 != UINT32_MAX && l32 != UINT32_MAX && i32 < l32;
            }
            const DynamicTestImage i_phdr_i = dynamic_test_image(b_phdr_i);
            uint32_t exp_interp_idx = UINT32_MAX;
            uint32_t exp_load_idx = UINT32_MAX;
            if (i_phdr_i.valid)
            {
                for (uint32_t p = 0; p < i_phdr_i.header->e_phnum; p += 1)
                {
                    const uint32_t pt = i_phdr_i.program_headers[p].p_type;
                    if (pt == PT_INTERP && exp_interp_idx == UINT32_MAX)
                    {
                        exp_interp_idx = p;
                    }
                    if (pt == PT_LOAD && exp_load_idx == UINT32_MAX)
                    {
                        exp_load_idx = p;
                    }
                }
            }
            foreign_test_expect(tally, ok_order_links && elf32_interp_first && exp_load_idx != UINT32_MAX && exp_interp_idx != UINT32_MAX &&
                                           exp_load_idx < exp_interp_idx,
                                "automatic PT_INTERP precedes PT_LOAD in ELF32 too, while explicit PHDRS keeps authored order (#6974)", err_path);

            // 4c. Dynamic-plan fixed-point convergence: stable SHN_ABS case, 3-walk SHN_ABS->section-relative flip
            // depending on SIZEOF(.dynamic), and explicit refusal when an oscillating expression cannot converge.
            char* cmd_c_stable[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_conv_stable, conv_obj, (char*)"-o",
                                     out_conv_stable, 0 };
            char* cmd_c_flip[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_conv_flip, conv_obj, (char*)"-o",
                                   out_conv_flip, 0 };
            char* cmd_c_osc[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_conv_osc, conv_obj, (char*)"-o",
                                  out_ref, 0 };
            const bool ok_conv = test_run(cmd_c_stable, "/dev/null", err_path) == 0 && test_run(cmd_c_flip, "/dev/null", err_path) == 0;
            const String8 b_cs = ok_conv ? foreign_test_read(arena, out_conv_stable) : (String8){ 0 };
            const String8 b_cf = ok_conv ? foreign_test_read(arena, out_conv_flip) : (String8){ 0 };
            const DynamicTestImage i_cs = dynamic_test_image(b_cs);
            const DynamicTestImage i_cf = dynamic_test_image(b_cf);
            const Elf64_Shdr* s_cs_rela = i_cs.valid ? dynamic_test_section(&i_cs, ".rela.dyn") : 0;
            const Elf64_Shdr* s_cs_data = i_cs.valid ? dynamic_test_section(&i_cs, ".data") : 0;
            const Elf64_Shdr* s_cf_rela = i_cf.valid ? dynamic_test_section(&i_cf, ".rela.dyn") : 0;
            const Elf64_Shdr* s_cf_text = i_cf.valid ? dynamic_test_section(&i_cf, ".text") : 0;
            uint64_t cs_ptr_val = 0;
            if (s_cs_data != 0 && s_cs_data->sh_size >= 16 && s_cs_data->sh_offset + 16 <= b_cs.length)
            {
                memcpy(&cs_ptr_val, b_cs.pointer + s_cs_data->sh_offset + 8, sizeof(cs_ptr_val));
            }
            bool cf_has_text_reloc = false;
            if (s_cf_rela != 0 && s_cf_text != 0 && s_cf_rela->sh_size == 2 * sizeof(Elf64_Rela) &&
                s_cf_rela->sh_offset + s_cf_rela->sh_size <= b_cf.length)
            {
                for (uint32_t r = 0; r < 2; r += 1)
                {
                    Elf64_Rela rel;
                    memcpy(&rel, b_cf.pointer + s_cf_rela->sh_offset + (uint64_t)r * sizeof(Elf64_Rela), sizeof(rel));
                    cf_has_text_reloc = cf_has_text_reloc ||
                                        (ELF64_R_TYPE(rel.r_info) == R_X86_64_RELATIVE && (uint64_t)rel.r_addend == s_cf_text->sh_addr);
                }
            }
            uint64_t cs_relasz = 0;
            uint64_t cs_relacount = 0;
            uint64_t cf_relasz = 0;
            uint64_t cf_relacount = 0;
            char* run_cs[] = { runner_bin, out_conv_stable, 0 };
            char* run_cf[] = { runner_bin, out_conv_flip, 0 };
            const int osc_rc = test_run(cmd_c_osc, "/dev/null", err_path);
            const String8 osc_err = foreign_test_read(arena, err_path);
            const bool conv_ok =
                ok_conv && s_cs_rela != 0 && s_cs_rela->sh_size == sizeof(Elf64_Rela) && cs_ptr_val == 0x5678 &&
                dynamic_test_tag(&i_cs, DT_RELASZ, &cs_relasz) && cs_relasz == sizeof(Elf64_Rela) &&
                dynamic_test_tag(&i_cs, DT_RELACOUNT, &cs_relacount) && cs_relacount == 1 && dynamic_test_tag(&i_cs, DT_INIT_ARRAY, &tv) &&
                test_run(run_cs, "/dev/null", err_path) == 42 && s_cf_rela != 0 && s_cf_rela->sh_size == 2 * sizeof(Elf64_Rela) && cf_has_text_reloc &&
                dynamic_test_tag(&i_cf, DT_RELASZ, &cf_relasz) && cf_relasz == 2 * sizeof(Elf64_Rela) &&
                dynamic_test_tag(&i_cf, DT_RELACOUNT, &cf_relacount) && cf_relacount == 2 && dynamic_test_tag(&i_cf, DT_INIT_ARRAY, &tv) &&
                test_run(run_cf, "/dev/null", err_path) == 42 && osc_rc != 0 && foreign_driver_test_contains(osc_err, "dynamic section layout") &&
                !foreign_driver_test_contains(osc_err, "failed: none");
            foreign_test_expect(tally, conv_ok,
                                "scripted dynamic plan converges multi-pass SIZEOF(.dynamic) flips and explicitly refuses non-convergent oscillation (#6974)",
                                osc_err.pointer);

            // 5. Explicit refusal diagnostics (never "failed: none").
            char* ref_needed[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_all_sh, usedep_obj, dep_so, (char*)"-o",
                                   out_ref, 0 };
            char* ref_got[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_all_sh, got_obj, (char*)"-o", out_ref, 0 };
            char* ref_ifunc[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_all_sh, ifunc_obj, (char*)"-o", out_ref, 0 };
            char* ref_dpie[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)"-T",
                                 lds_all_exe, exe_obj, (char*)"-o", out_ref, 0 };
            char* ref_assert[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-static", (char*)"-T", lds_assert, exe_obj, (char*)"-o", out_ref, 0 };
            char* ref_phdr[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-static", (char*)"-T", lds_bad_phdr, exe_obj, (char*)"-o", out_ref, 0 };
            char* ref_mix[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"-T", lds_mix_ver, sh_obj, (char*)"-o", out_ref, 0 };
            struct
            {
                char** argv;
                const char* expected;
                const char* label;
            } refusals[] = {
                { ref_needed, "needed shared library", "needed library in -shared -T" },
                { ref_got, "GOT relocation", "GOT reloc in -shared -T" },
                { ref_ifunc, "IFUNC symbol", "IFUNC call in -shared -T" },
                { ref_dpie, "not a dynamic executable", "dynamic -pie with -T" },
                { ref_assert, "ASSERT failed", "false ASSERT in -T" },
                { ref_phdr, "PHDRS", "unknown PHDRS name in -T" },
                { ref_mix, "anonymous version tag", "mixed anonymous and named inline VERSION" },
            };
            bool refusals_ok = true;
            for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(refusals); r += 1)
            {
                const int rc = test_run(refusals[r].argv, "/dev/null", err_path);
                const String8 err = foreign_test_read(arena, err_path);
                const bool ok = rc != 0 && foreign_driver_test_contains(err, refusals[r].expected) && !foreign_driver_test_contains(err, "failed: none");
                if (!ok)
                {
                    refusals_ok = false;
                    foreign_test_expect(tally, false, refusals[r].label, err.pointer);
                }
            }
            foreign_test_expect(tally, refusals_ok, "scripted writer refusals state their cause and never report failed: none (#6974)", 0);
        }
    }
    arena_pop_to(arena, saved);
}

#include <tests/linker/driver_words.c>

static void foreign_driver_test_regressions(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, const ForeignTestSystem* system)
{
    const uint64_t saved = arena->length;
    ForeignTestPath start_source;
    ForeignTestPath start_object;
    static const char start_text[] =
        ".text\n"
        ".globl _start\n"
        ".type _start,@function\n"
        "_start:\n"
        "call main\n"
        "mov %eax,%edi\n"
        "mov $60,%eax\n"
        "syscall\n"
        ".size _start,.-_start\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    snprintf(start_source, sizeof(start_source), "%s/fdriver_issue_start.S", directory);
    snprintf(start_object, sizeof(start_object), "%s/fdriver_issue_start.o", directory);
    foreign_driver_test_script_phdrs(tally, directory, arena);
    const bool start_made = foreign_driver_test_compile_c(tally, "compile issue _start fixture", start_source, start_object, start_text, 0, 0);
    if (start_made)
    {
        foreign_driver_test_regressions_cases(tally, directory, arena, interpreter, start_object);
        foreign_driver_test_canonical_got(tally, directory, arena, interpreter, start_object);
        foreign_driver_test_map_members(tally, directory, arena, start_object);
        foreign_driver_test_map_sections(tally, directory, arena, interpreter, start_object);
        foreign_driver_test_refusals(tally, directory, arena, interpreter, start_object);
        foreign_driver_test_words(tally, directory, arena, interpreter, start_object, system);
        foreign_driver_test_shared_names(tally, directory, arena, interpreter);
        foreign_driver_test_shared_dynamic_list(tally, directory, arena, interpreter);
        foreign_driver_test_gc_copies(tally, directory, arena, interpreter);
        foreign_driver_test_tls_dialects(tally, directory, arena, interpreter, start_object, system);
        foreign_driver_test_default_version(tally, directory, arena, interpreter, start_object);
        foreign_driver_test_versions(tally, directory, interpreter, arena);
        foreign_driver_test_data_start(tally, directory, arena, interpreter);
        foreign_driver_test_suite_links(tally, directory, arena, interpreter, start_object);
        ForeignTestPath source;
        ForeignTestPath object;
        snprintf(source, sizeof(source), "%s/fdriver_suite_main.c", directory);
        snprintf(object, sizeof(object), "%s/fdriver_suite_main.o", directory);
        if (foreign_driver_test_compile_c(tally, "compile the suite options' program", source, object, "int main(void) { return 42; }\n", 0, 0))
        {
            foreign_driver_test_suite_options(tally, directory, arena, interpreter, start_object, object);
        }
        foreign_driver_test_sysroot_needed(tally, directory, arena);
    }
    foreign_driver_test_script_bounds(tally, directory, arena);
    foreign_driver_test_disjoint_sections(tally, directory, arena, interpreter, system);
    foreign_driver_test_absolute_symbols(tally, directory, arena, interpreter);
    foreign_driver_test_shared_script_dynsym(tally, directory, arena);
    foreign_driver_test_shared_script_relocs_and_exprs(tally, directory, arena);
    foreign_driver_test_script_empty_synthetic_sections(tally, directory, arena, interpreter);
    arena_pop_to(arena, saved);
}

static bool foreign_driver_test(const char* directory, Arena* arena, bool cross_check, ForeignTestSystem* system)
{
    const uint64_t saved = arena->length;
    ForeignTestTally tally = {
        .check = "foreign command driver",
    };
    foreign_driver_test_runpath_storage(&tally);
    ForeignDriverTestFiles files = { 0 };
    Runtime runtime;
    const bool found = runtime_discover(&runtime, RUNTIME_KIND_DYNAMIC) == RUNTIME_ERROR_NONE && runtime.loader_path.length != 0;
    foreign_test_expect(&tally, found, "find system loader for raw driver tests", 0);
    if (found && foreign_driver_test_compile(&tally, directory, &files, arena))
    {
        const bool large = foreign_driver_test_large(&tally, directory, &files);
        foreign_driver_test_interpreter(&tally, directory, &runtime);
        foreign_driver_test_paths(&tally, directory, &files, arena, runtime.loader_path);
        foreign_driver_symbols_test(&tally, directory, &files, arena, runtime.loader_path);
        foreign_driver_test_cases(&tally, directory, &files, arena);
        foreign_driver_test_startup(&tally, directory, &files, arena);
        foreign_driver_test_shared(&tally, directory, &files, arena, runtime.loader_path);
        foreign_driver_test_time(&tally, directory, &files, arena);
        foreign_driver_test_weight(&tally);
        foreign_driver_test_archive_weight(&tally);
        foreign_driver_test_archive_lanes(&tally, directory, arena);
        foreign_driver_test_archive_sum(&tally, directory, arena);
        foreign_driver_test_compressed(&tally, directory, arena);
        foreign_driver_test_unstarted(&tally, directory, &files, arena, large);
        foreign_driver_test_threads(&tally, directory, &files, arena, runtime.loader_path, large);
        foreign_driver_test_exit(&tally, directory, &files, arena);
        foreign_driver_test_strings(&tally, directory, &files, arena);
        foreign_driver_test_strings_kinds(&tally, directory, &files, arena, runtime.loader_path);
        foreign_driver_test_dynamic(&tally, directory, &files, arena, system, runtime.loader_path);
        foreign_driver_test_preinit(&tally, directory, &files, arena);
        foreign_driver_test_shared_ifunc(&tally, directory, &files, arena);
        foreign_driver_test_warnings(&tally, directory, &files, arena);
        foreign_driver_test_single_dash(&tally, directory, &files, arena);
        foreign_driver_test_build_id(&tally, directory, &files, arena);
        foreign_driver_test_execstack(&tally, directory, &files, arena);
        foreign_driver_test_plain_groups(&tally, directory, &files, arena);
        foreign_driver_test_none(&tally, directory, arena);
        foreign_driver_test_unread_relocations(&tally, directory, arena);
        foreign_driver_test_ctors(&tally, directory, &files, arena);
        foreign_driver_test_init_priorities(&tally, directory, &files, arena);
        foreign_driver_test_smallreloc(&tally, directory, &files, arena);
        foreign_driver_test_max_page(&tally, directory, &files, arena);
        foreign_driver_test_abi_tag(&tally, directory, &files, arena);
        foreign_driver_test_plugin(&tally, directory, &files, arena);
        foreign_driver_test_link_options(&tally, directory, &files, arena, runtime.loader_path);
        foreign_driver_test_notes(&tally, directory, &files, arena);
        foreign_driver_test_regressions(&tally, directory, arena, runtime.loader_path, system);
        foreign_driver_test_version_scripts(&tally, directory, arena);
        foreign_driver_test_scripted_versions(&tally, directory, arena);
        foreign_driver_test_version_duplicates(&tally, directory, arena);
        foreign_driver_test_tls_definition(&tally, directory, &files, arena, cross_check, runtime.loader_path, system);
        if (cross_check)
        {
            foreign_driver_test_oracles(&tally, directory, &files, arena, runtime.loader_path);
        }
    }
    runtime_release(&runtime);
    arena_pop_to(arena, saved);
    return foreign_test_report(&tally);
}
