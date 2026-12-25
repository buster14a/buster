# The Buster language

This is a design. No compiler for it exists. It comes from the experimental language of
[buster-legacy](https://github.com/buster14a/buster-legacy) (`.bbb` files), shaped anew around one goal: throughput.

**Status.** L0 finds out whether the language is worth building.
[#6430](https://github.com/buster14a/buster/issues/6430) has its steps, gates and state. Until L0's report, no code for
it enters this repository, and the scope in `README.md` and `AGENTS.md` stays as it is.

**Whose decisions these are.** The owner's, of 24 and 25 December 2026, unless a sentence says *proposed*.

**What is measured and what isn't.** *Measured* means a record from the Ryzen 7 9700X. *Counted* means a token census of
buster's own C, 521,571 lines at `affc7f112`
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/language-l0-2026-12-25)).
*Estimate* means worked out from operation counts and not run.

## In brief

- **The compiler is as fast as SIMD allows,** on one Zen 5 core first, then on several, then perhaps on a GPU. The rules
  of the language are chosen for that.
- **A statement fits in one register, and a name fits in one byte.** So a kernel can parse and type 64 tokens at a time.
- **Programs run at SIMD speed because they are written that way:** `foreach`, whole-array operations, blocks of lanes
  and single instructions. The same kernel can run on one core, on all cores or on a GPU.
- **A signature says everything a caller needs.** So every body compiles on its own.
- **Data holds no pointers,** only 32-bit handles and ranges. Tables can be copied to a file or a GPU as they are.
- **Races, wrong indices and stale slices are errors,** most of them while compiling.
- **Text and picture are two views of one program.** The picture comes later.

## A first look

```text
type Kind = enum u8
{
    name,
    number,
    mark,
}

type Token = struct
{
    kind: Kind,
    start: u32,
}

data is_word: [256]u8 = #run make_word_table();

// Runs while the program is compiled.
code make_word_table : fn () [256]u8
{
    data table: [256]u8 = zero;
    foreach (i in 0 .. 256)
    {
        data c = u8(i);
        data letter = (c >= 'a') & (c <= 'z') | (c >= 'A') & (c <= 'Z');
        data digit = (c >= '0') & (c <= '9');
        table[i] = u8(letter | digit | (c == '_'));
    }
    return table;
}

// Code for one element. The compiler spreads it over all lanes, or over a GPU.
code collect_names : fn (tokens: [..u32]Token, out: mut [..u32]u32) u32
{
    data count: u32 = 0;
    foreach (token, i in tokens)
    {
        if (token.kind == .name)
        {
            out[@claim(mut count, 1)] = i;
        }
    }
    return count;
}

// Code for whole registers. `here` has the lanes that the slice still fills. The others hold 0, and nothing is read for them.
code find_words : fn (text: [..u32]u8, starts: mut [..u32]u32) u32
{
    data count: u32 = 0;
    data last = false;
    for (data at = 0 .. text.count by 64)
    {
        data chunk, here = @load_part(vector[64]u8, text, at);
        data word = (is_word[chunk] != 0) & here;
        data first = word & ~@shift_in(word, last);
        count = @append(mut starts, count, first, at);    // checks once that they fit
        last = word[63];
    }
    return count;
}

code count_words : fn (files: mut Files, arena: mut Arena, path: [..u32]u8) (u32, LoadStatus)
{
    data count: u32 = 0;
    data text, status = read_file(mut files, mut arena, path);
    if (status == .ok)
    {
        data starts = @new(mut arena, u32, text.count);
        count = find_words(text, mut starts);
    }
    return count, status;
}
```

## Why the rules are what they are

Data-parallel passes have lost to a scalar loop on C's function bodies. The records name four causes, and each has a
rule against it here.

| Why they lost on C (measured) | Rule that removes it | buster's C (counted) |
| --- | --- | --- |
| 83 to 188 instructions a token, to work out every meaning it could have ([M1](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-m1-2026-12-12)) | numbers never convert by themselves, one change a statement | 2.3 conversions in 100 operators, in five files |
| 64-token windows only 23 to 47% full | at most 64 tokens a statement | 99.6% of 255,417 statements fit, tables of data apart. Packed whole, function by function, statements fill 80% of the windows |
| operands fetched from L2, 57 to 130 cycles a node ([seven designs](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-ceiling-2026-12-21)) | at most 256 names, 256 fields and 256 literals a function | all but 16 of 10,729 functions fit |
| scopes, control flow and calls left to a serial pass | one meaning for each name in a function | 419 names, in 273 functions, would need another name |

## Text

- **Files** end in `.bbb`. Outside strings and comments they hold ASCII only. Tabs and carriage returns count as blanks
  (*proposed*).
- **A comment** starts with `//` at the start of a line or after a blank, and ends with the line. That holds inside a
  string too, where it is written ` \//`. There are no block comments.
- **A string** is on one line. A quote in it is `\q`, so a quote byte always opens or closes a string. The other escapes
  are `\n`, `\t`, `\r`, `\0`, `\\`, `\/`, `\x41` and `\u{1F600}`.
- **A character** such as `'a'` is a number literal. The byte after the first apostrophe is the character, so `'''` is
  an apostrophe. A quote is `'\q'` (*proposed*).
- **Numbers** are `12`, `1_000`, `0xff`, `0b101`, `0o17`, `1.5` and `1e-3`, without suffixes.
- **A name** has at most 63 bytes.
- **`;` ends a statement,** and a line has at most one. A statement may run over several lines.

Any line can therefore be read without knowing what came before it. That is what several cores and a GPU need. Of 71,714
strings in buster's C, 51 have a blank and `//`, and 2,819 an escaped quote (counted).

## Declarations and modules

Every declaration starts with one of four words, so a scan of token kinds finds them all. Their order doesn't matter.

```text
import lexer = "compiler/lexer";
type NameId = distinct u32;
data window: u32 = 64;
code next : fn (state: mut lexer.State) lexer.Token
{
    ...
}
```

- **A folder is a module.** Its files see each other's names. Another module is imported under a short name.
- **Module-level `data` never changes.** State is passed as `mut`.
- **Words in brackets after a name** add properties, as in `code main[export] : fn [cc(c)] (...)`. `[public]` lets
  importers use a name, `[export]` gives it a symbol in the object file (*proposed*).

## Types

| Type | Written | Notes |
| --- | --- | --- |
| numbers | `u8` to `u64`, `s8` to `s64`, `f32`, `f64`, `bool` | integers wrap |
| enum | `enum u8 { name, number }` | without a base, the smallest unsigned type that holds it (*proposed*) |
| struct | `struct { kind: Kind, start: u32 }` | no pointers or slices inside |
| array | `[64]u8`, `[Kind]u32` | the second has one entry for each `Kind`, and only a `Kind` indexes it |
| slice | `[..u32]Token`, `[..Ref(Node)]Node` | names its index type |
| handle, range | `Ref(Node)`, `Range(u8)` | 32 bits, and two times 32 bits |
| pointer | `&Token` | in locals and parameters only |
| distinct type | `distinct u32` | mixes with nothing else |
| bit set | `set[Flag]` | `.weak in flags`, `flags \| { .hidden }` |
| bit fields | `bits u32 { kind: 5, depth: 3 }` | small numbers packed into one, used by name |
| vector, mask | `vector[64]u8`, `mask[64]` | up to four elements also have `.x` and swizzles such as `a.yzx` |
| matrix | `matrix[4, 4]f32` | |

**Handles.** A `Ref(Node)` is an index into a slice that takes `Ref(Node)` as its index. A `Range(u8)` gives a slice:

```text
type Node = struct
{
    left: Ref(Node),
    right: Ref(Node),
    name: Range(u8),
}

code name_of : fn (nodes: [..Ref(Node)]Node, names: [..Ref(u8)]u8, at: Ref(Node)) [..Ref(u8)]u8 from names
{
    return names[nodes[at].name];
}
```

**This rule changes the most code.** A quarter of the fields in buster's structs hold a pointer, and functions with 80%
of its tokens touch one (counted, by field names).

**Numbers never convert by themselves.** Both sides of an operator have one type. `u64(count)` converts and keeps the
low bits. A literal adapts to what it stands beside, is assigned to, or is passed to. With nothing to adapt to it is
`s32` or `f32`, and in a range `u32` (*proposed*). Small types stay small: `u8 & u8` is a `u8`, with 64 lanes in a
register.

**A local may leave out its type:** `data next = node.next;`. A local without a value is an error. It says `undefined`,
which leaves the memory as it is, or `zero`.

**Columns are still open.** Whether a table is stored field by field is said by a `table` type, by a word on the array
type as in Odin's `#soa`, or by hand as today. L0 writes one program in all three ways, and the owner picks.

## Expressions

| Level | Operators | |
| --- | --- | --- |
| 1 | `*` `/` `%` `<<` `>>` `&` | |
| 2 | `+` `-` `\|` `^` | |
| 3 | `==` `!=` `<` `<=` `>` `>=` | one at a time |
| 4 | `and` `or` | not mixed without parentheses |

- **`and` and `or` stop early.** `&`, `|`, `^` and `!` on bools compute everything, so `(a < b) & (c < d)` has no
  branch.
- **`if (wide) 64 else 16`** is an expression that runs one side. The intrinsic `@select(wide, 64, 16)` computes both.
- **Nothing changes inside an expression.** There is no `++`, and an assignment is a statement.
- **At the limits** (*proposed*): a shift by the width or more gives 0, or the sign for a signed right shift, as in
  [SPMD C](spmd.md#lanes-that-arent-there). The smallest number divided by -1 wraps. A division by zero stops the
  program, as a wrong index does.
- **`@name(...)`** is an intrinsic, and `table[vector]` looks up every lane.

## Statements

```text
data first, status = next(mut state);       // new names
count += 1;                                 // an assignment
flush(mut out);                             // a call
return count, status;

for (data i = 0 .. count by 4) { ... }
loop (at < text.count) { ... }              // while the condition holds
if (a < b) { ... } else if (a == b) { ... } else { ... }

switch (token.kind)
{
    .name, .number => { ... },
    .mark => { ... },
}
```

- **One change a statement.** It makes at most one assignment and at most one call with a `mut` argument. The right side
  is evaluated before the assignment. What the call changes may not appear anywhere else in the statement. So its parts
  can be evaluated in any order: `x = next(mut state) + 1;` is fine, and `x = state.at + next(mut state);` is an error.
- **At most 64 tokens,** its end mark included. A header such as `if (...) {` is a statement of its own, up to its
  brace. What stands in the block counts by itself. In a table of data, which is an array or struct literal given to
  `data`, each element counts by itself (*proposed*).
- **A name means one thing in a function.** It may be declared again in another block, but only with the same type.
  Nothing is shadowed.
- **`switch`** covers every case of an enum or has an `else`, and doesn't fall through. **`defer { ... }`** runs at the
  end of its block. **`break`** and **`continue`** may name a loop (all *proposed*).
- **There is no `goto`.**

## Functions

- **Parameters can only be read,** unless they come in as `mut`. A function without `mut` therefore has no effects.
- **What comes from outside** the program, such as files, a clock or a device, can only be passed as `mut`, also to read
  it. So a function without `mut` gives the same results for the same arguments. An imported C function needs a `mut`
  argument too, unless its declaration says `[pure]`, which is a promise that nobody checks (*proposed*).
- **Running on a GPU asks for more:** no imported functions and no instructions of the CPU. The compiler follows the
  calls to find out (*proposed*).
- **The call says it too:** `next(mut state)`.
- **Several results,** each used, or dropped with `_`. There is no error type: a status is an ordinary enum.
- **`return` anywhere.** An option of the compiler insists on one exit.
- **At most 8 arguments, and in one function 256 names, 256 fields and 256 literals.** Its names are its locals and what
  it uses of its module and imports: functions, types and constants. All size limits are hard errors for now and may be
  relaxed later.
- **Not in version 1:** generics, unions, recursion, function pointers. Handles, ranges, slices and the whole-array
  operations are built in for every type.

**`mut` while developing.** Fast mode accepts code that leaves out `mut`, in signatures and calls, and lists the places.
Release mode refuses it. A fix command writes the missing words into the source.

## Memory

- **An arena is a parameter.** A function that allocates takes `arena: mut Arena`, so a call shows that it may allocate.
  An arena gives out only new memory, so two results from one arena never overlap (*proposed*).
- **Pointers and slices live only in locals, parameters and results.** Nothing stored can point to memory that is gone.
- **A slice remembers where it came from.** Using it after `reset(mut arena)` is an error. The check stays inside one
  function, because a signature says `from` where a returned slice's source isn't clear:
  `code longer : fn (a: [..u32]u8, b: [..u32]u8) [..u32]u8 from a, b`.
- **What comes in as `mut` may not reach the function a second way.** `copy(mut a, a)` is an error. `@split(mut a, at)`
  gives two slices that don't overlap.
- **An index is checked,** in release mode too, unless the compiler sees that it's in range. A loop checks once before
  it starts where it can. On GPU kernels, checks left inside cost 17 to 22%, and well-placed ones nothing
  ([a study of 2026](https://arxiv.org/abs/2606.15991)).

## Parallel code

**`foreach` over elements.** Its rule is SPMD C's [independence rule](spmd.md#independence), checked by the compiler:
nothing that one iteration writes may be read or written by another.

- An array that the body writes is used in one of two ways in that loop: at the iteration's own index, or at slots that
  `@claim` gives out from one counter. `a[i] = a[i - 1]` is an error.
- Exempt are a claim's counter, reductions, a last value, and variables declared in the body.
- Anything else goes into `unchecked { ... }`, where fast mode tests reads and writes while running.

**What crosses iterations gives the serial loop's result,** for any number of lanes, cores or work groups:

- **A claim** returns the counter's first value plus what every earlier iteration claimed. An iteration that doesn't
  reach it claims nothing. A shared atomic counter can't give that order. The compiler uses a prefix sum, over the lanes
  and then over blocks. Where several cores or a GPU share a loop, it counts first and writes after. A body has one
  claim for each counter, outside inner loops.
- **Claims never overlap.** `@claim(mut count, 1)` gives one index. `@claim(mut out, mut count, n)` gives a slice of
  exactly n slots. n is unsigned, and 0 gives an empty slice. A counter that would pass its type's largest value stops
  the program.
- **A reduction** is a sum, a product, `&`, `|`, `^`, a smallest or a largest value. For floats it takes the fastest
  order, so its last bits may differ from the serial loop's and between machines.
- **A last value** is that of the last iteration that sets it.
- **If an iteration fails,** the program stops. With several cores, which one it names may differ from run to run, and
  what others have written by then isn't defined (*proposed*).

**Whole-array operations:** `@compress`, `@expand`, `@scan`, `@sort`, `@join`, grouped sums. Each has a tuned version
for the CPU and for a GPU.

**Blocks of lanes,** in two styles: whole vectors, as in `find_words` above, and one lane at a time, as in CUDA and
shaders:

```text
lanes (64)
{
    if (at + lane < text.count)
    {
        data word = is_word[text[at + lane]] != 0;
        data first = word & !@lane_before(word, last);    // lane 0 takes `last`
        if (first)
        {
            starts[@claim(mut count, 1)] = at + lane;
        }
    }
}
```

**A lane that isn't there** reads nothing, writes nothing, can't fail, and never reaches a result.

**Single instructions,** such as `@x86.vpternlogd(...)`, inside `when (cpu.avx512) { ... }`.

**Programs run on any x86-64.** A function with kernels is compiled once for each instruction set, and the program picks
one set when it starts. The compiler reports each kernel that it couldn't vectorize.

**Where a kernel runs** is said at the call, or by a graph:

```text
data here = collect_names(tokens, mut out);                // this core
data everywhere = run(cores, collect_names(tokens, mut out));  // all cores

graph front_end
{
    tokens = lex(source)       on gpu;
    names  = resolve(tokens)   on gpu, fused with tokens;
    code   = emit(names)       on cores;
}
```

## Parts that L0 doesn't build

**Compile time.** `#run` runs any code while the program is compiled, as in Jai. It may read files, and `add_source`
gives the compiler more text. So a compile goes in waves: what `#run` needs is compiled and run first, on the CPU at
full speed, then the rest. Such code gets its files as `mut` like any other, so the compiler knows what a build has read
(*proposed*). `when (condition) { ... }` picks code by target or setting. *It needs from the tables:* which functions a
`#run` reaches, and a compile that can add declarations later.

**Graphs.** A `graph` has named stages, and arrows where one stage's output is another's input. The compiler places
buffers, copies and waits. *It needs:* a stage's inputs and outputs from its signature alone, which `mut` and the
results give.

**The operating system and C.** System calls directly, as buster's engine makes them. C headers, read by buster's own C
front end: `import vk = c("vulkan/vulkan.h");`. And declarations by hand: `code write[import] : fn [cc(c)] (...)`. A
program without C needs no linker. *It needs:* C's types as Buster's, pointers in structs among them, usable only in
`unchecked` code (*proposed*).

**Release mode.** The same program through an optimizer, first [`buster-wf-opt`](commands/wavefront-optimizer.md)'s IR,
by its [typed operations](wavefront-one-front-end.md#typed-operations). Buster's reader says there: integers wrap, shift
counts and divisors are defined as above, an access has no alias class but what `mut` says. *It needs:* the types and
the operand order that the fast mode computes anyway.

**The picture.** A native window, once real tools compile. One program at four zoom levels: the pipeline with its
measured speed, a stage's lanes with real data, a function's structure, and an expression's nodes. Picture and text are
equal, down to single expressions, and an edit in one shows in the other. *It needs:* nothing lost between text and
tables, comments and places included, and errors that stay inside their statement or function, because an editor works
on code that doesn't compile yet.

**A GPU.** SPIR-V or CUDA code from the per-lane IR of the [SPMD work](spmd.md), and perhaps the compiler itself. L0's
second part answers the last question, if the owner says go.

## How it compiles

**The whole program at once,** to a finished executable or straight into memory. No caches: everything is compiled
again. Each function gets a stable hash, so that a store can be added later if measurements ask for one.

1. **Text.** 64 bytes a step to tokens, names and dictionaries. A function body becomes two bytes a token: its kind, and
   its place in one of the function's three dictionaries, for names, fields and literals. The kind says which one.
2. **Declarations.** Types, constants and signatures, in waves where one needs another.
3. **Bodies.** Each on its own, in windows of up to 64 tokens.
4. **Encoding,** and the executable.

**A window holds whole statements** of one function. Bracket depth is a prefix sum, and the operands of the four levels
come from bit masks. Then come the types, in rounds from the innermost brackets outwards:

- **A name, a field, a literal** has its type in its dictionary, which has up to 256 entries. Looking up one property
  takes one register for 64 entries, two for 128, and four with a selection step for 256. Functions with over 64 names
  hold a third of the tokens (counted), so all three sizes matter.
- **A field access, an index, a call, a conversion** gives a new type: the field's, the element's, the function's
  result, the named one. 89% of field accesses are one step deep (counted).
- **An arithmetic chain** has the type of its first operand that isn't a literal, and the others must match it.
- **A comparison** needs equal types on both sides and gives a bool, or a mask.

**Locals without a written type** are settled before that by a short pass over their first operands, chain by chain,
because types flow from one statement to the next.

**Missing `mut`.** The compiler trusts the signatures first. A body that changes more than its signature says reports
it. The reports spread to the callers level by level, which ends because there is no recursion, and only those functions
are compiled again.

**Errors** are found by the kernels and put into words by a slower pass over the one function (*proposed*).

**Fast mode's code** is simple and fixed by rule: temporaries numbered by operand depth, registers for the most-used
names, one instruction pattern for each operator and type.

### Budget

One 9700X core, for each token:

| | C today, `sqlite3.c` (measured): instructions, mispredicts, cycles | Buster (estimate) |
| --- | --- | --- |
| Text and names, for C also macros | 57.6, 0.33, 26.5 | 20, 0.05, 7 |
| Declarations | 12.2, 0.05, 4.0 | 10, 0.05, 4 |
| Bodies, dictionaries and local types included | 73.8, 0.56, 32.9 | 11, 0.06, 7 |
| Encode and write | 9.7, 0.03, 3.3 | 10, 0.03, 3.3 |
| Start and kernel | 3.6 cycles | 3 cycles |
| **Sum** | **153, 0.96, 70** | **51, 0.19, 24 (18 to 35)** |

C's rows are from [#4961](https://github.com/buster14a/buster/issues/4961). **The estimate can be wrong by a lot:** the
five passes tried on C were budgeted at 20 cycles a body token and took 73.

## L0: is it worth building?

**Three throwaway compilers** for one core subset: functions, locals, numbers, structs, slices, arrays, enums, distinct
types, `if`, loops, `switch`, calls, `foreach`, `when`, and what the language's own lexer needs of lanes and
instructions.

1. **A scalar loop** over the tokens, as the wavefront engine does for C.
2. **Windows,** as above.
3. **Flat tables,** pass by pass in tiles that fit L2, as Co-dfns and Pareas do.

All three emit the engine's own micro-ops (`WfMopOp` in `c_wavefront_base.h`: 8 bytes each, with labels), the same ones
in the same order. The engine's encoder and object writer do the rest. So their objects are equal byte for byte, and
that part costs the same as in the C compiler.

**What they are compared on.** buster's C can't be the yardstick as it is, because most of it touches stored pointers.
At least 938 functions with 51,000 tokens keep their exact meaning. So a first script turns the C into Buster code of
the same shape, whatever it then means, and a second one turns that into C again. The pair has one meaning by
specification, and that is checked.

- **The reference is a small interpreter,** written from the specification alone, slow and plain. The compilers and the
  generated C are each compared with it: results, refusals, failed bounds checks, arithmetic at its limits. So a mistake
  that a compiler and a script share still shows.
- **The generated C spells out Buster's arithmetic.** C computes `u8` and `u16` as `int`, so `(a + b) / 2` with two
  bytes of 200 is 200 there and 72 in Buster. The script narrows where a wider result could show, does signed `+`, `-`,
  `*` and `<<` on the unsigned type, and tests shift counts and divisors. It adds nothing where the result can't differ,
  and it doesn't rely on `-fwrapv`.
- **Both sides write the same kind of output:** a relocatable object with the same functions, symbols and unwind
  entries, from one fresh process on one core.
- **The gate asks whether the language is worth it.** There C counts with the faster of two forms, over all the code:
  the generated C, and the original C of the same functions. Both are already preprocessed, have only the declarations
  they need, and no bounds checks. Buster's side keeps its checks and leaves out every local type it may. The original
  doesn't always mean the same, because it has pointers where Buster has handles. Taking the faster form can only make
  the gate harder for Buster, and longer code is a cost of the language.
- **The matched pair asks what the compiler's design gives:** Buster against the generated C, one meaning, both with the
  same bounds checks. It is reported beside the gate.
- **Every `foreach` gives the serial loop's result:** in 1, 4, 16 and 64 lanes, and later on several cores, with claims
  that some iterations skip, claims of 0 and of n slots, reductions, last values and failing iterations.
- **Fixed by hash before the first timing:** the test code, both scripts, the compilers' revisions, and what an object
  must contain.

**The gates:**

| Gate | Passes if |
| --- | --- |
| Speed | the best of the three is at least 2 times as fast as `buster-wf-cc` |
| Lexer | the language's own lexer runs at most 1.5 times as long as the same lexer in C from clang -O2 |
| Code | on 30 functions that do real work, fast mode's code is on average no slower than `buster-wf-cc`'s, and none is over 1.25 times slower. Over all functions it is at most 10% larger |
| GPU, in the second part | faster than eight Zen 5 cores, measured over the same stages on 100 MB of source, copies included |

## What it takes from other languages

| From | Take | Avoid |
| --- | --- | --- |
| Odin | arrays indexed by an enum, bit sets, bit fields, distinct types, small vectors, `when`. `#soa` and `soa_zip` are models for the open question about columns | an operation that quietly becomes scalar code, as reported of its 32-byte runtime swizzle with AVX2 ([issue](https://github.com/odin-lang/Odin/issues/8199)) |
| Zig | vectors with ordinary operators, `@select`, nothing hidden | shuffles that only take constant indices |
| Rust | array chunks that only one task may write | portable vectors and `std::arch` as two separate worlds |
| CUDA, shaders | group memory, prefix sums and shuffles inside a group | races and barriers left to the programmer |
| LLVM IR, assembly, intrinsics | masks as values, compress, access to every instruction | a new name for each width and type |
| ISPC, buster's SPMD C | shared and per-lane values, claims, the independence rule | |
| Jai, Blood, Rattle | `#run`, `mut` at the call, checks that the compiler proves away | a hidden context |

Ideas may be used, their code may not.

## Open

- **Columns:** a `table` type, a word on the array type, or by hand. L0 shows all three.
- **May `a * b + c` be computed in one step?** It is faster and changes the last bit.
- **Which handle belongs to which table?** Two tables of `Node` both take a `Ref(Node)`.
- **Everything marked *proposed*.**
