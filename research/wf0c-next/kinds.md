# Which token kinds the quick readers take

A reader that looks at several tokens at once takes what its masks, words or tables let through. If two of the bits that tell two kinds apart aren't asked, an
invalid program compiles: `h(q->m, a]);` did. This is the list of all such places in `src/buster/compiler`, what each takes, and what of it is wrong.

Head of the list: ed805d24. Base: main 3204fc70.

## What was wrong

| program | the branch | main | cause | fix |
| --- | --- | --- | --- | --- |
| `sizeof(a * T])`, `sizeof(a, T])`, `sizeof((T]))`, `sizeof(1 * const])` with `typedef int T`, also in `typeof` and `_Generic` | takes it | refuses it | the typer (`wf_infer_expr_type_cold`) took whatever can start a type for a value, and nobody asked about the `]` behind it | a1ba911f |
| `_Generic(T], int: 1, default: 2)`, `_Generic(const], …)` | takes it | refuses it | the typer's look at the end of an operand let any token stand behind a word or name of a type | df8ae5e1 |
| `a = T;`, `h(T, a)`, `return a * T;`, `sizeof(a * T)` | takes it | takes it | `wf_leaf_slow` makes an `int` of every name that it doesn't know what to do with | a1ba911f |
| `sizeof(a const)`, `_Generic(T x, …)` | takes it | takes it | as in the second line | df8ae5e1 |
| `x = auto;`, `h(float, 1)`, `return double;`, `register + b` | takes it | takes it | the range of the kinds that start no operand in `wf_expr_rare_atom_io_cold` ended at `sizeof` (93), and 94 to 111 went on as a value | 6a9de90e |

All of it stands in cold code. The lines in `src/samples/compiler/diag/errors.txt` are `keyword_as_value` to `qualifier_behind_operand_of_sizeof`.

The new refusals went too far twice, both in the typer, which gets to see types only where it can't read them as such:

| valid program | refused since | fix |
| --- | --- | --- |
| `_Generic(T *(T), int: 1, default: 2)`, a function's type | a1ba911f | a4d0b2a5 |
| `sizeof(a + _Generic(T *, int: 1, default: 2))`, a type that a `_Generic` inside of an operand selects by | a1ba911f | d3a95a3b |

Seven lines with `ok` behind those of the refusals keep the valid neighbours. The refusals are the ones of the table above; there are no others.

## What stands behind every reader

1. `wf_pair_scan` (`lower_token_pairs.c`) looks at all neighbours of the whole tile before any reader does and refuses those that no C program has: `1 x`, `x 1`,
   `, )`, `( ,`, `; ]`, `+ ;`, `* =`, `int 3`, `x return`. So a loose reader matters only where each pair of neighbours is one that C has somewhere. Behind a name
   these are `( ) { } [ ] ; , : ? . ->`, every operator, a name, a qualifier or storage class, and every kind from 128 on.
2. `wf_structure_core` counts parentheses and braces. It doesn't count brackets, and doesn't ask whether a `(` is closed by a `)`: that is what a reader has to do
   with a `]` or `}` in the place of a `)`.
3. `wf_reject_stray_tile_cold` refuses `@`, `` ` `` and what is left of `#` and `##`.

## How it was asked

* `research/wf0c-next/tools/kindplaces.c` is the engine with another `main`: it calls the readers and tables themselves with each of the 256 kinds, all pairs, all triples and strings of
  four, and prints which they take.
* `research/wf0c-next/tools/kindsweep.c` (programs in `research/wf0c-next/tools/kindsweep.txt`, places in `research/wf0c-next/tools/kindslots.txt`) changes small programs and
  compares two builds (exit code, message, object); `research/wf0c-next/tools/kindsweep.py` asks clang about what they take.

| programs | how many | that only the branch takes |
| --- | --- | --- |
| 87 small programs, each token replaced by and preceded by each of 57 words, and taken out | 837,924 | none |
| the same with one word of every other kind that a file can spell (85) | 1,107,727 | none |
| two separators within 24 tokens replaced at once, by all pairs of 9 | 1,425,587 | none |
| what declares something as a header of two files in a batch, so that the demand pass reads it: single words, pairs, slots | 527,797 | none |
| the same behind 3,000 declarations, where a definition's head is learned | 163,583 | none |
| every string of up to four words (some three) in 41 places of a program | 2,132,806 | 12, `sizeof(a * T])` |
| every string of up to five words with a type's name among them in 19 places | 1,502,994 | 144, `_Generic(T])` |
| the lists with types again after the fixes, longer | 893,916 | none |
| all of the first list, and 24 of the places, at -O2 with buster-opt | 1,246,027 | none |
| `breakfuzz.py` with `PUNCT=1` over 735 samples | 19,000 | none that clang refuses |

Where the two builds differ otherwise, it is one of these: main prints `fatal error: wavefront compile failed (t.c): …` for the same message; a stray `]` in an operand
that is only typed has the message of 5941733a; `restrict` on what is no pointer to an object is refused, and comes behind the other faults of the same specifiers; and
macros that main expands wrongly. Of the programs that only the branch refuses (some 6,500) clang refuses each one.

## What is valid still compiles

`research/wf0c-next/tools/typeplaces.py` puts 142 types into 281 places: `sizeof` and `_Alignof`, `__typeof__`, `_Generic` as what it selects by and in the associations,
casts, compound literals, `__builtin_va_arg`, `__builtin_offsetof`, `__builtin_types_compatible_p`, `__builtin_choose_expr`, the atomic, overflow and object builtins,
statement expressions with declarations, attributes, `_Static_assert`, bounds, bit widths, enumerators, `case` labels and `asm` operands. The types are plain ones,
typedefs, pointers, arrays, functions and pointers to them, records, unions and enumerations with and without a body, qualified, atomic, aligned, vectors, variable
length arrays and `__typeof__` of each other. Each pair stands in several of 21 contexts, evaluated and only typed, and in constants at file scope. A list of its own
hides the typedef's name behind a variable, a parameter, a member, a label, a tag, a constant or another typedef. The rest nests places at random.

| build | programs | clang -std=gnu17 and main 7bb71993 compile | of those refused, -O0 and -O2 |
| --- | --- | --- | --- |
| a53b0eeb | 97,604 | 53,126 | 215, all `_Generic(TYPE, …)` inside an operand that is only typed |
| d3a95a3b | 179,562 | 94,162 | none |

The objects at -O0 are main's in all of them. Some 6,100 more clang compiles and both builds refuse, with the same message: builtins that main doesn't have
(`__builtin_classify_type`, `__builtin_alloca` and others), `_Generic(TYPE, …)` with an array's or an atomic type, which is clang's extension and which the typer doesn't
read, a statement expression or a changed object in a constant, and forms of `asm`. One program that isn't C, `&((int (*)[n])"s")`, ended both builds by a division by
zero; the branch compiles it now like the same without a literal.

## The places that the branch added or changed

"Exact" means that each token is compared with one kind, or lies in a range or table that has just the kinds listed.

| place | what it looks at | kinds that it takes | wrong ones | who asks |
| --- | --- | --- | --- | --- |
| `wf_call_plain_args` | 8 tokens as four pairs in one word | first of a pair: name, integer, string, character constant; second: `,` `)` `]` `}`. Of 3 million lists of four over 12 kinds none is counted wrong | `]` `}` | `wf_direct_call_body`, its only user: `)` ends the call, anything but a `,` is an error (d868e747) |
| `wf_call_plain_values_warm` | the kinds of the pairs that were counted | as counted; a name whose value isn't one load ends the run | – | |
| `wf_is_simple_assignment` | 4 tokens in one word | exactly `name = name ;` and `name = integer ;`: 2 of all 2^32 words | – | |
| `wf_enum_run` | 2 or 4 tokens in one word | exactly `name ,` and `name = integer ,`; the last one before the `}` goes the slow way | – | |
| `wf_items_read` (parameters, kept parameters, members) | 32 tokens by masks | `const`* and one of: `void` `char` `short` `int` `long` `_Bool` `float` `double`, `unsigned` alone or with the next of `char` `short` `int` `long`, a typedef's name, `struct`/`union` with a name; then `const`, `*` with `const`/`restrict`, a name right in front of the separator. Of 16,973,329 strings of up to four tokens it takes 476 as parameters and 119 as members, and clang all of those | – | |
| … its separator and stop | the next token | `,` or `)` for parameters, `;` for members, the list's length for kept ones | `BUSTER_WF_NO_STOP` is 255 and so is `WF_TOK_OTHER` | none can be in a tile: `wf_intern_tile` and the expansion drop them |
| `wf_plain_members_warm`, `wf_materialize_plain_proto_cold`, `wf_fs_define`, `wf_params_take` | the lanes of `wf_items_read` | as above; the end of the list has to be the end of what was read, and `, ...` is compared as one word | – | |
| `wf_fs_read_phrase`, `wf_fs_learn_phrase` (heads of declarations, up to 8 tokens; not changed) | 8 tokens by masks and `wf_spec_bit` | the specifiers of a declaration in any order that makes a type, one typedef's name or tag, `*` and qualifiers behind it; of all strings of up to three tokens 3,119, and clang all but 445 of those | `__extension__` behind another word, `int __extension__ f(int);`: main's, too | the token behind the head is compared with `(`, `;`, `[` |
| `wf_fs_phrase_run`, `wf_fs_listed_decl`, `wf_fs_inline_run` | the first bracket or `;` in 16 or 8 tokens, `( name ) (` as one word | the first of kinds 16 to 23; the phrase refuses all but `(`, `;` and `[` | – | parameters aren't read before the function is used, as on main |
| `wf_fs_keep_members`, `wf_parse_struct_spec_cold` | a body that waits | any but `enum`, a pragma, a string, `_Complex` and a `{` that isn't behind `struct`/`union` | – | read when something asks for a member or the size; an unused one is never read, as on main |
| `wf_dm_plain_item` | 64 tokens by `wf_dm_plain_class` | name `( ) ; *`, the types' keywords, `typedef static extern const volatile inline restrict`, `__attribute__`, `__extension__`, `_Noreturn`; one name that is declared and one type | the order of the keywords isn't asked | it says only where an item ends and which name it declares. Whoever uses the name reads the item |
| `wf_dm_marks_cold`, `wf_dm_index_seg_cold`, `wf_dm_at_file_scope` | brackets by range (16 to 21), `;`, `=`, `struct union enum`, `{`, a pragma | exact | – | |
| `wf_eval_expr`: name or integer, `name (` | kind less 1 at most 1; two kinds in one word | exact | – | |
| … `-1` and `~1` | `wf_op_lut32`'s sign for the token behind | any but `(` `[` `.` `->` `++` `--` | – | the walk reads the next token as behind any constant |
| … `->` and `.` | kind or 1 equals 27 | 26 and 27 | – | |
| … what is no operator behind an operand | `wf_op_lut32` is 0 | ends the expression | – | each caller asks for its own token: `wf_expect`, `wf_stmt_end_rare` |
| `wf_expr_rare_atom_io_cold` | a range | strings and numbers, `sizeof` `_Alignof` `_Generic`, the builtins | 94 to 111 | fixed, 6a9de90e |
| `wf_leaf_slow` | the kind, then what is bound to the name | numbers, strings, names of objects, functions and constants | a typedef's name | fixed, a1ba911f |
| `wf_infer_expr_type_cold` | the kind; `wf_can_start_type` for the rest | as `wf_leaf_slow`; whatever can start a type if the whole operand begins with a type | a type's name or keyword anywhere, and any token behind it | fixed, a1ba911f and df8ae5e1 |
| `wf_expr_split_cold` | 64 tokens: operators by `wf_split_order`, what an operand ends with | an operand ends with `) ] }`, a kind up to 6, or `++`/`--` behind one of these; operators are `,`, `?` and the binary ones | – | it only says where to split; each part is typed by itself |
| `wf_const_ints_cold`, `wf_eval_const_expr_named_cold` | kind by kind; `|` to `%` as a range (45 to 60) | integers, names of integer constants, `( )`, `| ^ & == != < <= > >= << >> + - * / %`; comparisons end the quick way | – | the caller asks for `,` `}` `]` `:` |
| `wf_stmt_local_decl_impl_warm` | the token behind a declared name by a word of 64 bits | `;` `,` `=` | – | |
| `wf_call_cuts` | 64 tokens: `,` at the call's depths, `[` and `?` | exact | – | the arguments are read up to their cut and have to end there |
| `wf_init_find_elem_end_cold` | `}` one level out, `,` at the level | exact | – | |
| `wf_addr_word` | `&` with the tokens around it | a value in front: name, integer, string, `]` `++` `--` | not `)`, character and floating constants | it only counts how many addresses may be taken; more is safe |
| `wf_arg_needs_eval_cold` | 64 tokens: assignments, `++ -- [ . ->`, calls, `({`, the va_ and atomic builtins | exact | – | it only decides whether code is made |
| `wf_has_pragma`, `wf_take_body_pragmas_cold`, `wf_lower_tile` | a pragma; `{` or a string among parameters | exact | – | |
| `wf_emit_assign_op`, `wf_emit_binop_slow`, `wf_expr_binop_io_cold` | tables by kind & 63 | asked only with an operator that `wf_op_lut32` has | – | |

`wf_params_fit_registers`, `wf_bind_func_few_cold`, `wf_type_with_lanes_cold`, `wf_param_word_of_row_cold` and `wf_apply_prefix_warm` work on types' words, not on
kinds. `wf_unescape_adj_str_cold`, `wf_eval_sizeof_size_cold` and the scan in `wf_leaf_slow` look at a string's bytes.

## The places that are main's

All of them compare with single kinds unless something else is said.

| place | kinds that it takes |
| --- | --- |
| `wf_role_lut` POSTFIX | `( [ . -> ++ --` |
| `wf_role_lut` STMT_PREV (`wf_stmt_can_start`) | `) { } ; :` `else` `do` `__extension__`, a pragma |
| `wf_role_lut` UNARY | `~ & + - * ! ++ --` `__real__` `__imag__` |
| `wf_role_lut` TYPE_START (`wf_can_start_type`) | the types' keywords, the qualifiers and storage classes, `struct union enum typeof`, `__attribute__`, `__extension__`, `_Alignas`; a name if it is a typedef's |
| `wf_role_lut` AFTER_TDEF | `( ) [ *`, the qualifiers, `__attribute__`, `__extension__`, `_Complex` |
| `wf_role_lut` DECL_AFTER, QUAL | `; , =`; `const volatile restrict` |
| `wf_spec_bit` (`wf_spec_run`) | the 24 words of a specifier list that are one token without an operand; `_Atomic`, `_Alignas`, `typeof`, tags and names are read apart |
| `wf_param_words_of_kind` (`wf_params_read_alike`) | name `( ) , . *`, the types' keywords, tags, qualifiers; both lists have to be the same but for the names of parameters |
| `wf_type_qual_lut` | `const volatile restrict`, `_Atomic` |
| `wf_stmt_follows` | any but `}` `case` `default` |
| `wf_next_comma_at`, `wf_comma_lanes`, `wf_find_rparen_depth`, `wf_next_of_kinds`, `wf_kind_run_end`, `wf_has_kind`, `wf_may_have_comma_operator` | the kind asked for, at the depth asked for |
| `wf_fs_param_tokens` | up to the `)` of depth 0; no `{` and no string on the way |
| `wf_attr_memo`, `wf_fs_tail_effect` | a list that is token by token the one that was read before |
| `wf_proto_names_repeat`, `wf_params_declare_tag` | names behind no `,`; `struct union enum` (72 to 74) with a name |
| `wf_leaves_no_read` | an assignment (32 to 42) outside of all parentheses, or a call of a name; it only says that nothing has to be read |
| `wf_init_flat_*` | `{ name|integer|1L , … } ,` compared with the pattern of the first row; `{` and `}` may be left out only as in that row |
| `wf_try_match_narrow_str_ptr`, `wf_try_parse_init_sizeof_str` | `"…"`, `("…")`, `(T*)"…"`, `sizeof("…")` with `+`/`-` an integer, and `,` or `}` behind |
| `wf_jump_origins_cold`, `wf_ai_read_kinds`, `wf_body_packed_after_cold`, `wf_lazy_structure_slice`, `wf_count_body` | keywords of jumps; classes of the tokens of an inline body, whose text was read before; brackets |

## What both builds take although it isn't C

clang refuses these, main and the branch don't. They come from a reader that steps over what it doesn't need, not from a mask. None is new, and they are left as they are:

* what stands in an unused prototype, and in an unused structure's body as far as its neighbours are possible: nobody reads them;
* the words of an `__attribute__` that nobody knows, and wrong separators in its list;
* builtins without parentheses (`x = __builtin_inff;`, `__atomic_load_n;`): known in `errors.txt`;
* tokens behind the last argument of `__builtin_va_arg`, `__builtin_va_end`, `__builtin_constant_p`, `__builtin_choose_expr` and the atomic builtins;
* `__extension__` behind another word of a declaration;
* `sizeof` in front of a type without parentheses (`sizeof const (int)`), and an operator in front of the parentheses (`sizeof -(int)`);
* `{ .m + 1 }` for `{ .m = +1 }`, `default 1` for `default: 1`, `_Generic(T + 1, …)`, `_Generic(T, a, …)`;
* everything that is about types: assignments to rvalues, integers for pointers and the like, a different list.
