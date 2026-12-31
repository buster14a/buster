# Wavefront value fixtures: text and preprocessing

Fixtures of `src/samples/compiler/values/`, which the `self` gate runs: each unit is built by `buster-cc`
and by clang, linked with the same clang-built harness, and must print clang's values. The others are under
[types, constants and initializers](wavefront-fixtures-values.md) and [expressions, calls and code](wavefront-fixtures-code.md).
Part of [the wavefront guide](wavefront.md).

```sh
./build/wf_gates --fixture values build/buster-cc clang
```

- `literals.c`: floating literals the lexer splits into pieces, in plain use, both conditional arms, a macro
  and arithmetic. A signed exponent without a `.` (`1e-3f`, `0x1p-120L`, `12e-3f`) lexes as `1e` `-` `3f`,
  and intern parses the pieces in length buckets, so either piece may be parsed first.
- `numeric_literals.c` ([#5719](https://github.com/buster14a/buster/issues/5719)): valid C17 numeric constants
  adjacent to the malformed rows (radix, leading zero, suffix, exponent, hexadecimal-significand and size limits)
  and malformed pp-numbers kept only in stringizing, skipped groups and unused macro bodies. The `values` suite refuses
  the malformed constants directly, in `#if`, macro bodies, `sizeof`, `_Static_assert` and `case` with clang's
  ordinary numeric-literal diagnostic and no object; long decimal floats past the 60-byte hot parse prefix keep
  clang's values and types; a malformed spelling is classified cold only when its shape is found irregular, so
  well-formed constants keep the fast paths.
- `holes.c`: such literals in a unit with no macro use and no `1.5`-style literal, where the joined
  pieces' holes are the only reason to compact the tile.
- `def_burst.c` ([#5271](https://github.com/buster14a/buster/issues/5271)): consecutive `#define` bursts exercising
  inline 2-way AVX-512 T1M (`9..24 B`) zero-copy/`str_pool` interning + 4-way AVX2 T1S (`1..8 B`) hits in
  `wf_define_intern_fast`, unified SIMD `WfMacro` registration in `wf_register_define`/`wf_register_define_empty`
  (with out-of-line `BUSTER_WF_PRESERVE_COLD_OZ` cold hooks preserving `#5233` Part C's `batch_ident_persist`
  invariant), and 16-wide zero-call burst T1M+T1S prefetching in `wf_prefetch_define_burst_leaf` (triggered in
  `wf_handle_directive` on single-TU and header-recording runs). Covers duplicate-in-burst last-write-wins
  transitions (`INT->INT`, `INT->EMPTY`, `EMPTY->INT`, `__LINE__->INT`, `INT->__LINE__`, `FULL->FULL`,
  `FUNC->FUNC`), mixed `T1S`/`T1M`/`T1L`/`>56 B` tiers, `//` and spliced-`//` comment gaps, name splices,
  multi-line `/* ... */` comments, keyword `#define`/`#undef`, and repeated `#include "def_burst_hdr.h"` header
  bursts. Verified against clang on LF and CRLF, at every tile target from 16 to 80, and under ASan+UBSan in
  `san`.
- `dense.c` covers comments, inactive directives, decimal and hex initializers, unsized arrays,
  packed bitfields, nested calls and the six-register argument boundary. The 65 tile targets
  from 16 through 80 must each produce the default object's bytes.
- `tiles.c`: literals of up to five pieces at every column, at every tile target from 16 to 80. A lexing
  round must not end inside a literal, and each object must equal the default target's. Its 64 `int loneN = 7 / 1;`
  lines hung the driver at 17 of those targets before #5312's fix (below).
- `pp_grow.c` has 24 macros of 58 new names each, so that the first use of one of them fills the table of names while the
  loop that replaces macros reads it.
- `pp_late.c`: macros that are named for the first time by a condition, a text, an argument, `##`, `#`, `push_macro` or their own text, after they were defined again, removed or
  pushed, and names of all lengths. The unit is compiled alone, so its `#define`s wait for their names ([preprocessor](wavefront-preprocessor.md)).
- `pp_made_names.c`: names that `##` makes in a macro's text before the macro is used, which become a macro's later, and a chain of `##` in whose middle a macro's name is made.
- `pp_open_call.c`: a macro's text opens a call that the tokens behind the macro's use close (`#define F G(` and `F 1)`), with nested
  parentheses, several arguments, `#`, `##` and `__COUNTER__`, and with a call of what the first one leaves. Every tile target from 16 to 80
  must give the same object, since the call's end can lie in a later tile.
- `pp_order.c` checks what a macro call reads of its arguments, and when: a `__LINE__` in an argument, behind an alias or where its macro
  is used first, a `__COUNTER__` in several arguments, strings beside `##` (`L ## #x`), a `)` in an argument that an inner call drops,
  a macro that a call's own text names where its plan was made outside of that call, and macros that are the name of another one, used for the
  first time and again.
- `pp_replaced.c`: the name at the end of a pasted argument that came out of its own macro, which nothing replaces again, and `__LINE__` through an
  argument's macro in front of an `#if` that asks for its own line first.
- `pp_called_results.c`: which names are replaced where a macro's result is called: a callee's own name behind a `##`, a `(` that another macro leaves, what left nothing in between, and empty
  arguments.
- `pp_cut_call.c`: a directive inside a call that a macro's text opens, with the macro's own name in it.
- `pp_nested_change.c`: the same uses again and again while names two, three and four levels below them get a definition, another one, and none, by
  `push_macro` too, with a definition in between that none of them needs. A text that is kept past such a change gives other values.
- `pp_moved_ends.c`: macros that become a `)`, a `(` or a `,` in or behind a call that is only made of what another one left.
- `pp_unused_counter.c`: a `__COUNTER__` in an argument that the text doesn't use.
- `pp_waiting_operand.c`, `pp_empty_operand.c`: what a `##` takes from an argument that has a call or a made name left in it, and a hidden name beside an empty one. `pp_hidden_time.c`: how long
  a macro is hidden that an argument has used ([#6635](https://github.com/buster14a/buster/issues/6635)).
- `pp_read_again.c`: macros whose text becomes one that calls another macro: the name comes from an argument, from the number of the arguments or from a `##`, and may be hidden there;
  and long object-like macros in a macro's text.
- `pp_runs.c` ([#5717](https://github.com/buster14a/buster/issues/5717)) checks function-like names before directives,
  at the end of a header and across ordinary whitespace, including aliases, calls and pasted names. It also checks
  nested lookups across define, undef and pop, and a pasted `__COUNTER__` that selects another expansion before
  a conditional. Every tile target from 16 to 80 must give the same object. A batch repeats
  `pp_runs_replay.h` to replay the parent around the name at the end of its child.
- `pp_spill.c` ([#5717](https://github.com/buster14a/buster/issues/5717)) puts 262,144 null statements before
  each of two function-like names, one at header EOF and one before a directive. At the default target both
  names spill. Both must stay ordinary function calls. A 16-token target and a batch must give the cold object.
- `pp_tmpl.c`: C17 preprocessor bytecode template, redefinition invalidation (`pdep` dedup and `>272`
  overflow fallback), dynamic `__LINE__` pasting, Tag-7 SIMD burst, Tag-8 fast patching, hoisted
  object/function X-list streaming, hideset disjointness, `#exp` spacing, and `__COUNTER__` exactness,
  verified at every tile target from 16 to 80. Also ([#6326](https://github.com/buster14a/buster/issues/6326)) a name that
  `#`, `##` or an unused parameter took out of a plan, defined afterwards, and the blanks that `#` spells in a plan. And
  ([#6207](https://github.com/buster14a/buster/issues/6207)) a pasted name that one macro hands to another, a row for each place it can
  have, and the other calls that a plan could write out wrongly. Each of these rows was wrong before, but for the ones with a name that
  is no macro, which are there to stay in the plan.
- `va_comma_raw.c` ([#6980](https://github.com/buster14a/buster/issues/6980)): GNU `, ## __VA_ARGS__` and named
  `, ## args` raw substitution and rescan hide sets (`f(x, f(y))`, `g(z, g(1, 2))`, mutual recursion), omitted vs
  explicitly empty vs expands-to-empty arguments, zero/one/two/15/16 fixed parameters, 15/17/65-token variable
  arguments, `#__VA_ARGS__` and `__VA_OPT__` beside it, compiled `BUSTER_WF_BC_VA_COMMA` logging plans, `__COUNTER__`
  rollback, keyword macros, call-forming tail hazards, `#if`, and header re-inclusion (`va_comma_raw.h`), verified
  against clang at every tile target from 16 to 80, under `-std=c17`, and across batch header replay (`batch/va_comma`).
- `counter_if.c`: `__COUNTER__` read by `#if` and `#elif`
  ([#5317](https://github.com/buster14a/buster/issues/5317)), directly and through object-like and
  function-like macros, with text uses before, between and after; `#elif` after a false `#if`, in skipped
  `#if 0` and `#ifdef` groups and in a chain; two such conditionals in one function body; 300 declarations
  between a text use and the directive. Verified at every tile target from 16 to 80. The lexer evaluates a
  directive before the tile text lexed ahead of it is expanded, so a directive that reads the counter while
  such text waits undoes its read and stops the lex at its `#`, as `#define` does (`wf_pp_eval_if_cold`);
  an `#elif` found while skipping is evaluated when the next lex starts (`wf_lex_resume_elif_cold`).
- `if_depth.c` ([#5374](https://github.com/buster14a/buster/issues/5374),
  [#5364](https://github.com/buster14a/buster/issues/5364)): `#if` conditions nested 63 to 5,000 deep
  (sums, bare parentheses, unary operators, `?:`, macros, a function-like macro the flat evaluator reads
  through `wf_ifx` before a 3,000-pair nest, a spliced line over 4,096 bytes, `#elif`, a function body), a
  short line and a 600-byte line whose macros expand to 2,047 tokens, and `__COUNTER__` in a line expanded
  twice. `wf_pp_eval_if_cold` evaluates a line of fewer than 512 bytes in its stack buffers, as before, and
  a longer one in buffers mapped a token per byte (`wf_pp_eval_if_long_cold`); its operator and value stacks
  are as long as its token buffers, so nesting never overflows them. An expansion that fills its buffer is
  expanded again, with `__COUNTER__` restored, into buffers as long as the expander's, 524,288 tokens
  (`wf_pp_eval_if_regrown_cold`); a line past that fails the compile with a diagnostic, which the `values` suite
  checks with a 540,000-token line.
- `splice_skip.c` ([#5293](https://github.com/buster14a/buster/issues/5293)): in a skipped group a `#` is a
  directive only at the start of a logical line. A `#endif`, `#else`, `#elif` or `#if` that begins the
  physical line after a splice continues the line before it (a directive or code line, a `//` comment, a
  quote), unless only whitespace and comments precede it there (spaces, `/* c */`, `/* " */`, a block comment
  across lines). Its two includes of `splice_skip.h` check the same rule in include-guard detection. A CRLF copy
  (`splice_skip_crlf`, written by the `values` suite) runs too, and both at every tile target from 16 to 80. Joining
  splices inside tokens and directive names belong to `splice_token` ([#5312](https://github.com/buster14a/buster/issues/5312)).
  The skipped-group scan and the guard scan take the logical-line check only for a line-start `#` whose newline
  may be escaped (`wf_skip_hash_class` 2: a `\` or CR before it): `wf_skip_hash_after_splice_cold` lexes forward
  from where the group's last check stopped, with comment, quote and splice state, so a group's text is lexed
  about once there. The skipped-group scan makes that call between blocks, not inside its event loop, where a
  call kept the loop's state on the stack: on the 9700X `sqlite3.c`'s LEX stage retired 0.17 M more
  instructions with it inside, 0.03 M (0.18%) with it outside, for about 5,500 candidate `#`s in 2,600 groups.
- `hide_chain.c` ([#5372](https://github.com/buster14a/buster/issues/5372)): macro chains up to 300 levels deep,
  object-like and function-like, with `##`, through arguments and in `#if`, each ending in the macro at its top or
  entered in its middle, which the hide set must still hold. One ends in a call whose name and parenthesis have
  separate sets of over 300 identifiers, whose intersection is all of the chain (#6461): the search looked at the
  low 8 bits of a count, and missed up to 16 in 256. Hide sets are runs of identifiers in `pp_hs_pool`
  with no size limit (63 before): a run under 255 is named by its start and length, a longer one by a two-word
  descriptor that descriptors grow down to from the pool's top (`wf_pp_hs_name`). A set that adds to a run ending
  at the pool's top extends it in place, so a nested expansion shares the hide set around it and a plain chain
  costs a word a level (`wf_pp_hs_union_add`). A union tests the smaller set against the larger 16 identifiers at
  a time and writes only what is missing (`wf_pp_hs_union_two`), with no 64-entry buffer to drop identifiers. A
  `)` token d levels deep in a macro argument still takes a copy of its d-identifier set, so the pool's 131,072
  words hold about 510 such levels; parentheses fail at 256 before that (#5373). On the 9700X, against
  `a00a9e09`, Lua's `lvm.c` retired 37 K fewer instructions (21.897 M to 21.860 M), Lua's batch 35 K fewer and
  `sqlite3.c` 0.9 K more; the gate corpora's objects are unchanged. Parenthesized chains stay below 256 nested
  parentheses, and `#if` chains use none.
- `macro_nest.c` ([#5378](https://github.com/buster14a/buster/issues/5378)): function-like invocations nested in each
  other's arguments, 17 to 400 deep, through another macro, with two parameters and `__VA_ARGS__`, with
  self-referential function-like and object-like macros inside the nest, with `__COUNTER__` in the argument and in
  each level's body, and in `#if` lines 16 to 200 deep (true and false), which the same expander expands and which
  gave a wrong condition from 17 levels, silently. The Prosser expander needs a frame per argument being prescanned.
  Before, a 17th was copied unexpanded and its calls painted by the rescan. Now `wf_pp_expand_stream_cold` keeps its
  arguments and `__COUNTER__` in the engine (`pp_stream_args`) and runs the loop on 16 frames of its own stack
  (`wf_pp_expand_stream_local`, base's code but for one store on the path that needs a 17th: frame 0's count becomes
  `UINT32_MAX`); that result runs the expansion again from its start on 4,096 frames mapped on first use
  (`wf_pp_expand_stream_deep_cold`), with `__COUNTER__` given back. Every pending level keeps its argument in the
  expander's scratch, about 2 d² tokens at depth d, so `F(x) x + 1` nested 419 deep fills it (418 compiles): in the
  deep instance a full scratch or token stack fails with `macro expansion capacity exceeded` instead of compiling what
  is left, and the `values` suite checks that for a 600-deep nest that clang compiles. An expansion stream also fails with
  that diagnostic after `32 * pp_work_cap` token steps, so an exponential macro expansion stops before spending the
  fuzzer's timeout reaching the capacity; a main-tile expansion whose output fills its segment is refused with the
  same diagnostic rather than compiled truncated (#5468). Verified at every tile target from 16
  to 80. Also a macro whose own parentheses don't match, `3) + (4`, handed to another
  ([#6207](https://github.com/buster14a/buster/issues/6207)): it has to be this unit's first one.
- `pragma_in_body.c` ([#6124](https://github.com/buster14a/buster/issues/6124)): `#pragma STDC` and `#pragma pack` inside
  functions, one of them in a body that the optimizer leaves to `-O0`'s code, and the declarations after such functions
  ([#6139](https://github.com/buster14a/buster/issues/6139)), and pragmas in a statement expression, in front of its value too. `unity.c` has them in functions that a unity unit keeps back. See [the language guide](wavefront-language.md#pragmas-in-a-captured-body).
- `stringize_escape.c` ([#5917](https://github.com/buster14a/buster/issues/5917)): backslashes outside of literals in the operand of
  `#`. Each stays alone (C17 6.10.3.2p2), so `#` of `\n` is a newline and of `\u00e9` an é; both were spelled with two.
  clang and gcc drop one that would take the closing quote.
- `ucn.c` ([#5345](https://github.com/buster14a/buster/issues/5345)): string literal escapes and prefixes. A
  `\u`/`\U` escape is its code point's UTF-8 in a narrow or `u8` literal (`wf_unescape_str_cold`); a wide
  literal is decoded from its source straight to code units (`wf_unescape_wide_cold`): a source character or
  UCN gives its code point (a surrogate pair above U+FFFF in `u"..."`), a `\x` or octal escape one whole unit.
  `wf_unescape_adj_str_cold` writes a literal's elements at the widest piece's width (`wf_str_adj_width`), so
  `char16_t`, `char32_t` and `wchar_t` arrays (static, thread-local, local, members, rows, sized and unsized),
  `.rodata` pointers, `sizeof` and folded subscripts all take the same units. Constant evaluation, expression
  lowering and B1 get the element type from `wf_str_adj_element`. A bounded array can take a prefix. A
  literal placed by `wf_emit_str_lit_cold` needs room for its aligned start, every decoded element and
  the terminator. `wf_test_rodata_strings` checks the last element that fits and the first that does
  not, including adjacent pieces, escapes and wide elements. Adjacent pieces with two encoding prefixes
  and a `\x` too wide for its unit fail with a
  diagnostic, as clang refuses them; the `values` suite compiles one-line units for both. So do a `\x` without
  digits, a `\u` or `\U` that is cut short or names a character that C17 6.4.3 doesn't allow, and a wide literal's
  source character that isn't UTF-8 ([#5917](https://github.com/buster14a/buster/issues/5917)): `wf_ucn_error` has the rule for
  character constants, too. `wf_check_strs_cold` decodes the literals that nothing reads: a `_Generic`'s other associations, a
  `_Static_assert`'s message and what the typer passes over. One that is only stringized or dropped is never decoded.
  A `static inline` function's body that nothing needs isn't read, an attribute's text that the engine ignores and an
  `asm` clobber aren't either. Character constants are
  decoded by the lexer's `wf_scan_char`, not here ([#5419](https://github.com/buster14a/buster/issues/5419)).
- `char_const.c` ([#5419](https://github.com/buster14a/buster/issues/5419)): character constants in
  expressions, case labels, static initializers, enumerators, macro bodies and `#if`, LF and CRLF. A `\x` or octal
  escape is one code unit of the prefix's width, `\u`, `\U` and a UTF-8 source character their code point, a plain
  constant of one character a signed `char` and of more its last four bytes; `u'…'` is an `unsigned short`
  (`WF_TOK_INT64`), `U'…'` an `unsigned int` and `L'…'` an `int`. `wf_scan_char` reads one character, a simple
  escape and a short `\x` or octal escape below 0x80 inline; the rest go to `wf_char_const_cold`, which reads the
  prefix back from the source, and a prefixed constant is decoded again where its prefix token is dropped
  (`wf_lex_char_after_ident_cold`, and the preprocessor's prefixed branches). A constant whose prefix ends a tile
  goes to the next tile with it (`wf_lex_tile_end_prefix_cold`, #5452). An `INT` token's value stays below 2^31 (`#if` and 8-byte array
  elements read it zero-extended), so a negative one, `'\377'`, is an `int` `WF_TOK_INT64`. The `values` suite also
  compiles one-line units clang refuses, which must fail with a diagnostic (an escape or character too large for
  its type, a bad universal character name, several characters in a prefixed constant, `u8'\x61'` before C23),
  and unused macro bodies holding them, which compile. An empty constant, `'''` (a quote between quotes), a raw
  newline between quotes, or a constant cut short at a newline or the end fails with a diagnostic in code, macro
  bodies and `#if`, while an unused macro body or skipped group keeps it; the 3-byte path's `wf_char3_mid_lut`
  sends those shapes to the rare path. Verified against clang and at every tile target from 16 to 80. A closed
  constant that clang refuses fails only where it survives macro expansion or stands in a `#if`
  ([the preprocessor guide](wavefront-preprocessor.md#preprocessing-tokens-by-macro-place-5895)).
- `char_residual.c` ([#5451](https://github.com/buster14a/buster/issues/5451)): `u'a'` and `U'a'` in expressions,
  `sizeof`, `_Generic`, case labels, static initializers, enumerators and `#if`. The lexer's 3-byte path
  (`wf_lex_tile_core`) takes one byte between quotes only when the quote follows no word character, so a prefixed
  constant (and `u8'a'`, refused before C23) goes to the rare path, which decodes it with its prefix; and only a
  byte below 0x80 other than a backslash, so a lone byte above 0x7f, which is not UTF-8, is read by `wf_scan_char`
  as a signed char (a raw 0xE9 byte between quotes is -23, an `int` `WF_TOK_INT64`) and is refused in a prefixed
  constant. The `values` suite writes `char_raw.c`, whose constants hold such bytes, and compares its values with clang's;
  it also compiles `u8'a'` and `u`, `U` and `L` constants holding one such byte, which must fail. Verified against
  clang and at every tile target from 16 to 80. `wf_lex_tile_core` retires fewer instructions than before (the
  3-byte path no longer looks for a prefix), and the objects of SQLite and Lua are unchanged. A negative constant in
  a macro body (`#define N '\377'`) stays an `INT` token whose value is a negative int, so the readers that widen an
  `INT` to 64 bits sign-extend it: the 8-byte flat array path (`wf_init_flat_int_array_avx512`, packed and not),
  `wf_ifx_from_pp`, `wf_pp_eval_if_stacks` and the `- INT` and `(INT)` bodies' `HAS_INT` value. The fixture holds
  such bodies of one token and more in `long`, `unsigned long` and `long long` arrays, packed runs among them, and
  in `#if`.
- `splice_token.c`: backslash-newline splices inside tokens, comment openers and directive names, which C17's
  phase 2 joins (#5312, #5308): #5312's table, chained splices, character constants and literal
  prefixes, pp-numbers, `<<=` `...` `##`, `/\⏎/` and `/\⏎*`, a multi-line `#define`, a function-like macro's
  name cut before `(`, `#if`/`#ifdef`/`#elif`/`#undef` lines, spliced `#endif`/`#else`/`#elif` in skipped
  groups, comments between `#` and a directive name (active and skipped, including one across lines and one
  around a spliced name), splices between tokens and in strings, `__LINE__` on and after each kind, and 64 records
  of each of four kinds whose splices reach every lane of a 64-byte block. The `values` suite also builds
  `splice_token_crlf`, a CRLF copy it writes, with the same harness; both run at every tile target from 16 to 80.
  Its `splice_5308` cases compile with the wavefront driver, clang and gcc and compare exit status and global symbol
  sets (#5308).
- `pp_number.c` ([#5913](https://github.com/buster14a/buster/issues/5913)): numbers that go on behind an exponent's sign
  (`0x1e+1`), spelled by `#`, pasted, dropped and skipped, beside what only looks like one, and valid `0xHH` constants in the
  runs that are read together, at every tile target from 16 to 80. The suite's numeric rows refuse the ones that survive.
- `dollar_names.c` ([#6198](https://github.com/buster14a/buster/issues/6198)): names with a `$` as macros, parameters, objects
  and guards, in every directive that has a name, from one byte to more than 64, at every tile target from 16 to 80.
- `condition_groups.c` ([#5916](https://github.com/buster14a/buster/issues/5916)): the group that a `#if` takes with a macro call
  behind `0 &&` or `1 ||` whose replacement has operators outside parentheses, and with 15 to 66 tokens. Also `!`, `~` and `-` in front
  of a comparison or a sum, and names of directives in a skipped group that begin like `#else` and go on for 34 to 38 letters (#4961),
  and operators of every level, `?:` inside of groups, characters, queries behind a macro, comments and lines of more than 512 bytes.
- `operand_blanks.c` ([#6198](https://github.com/buster14a/buster/issues/6198)): tokens that touch, spelled by `#`: digraphs, numbers
  that start with a dot, dots, operators longer than any token, and the blanks of expansions that leave nothing, with case ranges
  and operators without blanks as code, at every tile target from 16 to 80.
- `gnu_va_comma.c` ([#6799](https://github.com/buster14a/buster/issues/6799)): GNU `, ## __VA_ARGS__` and named `, ## tail` comma
  elision and retained-comma whitespace: omitted vs explicitly empty vs expands-to-empty arguments, both spacing directions across
  definition and invocation, standard variadic controls, zero-fixed-parameter variadics, raw substitution and recursion hide sets,
  duplicate uses, `__VA_OPT__` and `__COUNTER__` interactions, digraph `%:%:`, and `#if` counts, at every tile target from 16 to 80.
- `splice_comment.c` ([#5968](https://github.com/buster14a/buster/issues/5968),
  [#5969](https://github.com/buster14a/buster/issues/5969), [#5970](https://github.com/buster14a/buster/issues/5970)): splices in
  comment ends and openers, before a `#define`'s name and in pragmas, and comments that go on over a `#define`'s line behind a `//` in a string, also as CRLF, both at every tile target from 16 to
  80. The suite's sweep puts each behind 0 to 139 bytes, over the edges of a 64-byte block.
- `splice_digraph.c` ([#5937](https://github.com/buster14a/buster/issues/5937)): splices in digraphs, as brackets, as a directive's
  `#` in active and skipped groups, and in macro bodies and `#` operands.
- Copies named `_blank` ([#5980](https://github.com/buster14a/buster/issues/5980)): the suite writes the `splice_*`, `hash_line` and
  `open_string` units with blanks behind each splice's backslash and runs them with the same harnesses.
- `splice_escape.c` ([#5775](https://github.com/buster14a/buster/issues/5775)): a splice inside an escape, behind its
  backslash (`"a\\⏎b"` is `"a\b"`) or between its digits, in plain and prefixed strings, character constants, macro
  bodies, arguments and stringizing, `#if`, `#line`, `#pragma` and skipped groups, with 0 to 70 bytes before it, so
  that it falls on both sides of a 64-byte block edge. The `values` suite runs it as LF and as CRLF, and at every tile target
  from 16 to 80. Its `splice_5308` cases `escape_*` hold the `#define` that dropped the rest of its file with exit 0
  and the strings that must be refused (`"p\\⏎\"q"`).
- `splice_stringize.c` ([#5893](https://github.com/buster14a/buster/issues/5893)): splices in the operand of `#`:
  inside plain and prefixed strings (0 to 70 bytes before the splice, both sides of a 64-byte block edge), and beside
  punctuators, identifiers, numbers, character constants, comments and stray bytes, with and without white space,
  through nested and variadic macros, and brackets and digraphs of a spliced macro body. The `values` suite runs it as LF and
  as CRLF, and at every tile target from 16 to 80.
- `counter_args.c` ([#5332](https://github.com/buster14a/buster/issues/5332)): `__COUNTER__` in macro
  arguments, directly and through macros, in nested calls, through `#`, `##` and `__VA_ARGS__`, with more than
  two arguments and with a parameter used twice. Each expansion takes the next value once: a SoA attempt that
  gives up returns the values it took before the call is expanded again (`wf_pp_phase2_slow_stop_cold`), and
  the Prosser expander prescans an argument once however many times its parameter is used
  (`WfPpExpFrame.pre_done`). Verified at every tile target from 16 to 80.
- `t1l_pp.c` ([#5322](https://github.com/buster14a/buster/issues/5322)): `25–56 B` preprocessor-interned
  identifiers via `##` token pastes (64 distinct identifiers spanning lengths 25–56), `#define`/`#ifdef`/
  `#ifndef`/`#undef`/redefine directives, a 40-byte include guard (`t1l_pp_guard.h`), dynamic `__LINE__`
  macro eviction, within-batch repeat patterns (1-, 4-, 8-, and 12-period), and `>56 B` identifiers.
  Verified at every tile target from 16 to 80; under ASan, `eng->t1_long` carries a poisoned trailing guard
  region so any out-of-bounds `T1L` access fails immediately.
- `str_char.c` ([#5448](https://github.com/buster14a/buster/issues/5448)): `#` on a character constant gives its
  exact spelling (plain, escaped, `L`/`u`/`U`, multi-character, inside larger operands, in a replacement list,
  through nested expanded operands and through an identity macro argument), not its value. In an argument the
  stringizer reads the constant from the current file right after the punctuator before it
  (`wf_pp_spell_char_src_cold`) and keeps it when its value matches. A nonnegative plain or `L` character constant
  in source or in a macro body is a `WF_TOK_SPELL` token whose data is the source offset of its spelling; a `u` or
  `U` constant or a negative one stays a `WF_TOK_INT64` pool entry for its value and type, with the spelling in
  `eng->i64_src`. `wf_restore_spelled_ints` decodes a `WF_TOK_SPELL` token to `WF_TOK_INT` with its value before
  lowering so it takes the unchanged INT path and uses no i64 pool entry.
- `str_int.c` ([#5448](https://github.com/buster14a/buster/issues/5448)): `#` on a hex, octal or binary constant
  written in an argument right after a punctuator keeps its spelling: `wf_pp_spell_int_src_cold` reads it from the
  source when its value matches the token's, which holds only the value. A leading-zero, hex, octal, binary or
  incomplete `0x`/`0b` constant in source, a macro body or a directive buffer becomes a `WF_TOK_SPELL` token naming
  its source offset (the source lexer, its fast 2-digit SWAR path, the hex bursts and `wf_pp_parse_num_tok_cold`
  emit it) and is restored to `WF_TOK_INT` before lowering; it stays spelled through macro arguments and nested
  expanded operands. An incomplete `0x`/`0b` pp-number keeps its spelling through `#` and paste, but one that
  survives into code or `#if` is refused with clang's diagnostic instead of becoming zero
  (`wf_pp_spell_lit_value_cold`, reached before `wf_restore_spelled_ints` converts tokens). A token paste spells its
  operands and lexes the result back with the spelling recorded (`wf_pp_paste_pair_cold`; the suffix
  `INT##(u|L|LL|ul)` fast path records `eng->i64_src`), so `XSTR(CAT(0x,10))` and `XSTR(CAT(1,11))` keep `0x10`
  and `1LL`. The fast `#define` classifiers send a multi-byte leading-zero value
  to the lazy body parser (`BUSTER_WF_DEF_KIND_LAZY`) so that spelling stays, and ordinary 32-bit macro-body
  literals never consume the fixed i64 pool; the generated non-stringizing 138,240-literal case checks that. Batch
  macro/template replay refuses `WF_TOK_SPELL` tokens whose offsets name one unit's source, and header recording
  restores them before copying tokens. `wf_pp_spell_lit_value_cold` decodes the common one-character/simple-escape
  constants and 2-digit octal / short `0x` hex spellings before its cold fallback. `wf_restore_spelled_ints_range`
  ([#5704](https://github.com/buster14a/buster/issues/5704)) compresses each 16-token group's spelled offsets and
  token positions into two 64-entry buffers, and `wf_spell_decode_batch` decodes them eight to a zmm register, a
  literal a quadword lane: `0x` and one to eight digits under 2^31, or a plain constant without a backslash (99.6% of
  `raddbg_main.c`'s 107,249 and 96.3% of `sqlite3.c`'s 7,087); other shapes take the cold function. On the 9700X,
  against a call a token, `raddbg_main.c` reads 0.986 of the user cycles, `sqlite3.c` 0.995 and `radbin_main.c`
  0.999 at four placements, with identical objects; prefetching the spellings and a four-wide decode inside the
  scan's groups did not pay
  ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5704-spelled-literal-restore-2026-12-21)).
- `spell_batch.c` ([#5704](https://github.com/buster14a/buster/issues/5704)): 133 spelled literals in one tile, so
  `wf_restore_spelled_ints_range`'s batch passes 64 entries and carries the rest into the next, with cold fallbacks
  (escapes, octal, binary, multi-character, `L` and long hex spellings) on both sides of the flush, and a last batch
  of five fast and cold lanes whose final literal is the last byte of `spell_batch_tail.h` (no newline follows it),
  so the decode reads into the zero padding after the file. The `values` suite compares values with clang and checks every
  tile target from 16 to 80, where the walks' last chunks hold every number of lanes from one to eight.
- `long_tokens.c` ([#5971](https://github.com/buster14a/buster/issues/5971),
  [#6175](https://github.com/buster14a/buster/issues/6175)): names of 254 to 300 characters that differ in the last one
  only, and `#`, `##` and `__FILE__` on both sides of the preprocessor's stack buffers (256, 1,024 and 4,096 bytes) and up
  to 51,000 bytes. No spelling is cut. A stack buffer that is too small makes the same function run again on the heap:
  `wf_pp_stringify_long_cold` for operands that a macro gives, `wf_pp_stringify_soa_long_cold` for those straight from the
  source, `wf_pp_paste_long_cold` for `##`. The unit has rows for each. Where the tile's length of a name is its byte's
  largest value, 255, the source gives the rest (`wf_tile_name_length`).
  - **The limits,** both refused by name: a name has at most 65,535 characters, since its length has 16 bits, and a string
    that `#` makes has to fit in the source arena.
  - **`wf_vl_long_names`** writes units with names of 65,535 characters in the source and in a header that each includes
    twice. Alone, in a batch, in reverse and with `--no-demand` they give the same objects, which link with clang's
    harness.
  - **C++:** `src/samples/compiler/cxx/text-long.cpp` has raw strings and prefixes of those lengths.
- `str_lit.c` ([#5448](https://github.com/buster14a/buster/issues/5448)): `#` on a literal the engine keeps in its
  pools (a suffixed or wide integer, a floating constant, a u, U or negative character constant, and a plain
  integer or character constant from a replacement list) keeps its exact spelling at every macro level, including a
  suffix pasted onto an integer by `CAT(1,u)` or `CAT(1,LL)`. The pool entry records where the literal is spelled
  (`eng->i64_src`, `eng->f64_src`, tagged with the unit that wrote it), and `wf_pp_spell_tok_cold` copies it from
  there.
- `line.c` ([#5448](https://github.com/buster14a/buster/issues/5448)): direct and macro-expanded `#line` operands
  are parsed as decimal digit sequences from their full expanded spelling, so leading-zero spellings (`0007`,
  `0010`, `0009`, and a 70-zero operand) set lines 7, 10 and 9 rather than octal values or pp-numbers, matching
  clang. `line_sat.c` ([#5527](https://github.com/buster14a/buster/issues/5527)): a huge `#line` operand clamps to
  `INT32_MAX`, and moving across later newlines returns `INT32_MAX` instead of overflowing. The cached logical
  line stays wide and is clamped only when `__LINE__` is returned, so forward saturation followed by a backward
  lookup agrees with a fresh lookup, as `--test` checks together with restoring that wide line from a saved
  include-point anchor.
- `directive_name.c` ([#6340](https://github.com/buster14a/buster/issues/6340)): the valid neighbours of the `directive
  name` refusal rows ([rules](wavefront-preprocessor.md#names-in-directives-6340)): null directives, blanks, comments and
  splices around macro names, each form of a parameter list, a list that ends at byte 63, 64 and 65 of the line's load,
  line markers, and names that are none in a skipped group. `directive_lone_hash.h` is a file of one byte, `#`: the
  fuzzer, which starts from every fixture, found a read of the byte in front of such a file.
- `directive_text.c` ([#6240](https://github.com/buster14a/buster/issues/6240)): strings in `#line N "file"`, in
  `#include` through a macro, and in `#if` and `#elif` lines with a splice. Their text is copied to a buffer before it
  is lexed, and a string's scan loads 64 bytes at a time, so 64 zero bytes follow the copy. The `msan` gate compiles
  the unit, and `line_marker.c`, and stops on a copy without them. `dt_has_macro` asks for headers behind macros with
  `__has_include` ([#6208](https://github.com/buster14a/buster/issues/6208)).
- `str_prefix.c` ([#5448](https://github.com/buster14a/buster/issues/5448)): `#` on a string literal keeps its
  `L`, `u`, `U` or `u8` prefix and the operand's spacing, at every macro level, from an argument or a replacement
  list (`#define U8STR u8"y"` then `XSTR(U8STR)`). The lexer drops the prefix token, so `wf_pp_str_prefix_cold`
  reads it back from the bytes before the quote, as lowering's `wf_str_lit_prefix` does; an arena copy keeps the
  `u8` prefix's two bytes before the quote.
