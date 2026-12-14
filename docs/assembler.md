# Assembly frontend

The frontend in [#222](https://github.com/buster14a/buster/issues/222)
is a callable GNU-syntax assembler in the existing compiler executable. It uses
AVX-512 throughout, one implementation per step (#2924). Its layout's passes
take sixteen events at a time (#3429); the first addresses' running sum stays
scalar, as measured below. It selects the
existing 16-byte `X86Instruction` records and emits the existing `Link` tables
and ELF writer's output. The direct compiler path still emits records itself.
No production command invokes another assembler or a C parser.

## Commands and runnable fixture

On the approved 9700X, with **each command separately** inside the host's
`EXCLUSIVE_OWNER=<name> ~/buster-fast-bench/exclusive.sh` wrapper:

```sh
./build.sh --config Release
./build/compiler assemble -o /tmp/sum.o examples/assembler/sum.s
clang examples/assembler/caller.c /tmp/sum.o -o /tmp/assembler-example
/tmp/assembler-example
./build/compiler test-assembler --cross-check
```

The example returns success only when both calls compute the right value. Its
function has arithmetic (including positive 200), indexed memory, forward and
backward local branches, an external function call and RIP-relative read-only
data. The tests also import an assembled `_start` object into Buster's own
linker, write its executable and run it.

`compiler -c input.s -o output.o` is an alias for `assemble`. Without `-o`,
the output is the input's basename with `.o` in the current directory. The
input is read to its end, so a pipe or `/dev/stdin` works too. Regular-file
storage starts at the file's size; streams and files that grow extend their
arena buffer in place. Input no longer has a 64 MiB ceiling (#1368).
Default input syntax is AT&T; `--intel` selects Intel without register
prefixes. `.intel_syntax noprefix` and `.att_syntax prefix` switch syntax in
the source. The `prefix`/`noprefix` arguments control register spelling.
`--timing` prints initialization,
read, frontend phase, object/write and total times plus arena usage.

Output feature admission uses the shared [target policy](x86-target.md), separate
from the host ISA. `-march=` accepts `x86-64` (the default), `x86-64-v2`,
`x86-64-v3`, `x86-64-v4`, `znver5` and `native`. `-mtune=` does not enable
instructions. The last target option wins. The earlier `--isa=x86-64`,
`--isa=avx2` and `--isa=avx512f` spellings remain aliases for baseline, v3 and
v4 respectively, within the same documented syntax subset.

`x86_match_initialize(index, target)` intersects the admitted forms (below,
"The admitted forms") with the target's allowed forms once, keeping unsupported
instructions out of both matching paths. An index belongs to that target and can be reused for its
inputs. Final resolved records also pass the shared target/operand validator
before encoding. The encoder's hot loop has no new checks.

An uppercase `.S` extension enables the shared preprocessor's explicit assembly
mode before assembly, using the same target for feature macros and form
eligibility. `-I`, `-D`, `-U`, `-include` and the preprocessor's include
directory options are available. It defines `__ASSEMBLER__`, expands `$MACRO`
as an immediate, and accepts unknown `#` lines as assembly comments. As with
GCC and Clang, a paste that doesn't form one token leaves both tokens without
an error, so `$ ## x` gives `$` and the expanded `x`, and `% ## x` a register.
Literals remain opaque. Includes, conditionals, function macros, stringizing and token
pasting use the existing engine; C preprocessing keeps its existing behavior.
The adapter uses both existing vector/scalar kernels and printers. A growing
in-memory stream writes their chunks directly into the caller's arena and
carries line markers to assembly diagnostics; no subprocess, second source
copy or temporary source file is used. `compiler -E -x assembler-with-cpp input.S`
also exposes this preprocessing mode.

## Supported input

Mnemonics use lowercase. Register names are read as GNU as reads them: in any
case (`RAX` is `rax`), and with canonical numbers only (`r08`, `xmm00` and
`k00` are symbol names). GPRs of 8/16/32/64 bits (including
high-byte registers), XMM/YMM/ZMM and mask registers have explicit classes.
The frontend checks the encoder's high-byte/REX, address and decoration rules
before trusted encoding. Addressing is 64-bit (or 32-bit, below) base plus index times 1/2/4/8
plus a signed 32-bit displacement, RIP relative, or absolute displacement;
FS, GS and SS overrides are supported (SS's in a form below
`BUSTER_X86_FORM_SS_ROWS`, every form but APX's EVEX ones). An Intel scale can come before or after its
index (`4*rsi`, as LLVM writes it, or `rsi*4`), and a term can carry a sign
(`[rax + -8]`); a register term takes only unary pluses (`[rax + +rsi]`). As in
GNU as, without register prefixes a register's name is never a symbol: in an
expression (`.quad rsi`, `dword ptr eax`, `[rax + -rsi]`) it is refused as an
invalid use of a register. Address expressions retain registers through
parentheses: `[rax+(rsi)]` and `[rax+2*(rsi)]` have their usual addressing
meaning. Subtracting registers, multiplying registers together and scales
outside 1/2/4/8 are rejected. Intel memory can specify `byte` through
`zmmword ptr`, including GCC's uppercase `QWORD PTR`. Both `[rip+symbol]`
and `symbol[rip]` are accepted. A sized operand in brackets, as GCC writes a
call through a table's member (`call [QWORD PTR "aSyscall"[rip+56]]`, #4542),
is the operand inside them, as GNU as reads it.
A memory operand's ES, CS or DS override (#4544: GCC's Intel syntax writes an
absolute address as `QWORD PTR ds:16`), in either syntax, takes GNU as's prefix
before the instruction (`asm_operand`, `X86Operand.prefix`): ES's 26 and CS's 2E
always, DS's 3E only where DS isn't the default segment, a base of RBP or RSP
(EBP or ESP; not R13 or R12), so `mov rax, QWORD PTR ds:16` is `48 8b 04 25 10
00 00 00` and `mov rax, ds:[rbp+8]` is `3e 48 8b 45 08`. It comes before a 67,
LOCK and 66, and after a waiting x87 store's 9B (`fstsw word ptr es:[rax]` is
`9b 26 dd 38`). llvm-mc writes DS's 3E everywhere.
A 32-bit address in 64-bit mode (#2339), as GNU as and clang's integrated
assembler take it: 32-bit base and index registers (`r8d` to `r15d` too), or
EIP, in either syntax, e.g. `leal (%eax,%ecx), %eax` from an inline template's
`int` operands. Mixing 32- and 64-bit registers in one address is refused. The
record encodes the address by the registers' numbers and the bytes take a 67
after a waiting form's 9B and a segment override, before 66, lock, REX and
VEX, as both assemblers order it (`64 67 66 89 00` for `movw %ax,
%fs:(%eax)`; `asm_emit_address32`). An absolute disp32 of such an address is
GNU as's `R_X86_64_32` in a `.s` file and clang's `R_X86_64_32S` in a C unit's
assembly (`AsmOptions.integrated`). `asm_assemble_code`'s records have no room
for the 67, so an inline template with one is assembled whole, as its helper.
`test-assembler --cross-check` compares the forms with GNU as.
Ambiguous memory width is an error. Intel `offset symbol` requests an
immediate address, as does GCC's `OFFSET FLAT:symbol`; a bare symbol in an ordinary operand denotes memory, and in
a branch its destination, unless a width asks for memory: `call qword ptr
callback` calls through the pointer at `callback`. AT&T uses `%register`,
`$immediate`, displacement/base/index/scale, and `*` for indirect calls/jumps.
The displacement can contain parenthesized arithmetic before the address tuple,
such as `(-1-2)(%rdi,%rdx)`; a grouped expression alone denotes absolute memory.
A complete alias (`jnb`, `jnl`, `sal`, `setz`, `cmovnae`) is never read as a
suffix. `pushw` covers the 16-bit register and memory forms as well as
immediates. AT&T extension spellings (`movzbl`, `movzwl`, `movsbl`, `movsbq`,
`movslq`, and their other source/destination widths) check both widths, and so
does LEA's suffix, which sizes only its destination. `cbtw/cwtl/cltq/cwtd/cltd/cqto`
name the corresponding sign-extension instructions, and GNU as's other AT&T
names are taken too: `stosl`, `insl` and the other dword string instructions
(also with GNU as's explicit operands, below),
`iret` and `sysret` (and their `l` spellings), the far returns `lret`, `lretw`,
`lretl` and `lretq`, and the x87's 16-bit environment and state forms
`fnsaves`, `fnstenvs`, `frstors` and the others. Intel's `movsx` of a
doubleword source is `movsxd`, as GNU as reads it (`movsx r8, r8d`), and a shift
or rotate of one operand shifts by 1 (`shrl %ecx`, `shr ecx`), the D1 form.

A string instruction takes GNU as's explicit operands too (#1115: clang's
`rep;movsq (%rsi), %es:(%rdi)` and `rep;stosb %al, %es:(%rdi)`, and Intel's
`rep movsb es:[rdi], [rsi]`, `asm_string_operands`): RSI's memory, of any
segment, as the source; RDI's, of ES or none, as the destination; the
accumulator and DX's port (`%dx` or `(%dx)`) where the instruction has them, in
AT&T's order or Intel's reverse. They give an unsuffixed mnemonic its size (`stos
%eax, %es:(%rdi)` is `stosl`, `lods eax, dword ptr [rsi]` is `lodsd`) and must
agree with a suffix's. As GNU as does, the source's segment but DS's and 0x67
for ESI and EDI are written before the instruction's own prefixes, which inline
assembly's records can't hold (its unit is assembled whole). Operands of another
shape are left to the instruction's forms (SSE's `movsd` and `cmpsd`). A
destination of another segment, a register of another size, mixed address sizes
and Intel's operands without a size are refused, as GNU as refuses them; so,
deliberately, are AT&T's without a size and RDI's memory as the source, where
GNU as only warns.

#1115 added what GCC's and Clang's ordinary `-S` output needs beyond that:

- The x87's stack registers' two GNU as spellings that #1126's review left to
  #1223 (#147's forms, below): `ffreep %st(i)` and the commutative pops'
  reversed operands. LLVM's `fucompi` and `fcompi` are `fucomip` and `fcomip`
  (clang's long double code writes them).
- The compare-predicate names, each the instruction without the predicate and
  the predicate's number as its immediate:
  - SSE's `cmpPss`, `cmpPsd`, `cmpPps` and `cmpPpd`, with eight predicates
    (`cmpltsd` is `cmpsd $1`, which clang writes for a comparison's mask);
  - AVX's `vcmpP...`, with 32 predicates and the aliases of the first eight;
  - AVX-512's `vpcmpP{b,w,d,q}` and `vpcmpPu{b,w,d,q}`, with eight predicates.
    `vpcmpeq{b,w,d,q}` remain PCMPEQ's own forms.
- GNU as's `data16` and `rex64` written as instructions of their own, alone or
  before an instruction on their line. Each is its byte (66 and 48), as GNU as
  writes it: the general-dynamic TLS sequence is so written (clang's `data16` /
  `leaq x@TLSGD(%rip), %rdi` / `data16` / `data16` / `rex64` / `callq
  __tls_get_addr@PLT`, GCC's `data16 leaq ...` / `.value 0x6666` / `rex64` /
  `call`). C's inline assembly assembles a template with one whole. They are
  lowercase, as every mnemonic is here (GNU as takes either case).

### The admitted forms (#1134)

The syntax admits the form table's forms of 64-bit mode itself, not a list of
families (`x86_match_supported`): a form is admitted when

- its operand roles are ones the matcher has (`x86_match_roles`): none, rm, reg,
  vvvv (first, as BMI's `blsr` and the vector shifts by an immediate have it, or
  third, as BMI2's `shlx`), an immediate, a branch target, the accumulator, CL,
  the count 1, an `/is4` register (VEX's four-operand blends), XMM0 written
  out (SSE4.1's blends, `sha256rnds2`) and the x87's st(0) beside an st(i)
  (#147), at most four of them;
- every operand descriptor is one the parser reads: general registers of 8 to 64
  bits, XMM, YMM and ZMM registers, opmasks, the x87's stack registers
  (`%st` and `%st(i)`, Intel's `st` and `st(i)`, #147), MMX's `%mm0` to `%mm7`
  (#1846), memory addressed by general registers, and a gather's or scatter's
  vector-indexed (VSIB) memory (#1115: `vpgatherqd 32(%rdx,%ymm7), %xmm8
  {%k1}`, Intel's `[rdx+4*ymm7]`, whose vector register is the index wherever
  it is written); not bound, control, debug, segment or tile registers,
  register pairs or a default flags value. The target table classifies MMX's
  `movd` and `movq` forms (#1846: `movq %mm0, %rax`, `movq (%rdi), %mm2`, 0F 6F
  and 0F 7F between memory and an MMX register and from one to another, as GNU
  as picks them), `emms`, and the rest of MMX's integer forms (#2201): `padd*`,
  `psub*`, `pand`, `pandn`, `por`, `pxor`, `pmul*`, `pmaddwd`, `pcmp*`, `pack*`,
  `punpck*` and the shifts by an MMX register, memory or an immediate, all
  baseline; SSE's and SSE2's MMX forms (`pavg*`, `pmax*`, `pmin*`, `pmulhuw`,
  `psadbw`, `pshufw`, `pinsrw`, `pextrw`, `pmovmskb`, `movntq`, `maskmovq`,
  `paddq`, `psubq`, `pmuludq`, `cvt*pi*`, `movq2dq`, `movdq2q`), baseline too;
  and SSSE3's (`pshufb`, `phadd*`, `phsub*`, `pmaddubsw`, `psign*`,
  `pmulhrsw`, `pabs*`, `palignr`), under SSSE3. `test-assembler --cross-check`'s
  round trip compares each with GNU as. 3DNow!'s forms stay out. A VSIB operand matches only a VSIB form of its index's class, and
  memory of a general index only the others. The mask, index and destination
  registers must be distinct, which GNU as only warns of (the instruction
  faults);
- its mnemonic is one the parser spells, with the catalogue's prefixes composed
  from their tokens: `lock` before any instruction, `notrack` and `bnd` before a
  near call or jmp, `rep`, `repe` and `repne` before the string instructions and
  `ret`. The other prefixed spellings (`rex.w`, the branch hints `cs` and `ds`,
  `xacquire`, `xrelease`) aren't, nor is the form table's `data16` prefix: a
  `data16` statement is its byte (above);
- and it has no EVEX feature the parser has no syntax for: suppressed exceptions
  (`{sae}`), APX's new data destination and no flags, and source conditions.
  Embedded rounding (`{rn-sae}`) has no syntax either, so its forms never match.
  The far call and jmp through memory aren't near branches' syntax.

The x87's forms of st(i) take the operands GNU as leaves out (#147,
`asm_x87_operands`): `fxch`, `fcom`, `fcomp`, `fucom` and `fucomp` alone are
of st(1); `fadd %st(i)` is of st(0) and st(i); `faddp` alone is of st(1) and
st(0), and `faddp %st(i)` of st(i); `fcomi %st(i)` is of st(0) and st(i).
AT&T's bare `fadd`, `fmul`, `fsub`, `fsubr`, `fdiv` and `fdivr` are their
popping forms, which GNU as warns it translates them to, and which Intel syntax
refuses, as GNU as does, though clang's assembler takes them. In AT&T syntax a
subtraction or division whose destination is st(i) (`fsub %st, %st(1)`,
`fsubp`, and every popping form) assembles as Intel's reversed one, as GNU as
and clang assemble it (the System V assembler's convention: `fsub %st, %st(1)`
is Intel's `fsubr st(1), st`); Intel syntax takes them as Intel's manual has
them. An x87 memory operand without a width (`fstp (%rax)`), which GNU as takes
with a warning as its default width, is refused, as clang refuses it. Two GNU
as spellings that #1126's review left are taken since #1223 (#1115):
`ffreep %st(i)` (DF C0+i, baseline in the target table, below), and the
reversed operands of the commutative popping forms (`faddp %st(1), %st` and
Intel's `faddp st, st(1)`, `fmulp`'s), which GNU as warns it translates to
`faddp %st, %st(1)`. GNU as refuses the other pops so (`fsubp %st(1), %st`),
and so does this assembler.

About 6,100 forms pass, of about 1,900 mnemonics (the index has 4,096
buckets). The target intersection then keeps out every form the target's
features don't allow, and every form the [target table](x86-target.md) doesn't
classify, which no target allows: the table fails closed. #1134 classified the
user-level forms the table hadn't (SSE4.1's, SHA's, ADX's, MOVBE's, RDRAND's,
RDSEED's, the cache and prefetch instructions', the XSAVE family's, FSGSBASE's,
the shadow stack's, the baseline's system instructions, AVX's and AVX2's VEX
forms, and AVX-512 F, BW, DQ, CD and VBMI forms), and an index for every feature
(the C lowering's) holds about 4,200 forms. The extensions the table has no
feature for (AVX512-FP16, AVX10.2, AMX, XOP, FMA4, TBM, LWP, Key Locker, APX's
EVEX promotions and the others) stay out on every target. Other unsupported
syntax is diagnosed: rounding/SAE, pseudo-prefixes outside the subset below,
far branches, 16/32-bit execution modes and 32-bit addresses (but a string
instruction's, below), two segment overrides on one address, relocation modifiers other than `@PLT`,
`@GOTPCREL`, `@GOTPCRELX` and the TLS models' (below), debug directives other
than the compiler's `.file` and `.loc` (the line table, below), `.uleb128` and `.sleb128` data, and
macro-assembler directives. An unsupported form never reaches the trusted
encoder. FFREEP (`ffreep %st(i)`, DF C0+i), which every x86-64 processor runs,
is baseline in the target table with the x87's other stack-register forms
(#1115).

In AT&T and Intel syntax the assembler reads the encoding choices that
`-S` writes. `{load}` selects the form with the destination in ModRM.reg
and `{store}` selects the reverse form for register moves and arithmetic.
`{vex}` and `{evex}` select the encoding family within the target's enabled
forms. A direction and a family can appear together in either order.
`{disp32}` selects a direct branch's rel32 form even when its target is
within rel8 reach. On a ModRM memory operand it requests a four-byte
displacement, including zero and values that fit in an EVEX compressed
displacement. The assembly writer's explicit `.section .eh_frame,"a",@unwind`
produces an ELF section of type `SHT_X86_64_UNWIND`.

An AT&T size suffix is the matcher's to check, by each form's suffix width
(`x86_match_suffix_width`), when the full mnemonic isn't a name of the index:

- `b`, `w`, `l` and `q` give the width of the form's general-register or memory
  operand, but of a general-register destination where the source is a vector
  or mask register: `cvtsi2sdl (%r8), %xmm1` sizes its source, `crc32b %al, %ecx`
  its source byte, and `cvtss2siq (%rax), %rax` its destination. A suffix the
  registers disagree with is diagnosed as such once the operands match without
  it (`addl %rax, %rbx`);
- the x87's memory widths: `s` a float's or a short's, `l` a double's or a
  long's, `t` an extended value's and `ll` or `q` a long long's, where the x87's
  integer instructions are those whose names start with `fi` (`fadds`, `fiaddl`,
  `fistpll`, `fldt`);
- a vector memory operand's width: `x`, `y` and `z` for 16, 32 and 64 bytes,
  where the memory's width would be ambiguous (`vcvtpd2dqx (%rax), %xmm0`).

Intel memory widths are `byte` to `zmmword ptr`, `tbyte ptr` (10 bytes) and
`fword ptr` (a far pointer's 6). Broadcasts take `{1to2}` to `{1to32}`, as the
vector's elements are many.

Of the forms that match an instruction, the matcher takes a legacy or VEX one
before an EVEX one, as GNU as does, though EVEX's compressed displacement
(disp8\*N) can make the EVEX form shorter: AVX-512 isn't what an AVX instruction
needs, and the C lowering's index has every feature. A VEX form whose features a
processor with its EVEX sibling's may lack (AVX-VNNI's `vpdpbusd` and the
others, which Zen 4 lacks beside AVX512-VNNI) comes after the EVEX one, as GNU as
picks it without `{vex}`. Then it takes the shortest, and of two as short, an
immediate's sign-extended imm8 form before the accumulator's, as GNU as picks
them (#1115: `cmpw $120, %ax` is `66 83 f8 78`, not `66 3d 78 00`): AX's 16-bit
forms, whose imm16 makes them as long; and SSE2's and AVX's `movq` between
memory and an XMM register in its own form (`F3 0F 7E`, `66 0F D6`), not the
general register's, which takes memory too (#1115: clang's `vmovq %xmm1,
(%r14,%rcx)` is `c4 c1 79 d6`, as long as `c4 c1 f9 7e`). AVX-512's EVEX `vmovq`
takes the general register's form, as GNU as does. An exchange of two general
registers with the accumulator first swaps its operands, so that `xchg rax, rcx`
takes the accumulator's one-byte form (`48 91`), as GNU as encodes it; `xchg
eax, eax` takes 87's form, since 90 is NOP, which keeps RAX's upper half, and
`xchg rax, rax` is `48 90`, a NOP as GNU as's `90` is.

A diagnostic for an instruction that doesn't match names it as the source writes
it and says why: `instruction not supported` (a name the syntax doesn't admit,
or whose forms no target allows), `instruction requires ISA features the target
lacks (see -march)`, `no form of the instruction takes these operands` (`on this
target`, where the target refuses some of its forms), or `mnemonic suffix and
register width disagree`. The `assemble` command prints the name after the
message (`error: instruction not supported: vpfoo`); C's inline assembly reports
the message alone, at its statement.

Statements end at newline or semicolon. `#` and `//` start line comments;
`/* ... */` comments preserve statement newlines. Strings preserve embedded
comment characters and support quote/backslash, `n/r/t/b/f`, and one to three
octal escape digits. Source slices need no terminator or padding. Diagnostics
report the physical source line and byte column of the first error in `.s`.
For `.S`, line markers recover the presumed filename and line, including
includes and `#line`; the column refers to the expanded assembly line.

Named labels, GCC's quoted symbol names, and numeric labels `0` through `9` support forward/backward
references. Numeric labels have a namespace distinct from user names.
An undefined ordinary symbol becomes an external, a global unless `.weak`, as
GNU as makes one `.local` names too (#1115). Undefined `.L` names and numeric
labels are errors (GNU as lists the former as an undefined global, for the link
to refuse). As GNU as does, the object lists every undefined symbol the source
names, though no relocation refers to it: `.globl x`, `.hidden x`, `.size x, 4`,
`.type x, @function`, an alias's target, or `x - x`; with its `.type` and
`.size` (`ObjectOptions.undefined_types`), and its visibility. A `.weak` one is
listed only if something refers to it. Global/weak symbols
retain relocations where interposition or linking can change their address.
As with GNU as without `-mshared`, same-section global `jmp`/`jcc` targets
resolve in place. Global calls retain PLT32, and cross-section local branches
use PC32.

Directives:

| Purpose | Supported directives |
| --- | --- |
| Sections | `.text`, `.data`, `.bss`, named `.section` with `a/w/x/M/S/T/R/G` flags or linked-order `"awo"`, `@progbits`/`@nobits`/`@note`/`@init_array`/`@fini_array`, merge entry sizes (merged strings of 1-, 2- and 4-byte characters), optional `unique,ID`; `.pushsection`/`.popsection` and `.previous` switch and return |
| Symbols | `.globl`/`.global`, `.local`, `.weak`, `.hidden`, `.protected`, `.internal`, `.type` (`function/object/tls_object/notype/gnu_indirect_function/gnu_unique_object`, prefixed by `@` or `%`), `.size`; `.comm` and `.lcomm` (below) |
| Constants | `.equ`/`.set` (absolute, used before or after its definition, and either may reassign; or a symbol plus a constant, below), `.equiv` (rejects redefinition) |
| Data | `.byte`, `.word`/`.short`/`.value`, `.long`/`.int`, `.quad`, `.uleb128`, `.sleb128`, `.ascii`, `.asciz`/`.string`, `.base64` (GNU as 2.43's, which GCC 15 writes for string literals: groups of four characters, `=` padding the last), `.zero`, `.skip`/`.space` (each with an optional fill byte: clang writes `.zero 16,63`) |
| Explicit relocations | `.reloc ., R_X86_64_KIND, symbol+addend`, for the link representation's named relocation kinds, followed by a zero field of the required width |
| Alignment | `.align`/`.balign` with power-of-two byte alignment, `.p2align`; optional byte fill and maximum skip (0 is none); `.nops` writes NOPs of a given length |
| Metadata | `.file "name"`, `.ident`, `.addrsig`, `.addrsig_sym`; numbered DWARF `.file` and `.loc`, which make GNU as's line table (below); LLVM's `.prefalign` is accepted but adds no alignment |
| Unwind | `.cfi_startproc [simple]`, `.cfi_endproc`, CFA/register/offset rules, state save/restore, escapes, return column and signal-frame metadata |

Each section is identified by its name, group, linked symbol, retain flag and optional unique ID, and keeps its own properties,
alignment, layout and atom, including
`.text.*`, `.data.*`, `.rodata.*`, `.bss.*` and mergeable string sections.
Redeclarations must preserve its properties; zero-fill sections accept only zero
fill. A section without a type takes the one its name gives it, as GNU as and
LLVM's assembler give it: `.note*` a note's, `.init_array*` and `.fini_array*`
the arrays' (#1848). An array of constructors or destructors is an atom of its
class (`BUSTER_LINK_CLASS_INIT_ARRAY`, `_FINI_ARRAY`) whatever its name, so that
the direct path runs its entries; a note is data of its flags' class, which
the object writer writes `SHT_NOTE`. Subsections, strings of characters wider
than 4 bytes and other ELF section types (`@preinit_array` among them) are
diagnosed. Strings of 2- and 4-byte characters
(GCC's wide literals, `.rodata.str4.4,"aMS",@progbits,4`) are read-only data
atoms, as the importer classes them, whose sections keep their merge flags and
entry sizes (#1115). Exported absolute symbols (with an explicit binding,
a visibility or a `.size`) are written as `SHN_ABS` symbols of their binding and visibility, and a constant
used before its `.set`/`.equ` folds to its value at match and resolve time (#5042); absolute symbols in a
section group are diagnosed.

The `G` flag takes a group signature after the section type (and after the entry
size for `M`): `.section .debug_macro,"G",@progbits,signature,comdat`. The
optional `comdat` selects duplicate elimination; without it the group has zero
selection flags. A signature may be an unquoted name or a quoted nonempty name.
Sections with the same name in different groups, and an ungrouped section of
that name, remain distinct. Reopening one preserves its group and attributes;
`.pushsection`, `.popsection` and `.previous` retain the full section identity.
The same path handles executable `"axG"`, mergeable `"aMSG"` and TLS zero-fill
groups. Linked-order groups put the linked symbol before the group signature,
as in `.section .entries,"awoG",@progbits,entry,signature,comdat`.
The `R` flag preserves `SHF_GNU_RETAIN` and gives the object GNU's OSABI.
A uniquely named section can itself be a group signature; its section
symbol is used. Attributed section signatures, other linkage spellings and changes
to an existing group's flags are diagnosed. Bare section-name expressions
are diagnosed once multiple section identities have that name: GNU as versions
2.46 and 2.47 resolve those references differently. Binding, visibility, type
and size directives naming a section are diagnosed before or after its
declaration: the object writer does not yet preserve these section-symbol
attributes.

Standalone assembly accepts the patchable-entry table's linked-order syntax
from `-S`, `.section name,"awo",@progbits,label[,unique,ID]`. The label may
be defined later and must belong to an earlier section class. Each combination
of section name, associated symbol and optional ID selects its own section,
even when several targets lie in the same code section. The object writes the
associated section's index in `sh_link`. Ordinary symbol definitions and
explicit symbol directives take precedence over a linked-order table of the
same name. A section reference can select a uniquely named table and is
diagnosed when the name ultimately identifies multiple sections. Quote names
such as `"123patch"` and `"."` to reference their sections. The unquoted `.`
is the location counter. A defined ordinary COMDAT signature also takes
precedence over a linked-order table with the same name.

An explicit `unique,ID` is also accepted for ordinary and grouped sections.
The ID is an unsigned 32-bit integer; `unique,0` differs from an omitted ID.
Reusing the same ID and other identity fields reopens that section. A group
without COMDAT selection leaves the linkage argument empty before its ID:
`.section .plain,"aG",@progbits,signature,,unique,1`.

`@gnu_unique_object` supplies both object type and GNU unique binding for a
definition; a TLS section promotes its type to TLS. A subsequent `@object`
preserves that binding, while another type restores the ordinary binding
given by `.globl`, `.weak` or the local default. `.local` clears unique binding.
Undefined unique declarations use ordinary global or weak binding. Unique
definitions and `@gnu_indirect_function` definitions give the object GNU's OSABI.

The assembly writer uses `.reloc` when a normal expression would choose a
different ELF relocation kind. This escape accepts the current location,
one symbol and a signed 64-bit addend. The following bytes must contain the
entire zero-initialized field; zero-fill sections, overlapping fields and
nonzero data are diagnosed. It does not accept an arbitrary relocation offset.

`.set name, symbol + constant` (#1115: GCC's constant pools write one entry
within another, `.set .LC4,.LC11+4`) is an alias, which may come before its
target. Once the source has defined every symbol, the alias of a label it defines
is a symbol at the label's place plus the constant, as GNU as makes it (its
relocations in a merged section refer to it: `.LC4 - 4`); a reference to the
alias of an undefined symbol is one to that symbol plus the constant, and that
alias is in no table, exported (`.globl`, `.weak`) or not: GNU as drops it with
its own binding, visibility, type and size (#1115). Its target is listed, with
the target's own binding (a `.weak` target stays weak). An alias of an alias is
its target's target. As GNU as's `copy_symbol_attributes` does, an alias takes its
target's type and size where it has none of its own. It takes them at `.set`
when the target is defined by then (a later `.type` or `.size` of the target
isn't copied), or once a target defined later is. GCC writes `.weak alias` and
`.set alias,original` for a weak function alias, which is then FUNC with the
function's size. An `.lcomm` object's alias is OBJECT, and the alias's own
`.type` and `.size` replace them. GNU as writes a size that reaches past the
symbol's section end (`.size` beyond it, or an alias of `object+2`, which takes
the object's size). A `Link` symbol lies within its atom, so it holds the bytes
that remain, and `ObjectOptions.symbol_sizes` gives the object GNU as's
`st_size`. The C checker's merge of a whole-unit inline-assembly Link into a
program (`c_check_program_emit.c`) doesn't read that table, so such a symbol
keeps the clipped size there.

`.comm name, size[, alignment]` and `.lcomm name, size` (#1115) are GNU as's
for ELF. A global's `.comm` (C's tentative definitions under `-fcommon`) is a
common symbol: an `SHN_COMMON` OBJECT of its size whose value is its alignment,
the third operand or the size's power of two up to 16. In the `Link` it is the
representation #147 gave C's commons: a `BUSTER_LINK_SYMBOL_COMMON` symbol of
its own zero-filled atom, which the object writer leaves to the linker
(`SHN_COMMON`, its value the atom's alignment). `AsmResult.common_count` counts
them, and the C checker refuses a template's. As GNU as does, an alias of a
global common (`.set a, c`, before or after the `.comm`) and a TLS modifier on
one are refused. A local's `.comm` (GCC's statics at `-O0`:
`.local x` / `.comm x,4,4`) and every `.lcomm` are objects of `.bss`, placed
after its other contents (GNU as's subsection 1) in directive order, aligned to
the third operand, or for `.lcomm`, whose ELF form takes none, to the size's
power of two up to 8. A global's repeated `.comm` keeps the first size, as GNU
as does (it warns of another), and takes the last directive's alignment, or
without one (or 0) the kept size's power of two: `.comm x,4,4` then `.comm
x,4,16` is aligned to 16. A local's repeated `.comm` or `.lcomm` and a defined
name are duplicate definitions, as in GNU as; a weak name is refused. A global
common made local (`.local x`) stays a global common, as GNU as keeps it, until
it is declared again: GNU as then places it in `.bss` with the other local
commons, at the new directive's alignment (its operand, none for `.comm`
without one, or `.lcomm`'s by size) plus its first common size, and of that
first size, so `.comm x,4,4` / `.local x` / `.comm x,8,8` reserves 8 bytes and
puts the 4-byte `x` at the second 4. The assembler does the same
(`AsmSymbol.common_bias`).

A C unit's assembly (inline templates and file-scope `asm`, assembled with
`AsmOptions.integrated`) instead takes clang's integrated assembler's
alignment where GNU as's differs (#2304): 1 for a `.comm` without a third
operand and for every `.lcomm`, so `.comm x,4` is an `SHN_COMMON` of value 1
and `.lcomm a,3` / `.lcomm b,4` puts `b` at 3, as clang's `-c` objects have
them. `.s` files given to `assemble` or the driver keep GNU as's rules above:
test-assembler's cross-check compares them with GNU as, and a hand-written
`.s` is more often written for GNU as than for clang's assembler.
The writer automatically emits a non-executable-stack note. Both GCC's
`.section .note.GNU-stack,"",@progbits` and Clang's quoted section name are
accepted; the note must remain empty and non-executable.
Code alignment without a fill, or with `0x90`, pads with GNU as's NOPs: a
one-byte nop first when the section's last statement was data, a jump over the
rest past seven NOPs' worth, then the remainder's NOP and 11-byte ones. Other
fills, and other sections, use the fill byte (zero by default). `.nops` writes
those NOPs of the length it asks for; its optional control is accepted and
ignored. `.` in a data
directive is the address of its own datum.
Direct branches require label or symbol targets. Absolute numeric destinations
are diagnosed because the shared writer has no absolute-symbol relocation;
they are never interpreted as relative instruction displacements.

Expressions use decimal, octal, hex and binary integers; parentheses, unary
`+/-/~/!`, multiplication/division/remainder, shifts, bitwise `&/|/^/!`,
addition/subtraction, comparisons, and logical `&&/||`. Precedence follows
[GAS](https://sourceware.org/binutils/docs/as/Infix-Ops.html): multiplication
and shifts, then bitwise, additive, comparisons, `&&`, and `||`. Comparisons
are signed and return -1 or 0; logical operations return 1 or 0. There is no C parser assumption. Intermediate values must stay
within `[INT64_MIN, UINT64_MAX]`; each output field has a separate range check.
Bitwise operations use 64-bit two's-complement values (`~0` is `-1`). Division
and remainder interpret those same bits as signed 64-bit operands, regardless
of literal spelling. Their host arithmetic is widened after interpreting the
sign: `0x8000000000000000 / -1` yields the 64-bit pattern
`0x8000000000000000`, and its remainder is zero, without host overflow.
One symbol plus an addend is relocatable. Same-section label differences can
be used in data and `.size`; instruction operands require an absolute value
or symbol plus addend. As GNU as does (#1115: GCC's PIE jump tables, `.long
.L45-.L35` in `.rodata` of `.text`'s labels), a `.long` or `.quad` difference
whose subtrahend is a label of the datum's own section and whose minuend is
elsewhere or undefined is PC-relative: a PC32 or PC64 relocation of the
minuend, whose addend adds the datum's distance from the subtrahend. A
subtrahend in another section is refused, as GNU as refuses it. Constant values are captured at their use point.

Instruction selection preserves immediate values: an imm8 sign-extending
form can represent `-128..127`, so `add rax,200` uses a wider form. Whole-width
fields accept signed values or unsigned bit patterns of their width.
The assembler canonicalizes a whole-width unsigned spelling before matching:
`andw $65535,%si` chooses the same sign-extended imm8 as `andw $-1,%si`.
The matcher takes a value's immediate by the compiler's own rule
(`x86_immediate_encodes`, [the x86 semantics](x86-semantics.md)) and writes its
field's bits (`x86_immediate_field`), so an unsigned spelling of a sign-extended
pattern takes the shorter field without a register to give its width too:
`pushw $0xffc8` is `66 6a c8`, as GNU as assembles it. A count or a control
byte takes the field's bits, signed or unsigned. `x86_match_initialize` needs
`x86_semantics_initialize` first.
Relocations are PC32/PLT32, ABS32/ABS32S and ABS64 with explicit signed 64-bit
addends. A symbol's `@PLT` makes a call or jump a PLT32 reference;
`@GOTPCREL` and `@GOTPCRELX` on a RIP-relative memory operand read the GOT
slot, in the relaxable form where the shared linker may rewrite the
instruction. The TLS models' modifiers (#1115), in either case (clang writes
`@TPOFF`, GCC `@tpoff`), take the `Link`'s TLS kinds:

- `@TPOFF` (local-exec) and `@DTPOFF` (local-dynamic's offset) in a signed
  32-bit field: a displacement without RIP or an immediate the form
  sign-extends (`movl %fs:x@tpoff, %eax`, `leaq x@dtpoff(%rax), %rdx`,
  `addq $x@tpoff, %rax`), as TPOFF32 and DTPOFF32. `.long` takes them too
  (DWARF's `.long x@dtpoff`).
- The same in 64 bits: `.quad x@tpoff` and `.quad x@dtpoff` (GCC's and Clang's
  `-g` DWARF of a TLS variable) and a 64-bit immediate (`movabsq $x@tpoff,
  %rax`), as TPOFF64 and DTPOFF64. Inline assembly's templates take only the
  code generators' kinds (`link_kind_fits`), which these aren't.
- `@GOTTPOFF` (initial-exec), `@TLSGD` (general-dynamic) and `@TLSLD`
  (local-dynamic) on a RIP-relative displacement, as GOTTPOFF, TLSGD and TLSLD.

As GNU as does, a TLS modifier makes its symbol `STT_TLS`, an undefined one too,
through an alias as well (`.set alias,target` then `alias@TPOFF` makes `target`
one)
(and a symbol of a TLS section is one, `.type x, @object` in `.tbss` as the
compilers write it), and every modifier but `@PLT` declares
`_GLOBAL_OFFSET_TABLE_`, an undefined global no relocation refers to. A TLS
modifier on another section's symbol is refused. Symbolic byte/word data,
nonrepresentable expressions and oversized
fields fail instead of truncating. Absolute memory uses signed disp32; 16/32-bit
LEA destinations use ABS32 because those instructions truncate the address.

Assembler-local `.L*`, numeric labels and `.` do not appear in the object symbol
table unless a relocation needs the symbol itself, such as certain string-pool
references. Ordinary named locals remain visible.

CFI emits `.eh_frame` with GNU-as-compatible CIE/FDE bytes and PC32 relocations.
An explicitly declared `.eh_frame` keeps its bytes and relocations; generated
CFI follows them, with padding and relocation offsets relative to the section.
`.cfi_sections` before the first procedure chooses `.eh_frame`, `.debug_frame`
or both; GCC and Clang write `.cfi_sections .debug_frame` for `-g` without
unwind tables (#1115). `.debug_frame` follows GNU as's form: CIEs of version 1
without augmentation (id `0xffffffff`), shared between FDEs as in `.eh_frame`,
FDEs of an ABS32 relocation of their CIE's offset and 64-bit addresses (ABS64),
and every entry padded to 8 bytes with `DW_CFA_nop`. It is written after the
line table's sections, as GNU as's `cfi_finish` runs after its `dwarf2_finish`.
Supported rules are `def_cfa`, `def_cfa_register`, `def_cfa_offset`,
`adjust_cfa_offset`, `offset`, `rel_offset`, `val_offset`, `register`, `restore`,
`undefined`, `same_value`, `remember_state`, `restore_state` and `escape` (each
with the `.cfi_` prefix). Registers may be DWARF numbers or supported x86 names.
The default x86-64 initial CFA/return-address rules can be suppressed by `simple`.
`return_column` and `signal_frame` are supported. Personality/LSDA augmentation,
SFrame output, `.cfi_sections` after the first procedure (which GNU as applies
to the procedures after it), a `.debug_frame` of the source's own bytes beside
CFI's (which GNU as appends to) and procedures that cross sections are
diagnosed. Unsupported CFI is never silently discarded.

### Line table (`.file N`, `.loc`)

GCC's and Clang's `-g` output (#1115) gives each row of the DWARF line table as
a `.loc`, and leaves the table itself to the assembler, as GNU as's dwarf2dbg
writes it (`assembler_lines.c`). The rules follow its behavior, read from its
source and checked against its objects, binutils 2.42's and 2.47's alike for
compiler output; no code of it is here.

- `.file N ["directory"] "name" [md5 0x...]` fills the file and directory
  tables. `.file 0` (DWARF 5) names the compilation's directory, directory 0,
  and the main file, whose own directory follows it, as GNU as compares a file's
  path with that directory (so `.file 0 "/d" "/d/x.c"` gives `/d` twice). A
  slot taken again must name the same file. The table is DWARF 5's after `.file
  0` or `.loc 0`, and GNU as's default DWARF 3's otherwise.
- `.loc file line [column] [basic_block] [prologue_end] [epilogue_begin]
  [is_stmt 0|1] [isa N] [discriminator N] [view V]` makes a row: at the next
  instruction (a `data16` or `rex64` statement is one, data isn't), at the next
  `.loc`, or at once with a view. The column, `is_stmt` and isa last until a
  `.loc` changes them; a row of line 0 (Clang's `.loc 0 0 5`) is none, and
  neither is one outside a loaded code section.
- A view (`view .LVU3`) is a symbol whose value is its row's view number, which
  data reads (`.uleb128 .LVU3`, `.byte .LVU3`): 0 at its section's first row,
  after `view -0`, and where the address has moved past the previous row's,
  and otherwise one more than the previous row's. Layout recomputes them
  between its passes where an alignment's padding has come or gone between two
  rows and a LEB128 of a view number could change size by it
  (`asm_relax_seams`), as a LEB128 reads labels (`asm_line_views`). `view 0`
  asserts 0; a numeric view but 0, or a defined symbol, is refused.
- After layout, `.debug_line` gets GNU as's header, tables and a sequence per
  code section in the order of its first row (`asm_line_emit`), with the
  directories' and files' names appended to `.debug_line_str` (DWARF 5) as
  GNU as appends them. A sequence starts at its first row's
  `DW_LNE_set_address` and ends at its section's end; a row sets what changed of
  its file, column, discriminator, isa and `is_stmt`, its flags, then its
  advance, the smallest of GNU as's encodings. GNU as states a `view -0` row's
  address again where its frags can't tell it from the previous row's: in the
  same frag at the same offset, or at its frag's start where the previous row
  ended its frag's bytes. Its frags end at an alignment, a `.skip`, a symbolic
  LEB128 and after a `jmp`'s or `jcc`'s opcode, which are modeled; they also end
  where its memory chunks fill, which isn't, so such a row can take an advance
  here where GNU as states its address: the same row either way.
- GNU as writes the table where there are rows, or a `.debug_info` of bytes, and
  `.debug_line` is empty (GCC's holds only its label); its own `.debug_info` for
  rows without one isn't written here, and such rows are refused, as are rows
  beside a `.debug_line` of bytes (GNU as's fatal error) and a DWARF 5 table
  without `.file 0`'s directory (where GNU as takes its working directory).

## Code inside another function

`asm_assemble_code(source, index, options, output, scratch)` assembles a source
whose records another function holds: C's inline assembly, after the
lowering substitutes its operands ([the inline assembly guide](c-inline-assembly.md)).
It returns `AsmCode`:

- the instructions' records, in order;
- each `jmp` and `jcc` to the source's own label without an addend as branch
  sizing's columns: a rel8 at displacement 0, its target the label's next
  record or the count for the end;
- each other symbolic field as a reference by name, with its field, kind and
  addend, the record marked `BUSTER_X86_FORM_FIXUP`: a name the source doesn't
  define (`.L` ones among them, which another source may define), or one of its
  own named labels as data, as a call's target or with an addend (a branch's
  from its rel32 form);
- its named labels, each with its next record: the caller makes them symbols.

It takes instructions, labels and the syntax directives, and refuses:

- every other directive: the code has no sections, data or symbols of its own (the C checker assembles such a template
  whole instead, `asm_assemble`'s unit, c-inline-assembly.md's "Templates that take directives"), and so does a
  `data16` or `rex64` statement, which is a byte of its own (#1115);
- its numeric labels and `.` but as a `jmp`'s or `jcc`'s target without an
  addend, and `loop` and `jrcxz` to its labels with an addend or across a
  sized `jmp` or `jcc`, whose failure sets `AsmCode.directive` as a
  directive's does, for the caller to assemble the source whole (#1845). A
  `loop` or `jrcxz` to its own label otherwise is a record whose rel8
  displacement it fixes by the records' lengths (#1839), with no branch
  column entry;
- undefined numeric labels.

Lexing, parsing and matching are `asm_assemble`'s. The parser's tables come
from `scratch`, which is as it was after. The result comes from `output`, which
a failure leaves as it was too. `test-assembler` folds its records, columns,
references and diagnostics into its digest.

## Data-parallel design

`asm_assemble(source, index, options, arena)` returns `AsmResult`, containing a
`Link`, a diagnostic byte offset/message and phase timings. Its `entry_atom` is
the default text section's atom (the source's first byte), `entry_code` says
whether that section holds code (anything but labels and alignment or NOP
fill), and `ret_first` says whether the first control flow is a return before
any branch. `absolutes` lists the source's `.set`/`.equ` symbols with their
values; they are not in the `Link`, as no object owns them (another source's
reference is the C checker's to refuse). `directives` says, for each link
symbol, whether a binding or `.size` directive gave it, which the C checker
applies to a program symbol the name maps to. The source, index
and output arena must remain alive while the result is consumed. Initialize
the caller-owned `X86MatchIndex` and encoder once. Failure restores the caller's
arena position and clears the output link. The source-offset implementation
limit is `UINT32_MAX - 4` bytes (four token lookahead records); the token-count
limit is `(1u << 30) - 4`, so the doubled power-of-two symbol table fits its
32-bit slot count. These bounds are checked before narrowing or sizing the
corresponding tables. Available arena memory can refuse a smaller input.
Sections remain bounded to 256 MiB and expression stacks to 128 entries.
`test-assembler` covers a 65 MiB source through both lexer paths and the
printer's growing stream, small/expanding/exact-fit pipes, allocation rollback,
a sparse file beyond the offset limit, and the token-count admission bound.

The section adapter in `assembler_sections.c` hands `object_build` optional
`ObjectOptions.atom_sections` indexed by AtomId and `temporary_symbols` indexed
by SymbolId. Both counted tables cover their entire Link column, including id
zero, and belong to the same result arena. Names are counted slices; no table
or name requires padding. Every described atom already contains one complete
section, so the writer need not reconstruct grouping. A zero-initialized
`ObjectOptions` retains the compiler writer's existing grouping and symbols.
The writer checks table counts, section types and merge entry sizes before
emitting bytes, then compacts temporary locals only after seeing every fixup.

Section groups use optional, producer-owned `Link.groups`: group records with
a name, signature symbol, unit and selection flags, plus an AtomId-indexed
membership table. Both tables include a zero sentinel; the membership table
covers every atom, and every group's atoms belong to its unit. They share the
result arena's lifetime. With no groups the fields stay zero and the ordinary
writer path allocates no group tables. The writer validates this metadata,
counts members and relocation members, then places all `SHT_GROUP` sections
before their members. Each member and its relocation section has `SHF_GROUP`.
The group's `sh_link` names the symbol table and `sh_info` names its signature.

A group-only signature is a local NOTYPE symbol in the `.group` section. A
section-name signature uses that section's local STT_SECTION symbol. An ordinary
global, referenced undefined or defined symbol retains its identity.
As GNU as does, an unused weak signature, or a temporary local definition that
normal symbol lowering elides, instead receives the synthetic group-local
signature. A temporary definition needed by a relocation remains its original
symbol. Group names and membership are compared semantically by the GNU oracle,
not by numeric section indices, so duplicate section names cannot hide a
relocation targeting the wrong group.

`assembler_cfi.c` retains ordered directives as events attached to fragment IDs.
`asm_cfi_emit` consumes final fragment positions after branch relaxation,
deduplicates identical initial CIE programs and emits FDEs in procedure order.
Layout and emission share stable per-section fragment ranges. The single
post-layout CFI fragment is inserted into their reserved extra slot, preserving
all source fragment identities and each section's order. Emission visits only
that section's range; adding function sections does not multiply full-stream
rescans. Instruction encoding may batch across intervening declarations of
other sections because their final bytes are contiguous in the code section.
Empty CFI emits no atom; malformed state, capacities and representability limits
produce diagnostics and restore the assembly arena. The native code generator's
fixed-frame CFI producer remains separate.
CFI byte capacity depends on its event count, procedure headers and actual escape
payload, with separate scratch for the largest understood initial CIE program.
Unrelated source bytes do not inflate either buffer. A sparse-CFI stress case
compares retained arena use with a 16-byte and a 1 MiB comment prefix.

Each step is vectorized:

1. The lexer classifies 64 source bytes, computes word/token boundary masks,
   compresses starts/ends/kinds in registers and transposes them into 16-byte
   token records. Masked tails respect the logical slice. Strings, comments
   and stray bytes leave the block loop for a rare path that scans 64 bytes at
   a time too: a string's escapes come from its backslash bits in order (a
   carry crosses blocks), and a block comment's close is a `*` mask ANDed with
   the next byte's `/` mask, its newlines emitted as line tokens (#3452).
2. Eight bounded register spellings are classified together and cached in the
   token's existing reserved field. Two 32-entry tables in ZMM registers resolve
   short names by hash and full-key comparison; vector arithmetic handles
   numbered GPRs, XMM/YMM/ZMM and opmasks. A word the cache doesn't hold goes to
   the complete scalar spelling grammar, which the tests check the cache against.
   Both accept mixed-case register names and leave
   noncanonical numbers such as `r08` and `xmm00` as symbols. Intel and AT&T
   register/address/decorator parsing reuse this cache. Common Intel statements
   still form batches of up to 16 instructions; their decimal operands reduce
   digit pairs and quartets instead of an eight-step multiply chain. Leading-zero
   integers retain the scalar octal grammar. Labels and directives delimit
   batches, and expression/state decisions keep their exact source order.
3. An open-addressed dictionary gives each canonical mnemonic its own contiguous
   form group, preserving catalogue order. `movabs` and `pushw` retain their
   explicit alias predicates. Sixteen candidates compare
   operand kind/class/width, fixed registers, feature level, broadcasts and
   signed/unsigned immediate ranges in parallel. Only survivors construct
   final records and run `x86_validate`. Precomputed role/spelling columns
   eliminate repeated string and syntax interpretation. A surviving candidate
   runs complete validation once, then `encode_one` gives its length. Final
   resolved records are validated
   separately as before. Encoder rows remain the encoding authority. This
   helper is the bounded shared slice of #221, not its IR semantics/effects work.
4. Instruction-only layouts use the existing branch sizer after proving its
   index-based contract (its vector path alone since #2924). Mixed assembly
   partitions fragments by section and sums their sizes in order, recording
   alignments', branches' and LEB128s' events as columns. This step is scalar:
   summing 16 sizes at a time by a prefix network made layout 0.1% to 3.8%
   slower on every input (#2924). The passes over the events take sixteen at a
   time (#3429, below).
5. Encoding batches up to 256 contiguous instructions through the existing
   AVX-512 encoder. The section allocation includes the
   encoder's required capacity and store padding beyond its logical size.
   Data and relocation fields are explicitly written after preceding batches.
   A symbolic field, 4 or 8 bytes, is zeroed for the Link by `asm_clear_field`'s
   two 4-byte stores, out of line (#4820): inline, they or a masked store left
   `asm_assemble`'s batch-gathering loop with a reload an instruction, and
   sqlite3.c by gcc -O2 retired 279K to 304K more instructions than main's
   `memset` calls; out of line, 98K fewer
   ([record](https://github.com/buster14a/buster-performance/tree/148f7ca04/docs/measurements/assembler-fixup-clear-4820-2026-12-13)).

Labels, declarations and expression state retain their source order. For
mixed fragments, branch promotions remain an ordered pass, sixteen events at a
time up to each event that changes size; layout timings include it. No claim is made that a stage cannot be vectorized further.

A directive is found by number (#4363, `asm_directive_number`). The statement's
name is loaded once under a mask; its first eight bytes are compared with every
directive's, eight keys at a time, and the whole name, 32 bytes with its zeros,
then decides among the few with that key (the `.cfi_def_cfa`s share one).
`asm_directive` and `asm_cfi_directive` branch on the number. Before, they
compared the name with one directive after another, a `strlen` and a `memcmp`
each: fifty before a `.long` or a `.uleb128` was known, which a debug section
has a million of. A name in an expression or a label is hashed once
(`asm_name_hash`) for the two questions asked of it, whether a section has that
name and which symbol it is; a plain section's hash is its name's own.
On the 9700X the two took the parse of sqlite3.c by `gcc -O2 -g` from 806 ms
to 677 ms of a whole `assemble`'s 1,208 ms, and the parse of sqlite3.c and
`lvm.c` without debug information to 0.87 to 0.91 of main's
([record](https://github.com/buster14a/buster-performance/tree/27aff5aac/docs/measurements/assembler-names-4363-3452-2026-12-07)).

An instruction's mnemonic is worked out once a spelling (#3452, `AsmMnemonic`).
What `asm_instruction` asks of the name is the same for every instruction that
spells it: the catalogue's name behind an alias (`sal`, `je`), an AT&T suffix
and the width it gives, a compare's predicate, and whether it is a branch, a
shift, an exchange, LEA or an x87 instruction. The parser keeps those under the
name's 31 bytes and its syntax, in a table it probes with one masked load and
one 32-byte compare; AT&T's `movq` takes one more bit, whether a vector
register is among its operands. Only the first instruction of a spelling walks
the chain of name comparisons: sqlite3.c by `gcc -O2` has 218,692 instructions
of 205 spellings. A prefix that takes the next word (`lock`, `rep`, `notrack`,
`bnd`) and a string instruction, whose operands may name its size, are worked
out each time, as before.
With the table, sqlite3.c by `gcc -O2` parses in 26.5 ms where main took
43.0 ms, and assembles in 76.8 ms where it took 92.9 ms; with debug information
it assembles in 1,036 ms where it took 1,208 ms. `benchmark-assembler`'s AT&T
rows parse in 0.55 to 0.73 of main's time, and no workload is slower at any
size
([record](https://github.com/buster14a/buster-performance/tree/27aff5aac/docs/measurements/assembler-names-4363-3452-2026-12-07)).

The parser reads its tokens as columns before it parses a statement (#3452).
`asm_cache_registers` passes over the token records eight at a time: it writes
each token's kind as a byte, and packs the words of eight bytes or fewer, which
alone can name a register, into a queue. Eight queued words at a time have
their text gathered and their registers classified
(`asm_word_registers_vector`), so each classification works on a whole vector
of words, whatever their share of the tokens; before, a loop copied one word's
bytes at a time. `asm_token_marks` then reads the kinds 64 at a time and leaves
three bits a token: a statement's end, a comma outside every operand delimiter,
and a delimiter that fails its statement, which is one closed with none open or
a statement's end with one still open. The depth before each token is a prefix
sum of the block's delimiters over the depth carried in. A failing delimiter
leaves the depth at zero, so the tokens after one are summed again from zero.
`asm_parse` finds a statement's end, and `asm_instruction` its operands, by the
next set bit (`asm_next_mark`), where each walked the statement's tokens. The
ends' count bounds the instruction tables, which the lexer counted in a pass of
its own. The operands themselves are still read a statement at a time by
`asm_operand`'s grammar.
On the 9700X, lexing and parsing together take 0.87 to 0.91 of main's time on
sqlite3.c and Lua's `lvm.c` by gcc and clang `-O2` (sqlite3.c by gcc: 29.5 ms
to 25.8 ms, and a whole assembly 75.7 ms to 71.9 ms), and 0.89 to 0.96 on
`benchmark-assembler`'s workloads from 16 functions; a source of one function
reads the same to the microsecond
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/assembler-token-marks-3452-2026-12-08)).

The register tables use Zen 5's measured
[`VPERMW`](https://uops.info/html-instr/VPERMW_ZMM_ZMM_ZMM.html) cost:
one micro-op, four-cycle register latency and 0.50-cycle reciprocal throughput.
This avoids a memory gather; the measured ZMM
[`VPGATHERDD`](https://uops.info/html-instr/VPGATHERDD_ZMM_K_VSIB_ZMM.html)
is 64 micro-ops and about 12.6 cycles per instruction. Full-key comparison
after the permute rejects unknown spellings that hash to the same slot.
The decimal reductions use
[`VPMADDUBSW`](https://uops.info/html-instr/VPMADDUBSW_ZMM_ZMM_ZMM.html) and
[`VPMADDWD`](https://uops.info/html-instr/VPMADDWD_ZMM_ZMM_ZMM.html), each
one micro-op on FP0/1 and 0.50-cycle reciprocal throughput. Both have measured
latencies of three cycles from operand 2 and two from operand 3 to the result.
These guide the algorithm; the complete
assembler measurements decide whether its extra token pass and temporaries pay.

Relaxation starts short and only promotes a branch once. Assembly of only
labels and instructions in one section takes the branch sizer's columnar
layout, whose least fixed point is GNU as's there. Otherwise layout is GNU as's
`relax_segment` (#1115), because compilers' output is compared with GNU as's
objects byte for byte. A pass visits a section in order, and growth moves the
rest at once. A branch measures backward targets where this pass put them. A
forward target is where the last pass put it, moved by the stretch so far when
the stretch is negative or no alignment lies between them. Otherwise the
alignment may absorb it, and a branch whose target then lies behind it waits for
the next pass. Alignment pads to where it now starts, and `.uleb128` and
`.sleb128` take their value's size. Passes repeat until one grows nothing.
Max-skip alignment (`.p2align 4,,10`) lets a distance shrink as earlier code
grows. Which branches grow therefore depends on this order, not only on the
final layout, and the order matters to the bytes. GCC 16's `-O2` floating
program had a backward `jmp` that an earlier round-based layout grew and GNU as
keeps short. On GCC 13's `-O2` output of 1,500 generated branchy functions
(11 MB), that layout grew branches worth 80 bytes that GNU as keeps short.

The passes are as many as GNU as's (179 on those functions, as growth reaches
each later function a pass later; 96 on sqlite3 by `gcc -O2`), so a pass reads
little (#3429). Only alignments, LEB128s and short branches that may grow
change size: the events, a column each (role, end, size, anchor and distance),
as GNU as's frags hold the bytes between two variable parts. A label is its
anchor event's end plus a fixed distance. A pass takes sixteen events at a time
for the stretch they enter with (`asm_relax_pass`): masked loads, one gather
of the branch targets' anchors, and compares that say which branch grows, which
alignment pads differently and which LEB128 is due a size. The events before
the first that changes move by one masked store, and none when the stretch is
zero; that event alone is a scalar step, as it changes the stretch the rest
see. A LEB128's value is where the last pass left its labels, so its size is
known before the pass: `asm_relax_lebs` reads, eight at a time, the ones with a
label that moved, and a pass changes those whose size is due. A section whose
last pass changed nothing isn't passed again; one without branches is passed
from its first due LEB128; one of LEB128s alone that nothing reads a place of,
a debug section, only takes the due sizes (`asm_relax_loose`). Fragment offsets
are written once, after the passes, by a running sum.

On the 9700X ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/assembler-layout-3429-2026-12-07)),
layout of sqlite3 by `gcc -O2` takes 20.7 ms where the pass over 32-byte event
records took 43.3 ms, and the same file with `-g`, whose debug sections hold
846,098 LEB128s, 0.17 s where reading every LEB128's expression in every pass
took 4.16 s (GNU as takes 1.03 s for the whole file, this assembler 1.11 s,
where it took 5.07 s). The final check validates only the records that changed
since matching, a branch's and a scan's: `x86_match` validated the others. The
first addresses and the final offsets stay scalar running sums: each reaches
its fragments through `fragment_order`, and sixteen at a time by a prefix
network was 0.1% to 3.8% slower on every input (#2924). An earlier version that
skipped events whose distances a pass doesn't change visited 15 times fewer
events but took as long, so it isn't kept. A LEB128 that bounces across an
alignment, which GNU as pads to break, is refused once the passes exceed one
per branch and nine per LEB128. Rel8-only branches are range-checked against
the final layout.
There is no implicit expansion that changes flags or registers.

## Tests and measurements

`test-assembler [--cross-check] [--keep] [--seed N] [--fuzz N]` folds token
streams, diagnostics, ELF output, matches and inline code into a digest, which
with the default seed and fuzz count must be the one recorded where the scalar
paths gave the same outputs (#2924). It checks valid
batches of 0..65 instructions at all 64 source misalignments, malformed text
and binary bytes, and both ends of protected pages for lengths 0..1099.
Fixtures cover immediate/operand boundaries, section changes, expressions,
labels, relocation addends, branch growth across data/alignment and failures,
the defects of #235, and code padding of every length to 135 bytes after an
instruction and after data, which the cross-check compares with GNU as byte
for byte when GNU as pads as binutils 2.47 does (2.42 orders its long NOPs
differently; the test says so and keeps its known-byte padding checks).
The tokens' columns have fixtures of their own: made sources whose words name
registers of every class, none, or are too long to, in every mix with
punctuation, check each token's cached register and kind
(`asm_test_register_cache`); and an operand with commas inside its delimiters,
one 70 delimiters deep and the delimiters' errors, after 0 to 140 tokens of
other statements, with made streams of kinds, nested to 512 delimiters deep,
whose marks the maker knows (`asm_test_token_marks`).
The cross-check compares section bytes/properties, symbols and relocations
with GNU as using the existing object comparator, and links/runs the examples.
Different ELF file layouts, GNU as's relocation order and automatic stack notes are normalized. Existing
independent encoder/GNU-as tests remain required.
The `.S` fixtures compare both complete driver paths, independently preprocess
with Clang's assembler-with-preprocessor mode, compare objects with GNU as,
and check included-source diagnostics and preservation of existing output
when assembly fails. Without external tools, the test also preprocesses pastes
and 20,000 pp-numbers that `$` splits into five tokens each through both
kernels, and reads assembly from a pipe.

The round trip (`assembler_round_trip_test.c`, #1134) is the syntax's coverage
test, which grows with the form table: every form an index of every feature
holds but branches (whose destinations are labels) and embedded rounding, as
four random records each of the encoder tests' generator, printed in Intel
syntax by their GNU as printer without its pseudo-prefixes and in AT&T syntax by
the test's own printer (reversed operands, `%`, `$`, `*` for an indirect
branch, the destination's `{%kN}{z}` last, a suffix where the operands leave
the width open, and GNU as's AT&T names). Each line must assemble into one
record (which goes into the digest), both syntaxes into the same bytes, and that
record must be the
original instruction: its mnemonic, its operands in Intel order (the
immediate's value at the operation's width), its decorations and broadcast, and
the matcher's choice among its encodings (no higher rank, and of the original's
rank no longer). With `--cross-check`, GNU as assembles two records of every
form in both syntaxes, each in a 16-byte slot filled with `int3`, and its bytes
must be the matcher's, but where GNU as would choose another encoding of the
same instruction (`x86_assembler_prefers_another_form`), which is counted. The
sources enable MPX (`.arch .mpx`), whose `bnd` prefix binutils 2.46 and 2.47 take
only so. On binutils 2.42 that was 16,314 of 16,316 lines the same and 2 counted
(GNU as's imm8 form of `add $49,%ax`, in each syntax), which the matcher takes
since #1115. With #1115's x87 forms, 4,119 forms round-trip, and on binutils
2.42 16,474 of 16,476 lines were the same and 2 counted: GNU as's two-byte VEX
form of `vmovss` between registers (`asm_round_trip_gnu_prefers`, #147's: the
round trip's lines have no `{load}`), in each syntax; the report names them. The
issue's 47 inline-assembly instructions and #1115's are fixtures of their own,
compared with GNU as too, beside each diagnostic's message and name and the
encoding choices above.

The matcher tests also fold the selection into the digest on every admitted
catalogue row with 64 operand variations, and check each match's length and
bytes against the validated encoder: range limits,
symbols, invalid registers, implicit accumulators with inconsistent class/width,
memory widths, broadcasts and decorations. Register classification checks every
two-byte key, every mixed-case three-letter key, and all case combinations of
numbered/suffixed spellings, including leading zeroes and register limits. Decimal tests replace every digit
position with all 256 byte values at lengths 0..8 and all partial batch widths,
checking both values and untouched inactive stores against the scalar grammar.
Another 576 inputs place every RIP case spelling in either operand position,
after 0..17 valid rows and with or without a later malformed directive. They
check the exact diagnostic and byte location across the 16-row batch boundary:
the cache recognizes RIP for addresses, but the simple batch must leave a
standalone RIP operand to the full parser.

```sh
./build/compiler benchmark-assembler --external
./build/compiler benchmark-assembler --workload registers
./build/compiler benchmark-assembler --workload simd
./build/compiler benchmark-assembler --workload att
./build/compiler benchmark-assembler --input /path/to/compiler-output.s --external
```

Run each separately under the 9700X lock with `taskset -c 2`. The default
workload has 256 generated functions, including branches, memory, alignment,
external references and section changes. These are controlled synthetic
workloads, not a compatibility corpus. `--functions 1..2048` changes size.
There are 21 samples after a warmup; output is checked outside the
timed interval. Phase medians and whole-run medians are reported independently.
`--input` reads a counted source once before timing, so the same phase/object
measurements can cover frozen compiler output. Its printed function count is
zero (unknown), not an inferred symbol count. The CFI column is a subset of
encode/link time, not an additional phase to add to the total.
Initialization and index/work-arena sizes are included in the report.
`--external` rotates fresh Buster, GNU as and Clang
integrated-assembler processes. They read the same warm `.s` file and overwrite
the same object path. All include startup, input and output I/O; none preprocess
the input. The component benchmark excludes file I/O and reusable initialization,
so its numbers must not be compared directly to those subprocess times.

### 9700X measurements, 2026-10-21

Revision `83291a2a7e96489b714266f04d3429b97f4c6746`, production `build.sh`
(`-O3 -march=native`), Clang 23.1.1, GNU binutils 2.47, Linux 6.18.50-2-lts,
Ryzen 7 9700X, CPU 2. Each command held the shared exclusive lock separately.
The following are 21-pass medians with 256 generated functions:

| Workload | Instructions | Source bytes | Scalar total ms | Vector total ms | Scalar / vector |
| --- | ---: | ---: | ---: | ---: | ---: |
| Mixed Intel | 9,984 | 153,295 | 3.519 | 2.145 | 1.64 |
| Intel registers/immediates | 8,448 | 115,261 | 3.118 | 1.718 | 1.81 |
| AVX-512 masks/broadcasts | 8,448 | 317,029 | 3.684 | 3.384 | 1.09 |
| AT&T | 9,984 | 177,355 | 3.325 | 2.581 | 1.29 |

Mixed Intel phase medians, in milliseconds:

| Path | Lex | Parse | Match | Layout | Encode/link | Object |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Scalar | 0.107 | 1.373 | 1.584 | 0.167 | 0.276 | 0.010 |
| Vector | 0.052 | 0.864 | 0.968 | 0.167 | 0.082 | 0.010 |

The mixed run's one-time encoder/index initialization was 0.939 ms. Its index
used 401,928 bytes, work arena 16,816,496 bytes and ELF output 99,760 bytes.
Work-arena usage is allocated space, not total RSS: source/reference buffers,
shared encoder tables and unused virtual arena reservations are separate.
Register, SIMD and AT&T work arenas used 13,039,928, 28,538,736 and 20,633,968
bytes respectively. Memory remains a useful optimization target.

The common Intel batch parser reduces register/immediate parsing from 1.162
to 0.523 ms. Decorated SIMD still uses the exact grammar (2.230 ms scalar,
2.302 ms vector), as does AT&T (1.291 versus 1.292 ms). Those are measured
remaining costs, not claims that these grammars cannot be vectorized. Layout
also remains essentially equal at these sizes; ordered symbol/fragment work
and frequent alignment boundaries limit the benefit of its prefix scans.

For the mixed input, fresh-process medians were 4.222 ms Buster vector,
5.436 ms Buster scalar, 4.772 ms GNU as and 12.872 ms Clang integrated assembler.
These include the same warm input/output file boundary and each tool's startup;
Clang's driver cost is included. This is one synthetic workload, not a general
assembler throughput ranking or a `.S` preprocessing measurement.

Back-to-back vector mixed runs measured 2.111 ms; runs following 100 ms of
scalar assembly measured 2.121 ms. This experiment showed no large transition
penalty on this workload; it does not establish that Zen 5 transition state is
irrelevant for other workloads.

For attribution, a separate 2,048-function vector benchmark (79,872 instructions
per assembly) under `perf stat` recorded 2,475,482,186 cycles, 11,880,699,707
instructions, 2,092,414,844 branches, 3,286,114 branch misses and 6,583,238 cache
misses over the entire 0.447 s benchmark process. These counts include its
initialization, warmups and output checks, rather than just a timed kernel.
At 999 Hz, a separate profile collected 415 samples with none lost: approximately
25% were in `asm_assemble` (including inlined matching/layout), 16% in
`asm_parse`, 11% in `encode_one`, and 24% combined in `instruction_is_valid`,
`mode_register_is_valid` and `template_checks`. Candidate validation and scalar
length encoding are visible remaining costs. The generated lexer code contains
masked ZMM byte comparisons and register-form `vpcompressd`; source intrinsics
were not optimized into a scalar byte loop.

The implementation is original; the syntax references are the GNU assembler's
[x86 syntax](https://sourceware.org/binutils/docs/as/i386_002dVariations.html),
[expressions](https://sourceware.org/binutils/docs/as/Expressions.html) and
[alignment](https://sourceware.org/binutils/docs/as/Align.html) documentation.
No GNU implementation code was imported.

### Parser and matcher optimization, 2026-10-22 (#234)

The baseline is `7c291ed22e2993b53f0bd2a9202b9e1c32f779e0`: main's decoder
implementation plus the unchanged assembler fixes from PR #237 at `b7db5bf`.
The optimized code is `c13f5a6d013375922daeeeaab39654ed4ad1d5e4`. Both use the
same production build and benchmark on the 9700X above, CPU 2, with a separate
exclusive lock for every command. The baseline was rebuilt in an isolated
directory from its exact tracked revision. The following SHA-256 values identify
the two immutable executables used for that experiment's repeats:

| Executable | SHA-256 |
| --- | --- |
| Baseline | `8a6d0c5cc28bf060d1be15f34c1c46967bf1f8531663467d84ed848add43ab58` |
| Optimized | `6badd67c1b52dfb81a032b526acaf70299c2207071f2701698c2c45aa56f9304` |

Each entry below is the median of three independent process medians, each of
21 interleaved passes. Brackets give the range of those three medians; they
are not confidence intervals. All retained processes are included, including
the slower register-workload sample. Workloads and instruction counts are the
same as the preceding table.

| Workload | Baseline vector ms [range] | Optimized vector ms [range] | Less total time |
| --- | ---: | ---: | ---: |
| Mixed Intel | 2.209 [2.190, 2.218] | 1.528 [1.512, 1.556] | 30.8% |
| Intel registers/immediates | 1.743 [1.742, 1.786] | 1.266 [1.247, 1.546] | 27.4% |
| AVX-512 masks/broadcasts | 3.580 [3.450, 3.743] | 1.793 [1.788, 1.799] | 49.9% |
| AT&T | 2.703 [2.697, 2.723] | 1.685 [1.682, 1.708] | 37.7% |

The repeated vector phase medians show where the changes pay:

| Workload | Parse baseline / optimized ms | Match baseline / optimized ms |
| --- | ---: | ---: |
| Mixed Intel | 0.902 / 0.522 | 0.985 / 0.681 |
| Intel registers/immediates | 0.539 / 0.306 | 0.853 / 0.586 |
| AVX-512 masks/broadcasts | 2.487 / 0.864 | 0.579 / 0.418 |
| AT&T | 1.398 / 0.671 | 0.962 / 0.676 |

Layout, encoding/linking and object construction are essentially unchanged.
The scalar reference totals were 3.778 to 3.878 ms for mixed Intel (+2.6%),
3.273 to 3.367 ms for registers (+2.9%), 3.902 to 3.697 ms for SIMD (-5.3%),
and 3.467 to 3.488 ms for AT&T (+0.6%). Its semantic matching and validating
encoder calls remain independent; the default-path improvement is not a claim
that every scalar workload improved.

Separate `--only vector` runs, again three processes per cell, distinguish
sustained work from work immediately following 100 ms of scalar assembly
(`--only` and `--after-scalar` were removed with the scalar paths in #2924;
these tables record their measurements as they were):

| Workload/state | Baseline ms [range] | Optimized ms [range] |
| --- | ---: | ---: |
| Mixed, sustained | 2.214 [2.164, 2.244] | 1.511 [1.504, 1.553] |
| Mixed, after scalar | 2.211 [2.208, 2.230] | 1.538 [1.517, 1.558] |
| SIMD, sustained | 3.536 [3.522, 3.626] | 1.834 [1.793, 1.854] |
| SIMD, after scalar | 3.610 [3.587, 3.627] | 1.789 [1.784, 1.870] |

The gain survives both states; these samples do not show a consistent large
transition penalty. Fresh-process mixed assembly also improves, with startup
and file I/O included. These are three independent `--external` processes,
each rotating 21 samples of every tool:

| Tool | Baseline experiment ms [range] | Optimized experiment ms [range] |
| --- | ---: | ---: |
| Buster vector | 4.294 [4.273, 4.295] | 3.569 [3.552, 3.581] |
| Buster scalar | 5.647 [5.642, 5.653] | 5.732 [5.710, 5.762] |
| GNU as | 4.815 [4.792, 4.857] | 4.816 [4.799, 4.818] |
| Clang integrated assembler | 12.383 [12.373, 12.421] | 12.380 [12.346, 12.529] |

This is a 16.9% reduction in Buster's complete vector command time on the
mixed synthetic workload. It is not a general assembler ranking or a `.S`
preprocessing result. Repeated mixed initialization medians were 0.734 ms
baseline and 0.715 ms optimized, with overlapping ranges. The matcher index
grows from 376,872 to 419,496 bytes (+42,624); cached register descriptors use
existing token storage. Work arenas and output sizes are unchanged. Index size
is not total RSS or the encoder's shared table storage.

The production candidate passed 360,077 checks with GNU-as cross-checks.
An `-O1 -fsanitize=address,undefined -fno-omit-frame-pointer` build passed
396,161 checks with `--cross-check --fuzz 20000 --seed 7`, leak detection and
undefined-behavior failures enabled, with no sanitizer diagnostics. That
executable's SHA-256 is
`a7b492a39d051edfb0494dc9a43d2856903308513f285656fbdd189d6077c90b`.
The call-graph check found no cycles across 18 translation units and 6,630
functions. Independent review found an implicit-accumulator class/width
mismatch in the vector prefilter; it was corrected and added to the direct
matcher tests before these final builds and measurements.

Generated code inspection confirms register-form ZMM `vpermw` table lookups
in `asm_assemble` and ZMM `vpmaddubsw`/`vpmaddwd` decimal reductions in
`asm_parse`. A separate 9,999 Hz cycle profile of the 2,048-function vector
benchmark collected about 3,000 samples with none lost: `asm_assemble` 23.81%,
`x86_match` 13.32%, `asm_parse` 11.79%, `encode_one` 10.32%, and validation
helpers 16.11% combined. These are whole-process samples, including setup and
checks. Candidate construction/validation, ordered grammar and layout remain
substantial costs; the results do not establish a throughput ceiling.

A separate pair of `perf stat` runs on the same 2,048-function workload
recorded 2,614,092,053 to 1,932,733,889 user cycles, 11,985,796,733 to
9,114,257,064 instructions, 2,126,225,601 to 1,423,351,515 branches and
3,239,703 to 1,030,654 branch misses, baseline to optimized. Counters ran
100% of the enabled time. These whole-process counts include initialization,
warmups, validation and the 21 passes; they are attribution evidence, not
per-instruction kernel counters or a substitute for the repeated timings.

### Final register syntax and diagnostic validation, 2026-10-22

The final PR #237 fixes add case-insensitive register names, canonical register
numbers, register-expression diagnostics and unary-plus address terms. Revision
`2e36d2b6b9603fed5872dd2cfad4259bdb439181` preserves those rules in the scalar
grammar and the vector cache. The latter folds ASCII letters in parallel and
rejects noncanonical numbers such as `r08` and `xmm00`. RIP's cache entry remains
available for addresses, while a vector class mask excludes it from standalone
operand batches. This preserves the parser's diagnostic location and source-order
error reporting, including when a later directive is also invalid.

Both production and `-O1 -fsanitize=address,undefined -fno-omit-frame-pointer`
builds passed 1,909,405 checks on the 9700X with
`test-assembler --cross-check --fuzz 20000 --seed 7`. This includes the 576 RIP
inputs above, GNU-as cross-checks, executable and `.S` fixtures, guarded memory,
and exhaustive register/decimal tests. The sanitized run enabled leak detection
and stopped on undefined behavior; no sanitizer diagnostics occurred. Every
build and test held the shared lock separately. A focused follow-up review
found no other cached register class bypassing a parse-time restriction in the
Intel simple batch.

The full [9700X CI run](https://github.com/buster14a/buster/actions/runs/39755230518)
also passed for this head, including 1,873,321 assembler checks with seed 1 and
2,000 fuzz cases. Its call-graph check found no cycles across 18 translation
units and 6,860 functions. The combined disassembler/GNU-tool tests passed too.
CI tested merge `52d8d53d3a15b86107616abd1a550acd4f347f1e`, combining this
head with main `9713624349981908171fae1eb73d0d2bf05e351e`.

| Executable at `2e36d2b` | SHA-256 |
| --- | --- |
| Production | `0ad5957568379c99aa4f63e86bacc0ca5a1f08fa7c0482a10d9f5aedd60d4eec` |
| ASan/UBSan | `6313e295ce88a4ce85ec1bccdca2aef39835970ea67675606ce5929ea6756320` |

Inspection of that exact production executable confirms ZMM `vpermw` register
table lookups and masked byte case folding in `asm_assemble`. `asm_parse`
contains the register-class mask that excludes standalone RIP, followed by
ZMM `vpmaddubsw` and `vpmaddwd` decimal reductions. `x86_match` uses masked
ZMM column loads and comparisons for its candidate prefilter. The executable
copied back for inspection has the same SHA-256 as the frozen benchmark candidate.

### Measurements after the final syntax fixes, 2026-10-22

The following comparison includes the final register rules and RIP diagnostic
fix. Its baseline is main `50350966fe85a88947457d7ce765d1c2b70c9148`, with
production executable SHA-256
`2bb8107d0def189496b920c318941c2b5aaeb0cbc97636b7433b54442768588d`.
The candidate is the production `2e36d2b` executable identified above. Both
are isolated builds, frozen before measurement, using the same benchmark
source (SHA-256
`64dcd006393830127191ddbdd589d28d960f84f5a7037043730f4226dba5f102`).
The toolchain, host and CPU pinning are the same as above. Every invocation
acquires and releases the shared host lock separately, including between
baseline and candidate; waiting CI and other owners run between invocations.

There are three processes per workload and variant, each with 21 internal
passes. The second round reverses baseline/candidate order. The mixed workload
also runs `--external`; separate `--only vector` runs measure sustained work
and work immediately after `--after-scalar 100` (flags since removed, #2924). Values are medians of the
three process medians, with their full ranges in brackets; no samples are
discarded. Input sizes and instruction counts match the earlier tables.

| Workload | Baseline vector ms [range] | Optimized vector ms [range] | Less total time |
| --- | ---: | ---: | ---: |
| Mixed Intel | 2.227 [2.220, 2.244] | 1.527 [1.526, 1.545] | 31.4% |
| Intel registers/immediates | 1.793 [1.780, 1.810] | 1.256 [1.254, 1.265] | 29.9% |
| AVX-512 masks/broadcasts | 3.568 [3.493, 3.637] | 1.823 [1.806, 1.885] | 48.9% |
| AT&T | 2.644 [2.631, 2.767] | 1.697 [1.696, 1.704] | 35.8% |

The optimized totals are 152.9, 148.7, 215.8 and 170.0 ns per instruction,
respectively. The reductions exceed the observed process ranges for every
workload. The repeated phase medians attribute the gains to parsing and
matching:

| Workload | Parse baseline / optimized ms | Match baseline / optimized ms |
| --- | ---: | ---: |
| Mixed Intel | 0.921 / 0.528 | 0.980 / 0.673 |
| Intel registers/immediates | 0.561 / 0.310 | 0.866 / 0.590 |
| AVX-512 masks/broadcasts | 2.474 / 0.887 | 0.580 / 0.419 |
| AT&T | 1.339 / 0.681 | 0.965 / 0.677 |

The independent scalar reference has modestly higher medians, so these gains
apply to the default vector path:

| Workload | Baseline scalar ms [range] | Optimized scalar ms [range] | More total time |
| --- | ---: | ---: | ---: |
| Mixed Intel | 3.834 [3.751, 3.856] | 3.998 [3.905, 4.000] | 4.3% |
| Intel registers/immediates | 3.327 [3.259, 3.354] | 3.385 [3.351, 3.422] | 1.7% |
| AVX-512 masks/broadcasts | 3.874 [3.805, 3.907] | 3.917 [3.863, 3.919] | 1.1% |
| AT&T | 3.418 [3.418, 3.550] | 3.519 [3.519, 3.534] | 3.0% |

The corrected candidate also retains the gain in both vector states:

| Workload/state | Baseline ms [range] | Optimized ms [range] |
| --- | ---: | ---: |
| Mixed, sustained | 2.214 [2.195, 2.266] | 1.547 [1.516, 1.563] |
| Mixed, after scalar | 2.258 [2.237, 2.263] | 1.534 [1.523, 1.574] |
| SIMD, sustained | 3.525 [3.522, 3.621] | 1.815 [1.806, 1.873] |
| SIMD, after scalar | 3.613 [3.474, 3.650] | 1.815 [1.810, 1.824] |

The complete mixed-input command includes startup and file I/O:

| Tool | Baseline experiment ms [range] | Optimized experiment ms [range] |
| --- | ---: | ---: |
| Buster vector | 4.317 [4.294, 4.323] | 3.565 [3.530, 3.588] |
| Buster scalar | 5.558 [5.551, 5.621] | 5.772 [5.743, 5.798] |
| GNU as | 4.821 [4.794, 4.829] | 4.815 [4.772, 4.849] |
| Clang integrated assembler | 12.247 [12.228, 12.673] | 12.460 [12.339, 12.774] |

The corrected vector command uses 17.4% less time. The external tools are
controls run alongside each experiment, not changed implementations. These
synthetic `.s` inputs do not measure `.S` preprocessing or general compatibility.
Mixed initialization is 0.860 ms [0.788, 0.868] baseline and 0.870 ms
[0.785, 0.906] optimized, with overlapping ranges. The matcher index remains
376,872 versus 419,496 bytes; token storage, work arenas and output sizes are
unchanged. The earlier source-pinned hardware counters describe the original
optimization experiment, not new counter measurements of this corrected binary.

### Main integration check, 2026-10-22

Revision `1034885a8e4090e42049e833e484b22bce7f0152` integrates the corrected
candidate with main `d9ee4394a758fc8d897ff4d70ea5b36571584ae0`. The assembler,
matcher, assembler tests and benchmark sources are unchanged; main adds other
translation-unit content and build inputs. The separately locked production
build has SHA-256
`374aa01093e1b9b47d133b224cba301eabfdd335d54b62cb655ab1a5ef2c3092`.

Following the [profiling guide](profiling.md), a further 18 invocations check
the integration: three processes each for mixed input with `--external` and
SIMD input, plus three per mixed/SIMD and sustained/after-scalar cell (the
`--after-scalar` flag since removed, #2924). Each
process uses 21 passes, CPU 2 and its own lock. The middle round reverses the
workload order. This is a focused comparison with the frozen corrected
candidate; it does not rerun registers or AT&T or replace the controlled
baseline comparison above.

| Case | Corrected candidate ms [range] | Integrated ms [range] |
| --- | ---: | ---: |
| Mixed, interleaved | 1.527 [1.526, 1.545] | 1.530 [1.526, 1.542] |
| SIMD, interleaved | 1.823 [1.806, 1.885] | 1.839 [1.818, 1.898] |
| Mixed, sustained | 1.547 [1.516, 1.563] | 1.546 [1.531, 1.555] |
| Mixed, after scalar | 1.534 [1.523, 1.574] | 1.543 [1.532, 1.569] |
| SIMD, sustained | 1.815 [1.806, 1.873] | 1.803 [1.803, 1.806] |
| SIMD, after scalar | 1.815 [1.810, 1.824] | 1.881 [1.871, 1.884] |

The mixed command is 3.568 ms [3.540, 3.578], against the corrected candidate's
3.565 ms [3.530, 3.588]. The integrated scalar medians are 3.919 ms
[3.895, 3.928] for mixed input and 3.876 ms [3.809, 3.929] for SIMD input.
The vector gains remain, but integration is not free in every state: SIMD
after scalar work takes 3.6% more time, with non-overlapping process ranges.
These runs establish the observed difference, not its cause. The other vector
ranges overlap or touch. This check covers the named integration revision;
it is not a measurement of subsequent main changes.

## Boundary audit #298

Audit pin: `42630114aeb0553c3e2fabfd7fe9bc84b0ce6126`;
[scope and evidence](simd-boundary-audit.md). Sources:
[frontend](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/assembler.c#L4)
and [I/O/object consumer](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/assembler_driver.c#L4).
Assembly is a real alternative producer of encoder records and Link data and
must remain in the shared-interface inventory.

| Producer → consumer | Contract |
| --- | --- |
| Counted assembly bytes → `asm_lex` → statements/operands | `AsmToken` is four u32 fields: start/end/kind/reserved. Vector register classification caches its bounded result in reserved; source spans remain for diagnostics. |
| `.S` preprocessing → printed assembly bytes → assembly lexer | Uses the PP assembly mode and spacing rules. This materialized text handoff is real; it is not C parser token conversion. |
| Statements/expressions → shared `x86_match` → fragments/records | Symbols and relative expressions retain identity/addends. Public input rejects unsupported forms and validates records before trusted encoding. |
| Fragments/labels/alignment → GNU-order layout → encoding/Link | Variable fragment counts and final offsets; branches promote in GNU as's pass order, alignment is recalculated. `asm_object` passes the shared Link to object preparation/building. |

The public source is bounded by its 32-bit offsets and four token lookahead
records (`UINT32_MAX - 4` bytes); the driver can read streams and keeps its own
terminator, while reusable `asm_assemble` takes a counted slice.
Caller arenas own tokens, fragments, symbols, emitted bytes and Link, and must
outlive object construction. Logical counts, allocated capacities and section
size limits (256 MiB) are distinct. Internal vector operations remain bounded;
spare arena space is not public readable padding. Failure returns diagnostics
rather than sending an invalid record to the unchecked encoder.

A logical assembly unit/section contains ordered directives, labels and
alignment, so sorting instructions or independently sizing arbitrary fragments
is invalid. Layout terminates because branches only grow (LEB128s are bounded)
and checks rel8-only
instructions after final placement. This differs from C `size_branches`, whose
record order is fixed and has no assembly alignment fragments; replacing one
with the other would lose a real dependency.

Disposition: retain shared form matching, cached register classification and
direct Link output. `.S` text materialization and per-fragment layout are
candidates only with producer + PP printing + lex/match/layout + object costs;
a faster matcher alone cannot justify another token representation.
`test-assembler --cross-check` checks bytes against GNU as's and execution;
`benchmark-assembler` includes its documented phase/initialization/memory costs.
The #233 compatibility corpus checks compiler-generated assembly through the
same real producer/writer boundary, including exceptional syntax, capacities
and output order.

## Compiler-output compatibility corpus (#233)

`examples/assembler/compiler-corpus.c` and its independent caller are original
fixtures. `test-assembler --cross-check` invokes GCC and Clang at O0/O2, in
AT&T/Intel syntax, with ordinary and separate function/data sections: 16 cases.
It targets baseline x86-64, disables CET and PIC/PIE for this corpus, and asks
Clang for GNU-compatible spelling with `-fno-integrated-as`. LLVM-only address
significance annotations have separate acceptance/refusal fixtures.

Every case requires GNU-as section properties/bytes/symbol/relocation
comparison and successful execution of both objects (ours and GNU as's) linked
to independently calculated results. The unwind callback
must identify both the assembled `corpus_call` and the caller's `main` by
`_Unwind_GetRegionStart`, as well as reach the expected frame depth. GNU
relocation records are sorted by offset using the existing importer sorter;
only the GNU copy's record order is normalized, never relocation meaning or
section bytes. `--keep` retains every generated source and object; a failing
case is retained regardless of that option.

Focused independent GNU-as fixtures additionally cover all expression operator
pairs, AT&T extension/conversion aliases, uppercase Intel operands, parenthesized
register addresses, constant reassignment, quoted names, local symbols,
same/cross-section branches, unsigned whole-width immediates, narrow LEA and CFI.
CFI cases exercise common/different CIEs, simple/signal frames, saved-state
transitions, signed/extended offsets/registers and all advance-location widths,
including a relaxed branch and alignment before a rule. A native command check
links and executes a 32-bit LEA against an address at `0x80000000`.

## Whole-program corpus (#1115)

`test-assembler --cross-check` also assembles GCC's and Clang's `-S` output of
ordinary C programs, as #1115 suggested, so that a gap of their output is a
named failure here rather than one a user meets. The programs are original
(`examples/assembler/program-*.c`, `assembler_programs_test.c`):

- `program-floating.c`: float, double and long double arithmetic, conversions
  and comparisons (scalar SSE, its compare predicates, the x87's stack
  registers) and the shifts by one;
- `program-storage.c`: thread-local variables of every TLS model, with threads
  (local-exec by default, initial-exec and general-dynamic by `tls_model`,
  which GCC follows, general- and local-dynamic with `-fPIC`), tentative
  definitions (`.comm` under `-fcommon`) and static zero-initialized storage
  (GCC's `.local` and `.comm`);
- `program-strings.c`: narrow and wide string literals (merged strings of 1-, 2-
  and 4-byte characters) and stdio;
- `program-switch.c`: dense switches, which GCC and Clang compile at `-O2` to
  jump tables of label differences across sections;
- `program-gather.c`: a table read through an index of each width, which clang
  compiles at `-O3 -march=x86-64-v4` to AVX-512's gathers.

GCC and Clang (Clang with `-fno-integrated-as`, as in the corpus above) compile
each at `-O0`, `-O2`, `-O2 -fPIC`, `-O3 -march=x86-64-v4`, `-O0` and `-O2`
with `-g`, `-O2 -g3`, and `-O2 -g -fno-asynchronous-unwind-tables` (whose CFI is
`.debug_frame`), in AT&T and Intel syntax, with `-fcf-protection=none` and
`-fcommon`: 160 sources. Every variant names its `-march` (`x86-64` but for
`-O3`), its debug information (`-g0`, `-g` or `-g3`) and `-fPIE` or `-fPIC`: a
compiler's defaults may be others (Ubuntu 26.04's GCC 15 writes AVX's
instructions at `-O2` without one). Each source must
assemble by both paths into the same object, by the `assemble` command too (with
the variant's `-march`), and that object must have GNU as's sections, symbols
and relocations (the comparator above). The program linked from it (by the
compiler that wrote it, with `-pthread`) must then print what the program
linked from GNU as's object prints, and succeed. The programs check their own
exactly representable results too. The x86-64-v4 programs run where the host
has every feature of x86-64-v4 (its whole parsed target, not only AVX-512 F, BW,
DQ and VL: clang's code for it takes FMA); elsewhere their objects are still
compared.

Where GNU as pads code unlike binutils 2.47 (2.42 orders its long NOPs
otherwise; `asm_test_gas_pads_like_2_47`), GNU as's code padding is taken as
ours before the comparison. The source is assembled again with its code
sections' alignment filled with `int3`, and the bytes where that object has
`0xcc` and ours doesn't are padding. Only those are copied into GNU as's object,
and every other byte, section, symbol and relocation is compared as on 2.47.
The programs' runs are compared on either.

The first corpus runs found three gaps beyond the issue's, which are fixed:

- GCC's `.set .LC4,.LC11+4`, a constant pool's alias (above);
- the 16-bit accumulator forms, which GNU as doesn't take where the imm8 form is
  as long (above);
- GCC 15's `.base64` (above), which it writes where GNU as takes it.

The `-g` variants' DWARF is the compilers' but for what they leave to the
assembler: the line table of their `.loc`s, GCC's view numbers, and TLS
variables' `.quad x@dtpoff` (DTPOFF64, above). Each matches GNU as's byte for
byte ("Line table" above).

Syntax and encoding rules are checked against the
[GNU assembler manual](https://sourceware.org/binutils/docs/as/), including its
[section](https://sourceware.org/binutils/docs/as/Section.html) and
[CFI](https://sourceware.org/binutils/docs/as/CFI-directives.html) descriptions.
The compiler-output corpus establishes its stated boundary; it does not imply
support for every instruction, assembler extension or CFI augmentation.

### Section-group regression coverage (#1268)

`assembler_groups_test.c` checks group headers and
signature bindings, duplicate `.debug_macro` sections, group relocation
membership, mergeable strings, TLS zero-fill, empty sections and malformed
group metadata. Ninety-six same-name groups exercise hash-table growth and
reopening. With `--cross-check`, GNU as supplies the independent object oracle;
two different COMDAT implementations with associated data and relocations are
linked and executed in both input orders. The program corpus's `-g3` variant
exercises GCC's real macro-information groups in both assembly syntaxes.
