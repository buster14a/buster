# Wavefront: the preprocessor

Splices, directives, digraphs, predefined macros, headers and tokens in macros. Part of
[the wavefront guide](wavefront.md), which has the tools, the builds and the gates.

## Splices that cut a token (#5312, #5308)

C17 translation phase 2 deletes every backslash-newline before tokenizing, so `in\⏎t`, `12\⏎34`, `p-\⏎>a`,
`'\⏎A'`, `/\⏎/`, `#def\⏎ine` and a skipped `#endi\⏎f` are one token each. The lexer and the directive scanners
read a splice as a blank, which is right between tokens and costs nothing; only paths that already meet a splice
test whether it joins the bytes around it (`wf_splice_joins`):

- the lexer's rare-special handler at a splice between two tokens (`wf_splice_join_tokens_cold`), and
  `wf_lex_tile` when a round stops at a splice at the tile limit, so that the token before it is still in the round;
- an escaped character constant longer than 4 bytes (`wf_splice_char_cold`);
- a directive whose first 64 bytes hold a backslash before the newline (`wf_handle_directive_slow_cold`), and a
  multi-line `#define` whose name ends at a backslash (`wf_pp_define_full_cold` already removes the body's splices);
  `wf_splice_line_cold` finds the line's splices 64 bytes at a time;
- the flat `#if` evaluator (`wf_if_skip_cmt_cold` refuses a joining splice, and `wf_pp_eval_if_cold` already reads
  the line with its splices removed);
- a skipped group's unmatched directive name with a backslash in its first 8 bytes (`wf_splice_skip_name_cold`);
- a string literal with a newline in it (`wf_lex_string_line_cold`, #5775, #5894; below).

Each check is out of line, and #5312 left the lexer's core loop (`wf_lex_tile_core`) unchanged. On the 9700X `sqlite3.c`
(581 splices, none joining) and the gated corpora compile to the same bytes, and LEX reads the same cycles as on `main`
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5312-splice-token-2026-12-17)).

A splice that joins gets its logical line rewritten in place (`wf_splice_rewrite_cold`, scalar): each splice inside
a token moves to that token's end, and one between a directive's `#` and the end of its name moves in front of the
`#`. The line keeps its length and every newline, so later lines keep their numbers, a token after the joined one
keeps the physical line clang gives `__LINE__`, and every handler sees an unbroken `#name`. A read-only mapped
source is made writable first (`MAP_PRIVATE`). A file without a joining splice is never written. #5293's continuation lines in
skipped groups are not covered. A splice in a digraph joins it like any other punctuator (#5937).

**A comment's end (#5969).** A splice that cuts `*/` leaves the slash first on its physical line. A newline and a star differ
in one bit, so the comment scans (the lexer's, `wf_warp_directive_line`'s, its tail's and the include guard's) look for a
slash behind either: one AND more for each vector (`wf_star_or_newline`). A slash behind a newline goes to
`wf_comment_spliced_close_cold`, which moves the splices behind the `*/` in place if a star stands before them. The lexer
takes the tokens of 64 bytes up to the first comment, literal, `#` or splice, and goes on behind that, so each comment goes
through this scan. `wf_warp_directive_line` also joins an opener that a splice cuts (`/\⏎*`, `/\⏎/`), since a
directive's comment may go on past its line.

**`#define` names (#5968) and pragmas (#5970).** A splice between `#define` and the name joins nothing, so no rewrite
happens: the slow directive path skips it as `#undef` and `#ifdef` do. A `#pragma` line with a backslash is read from a
copy without its splices, and `_Pragma`'s operand drops them as it is destringized. `splice_comment.c` holds these.

A splice inside a string literal stays where it is, since the literal's readers skip a backslash-newline, unless it
stands inside an escape: `"a\\⏎b"` is `"a\b"`, and `"\1\⏎1"` is `"\11"` (#5775). Every later stage reads the literal's
text from the source and pairs raw backslashes, so the lexer has such a literal rewritten before it emits the token: all
its splices move past its closing quote. `wf_scan_string_src` reports a newline before the closing quote,
`wf_spl_literal` reads that literal through its splices and says whether one cuts an escape, and only then does
`wf_splice_rewrite_cold` run. If the escaped character was a quote (`"p\\⏎\"q"`), the line's last quote opens a string
that never closes, which the lexer refuses when it reaches it (#5894, below). A directive's line isn't rewritten
for this, because its readers copy it without its splices, but `wf_warp_directive_line` has to find its end:
where a string stops at a newline, it reads the string again with `wf_spl_literal`. The
include-guard scan (`wf_pp_detect_guard_cold`) does the same.

`#` spells its operand after phase 2 (#5893), so the stringizers delete the splices themselves; the source isn't
written. `wf_pp_spell_tok_cold` copies a string that has a newline in it with `wf_pp_copy_spliced_cold`.
`wf_pp_space_flag_at` skips the splices after the token before (`wf_spl_skip`) and before the token itself
(`wf_spl_skip_back`) and only then looks for white space: `+\⏎ b` is `"+ b"` and `+\⏎b` is `"+b"`. It knows where a
punctuator, a string, a stray byte and a literal with a recorded spelling stand, so `x'c'` and `'a''b'` get no space;
two tokens without a known place always have one, since they can't touch. A `#define` body with
splices is lexed from a copy without them, so `wf_pp_body_unsplice_offsets_cold` moves its punctuators' offsets back to
the source, where `#` tells `{` from the digraph `<%`.

clang and gcc also take a backslash, blanks (space, tab, vertical tab, form feed) and a newline for a splice, and so does
the engine (#5980). A reader that meets one moves its blanks to the end of the logical line in place
(`wf_blank_splices_move_cold`), where they part no tokens, and goes on from the backslash, now an ordinary splice; every
later reader finds it so. The lexer sees one as a stray `\`. A `//` comment and a directive's line test the byte before the
newline that would end them (`wf_newline_maybe_escaped`, one table load) and look further only behind a blank. Skipped
groups and the include-guard scan read the text without writing it (`wf_newline_escaped`, `wf_after_splices`).

A block comment that never closes is refused with `unterminated comment` (#6185), in a unit, a header, a directive's line or a
skipped group, where clang names only the missing `#endif`.

**Source coordinates.** The rewrites here (`wf_spl_compact`, #5312; `wf_blank_splices_move_cold`, #5980) keep a file's length, the
order of its newlines and tokens, and every byte outside the logical line they change. So a token starts on the physical
line it has in the file, which is all that `__LINE__` and the diagnostics use; only a directive's `#` that a splice parts from its name
moves down to the name's line. Its offset is not: on a line that was rewritten, a token behind a
moved splice lies up to the moved bytes before its place in the file, and so would a column counted from it. No reader takes a
column today. The debug information of [#6180](https://github.com/buster14a/buster/issues/6180) will, and can't take it from
the engine's text for such a line. Both rewrites are out of line, on lines that no corpus has, so its copy of the engine can note
the line there (`eng->src` is written nowhere else but for `%:`, whose two bytes keep their place) and count that line's columns in
the file's own bytes.

### String literals left open (#5894)

A string must close on its logical line. To clang an open one is a single invalid token that takes the rest of the line,
a `)` or a comment opener included. It is an error where it survives preprocessing, and harmless in a skipped group, a
comment, a `#pragma`, a macro body that isn't used and an argument that is discarded. Before #5894 the literal ran to the
next quote and the lines between were lost without a message.

- **In-block strings:** `wf_lex_tile_core` looks for the closing quote in the mask of special bytes and newlines, one
  compare on that path alone. A newline found first is never a splice, since a backslash would have stopped it sooner.
- **Other strings:** `wf_consume_special_rare` calls `wf_lex_string_line_cold` for a string with a newline in it, or one
  that ends at the end of the file. It reads the literal through its splices and says whether it is open.
- **An open string** becomes a `WF_TOK_STRAY` token at its quote, as a stray byte does (#5450). The expander may discard
  or stringize it, and the same checks refuse one that survives, with `missing terminating '"' character`.
- **Macro bodies and directives:** the body parser and `wf_pp_lex_buffer_cold` give an open string the same token
  (`wf_pp_string_kind`), so an unused or discarded body compiles, and `#if "abc` fails even in an operand that isn't
  evaluated, as under clang. `#include` and `#line` keep their own messages for an open file name.
- **`#`** spells an open string to the end of its line and keeps its backslashes, as clang and gcc do.
- **A lone carriage return** ends a line, as for clang ([#6654](https://github.com/buster14a/buster/issues/6654)). Whoever meets the first `\r` of a text calls
  `wf_on_cr_cold`, which turns lone ones into newlines, and reads again; a text without a `\r` is never searched. From then on `cur_cr_end` says up to where the
  text is checked, and it is read only there. Behind the check every `\r` stands in front of a newline and is a blank: the lexer's table of classes goes by that
  state (`wf_ascii_lut_lo`), so CRLF files run through the same code as others. Entering another text has to set the state.
  - The loops that read a text from front to back (the lexer's, and that over skipped groups) move the limit along 1 KiB at a time, just in front of them
    (`wf_cr_step`), so that a big file comes from memory once and not twice. They keep `BUSTER_WF_CR_AHEAD` (4 KiB) checked behind the place where they are.
    So a directive's or a token's reader needs a check of its own only where it goes on farther than that: `wf_cr_unchecked` for a block of the
    text, `wf_cr_checked_at` on the way along a line and `wf_cr_check_line_cold` before splices are moved to the end of their logical line.
  - A check ends right behind a visible character (`wf_cr_border`), since a `\r` can change what stands before it: `\<LF><CR>` becomes `\<CR><LF>`. Behind
    `\<CR><LF>` it is a newline of its own. So a second pass over a text finds nothing.
  - An error's place is searched in the unit's whole text, so `wf_diag_check_returns` checks the rest of it first.
  - Once a file has asked for a line's number, its lines are counted tile by tile (`wf_pp_count_on`), while the text is still in the cache. Where a `\r` stands that no
    reader has met, as in a comment, they are counted only when somebody asks: the check can make one line of the two in `\<LF><CR>`.
- **Text that is rewritten in place** (lone returns, splices, `%:`) may be mapped read-only, a header's as well as the unit's: `wf_src_make_writable_cold`.
- **Fixtures:** `open_string.c` (LF and CRLF, at every tile target from 16 to 80) holds what must compile, and
  The `values` suite's `open_string` rows compare refusals and acceptances with clang. Its sweep puts the quote and the newline
  on both sides of a 64-byte block edge.

Between a directive's `#` and its name phases 2 and 3 leave horizontal whitespace (space, tab, form feed and vertical
tab), splices and block comments (whose newlines phase 3 replaces with a space). `wf_skip_hash_gap_cold` skips those
out of line, on a skipped group's candidate or a slow active directive that has one of the rare bytes after its `#`.
`wf_splice_rewrite_cold` uses the same gap before moving a name splice in front of the `#` (#5308). An unterminated
block comment in that gap fails with `unterminated comment` instead of reading as an empty directive at end of file.

The lexer round's end also stops a round that gave back every token it lexed (`wf_lex_tile`, as at a directive):
before #5312's fix a round with one slot left that held only `10` of `10\⏎;` or `7` of `7 /` gave it back forever.
`int v = 10\⏎;` repeated hung `buster-cc` at tile targets 19, 24, 29, 34 and 39, and `int v = 7 / 1;` at
18, 25, 32, 39, 46, 53 and 60; `tiles.c` and `splice_token.c` now cover it.

## The _Pragma operator (#5303)

`_Pragma ( string-literal )` (C17 6.10.9) is taken wherever it stands, written or produced by a macro, as clang takes it.

- **Recognition.** `_Pragma` is a dynamic built-in macro (kind 7) in the baked tables, so it costs only the macro
  lookup every identifier already gets. `wf_pp_seed_pragma_op_cold` installs it; `buster-wf --dump-baked-predefs` adds
  it to tables that lack it. Its expansion is one `WF_TOK_PRAGMA_OP` token, and it sets `pp_pragma_pending`, so a
  header that uses it isn't recorded for replay, as with any dynamic macro. `defined(_Pragma)` is 1, as in clang.
- **Taking it out.** A PP step whose expansion set `pp_pragma_pending` ends in `wf_pp_pragma_ops_cold`; the valid path
  pays one byte test per step, in `wf_pp_expand_tile` and `wf_pp_expand_raw_to_tile`. That function removes each
  `WF_TOK_PRAGMA_OP ( string-literal )` from the tile's expanded part wherever it sits, so mid-expression and
  call-argument uses read as if it weren't there. It destringizes the operand (`wf_pp_pragma_operand_cold`: prefix and
  quotes dropped, `\"` and `\\` unescaped) and reads it as a `#pragma` line:
  - A pack leaves a `WF_TOK_PRAGMA_PACK` in its place, coded by `wf_pp_pragma_pack_code_cold`, which is the same code
    `#pragma pack` uses, so lowering applies it in token order. A pack whose `_Pragma` follows anything but `;`, `{`,
    `}` or another pack sits inside a declaration or expression; it fails with a diagnostic.
  - `once`, `push_macro` and `pop_macro` would act after the step's text was expanded; they fail with a diagnostic.
  - Every other pragma is ignored, as `#pragma` ignores it.
  - A `_Pragma` whose operand hasn't been lexed yet stays for a later step. One without `( string-literal )` fails.
- **Fixtures.** `src/samples/compiler/values/pragma_op.c`: pack push/pop through `_Pragma`, `DO_PRAGMA(x) _Pragma(#x)`,
  `L`/`u8` operands and nested pushes, diagnostic macros at file scope, in bodies, after `if`/`else`/`for`, in an
  expression and in a call argument, `STR(_Pragma("x"))` and `#ifdef _Pragma`. All match clang at every tile target
  from 16 to 80, and the refused operands fail with a diagnostic.

## Digraphs (#5303)

`<:` `:>` `<%` `%>` `%:` `%:%:` (C17 6.4.6p3) are `[` `]` `{` `}` `#` `##`, everywhere, as in clang.

- **Lexer.** `<:` and `:>` are two more pairs of the vector two-byte merge: `wf_op_first`/`wf_op_second` bits (no other
  pair of those bytes matches) and two `wf_op_merge` slots, for which `&` gave up `BUSTER_WF_CLS_DUP`. `wf_lex_tile_core`
  compiles to the same instructions. `%` is a rare special (`BUSTER_WF_CLS_RARE`), so `wf_lex_percent_cold` takes it:
  - `%:` that starts a directive ([below](#where-a--starts-a-directive-5912)) becomes `# ` in place (a mapped source is made writable first, as a splice rewrite is) and goes to
    `wf_handle_directive` like a `#`, so every directive handler, and a lex that stops at the directive and resumes
    there, sees an ordinary `#`;
  - `%>` is `}`, `%=` and `%` are themselves, and a `%` right after a one-byte `<` token makes it `<%`, `{`;
  - a full tile that ends between `<` and `%` joins them in `wf_lex_tile_end_cold`.
- **What `%` costs.** Each `%` operator and each string literal whose closing quote follows a `%` in the same 64-byte
  block now takes the rare path. Counted with an instrumented copy: `sqlite3.c` 90 operators and 261 strings, `shell.c`
  9 and 182, Lua's 34 units 7 and 38, the 29-system-header batch none.
- **Skipped groups.** `wf_warp_inactive_if` finds `%:` with `#` in each 64-byte block and reads the name after the
  `:`; `wf_lex_resume_elif_cold` takes a `%:elif`. Strings and comments stay inert.
- **Headers.** A `%:` directive makes `wf_pp_detect_guard_cold` and `wf_cond_hdr_build_cold` read the header in full,
  so it is never taken for a guarded or dispatch header. The unity check counts `%:include`.
- **Macros.** `wf_pp_lex_buffer_cold` and `wf_pp_parse_macro_body_cold` lex the six digraphs with their length. 2 (4
  for `%:%:`) keeps their spelling, which `wf_pp_spell_tok_cold` uses for `#`, as it does a tile token's source bytes:
  `STR(<:)` is `"<:"` and `a %:%: b` pastes.
- **Fixture.** `src/samples/compiler/values/digraph.c` matches clang at every tile target from 16 to 80. It covers
  `digraph.h`, a header guarded with `%:` directives and included twice, plus digraph punctuators, `%:define`,
  `%:include`, `%:if`/`%:elif`/`%:else`/`%:endif` in active and skipped groups, stringizing and pasting, and `%`, `%=`
  and digraph text in strings and comments.

## Intentional RAD Debugger predefines (`__GNUC__ 4`, no `__clang__`)

`compiler/pp.c` (and baked `compiler/predefs.h`) intentionally predefines `__GNUC__=4` and omits `__clang__`:

- Defining `__clang__` causes RAD Debugger's `base_context_cracking.h` to take the Clang intrinsic path and `#include <immintrin.h>`, which selects clang-only paths the wavefront engine does not implement.
- The x86-64 baseline target macros of [#5611](https://github.com/buster14a/buster/issues/5611) (`__SSE__`, `__SSE2__`, `__MMX__`, `__SSE_MATH__`, `__SSE2_MATH__`, `__FXSR__`, `__k8__`/`__k8`, plus the ordinary floating-point, lock-free, integer-width and supported common predefines) are seeded and baked, and match gcc's and clang's values. With `__SSE2__` defined, RAD selects its SSE2 vector paths through clang's intrinsic headers, whose vector expressions the engine compiles; the `rad` gate still passes 5/5 unity builds and 8/8 official tests byte-equal to clang's.
- A macro may promise a feature only if the engine has it. `__FLT16_*` (no `_Float16`) stays undefined. `__GCC_ATOMIC_TEST_AND_SET_TRUEVAL` and `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_{1,2,4,8}` are predefined to `1`, and `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16` is defined to `1` whenever `BUSTER_WF_ISA_CX16` is enabled (matching the lowered `__atomic_*` and `__sync_*` builtins, [#5565](https://github.com/buster14a/buster/issues/5565)). `__STDC_NO_ATOMICS__`, `__STDC_NO_VLA__`, `__STDC_NO_COMPLEX__` and `__STDC_NO_THREADS__` are undefined: those features work, and the 11 `__CLANG_ATOMIC_*_LOCK_FREE` macros are seeded as `2` after `__auto_type`'s fixed identifier id so `<stdatomic.h>` works through the 15 lowered `__c11_atomic_*` builtins ([#5565](https://github.com/buster14a/buster/issues/5565)). The undefined names keep their baked identifier ids (`absent_predefs`), so `__auto_type`'s fixed id doesn't move.
- `__VERSION__` is `"4.2.1 Compatible Buster"`, which agrees with `__GNUC__` 4.2.1. It is a dynamic macro (`BUSTER_WF_DYNAMIC_VERSION`), as `__DATE__` is, because the baked tables can't hold a string. `__GXX_ABI_VERSION` is clang's 1002.
- To change the seeded list, build `buster-wf` with `-DBUSTER_WF_NO_BAKED_PREDEFS`, which seeds from the list instead of the baked tables, and run its `--dump-baked-predefs src/buster/compiler/predefs.h`.
- Compiler-capability macros for unimplemented features stay undefined: `__PRAGMA_REDEFINE_EXTNAME` (the pragma remains refused), `__GCC_ASM_FLAG_OUTPUTS__` and `__GCC_HAVE_DWARF2_CFI_ASM` (inline-asm templates are a closed set), `__STDC_EMBED_*` (no `#embed`), and `__SEG_FS`/`__SEG_GS` (segment asm). The `values` suite asserts their absence through the wavefront driver, and `wf_opt_test` checks them too.
- `__PIC__`/`__PIE__`/`__pic__`/`__pie__` are omitted: the objects are not PIC. `__SIZEOF_FLOAT128__` is `16`, as in gcc and clang, since binary128 is supported ([#5600](https://github.com/buster14a/buster/issues/5600), [the language guide](wavefront-language.md#ieee-binary128-__float128-_float128-5600)); it is seeded after every other predefine and after `__auto_type`'s fixed identifier id, so no fixed id moves. The long-double macros (`__LDBL_*`, `__DECIMAL_DIG__`, including the 80-bit x87 bounds and `LDBL_*` through `<float.h>`) are seeded and baked as [#5559](https://github.com/buster14a/buster/issues/5559) defines them; the `__LDBL_NORM_MAX__`/`__LDBL_DENORM_MIN__` values feed `LDBL_NORM_MAX`/`LDBL_TRUE_MIN`. When a predefine has no source spelling (the baked table), `#` spells it from its value and type as clang does: `3.40282347e+38F`, `9223372036854775807LL`, `1.18973149535723176502e+4932L`.
- In the `--wf-opt` optimizing path, baseline SSE macros stay defined for every x86-64 target, while the `k8` tuning macros `__k8__`/`__k8` are undefined for `-march=x86-64-v2`, `v3`, `v4` and `znver5`, as clang's target predefines do.

## Predefine value fixture

`src/samples/compiler/values/predefines.c` ([#5611](https://github.com/buster14a/buster/issues/5611)) checks the ordinary
floating-point `DECIMAL_DIG` macros through `<float.h>` and direct values, the long-double `__LDBL_*`,
`__DECIMAL_DIG__`, `__SIZEOF_FLOAT128__` and `<float.h>` `LDBL_*` values, types and spellings, the x86-64 baseline
target macros, the atomic lock-free and width macros, and `__CHAR32_TYPE__`; it prints every value for comparison
with clang's. `wf_opt_test`'s predefine matrix checks the long-double integer values and 16-byte literal sizes in
every optimizing target profile.
Clang’s C23 `<limits.h>` uses `__BOOL_WIDTH__` (1) for `BOOL_WIDTH` (#6884).

`wf_vl_features` in `src/tests/compiler/gates_values.c` pairs each feature macro with a program that uses the feature.
For `buster-cc`, and for `--wf-opt -O2` at every `-march`, a macro that promises the feature means that the program
compiles, links and prints what clang's does, and one that doesn't means that the program is refused with its own message and
leaves no object. A change that adds a feature therefore changes its macro too. The `-march` macros of single
instruction sets (`__AVX2__` and the rest) aren't in the table.

## A header that can't be found stops the compile (#5316)

An active `#include` or `#include_next` that finds no file is an input that couldn't be read, not a diagnostic: the
engine stops through `wf_fail_named_cold` with `'NAME' file not found`, the drivers print it after the unit's path,
exit 1 and write no object (an existing object at `-o` is removed or left as it was). Before, the directive was
skipped and the unit compiled without the header, so a missing generated `config.h` compiled the `#else` branch and
every configure header probe passed. `__has_include`/`__has_include_next` still answer 0, and an `#include` in a
skipped group is still not resolved. The name lives in the engine's `fail_text`; `wf_fail_adopt_cold` copies it at
the pipe's sync points, since the frontend engine is unmapped before the driver prints it.

An active `#include` or `#include_next` whose operand is not a header name stops the compile the same way, with
clang's message (#5347, `wf_pp_handle_include_impl_cold`): no operand, a bare `foo.h`, a computed include that
expands to nothing (an undefined `CONFIG_HEADER` among them) or to a token that is neither a string literal nor `<`
(`expected "FILENAME" or <FILENAME>`); a line or expansion that ends before its closing `"` or `>` (the same, or
`expected '>'`); and `""` or `<>`, written or expanded (`empty filename`). Before, each skipped the directive and the
unit compiled without the header. A computed include that names a header (a macro to `"x.h"` or `<x.h>`, an angled
name built from macros or a function-like macro, a stringized one) is unchanged.

A directory with the header's name is no match, and the search goes on with the next one, as in clang and gcc (#6217):
with `-I qt6 -I qt6/QtCore`, `<QtCore>` is the file `qt6/QtCore/QtCore`. `wf_pp_header_fd` closes it where the search
opens it, without a system call more for an `#include`: the read or the `fstat` that every header needs says that it is
a directory. A `__has_include` that finds a file makes one `stat` more. Before, the directory was read as an empty
header. The `driver` fixtures (`wf_dr_directory_headers`) hold it against clang.

**How a header is read.** A file compiled alone asks for 16 KiB of each header at once (`wf_pp_header_fd`). Nine in ten
are shorter, and the short count is their size, so they need no `fstat`. A longer one has its status asked for, and the
rest is read, or the file is mapped from 64 KiB on. What says that two headers are one file, for `#pragma once` and to
read each only once, is device and inode in a batch. In a file alone a header is known by its size and its first and
last 64 bytes, and only when two have the same are both asked for device and inode (`wf_hdr_same_file_cold`), so links
and copies are told apart as before. Memory behind the last header has to stay zero, since tables start there too. The
`driver` fixture `wf_dr_same_headers` has links, copies and headers around those sizes.

An include directory without entries is skipped once it has been listed, but not for a name that begins with a dot:
`<../x.h>` leaves the directory, so it doesn't matter what is in it (#6707). Before, the next directory's `../x.h` was
taken without a word. `wf_dr_empty_directory` holds it against clang.

- **Fixtures**: `src/samples/compiler/include`, checked in C by `wf_gates`' `self` gate (`wf_gate_self_include`):
  missing `<...>`, `"..."`, generated header and probe, `#include_next` with no later file, one of them over a stale
  object; and the controls, the generated header present (`-Igen`), `#include_next` reaching `next_b`, `__has_include`,
  skipped groups and resolved includes. The `operand_*` units hold one operand each that is not a header name and
  must fail with its message and no object, under clang too; `operand_skipped.c` keeps them in skipped groups and
  `computed.c` the computed includes that name headers, which must compile under both.

## Conditionals balance per physical file (#5294)

C17 6.10.1's grammar holds in each file on its own, so the engine stops with exit 1, clang's message and no object
when an active `#endif`, `#else` or `#elif` has no open level of its own file (`#endif without #if`), when an `#else`
or `#elif` follows its level's `#else` (`#else after #else`, `#elif after #else`), and when a file ends inside a
conditional it opened (`unterminated conditional directive`). Before, such units compiled silently.

- Each include frame's `if_depth_base` is its entry depth. In `wf_handle_directive` a close at or below it is caught
  inside the branch that already tests `pp_if_depth <= ib + 1` for the guard note, and a close with no level at all
  in the `pp_if_depth > 0` test the pop already makes, so the valid path keeps its instructions
  (`wf_cond_pop_endif_fast`); `wf_handle_directive_slow_cold` uses `wf_cond_close`. `wf_pp_pop_include_cold` refuses a
  file that leaves above its entry depth, before `wf_hdr_rec_finish_cold`, so a malformed header's recording never
  commits. The main file's end is checked where the frontend loops reach it (`wf_cond_check_eof`).
- `pp_if_stack` holds 2 for an arm entered by `#else` (taken in `wf_warp_inactive_if`), 1 otherwise. An active `#else`
  or `#elif` pops its level and calls the skip with its third byte as `mode` (`'s'` or `'i'`; 1 is the skip of a false
  `#if` or `#elif`); the skip reads the byte the pop left behind, so an `#else` or `#elif` after an arm entered by
  `#else` fails there, at any depth.
- `wf_warp_inactive_if` keeps a seen-`#else` bit per nesting level in `pp_skip_else` (levels 0 to 63) and
  `pp_skip_deep` (deeper levels, mapped on first use, `wf_skip_else_deep_cold`; 2^23 levels is an explicit limit), and
  checks every `#else` and `#elif` it passes, nested groups included, as clang does; a skip that reaches the file's end
  is unterminated. The bits live in the engine, not in a register; the new calls are `preserve_most`.
- **How the skip finds its directives** ([#5264](https://github.com/buster14a/buster/issues/5264)). Each 64-byte
  block produces a mask of `#` and `%` positions. Adding it to the mask of spaces and tabs one byte ahead sends
  a carry from each marker to its first nonblank. Even consecutive markers work because the second stops the
  first carry. `wf_skip_name_candidates` filters these positions by the first two bytes of a possible name.
  The last lane always passes the filter. If blanks reach it, the caller finishes that run starting there.
  The nearest marker at or before each surviving bit gives its original position. A `%` has to be
  followed by a colon after splicing. `wf_skip_prefix` checks the exact pair, including gaps and splices.
- [Measured on the 9700X](https://github.com/buster14a/buster-performance/tree/9bb706fa8c912aa841000c19a8e234d4695d6ba6/docs/measurements/wavefront-skip-carries-2026-12-26),
  this saved branch misses on all eight projects. Fresh-process throughput rose by 0.77% in the geometric mean.
  Seven projects were faster at every placement. musl was within its control spread, faster at five of eight.
- Only then does the text before it matter. A `#` at the start of an unspliced line is a directive unless a block
  comment is open there. That requires a `*` beside a slash since the last accepted directive, and the last such
  `*` cannot be an unambiguous close. `wf_skip_hash_name_cold` uses the nearest delimiter where it can, else
  `wf_skip_lex_to_cold`, an exact lexer of phases 2 and 3 that resumes where it stopped. A `#` found inside a comment
  settles the text up to the comment's end (`WfSkipLex`'s `settled`), and no look back passes a settled place, so a
  skip stays linear however many directives a commented-out stretch holds. So a comment, a form feed or a vertical tab
  before the `#` leaves it a directive, and a splice inside a comment delimiter is seen. The former scan kept comment,
  quote and line state for every byte it passed. `sqlite3.c`'s 57,388 skipped blocks hold 9,675 `#`, of which 5,231
  name a conditional.
- A guarded, `#pragma once`, replayed or conditional-dispatch header is skipped or replayed only after a full first
  entry, which runs these checks; a header whose guard is predefined is read by the skip, which checks it too.

- **Fixtures**: `wf_gates --fixture cond BUSTER_WF_CC [CLANG]`, run by `wf_gates`' `self` gate: 26 malformed
  units (each kind above, active, skipped and nested; the repeated `#else` 63, 64, 69 and 99 levels into a skip, at
  and past the 64-bit word; per header: only `#endif`, `#else` or `#elif`, a header left open with an active or a
  skipped group, a guarded header with an extra `#endif`, a guarded header left open and included twice, also in a
  batch, and `#else` after `#else` in a guarded header, also with its guard predefined) must fail under clang and
  under `buster-cc`, naming the error with no object; a batch stops at its malformed unit;
  `good.c`'s valid chains, nested skipped groups and guarded, dispatch and balanced headers give clang's symbols alone
  and in a batch that replays its headers, and `good_deep.c`'s 100 levels in a skip and 60 live levels give clang's, as
  do `good_skip.c`'s 896 skipped groups, with LF and with CR LF line ends. They cover comments that hold directives, `"/*"`,
  `// /*`, `it's /*` and `'"' /*`, directives behind comments, `/*/` and `*/*`, spliced comment delimiters, literals,
  `//` lines, `#define`s, a digraph and runs of blanks up to 67 bytes long, each behind 0 to 63 bytes of text.
  `good_long.c`'s 600,000 directives in one comment and 300,000 lines `#/**/define` must compile within 10 s.
  The suite writes the deep units, `good_skip.c` and `good_long.c` (`gen/`) at run time.

## Names in directives (#6340)

In active code a directive stops the compile with exit 1 and clang's message where its name, its macro's name, a parameter or
a line number is missing or is none; before, each was skipped or read as something else, with exit 0.

- **After `#`:** nothing but blanks and comments to the line's end is the null directive, a digit starts a line marker, and
  anything else (`#@`, `#!`, `#define$X`) is an `invalid preprocessing directive` (`wf_pp_unknown_directive_cold`).
- **After `#define`, `#undef`, `#ifdef`, `#ifndef`**, `wf_pp_macro_name_cold` diagnoses a missing or invalid name.
  The fast paths take names starting with an ASCII letter, `_` or `$` (#6198). VT, FF and NUL before the name
  are blanks, as they are before the directive's name. UTF-8 and universal character names take the existing
  fallback (#5915).
- **Name masks.** `wf_name_mask` and `wf_name_start_mask` share one shuffle by the low six bits of each byte.
  A signed byte must exceed its slot's bound. Every non-ASCII byte is negative. At each slot the upper ASCII
  candidate may be a letter or `_`. The only accepted lower candidates are `$` (paired with `d`) and the digits
  (paired with `p` through `y`). A digit is exactly one above its bound. Subtracting one with signed saturation
  before the comparison drops just the digits, without turning 0x80 into a positive byte. The lexer, flat
  conditional evaluator, definition batches, macro bodies and parameter checks use these sets. The driver's
  `wf_test_name_masks` checks every byte in every lane against the scalar preprocessor predicates.
- **The line boundary.** If the mask through the first backslash contains a newline, the first newline
  precedes any backslash. A block with no backslash has all 64 bits in that mask. `wf_newline_before_backslash`
  tests this for single directives and runs of definitions. A possible splice still takes the full scan.
  Together the name and line tests reduced instruction counts in all eight unpadded runs. The
  [cold 9700X sweep](https://github.com/buster14a/buster-performance/tree/d9e30029d0edeb0e2b0a64839243eb4e7f7ad715/docs/measurements/wavefront-name-bounds-2026-12-26)
  measured 0.26% more throughput across the eight projects (geometric mean), with 49 of 64 comparisons faster.
  The RAD Debugger and c-testsuite differences were within the variation between runs of the baseline.
  A [second sweep](https://github.com/buster14a/buster-performance/tree/249e5958f0f5d029d9a7097fcdeb8d51353cf919/docs/measurements/wavefront-name-bounds-followup-2026-12-26)
  with #6481 and #6483 on the baseline measured 0.25% more throughput, with 57 of 64 comparisons faster.
  SQLite, Shell, RAD Debugger and radbin improved on all eight placements. The c-testsuite result still
  depended on which build ran first. Two warm functions moved between builds on every placement.
- **Parameters.** The body parser reads them only when the macro is used, so `wf_pp_params_check` checks every
  function-like `#define`. One load accepts a plain list by its masks, with the `)` looked for only before the
  logical line's end. Comments, splices, `...`, long lists and errors go to `wf_pp_params_check_cold`.
  It doesn't look for a name used twice.
- **`#` and `##`** (#5921): `wf_pp_define_full_cold` looks for a `#` or a `%`, 64 bytes at a time. Only a body
  with one goes to `wf_pp_hashes_check`: no `##` at either end, and a parameter behind each `#` of a function-like
  macro. The text beside each settles that, also where it may stand in a literal or a comment: a `##` with text on both sides
  that is no comment or splice is right, and so is a `#` in front of a parameter's name. The parameters are found by masks;
  the others, and what is wrong, go to `wf_pp_hashes_check_cold`. The `values` suite's `replacement list` rows test both.
- **Line numbers:** `#line` or a line marker without a decimal number (`#1x`, `#line X`) is refused.
- **Tests:** the `values` suite's `directive name` refusal rows and `directive_name.c`.

## Where a `#` starts a directive (#5912)

A `#` or `%:` starts a directive only as the first token of its logical line, with splices and comments before it as
white space (C17 5.1.1.2, 6.10p2). `T((mov r0, #1))` has none, and `int t = 2; #define Q 7` is an error.

- **The test** is `wf_hash_starts_line`, asked wherever the lexer reaches a `#`: in `wf_lex_hash_warm`, which the vector
  loop and the rare path call, and for a `%:`. It is there and not in the vector loop so that `wf_lex_tile_core` and the
  hot functions behind it keep their size and places. Nearly every directive follows an unescaped newline, which two
  byte compares settle. The directive
  after a directive (`wf_handle_directive`'s own loop) and the one after a comment's newline are at a line's start by
  construction. A skipped group asks its own scan (#5293), which shares `wf_lex_to_hash_cold`.
- **`wf_hash_starts_line_cold`** takes the rest. White space back to an unescaped newline is a line start, and a token's
  last byte is not. Only the end of a comment or a splice leaves it open: then the text is lexed forward from the last
  token of this round or from the last `#` settled this way, whichever is later, so many such lines stay linear.
- **Any other `#`** is a `WF_TOK_STRAY`, as a `@` is (#5450): `##` is two, and `%:` is a `%` with the `:` behind it. An
  argument spells or drops them, and one that survives is refused (`stray '#' in program`).
- **In an object-like macro's body** a `#` stays `WF_TOK_PP_STR`, so that `#` spells it and `# ## #` joins it (the
  example of C17 6.10.3.3p4). A body that has one sets `saw_stray`, and the scan before lowering refuses a
  `WF_TOK_PP_STR` or a `WF_TOK_PP_PASTE` that reached the code.
- **Fixtures:** `src/samples/compiler/values/hash_line.c` (LF and CRLF, every tile target from 16 to 80) with two
  headers it includes again, for the recorded place across files, the stray refusal rows and batches of the `values`
  suite, and `wf_pptok`'s `#`, `##` and `%:` rows.

## Names, long operators, blanks and argument counts (#6198)

- **`$`** is a letter in a name, as in clang and gcc, wherever one is read: `wf_ident_char_lut` has it, and the readers that
  classify 64 bytes at once take it from `wf_name_mark_mask`.
- **Operators** are cut from the left, the longest first (C17 6.4p4). In the lexer's vectors two pairs that overlap take a rare
  path, which knows `<<=` and `>>=`: `<<==` is `<<=` `=`, and `<<<=` is `<<` `<=`. Dots are joined later: `...5` is an ellipsis
  and a 5, since every three dots from the left are one (`wf_fixup_float_at_cold`).
- **The blanks that `#` writes** come from the places of the two tokens (`wf_pp_space_flag_at`). A digraph is a byte longer than
  the bracket it stands for. Names and invalid numbers have no place, and the one pair of them that can touch is a name and a
  number that starts with a dot (`a.5fx`): that number stays a `WF_TOK_SPELL` at its place until `wf_restore_spelled_ints`.
- **In an expansion** a macro or an argument that leaves nothing passes its blank to the next token, also past the end of the
  call, as in clang and gcc (`pending_space` and `last_space` in `wf_pp_expand_stream_run`). A plan has no place for such a blank:
  one that left something empty out is marked (`BUSTER_WF_CF_BLANK`), and a `#` over its tokens goes to the general expander.
- **A name isn't a call** if its next token was another macro, even one that leaves nothing or starts with `(` (C17 6.10.3p10).
  While a plan is made, `BUSTER_WF_PP_APART` marks such a parenthesis, and a macro's name that ends up before it ends the plan.
- **Lookahead across a cut** ([#5717](../preprocessor-digest-spine.md)). An ordinary newline, comment or tile cut can
  separate a function-like name from its `(`. A directive or the end of an included file ends that lookahead.
  `wf_handle_directive` lets PP finish a possible name first, including one made by a call. `wf_pp_end_name_cold`
  releases a lone name and leaves a call that already has its `(` to the argument collector.
- **Spilled names.** When a replacement fills the tile, `wf_pp_finish_defer_cold` can put the deferred tail
  in the spill buffer. Only `pp_spill_defer_off` marks its start until `wf_drain_pp_spill` reaches it and sets
  `pp_deferred_macro`. Both tile loops drain before lexing another directive. If the tile fills before the
  drain finishes, both loops also keep the current header open. Its final name is then visible to
  `wf_pp_end_name_cold` at header exit, before the includer supplies any more tokens.
- **A macro call** needs as many arguments as its macro has parameters (6.10.3p4). The general expander
  (`wf_pp_expand_stream_run`) refuses any other count. The faster ones leave such a call to it, also those that skip the call of a
  macro without uses of its parameters: `wf_pp_skip_call_fast` counts the commas in the vectors that find the `)`, and
  `wf_pp_mac_arity` packs what a macro takes in a byte of its `WfMacFast`. A variadic macro may leave out its last argument. Where
  `, ##__VA_ARGS__` took the comma away, clang accepts one argument less and gcc doesn't; this engine refuses it.
- **Fixtures:** `values/dollar_names.c` and `values/operand_blanks.c` at every tile target from 16 to 80, the `values` suite's
  `macro arguments` rows and its calls that end beside the 16th, 32nd, 48th and 64th token (`wf_vl_call_edge`, both drivers), and
  `wf_pptok`'s spellings and its `live-operator`, `live-range` and `name` places.

## Calls written out in a macro's plan (#6207)

A macro's plan (`wf_pp_plan_make`) has the calls in the macro's body written out: `#define F(x) G(x, 1)` becomes G's
body with `x` in it. C replaces step by step instead. First the parameters are replaced and the pastes made, then the result is
read again, and G's arguments have their own macros replaced before G's body is around them (C17 6.10.3.1p1, 6.10.3.4p1). The plan
may only be used where both give the same tokens. Otherwise it isn't made, or it ends when it runs and the general expander takes
the call. That one works step by step and is right in all of these cases.

- **A pasted name in an argument**, `G(NAME_ ## x)`, is only known when the plan runs. `wf_pp_plan_mark_pastes` marks where such a paste
  begins and ends (`BUSTER_WF_PP_PASTE_OPENS`, `_CLOSES`). `wf_pp_exec_paste_bc_cold` ends the plan if the marked part names a macro, and
  goes on if it doesn't. A call costs more only if it needs to: in the eight corpora no call leaves its plan for this. In glibc's
  `<math.h>` the marked part is the second operand of another paste (`__DECL_SIMD_ ## sin ## f`), so `wf_pp_paste_groups` makes it on its
  own and then joins it to the front.
- **An argument that the inner macro drops** leaves nothing to check when the plan runs. With a paste in it there is no plan. A parameter in a call's
  arguments stays in `exp_pmask`, since a comma in its replacement decides which argument is which.
- **What replaces a parameter** may have a comma outside of parentheses (`wf_pp_toks_divide_args`). It may also have a parenthesis whose
  partner is elsewhere (`1)(`), but only if the unit has a macro with such a body. `wf_pp_parens_split` sees that as each used macro's body
  is read, and until then nothing else looks for it (`pp_has_split_parens`). A dropped replacement isn't looked at,
  so its parentheses don't count and it takes no `__COUNTER__` ([#6634](https://github.com/buster14a/buster/issues/6634)).
- **A name that becomes a call** when an argument, a paste or the number of the arguments has brought it (`F` in MD5's `ROUND(F, a, b, c)`, or musl's
  `__syscall3`): the plan's tokens are a text then, which is read again with these names as its macros (`wf_pp_plan_again`). An alias (`#define A G`, then
  `A(M)`) is called as the macro that it names. Where a parameter or a macro may supply the `(`, there is no plan, or it ends (`wf_pp_plan_may_open`).
  In an argument that is replaced, `wf_pp_expand_range_soa` asks this behind each macro (`wf_pp_call_may_go_on`): `F(G(1) T)` is a call if G leaves a
  macro's name and T is `(1, 2)`. `wf_pp_expand_xlist_soa_cold` asks it behind each row and each macro between the rows. A `(` with nothing but a vanished macro
  between it and a name in the same text calls nothing (`BUSTER_WF_PP_APART`); a plan that has lost such a place (`BUSTER_WF_CF_BLANK`) is taken to have it at its
  end and beside each empty argument.
- **What is hidden:** a macro's own name in what it became has the flag `BUSTER_WF_PP_NO_EXPAND` in the plans of others (`wf_pp_plan_settle`). A name that
  is read again may stand in what several macros became, so its plan must not have read one of the names that came before (`wf_pp_plan_meets_cold`), nor may
  the name be a word for one of them. A `##`
  that stays in the plan has the macros around it as a list (`BUSTER_WF_PP_PLAN_HIDES`), which follows its operands in the bytecode
  (`BUSTER_WF_BC_PASTE_HIDES`), and they stay hidden while the pasted name's macro is replaced. A plan that has read the name of the macro that uses it is
  made once more for that macro alone, without replacing the name (`wf_pp_plan_here_cold`). In the general expander a token's hide set is what is being
  replaced around it, as in clang and gcc: a call has the one of its `)`, and so have its arguments, whose names are marked for good if they are hidden
  where they stand ([#6635](https://github.com/buster14a/buster/issues/6635)).
- **What waits in an argument**, a name that `##` made or a call that the next reading replaces, can't be the operand of a `##` (`wf_pp_plan_waits`), and
  neither can a hidden name if the other operand is a parameter, which may be empty. Behind what is still to be called, no macro may leave a `,` or half a
  pair of parentheses (`WfPpPlan.calls`), and in a second reading no dropped argument may have a macro: it came out of an argument, replaced.
- **`...`** is one parameter while a text passes it on whole. A text that gives it to a call which takes it apart has a plan for each number of arguments that
  it is called with, up to eight (`wf_pp_prepare_va_spec_cold`), and so has a variadic macro that a text calls.
- **A long object-like macro** in a text, one whose plan has more than 128 tokens, is run when the plan runs (`BUSTER_WF_BC_CALL_OBJ`).
- **An empty parameter** at the edge of a longer argument of `##` (`BUSTER_WF_PP_PARAM_EDGE`) ends the plan: the paste takes the token beside it.
- **GNU `, ## __VA_ARGS__` (and named `, ## args`)** takes its variable argument raw as an operand of `##` and only rescans it
  with the enclosing macro hidden ([#6980](https://github.com/buster14a/buster/issues/6980)); the comma is deleted only when the
  variable argument is left out (`WfPpExpFrame.va_omitted`, keeping the comma for a macro without other parameters under `-std=c17`), not when
  an explicitly empty argument is passed. If a text has no other `##` (`wf_pp_mac_va_paste_kind` is 1), its plan has one parameter in place of each
  three tokens (`wf_pp_plan_va_commas`) and `BUSTER_WF_BC_VA_COMMA` for it. That writes the argument as it stands; if it has a macro, the plan ends and the
  general expander does the call. The plan of another macro takes neither such a macro nor a call with such an argument into it. That the comma's
  neighbours can make a call without it needs no check of its own: a parameter behind a name or a parameter counts as one that may bring a `(`.
- **In a batch** later units take a plan's bytecode as it is, with the marks and the hidden names, whose numbers last as long as the
  plans do. `pp_has_split_parens` stays set for as long, so it needs no place in the plan.
- **Fixtures:** `values/pp_tmpl.c`, sections 19 to 21, `values/pp_read_again.c`, `values/pp_called_results.c`, `pp_waiting_operand.c`, `pp_empty_operand.c`,
  `pp_hidden_time.c`, `pp_moved_ends.c` and `va_comma_raw.c`, the end of `values/macro_nest.c`, the batches of `batch/paste` and `batch/va_comma`, which the
  sanitizer gates run too, and the families of macros in `wf_cxx_check --generate` ([guide](cxx.md#checks)), which compares the tokens
  with clang's.

## #defines that wait for their names (#4961)

A small file uses few of the macros that its headers define, and in a process for one musl file 672 of 1,385 directive lines are #defines of new
names. In a process that compiles one file of less than 64 KiB with an `#include` (`late_on`) such a line isn't read. `wf_late_define`
notes the hash of its name, where the name stands and where the line ends (`WfLateDef`, 16 bytes), and goes on with the next line in the same loop.

- **A name takes its #define when it is first met** (`wf_late_claim`): in the interner, which asks for a name that has no identifier yet, and in
  conditions that need the macro's value. The macro is then put into the tables as `wf_handle_directive` would have done at its line.
  `#ifdef`, `defined` and `#undef` need no more than the note (`wf_late_find`): `#undef` drops it.
  `defined_bloom` has the waiting names too, so most names are told apart from them by one word.
- **Only a #define of a new name can wait.** If the name has an identifier, or another #define of it waits, the line goes the ordinary way, which
  compares the two (C17 6.10.3p2). `named_bloom` says for most names that they have none.
- **What is wrong with a line without its being used** is found at the line: its parameters (`wf_pp_params_check`), and a `#` without a
  parameter or a `__VA_ARGS__` that has no place there (`wf_pp_define_rare`, for lines with a `#`, a `%`, a splice or a `__V`).
- **Not in larger files, batches or `--wf-pipe`.** A large unit uses too many of its macros: `sqlite3.c` was 2.4% slower with it on the 9700X,
  `shell.c` 2.3% and `radbin_main.c` 1.9%.

`deffuzz.py` in the record of #4961 compares two builds over random programs of #defines, #undefs, conditions and headers.

## Which directories are asked for a header

A header is looked for in one directory after another, and an `openat` that finds nothing takes 700 cycles on btrfs and 1,850 on tmpfs. So the engine
learns from each miss (`wf_pp_note_dir_miss_cold`): that the directory doesn't have the first part of the header's path (`bits/`), and, once the misses
have cost as much as reading the directory would, which names it has (`inc_dir_bloom`). The directory's size says when that is
(`wf_pp_misses_worth_a_list`). A batch and a unity unit read the list after two misses and one. `wf_pp_dir_may_have` is asked before each
`openat`. A path with `..` leaves the directory, so nothing of this holds for it (#6707).

## The form of a condition (#5916)

A `#if` or `#elif` that is evaluated has to be an integer constant expression (C17 6.10.1p1), an operand that doesn't count
(`0 && ...`) included. Its macros are expanded first, so what one puts there counts too.

- **`wf_if_one_defined`** answers `defined X`, `defined(X)` and the two with a `!`, which are a third to a half of all conditions, from the line itself.
- **`wf_if_short`** evaluates most of the others. `wf_if_pack` makes one string of a line of up to 512 bytes first, with a letter for
  each word, the operators as they are and each one's place in the source, without blanks, comments and splices. The walk over that
  string takes a chain of `defined` by a loop of its own. Then it knows operands with `!` before them, comparisons of two or of a sum of two
  with a third, `&&` and `||`, groups and one `?:`. An operand is `defined`, a name, a number or a call.
- **`wf_if_tree`** walks over the same string for what that leaves: operators of every level, a `?:` anywhere, the values of groups and
  characters such as `'\0'`. An operator waits on a stack for its right side, and the next one of its level or a weaker one
  has its value worked out first. Neither reports anything: a line that can't be read to its end, or needs unsigned numbers, an overflow or a
  division by zero, goes to `wf_pp_eval_if_cold`.
- **A call** (`wf_pp_if_call`) goes by what its macro's text is, which is found out once and kept for the last eight macros (`WfIfCall`, `wf_pp_if_learn_call_cold`):
  - numbers, names of numbers and operators, each with parentheses, as glibc's `__GNUC_PREREQ (4, 3)`: `wf_pp_if_numbers` works it out in the text, while each argument is a
    decimal number and each name stands for one, so nothing is expanded. `wf_ifx_order` finds the order of up to eight operators at once when the macro is learned: it compares each one's precedence
    with all later ones, and a bit transpose (GFNI) puts the results in order;
  - a query with the parameter as its operand, as `__glibc_has_attribute (x)`: `wf_pp_if_query_answer`, which also has the queries that stand in the line. `wf_if_query` finds a query by a perfect hash of
    its name;
  - a name that `##` makes, as `__GLIBC_USE (X)`: `wf_ifx_join`;
  - anything else is expanded alone and has to give one operand (`wf_pp_if_name_value`).
- **A header that a batch records** uses the same readers. Each name that decides is noted (`wf_pp_if_notes_names`), and that a query was built in (`wf_hdr_rec_builtin_query_cold`).
- **What doesn't count**, behind `0 &&` and `1 ||`, has its form checked, and no call in it is evaluated (`wf_if_dead_call_end`). A call has the form
  of an operand if its macro's body has it with each parameter an operand
  (`wf_pp_if_call_has_form`) and no `||` or `?:` outside its parentheses, which would take in the text before the call: `0 && F(1)`
  is `(0 && 1) ? 2 : 3` if `F(a)` is `a ? 2 : 3`. That covers glibc's `__GNUC_PREREQ (4, 3)`, `__glibc_has_attribute (x)` and `__GLIBC_USE (X)`.
  A query of a header isn't looked up, unless the unit writes a depfile, which lists such a header. Anything else sends the
  line to `wf_pp_eval_if_cold`. The definition of every name that the walk looks at is recorded (`wf_pp_if_note_name_cold`), those
  in macros' bodies included, so that a batch reads a kept header again where one differs. Evaluating these calls made c-testsuite and Lua 1 to 2% slower on the 9700X.
- **`wf_pp_eval_if_cold`** takes the lines that both refuse. `wf_pp_if_form_cold` checks the expanded tokens before the
  arithmetic: operands and operators in turn, closed parentheses, and a `:` for each `?` within the same ones. The comma operator is
  accepted, as gcc does.
- **`__has_include` and `__has_include_next`** replace the macros of an operand that is neither a string nor starts with `<`, as an
  `#include` does (#6208). What comes out has to be a header's name (the `values` suite's `header operand` rows).
- **`defined`** needs a name, and a query its operand. Built-in queries (`__has_feature`, `__has_extension`, `__has_attribute`,
  `__has_builtin`, `__has_include`, `__has_include_next`, and C++'s queries) act as built-in operators only while they remain
  defined and not shadowed by a user `#define` (#6418): `#define` makes the name an ordinary macro, `#undef` leaves it undefined,
  `#pragma push_macro`/`pop_macro` restores a built-in query, and recorded headers depend on both `is_defined_bits` and `plain`
  (`is_macro_bits == 0`) so batches re-read headers when a unit redefines or undefines a query. Clang's and gcc's queries that
  this engine doesn't have (`wf_if_query_names`) are 0 while not redefined as macros, since headers ask
  `defined(__has_c_attribute) && __has_c_attribute(x)` on one line. The name of any other macro that isn't defined can't be
  called, as under clang and gcc.
- A condition in a skipped group, or an `#elif` behind a group that was taken, isn't read.
- **A `defined` or a query that a macro gives** (#6197, #6418) is evaluated in the walk that expands the line (`eval_if` of `wf_pp_expand_stream_run`), where its operand isn't expanded. A macro's plan isn't taken there if one of these is in what it gives
  (`wf_pp_if_any_live_cold`).
- **Fixtures:** `values/condition_groups.c` and the `values` suite's `condition` rows, the `driver` suite's batches with a shared header, `wf_pptok`'s `if` places and, for C++, `wf_cxx_check`'s conditions, which
  compare the group taken too.

## Preprocessing tokens by macro place (#5895)

A constant has to be valid only if it survives macro expansion or stands in a `#if` (C17 5.1.1.2 phases 4 and 7).
Until then it is a spelling, which `#` copies, an unused parameter drops and a skipped group ignores. So **no code
that runs before expansion may refuse a token for its value**: it keeps the token with its source text, and one place
after expansion refuses it.

- **Character constants:** `wf_char_const_cold` takes `keep` from every caller that makes a token. It then gives a
  constant that clang refuses as `BUSTER_WF_CHAR_BAD`, and the token is a `WF_TOK_SPELL` naming its text. The
  readers of a `WF_TOK_SPELL`'s value (`wf_restore_spelled_ints` before lowering, the `#if` evaluators) reach
  `wf_pp_spell_lit_value_cold`, which decodes it again without `keep` and fails with clang's reason. A constant cut
  short by the end of its line still fails at once, since the rest of the line is no token.
- **Stray bytes** (#5450, and the control bytes but NUL, tab, LF, VT, FF and CR, #5914): always a `WF_TOK_STRAY`, which `wf_reject_stray_tile_cold` refuses after expansion and
  `wf_pp_reject_stray_tokens_cold` in a `#if`. The lexer doesn't ask whether it is inside a macro call: in `C(D)(@)`,
  with `C(x)` giving `x`, the call only exists after an expansion.
  Its `#` is the byte itself: only a literal's `\` and `"` get a backslash (#5973), so `#` of `\n` is a newline. A lone `\` left at
  the string's end is dropped, as in clang and gcc, and one in front of a string without a prefix is doubled, so that the
  string's quote keeps its own.
- **Numbers:** a malformed one is a `WF_TOK_PP_NUMBER` or a `WF_TOK_SPELL`, refused by the same readers (#5719).
- **Numbers behind an exponent's sign** (#5913): `0x1e+1` is one pp-number, whatever its radix (C17 6.4.8). The lexer makes a
  token of each word, dot and sign, and the interner joins them. A number that ends in an e or a p with a sign behind it, and
  isn't a constant such as `1e-5f`, becomes a `WF_TOK_NUMBER_HEAD`; the names behind it are interned with the rest of the
  tile, and then `wf_number_tails_cold` drops the pieces and gives the head its spelling. Every such number is invalid. The hot
  paths pay a test of one byte for each `0xHH` constant; the others already leave a number with a letter to the slow parser.
  `values/pp_number.c` cuts these numbers at every tile target from 16 to 80 (`wf_lex_piece_joins` keeps them whole). A letter
  in front of a quote is no prefix where it belongs to a number, as in `1.L"a"` (`wf_num_covers_cold`).

`wf_pptok` checks the rule as a matrix, 226 spellings in 45 places, so that a class of tokens or a kind of place is
tested whole. Each cell is a unit of its own, and its answer is the refusal or the value of its `s`.

- **Run:** `wf_gates --fixture pptok BUSTER_WF_CC [CLANG]`, by `wf_gates`' `self` gate. It takes about three
  seconds on four CPUs: 10,170 compiles by `buster-cc` and none by clang or gcc, whose answers are in `expected.tsv`.
- **`known.tsv`** lists the cells that are known to be wrong, by issue, with the driver's wrong answer. An unlisted
  wrong cell fails. So does a listed one that is right, since a fix removes its lines, and one that is wrong in another
  way. A crash, a hang, a refusal without a message or an object left behind fails even when listed.
- **Where clang and gcc differ**, `expected.tsv` has both answers (`CLANG || GCC`). Either is right, and a third fails.
- **To add a spelling or a place**, edit the tables in `tests/compiler/pptok.c` and write the answers again with
  `wf_pptok --refresh clang gcc src/samples/compiler/pptok/expected.tsv`. Without that the check fails on the cells that
  have no answer. When a bug is about one spelling, add the spellings like it, not only the one reported. Leave out
  units whose behaviour is undefined, such as one that stringizes a lone `\`.
