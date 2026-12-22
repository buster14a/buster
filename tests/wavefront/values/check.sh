#!/usr/bin/env sh
# usage: tests/wavefront/values/check.sh BUSTER_WF_CC [CLANG]
# Value fixtures (#4961): each unit's functions, built by the wavefront production driver and by clang and linked
# with the same clang-built harness, must print the same values. For tiles.c, dense.c, pp_tmpl.c, two_phase.c,
# unity.c, zero_fill.c, counter_if.c, counter_args.c, splice_skip.c, splice_escape.c, splice_stringize.c, hash_line.c
# and splice_token.c (LF and CRLF), t1l_pp.c and hide_chain.c every tile target from 16 to 80 must give the default
# target's object. unity.c links only if the functions nothing names are left out, and its two `used` functions must
# be in the object. elide.c is checked at every tile target too, and each case of elide_refuse.c must be refused
# within 10 seconds with clang's diagnostic, as clang refuses it (#5375). if_depth.c nests #if conditions past the
# general evaluator's old limits (#5374, #5364).
# cl_elide.c, unsized array compound literals of aggregates under brace elision (#5421), is checked at every
# tile target too.
# scalar_excess.c's braced scalars hold excess values, which clang discards (#5422).
# anon_member.c's braces initialize anonymous struct and union members, not their first fields (#5474).
# agg_copy.c copies aggregates of 8 to 72 bytes at every copy site and zeroes 8 to 520 bytes, with guard bytes around
# each destination: copies of 9 to 64 bytes are 8-byte moves and zeroing of 16 to 504 goes through xmm15, both with
# overlapping tails (#5287); also checked at every tile target, since its copies to stack arguments mix ordinary mops
# with raw ones.
# macro_nest.c nests function-like invocations in arguments past the 16 prescans the expander once kept (#5378); a
# nest 600 deep, which clang compiles, needs more scratch than the expander has and must fail with its diagnostic
# instead of compiling an argument cut short. A function-like macro's '#' without a parameter is refused with clang's
# diagnostic (#5468).
# A unit named X_crlf is X.c with CR LF line ends, written with its X*.h headers to the scratch directory; it uses
# X_main.c.
# digraph.c (#5303) holds digraphs as punctuators and directive introducers (active, skipped, in a header included
# twice), in stringizing and pasting; also at every tile target.
# pragma_op.c (#5303) holds the _Pragma operator in declarations, statements and expressions, also at every tile target;
# a _Pragma that acts on the preprocessor (once, push_macro, pop_macro) or whose operand isn't a string literal must
# fail with a diagnostic.
# def_burst.c (LF and CRLF) exercises consecutive #define bursts across T1S/T1M/T1L/>56B tiers, duplicate-in-burst
# last-write-wins transitions, comment/splice gaps, keyword define/undef, and header bursts (#5271).
# lit_prefix.c places L, u, U and u8 literals so that each prefix ends a lexer tile at some target, which must leave
# the prefix to the next tile with its literal (#5452); it is checked at every tile target too.
# paren_depth.c nests parentheses 255 deep and is checked at every tile target too; at 256 and beyond, where the tile's byte paren depth would wrap, the engine
# must fail with its diagnostic while clang compiles the unit (#5373).
# brace_depth.c nests compound statements 253 deep in function bodies and is checked at every tile target too; at 254
# and beyond, with and without a local per level, where the tile's byte brace depth reaches the control stack's 255
# sentinel or wraps, the engine must fail with its diagnostic while clang compiles and runs the unit (#5418).
# An unmatched ')' or '}' is refused as an unmatched closing delimiter, not as a nesting-depth limit (#5468), even
# when a later opener wraps the depth byte in the same scan; the first token-order fault decides the diagnostic.
# pragma_pack_body.c puts #pragma pack inside struct bodies; each struct keeps the packing of its opening brace,
# as clang does (#5430).
# line.c checks direct and macro-expanded #line leading-zero decimal line numbers (0007, 0010, 0009 and a
# 70-zero spelling) against clang (#5448). line_sat.c checks that huge and maximum #line operands saturate at
# INT32_MAX instead of overflowing when lines move on (#5527).
# A #line filename that does not close on its line is refused with clang's "invalid filename for #line directive"
# (#5761's merge-queue fuzz campaign).
# line_marker.c checks GNU line markers `# N "file" [flags]` in the main file and in an included header against
# clang (#5613).
# numeric_literals.c holds valid C17 constants beside #5719's malformed shapes and malformed pp-numbers kept only in
# stringizing, skipped groups and unused macro bodies; its values match clang's, and check.sh refuses the malformed
# shapes with clang's ordinary numeric-literal diagnostic.
# str_char.c stringizes character constants, which keep their exact spelling, prefix and escapes included, in
# arguments and replacement lists and through nested expanded operands (#5448).
# str_int.c stringizes hex, octal and binary constants written in an argument or a replacement list, which keep their
# spelling at every macro level (#5448).
# spell_batch.c's spelled literals are restored in batches (#5704): 133 in one tile, so a batch passes 64 entries and
# carries the rest, cold fallbacks on both sides of the flush, and the last batch is a partial chunk of fast and cold
# lanes whose last literal is the last byte of spell_batch_tail.h; checked at every tile target too.
# str_lit.c stringizes literals the engine keeps in its pools (suffixed and wide integers, floating constants, u, U and
# negative character constants, and plain integers and character constants in a replacement list), which keep their
# exact spelling at every macro level (#5448); check.sh also generates a non-stringizing 138,240-literal TU to check
# that ordinary 32-bit macro-body literals do not consume the fixed i64 pool.
# str_prefix.c stringizes string literals, which keep their encoding prefix and spacing, in arguments and replacement
# lists (#5448).
# stray.c keeps '@', '`', '\\' and non-ASCII bytes where clang accepts them, including discarded, stringized and
# expanded macro arguments and a '\' in a replacement list; each stray refusal row (printf %b, so \\n ends a line) puts
# one, or a '#' or '%:' that starts no directive (#5912), in active code, a used macro's body, a macro argument that
# survives, or a #if line, clang refuses it, and the engine must fail with its stray diagnostic; a non-ASCII byte in an
# identifier or a used macro argument must fail with the engine's own (#5450).
# addr_const.c initializes static objects from address constants that are cast, offset, subtracted, compared or
# tested for truth, and each case of the address refusal list below, which clang refuses too, must fail with the
# engine's not-a-compile-time-constant diagnostic and leave no object (#5577). It also takes the address of string
# literals' elements, plain and wide, by subscript, dereference and offset (#5860).
# tls_addr.c (#5850) initializes thread-local objects at file and block scope from address constants: objects, string
# literals, functions, compound literals and labels, in scalars, arrays and structures. It prints them beside the .data
# objects at the same offsets, in two threads; it is checked at every tile target too. The tls_addr checks also want
# every such relocation in .rela.tdata with none in .rela.data, in a batch as well, and an address of a thread-local
# object refused.
# tls_label.c (#5850, #5857) has label tables, thread-local and shared, whose relocations have the same indexes in their
# sections' tables, and replaces elements of each: addresses by null, another label or a difference, and back. It is
# checked at every tile target, and with tls_addr.c through buster-wf-opt -O2, whose functions fall back to this lowering.
# label_diff.c (#5857) initializes static objects with differences of GNU label addresses, `&&a - &&b`: int, long and
# unsigned tables, casts, structures, ranges, thread-local objects, later initializers that replace them, differences
# past 127 and 32767, and more tables in one tile than one function's fix-ups. Every tile target too. The check below
# requires no relocation for a difference and a batch's objects to be the cold ones, and refuses what clang refuses:
# elements of one or two bytes, arithmetic on a difference, a widened one and an address in a narrow element.
# narrow_cast.c initializes static objects, enumerators and case labels through narrowing integer casts, which
# convert their operand to the cast type before the object's, integer or floating (#5449).
# bitfield_promote.c checks ordinary integer promotions of unsigned bit-field values: widths 1, 3 and 31 promote
# to signed int and width 32 stays unsigned int in unary, comparison, division and long/double widenings (#5582).
# packed_bitfield.c holds char, short, int and long bit-fields of packed structs whose bits cross the end of their
# unit: each is read and written in full, never past its last byte, which its harness puts before a PROT_NONE page
# (#5558).
# call_conversion.c checks ordinary function calls through function pointers convert each argument to the parameter
# types of variables, struct members, array elements, callback parameters, typedefs, dereferences and address-of
# expressions, including variadic, struct-returning and long double calls (#5586); checked at every tile target too.
# kr_call.c checks old-style (K&R) function definitions after a call in the same unit: the call applies default
# argument promotions, definitions keep their declared parameter types after queued functions flush, and promoted
# float parameters are converted at entry both from SSE registers and from stack slots past the eighth FP argument
# (#5614); checked at every tile target too.
# kr_declarator_callee.c and kr_declarator_caller.c are the two sides of calls to old-style definitions whose
# parameters have full declarators (#5859): pointers to functions (prototyped, unprototyped, variadic) and to arrays,
# arrays and functions adjusted to pointers, several declarators in one declaration, any declaration order, promoted
# char, short and float parameters, and more than six integer and eight floating arguments. Every pairing of the two
# built by wavefront, clang and gcc must print the same, and both are checked at every tile target too.
# proto_declarator_callee.c and proto_declarator_caller.c are the same for prototyped definitions (#5880, #5881): named
# and abstract declarators, functions and arrays adjusted to pointers, names in parentheses, typedef names in a list
# and as a parameter's name, and block-scope prototypes, members and pointers to functions with such lists. Lists that
# can't be read must fail the compile, each with its diagnostic and no object.
# fn_typedef_decl.c checks functions declared through function typedefs (#5740): `F f;`, `extern F f;`, `static F g, h;`,
# declarator lists, attributes, asm labels and block-scope declarations (also hiding a local object) declare functions
# with no storage whose calls convert arguments by the typedef's parameters; checked at every tile target too.
# fn_designator.c checks plain and lazy function designators with nonempty parameter lists: _Generic matches their
# function pointer types, and pointer assignment/calls keep the declared parameters, including a ten-parameter plain
# function, at every tile target too.
# fnptr_result.c calls functions that return a pointer to a function returning void, however they are reached (#5829); at
# every tile target too.
# fn_typedef.c checks that a function typedef names a function type (#5598): `*p` on an `F*` (tables, members,
# `**p`) calls the function, and a parameter declared `F f` is adjusted to the pointer; at every tile target too.
# va_opt.c checks C23 `__VA_OPT__` in variadic macro replacement lists (#5599): empty and comma-only variable
# arguments, parameters inside and beside it, stringizing, pasting and placemarkers at its edges, spacing seen by a
# later stringize, GNU named variadic parameters, #if and compile-time expressions, and a discarded `__COUNTER__`
# taking no value; it is checked at every tile target too. Its malformed forms (missing '(' or ')', nesting, '##' at
# either end, '#' before a non-parameter) are refused with clang's diagnostics.
# const_fold.c does integer arithmetic on constants beside the same on values read from memory, at the edges of every width
# and sign, and operations that a constant leaves without effect (#5829); at every tile target too.
# local_sizeof.c takes sizeof and _Alignof of locals in constant expressions: array bounds, enumerators, case labels,
# designators, bit-field widths and the types a body declares (#5958); at every tile target too.
# enum_scope.c checks block-scoped enumeration constants (#5595) and for_scope.c checks that each loop body opens its
# own scope, so a body declaration can shadow the loop variable (#5596). tag_scope.c checks scoped struct, union and
# enum tags, including lazy file-scope layouts and pointers declared before a shadowing local definition (#5597).
# enum_type.c checks GCC/clang enumeration type selection and enumerator values outside int, 64-bit values included
# (#5602).
# expr_depth.c (#5437) nests conditional operators, GNU ?:, && and ||, assignments and unary operators 63 deep and
# casts 15 deep, as deep as the expression evaluator's stacks hold, and is checked at every tile target too;
# one more of each, and the 968- and 2000-term ?: chains that once hung the compile, must fail within 10 seconds with
# its diagnostic while clang compiles the unit.
# stream_depth.c's file-scope initializers are longer than a tile and checked at every tile target too: the tile
# after one stops inside them must start at the braces still open, not at depth 0 (#5453).
# Each one-line unit in the refusal list subscripts a string literal in a constant expression in a way the engine
# does not fold (#5343), or holds a wide literal clang refuses (#5345): a \x escape too wide for its code unit, or
# adjacent pieces with two encoding prefixes, or holds a narrow or u8 literal's \x or octal escape past a byte, which
# clang refuses (#5429). Each must fail with a diagnostic instead of compiling. str_subscript.c also writes the element
# in every other way and in floating initializers (#5979), at every tile target too. esc_range.c also checks GNU \e and
# \E as ESC (27) in narrow, u8 and wide string literals (#5610).
# char_const.c is checked at every tile target too, LF and CRLF. Each unit of the character constant refusal list
# (#5419), whose lines are joined at @@, is refused by clang and must fail with a diagnostic; each of the acceptance
# list compiles under clang and must compile, since a constant clang refuses in an unused macro body or a skipped
# #if group is never decoded. The refusal list includes an empty constant, ''', a raw newline between quotes, and
# constants cut short at a newline.
# char_residual.c (#5451), checked at every tile target too, holds u'a' and U'a' where the lexer's 3-byte path read
# them, and negative constants of macro bodies in long arrays and #if; prefixed constants holding one byte that is not
# UTF-8 must fail, and char_raw.c, written here, holds plain ones, whose values must be clang's.
# uint_fold.c folds unsigned and 64-bit integer constant expressions in static initializers, case labels, enumerators
# and array sizes with C's types, and matches case values outside int32_t in a long switch (#5495).
# array_param.c parses C17 6.7.6.3 array parameter static/const/restrict/volatile qualifiers and [*] prototypes without
# creating phantom parameters or shifting later SysV ABI registers, and matches clang at every tile target (#5531). An
# array-parameter bracket with no closing ']' before its parameter boundary is refused with its diagnostic, not swallowed.
# array_typedef_ptr.c takes pointers to arrays named through a typedef (va_list*, jmp_buf*, a row pointer) and spelled
# out, and pointers to those pointers, in locals, globals, typedefs, members and parameters (#5589).
# hash_line.c (LF and CRLF, #5912) puts a '#' behind white space, comments and splices, where it starts a directive, and
# behind tokens, in macro arguments and in object-like bodies, where it is a punctuator that `#` spells.
# splice_escape.c (LF and CRLF, #5775) puts a splice right after an escape's backslash, in every kind of literal, macro
# bodies and arguments, #if, #line and skipped groups; at every tile target too. The splice_5308 cases include it.
# splice_stringize.c (LF and CRLF, #5893) puts splices in the operand of #: inside plain and prefixed strings, and
# between tokens with and without white space beside them, through nested and variadic macros; at every tile target too.
# open_string.c (LF and CRLF, #5894) holds strings a line leaves open where clang accepts them, and strings continued
# with a splice that has blanks before its newline; at every tile target too. The open_string rows below must be refused
# with clang's diagnostic or compile to clang's symbols, LF and CRLF, and a sweep moves an open string's quote and
# newline over a 64-byte block edge.
# The splice_5308 cases (#5308) compile spliced or comment-spaced skipped directives and compare the wavefront driver's
# exit status and global symbols with clang's and gcc's, LF and CRLF.
# lazy_member.c exercises lazy per-struct eng->members population, <=4-field small-struct bypass, forced 4,096-slot
# member_l1 evictions, designated initializers, anonymous flattening, and __attribute__((packed)) updates (#5487).
# gnu_asm.c checks the GNU `asm` keyword and empty inline-asm barriers keep operand values and renames (#5588);
# asm_ident.c is compiled as strict C17 to check that `asm` stays an ordinary identifier while __asm__ works (#5588).
# Unsupported ordinary inline-asm templates and file-scope asm are refused with a diagnostic naming the template
# (#5574), as are near misses of musl's templates (matched whole, with their constraints and operand types);
# gnu_asm.c checks musl's atomics and the accepted cpuid forms against clang.
# empty_asm.c checks `asm` statements with an empty template (#5856): a matrix of matching, in-out, memory and input
# constraints over the scalar, pointer, floating, struct and vector types and storage classes, crossed and named ties,
# one evaluation of each operand in order, bit-fields, register variables and the Linux and benchmark idioms; at every
# tile target too. The forms outside it are refused, below.
# memb_sat.c saturates the 32,768-slot eng->members table with 42,000 struct fields (600 x 70) and verifies exact
# offsets after member_l1 eviction across pre-, boundary-, and post-saturation structs (#5487).
# unity_grow.c grows the packed deferred inline store past its batch initial 4,096-dword / 256-def caps (#5487).
# prefetch.c checks that __builtin_prefetch evaluates its argument expressions for their side effects (#5592).
# builtin_args.c checks that va_end evaluates its argument and __builtin_expect its second one, once each, without
# disturbing the first one's value (#5862).
# static_lit.c holds static compound literals that name more compound literals (#5443): chains three deep, a member or
# element selected after the literal, grouped literals and members, array-member decay and pointer arithmetic with
# casts, and the plain and literal siblings after it; checked at every tile target too.
# builtins.c checks the supported ordinary builtins still compile and run, including <math.h> signbit and its
# __builtin_signbit* expansion, while unknown __builtin_* calls are refused with a diagnostic naming the builtin
# and no object (#5565).
# case_range.c checks GNU case ranges over signed, unsigned, promoted and 64-bit switch types (#5569).
# switch_table.c checks jump-table dispatch (#5744) at each edge of its rule (48 cases, a span of 10 times the values
# covered, 4096 entries), with holes, ranges, fall through, nesting and every selector width; also at every tile target.
# long_double.c checks long double floating literals (#5559): type in sizeof/_Generic, 80-bit values, conversions,
# global/static/local initializers and prototyped calls, at every tile target too.
# long_double_conv.c checks ordinary scalar long-double conversions (#5575): every integer width/signedness and
# float/double to and from long double through x87 conversions, _Bool and conditional truth, bit-fields (including
# automatic initialization and compound assignment), __int128 compound assignment, floating casts in integer
# constant expressions (enums, array bounds, case labels and _Static_assert), assignments, arguments, returns and
# conditional arms, at every tile target too.
# i128_array.c checks one-dimensional signed and unsigned __int128 array elements (#5575): subscript expressions have
# 16-byte width and __int128/unsigned __int128 type in _Generic for file-scope and local arrays, and values with
# nonzero high 64 bits round-trip through array stores and loads with both 64-bit halves preserved, without going
# through floating point; checked at every tile target too.
# variadic_long_double_callee.c and variadic_long_double_caller.c are the two sides of variadic calls with
# long double fixed parameters and trailing long-double arguments (#5575): each listed source type converts to the
# named parameter types, each trailing long double crosses in a 16-byte stack slot, and the callee reads both fixed
# and va_arg long doubles (mixed with int, double and __int128 arguments and va_copy). Each file is built by
# wavefront, clang -O0 and -O2 and gcc -O0 and -O2, and all 25 pairings, linked with clang's main, must print the
# same values; both files are checked at every tile target too.
# bool_conversion.c converts every store, ++/--, compound assignment and initializer to a _Bool object, array element,
# pointer target or bit-field to 0 or 1 (#5563, #5593).
# expr_type.c checks ordinary expression typing in _Generic controlling expressions (#5583) and __typeof__ (#5604):
# lvalue conversion, integer promotions, usual arithmetic conversions, pointer/array/function typing, casts, shifts,
# comparisons, conditionals, comma, calls, member access and string literals. declarator_types.c checks function
# definitions and prototypes returning pointers to arrays, multi-dimensional and struct arrays, static and typedef
# array returns, pointer-to-array objects and function-returning-function-pointer controls (#5594).
# init_string.c and init_arith.c cover the short string initializer and constant arithmetic slices of #5578:
# brace-enclosed strings for declared and unsized arrays (file-scope, static locals, automatic, nested members and rows
# with trailing commas, and compound literals), the address of a string literal, and mixed floating/integer constant
# expressions converted only after evaluation.
# long_string.c initializes character arrays from literals of more than 4,096 characters (one long literal,
# concatenated pieces, escapes, a universal character name cut by the array's end, wide), unsized, larger and
# shorter, at file scope, as locals and as struct members (#5606).
# paren_str.c initializes character arrays from string literals in parentheses (#5892), directly and by macros, nested,
# concatenated and with every prefix, at file scope, `static`, thread-local, automatic, as rows, members and compound
# literals, and from bare literals in rows of 1, 2 and 4 bytes under brace elision; at every tile target too. Its
# file-scope forms are also compiled with and without the parentheses, which must give the same object, symbol sizes
# included.
# string_value.c completes arrays of unknown size from a string literal in the later declarators of a list and through
# typedefs (#5938), and starts character-array members, rows and elements with a subscripted literal, `"abc"[2]`, which
# is a character and not the whole string (#5939), at file scope, `static`, thread-local and automatic; at every tile
# target too.
# expr_types.c reports the size, alignment and _Generic association of expressions that are not evaluated: `++*p`,
# `_Generic(...)`, statement expressions, builtins and long chains (#6003); at every tile target too.
# sizeof_operand.c gives sizeof and _Alignof operands that go on after their parentheses, `sizeof (a)[i]` (#5989), in
# functions and constant expressions; at every tile target too.
# index_first.c writes subscripts with the index first, `(i + 1)[p]` (#5982), and asks their types, over every kind of
# index, pointer and element; at every tile target too.
# init_addr.c covers the ordinary static object/array/member address-constant slice of #5578 with real objects:
# &, *, [], ., ->, pointer casts and parentheses in combinations, parenthesized element addresses, commutative
# subscripts, cast null-free member chains and static-local forms, all compared with the runtime object addresses.
# decl_list.c covers #5609: every declarator in a mixed file-scope comma-separated list keeps its own function or
# object type and initializer, including arrays of function pointers and pointers to arrays.
# decl_phrase.c covers #5928: prototypes, typedefs, `extern` objects and inline functions with types, pointers,
# qualifiers, tags and attribute lists in every place in front of and behind the name, their types by _Generic and
# their calls; also checked at every tile target.
# type_quals.c covers #5959: `const` and `volatile` at every level of a pointer, and `signed char` and `long long` behind
# one, as _Generic sees them in declarations at every scope, parameters, members, typedefs, calls and expressions; also
# checked at every tile target.
# func_name.c covers the ordinary __func__, __FUNCTION__ and __PRETTY_FUNCTION__ name, const array type
# (`sizeof`, `_Alignof`, `_Generic`, `__typeof__`) and static-initializer semantics of #5561, including
# conditional address initializers, using defined non-crashing checks only.
# atomic_layout.c covers the compile-time `_Atomic` slice of #5570: `_Atomic T`, `T _Atomic` and `_Atomic(T)` in
# file-scope/static/local/typedef/parameter/struct-member/array/pointer forms, type names (`sizeof`/`_Alignof`) and
# the <stdatomic.h> typedefs have clang's x86-64 atomic size and alignment. atomic_rmw.c covers the ordinary `_Atomic`
# read-modify-write slice: `++`, `--` and compound assignment on integer, float and double objects in all declaration
# forms, members, array elements, pointer dereferences and shared globals across four pthreads, floating operands on
# integer objects, seq_cst stores, and a store-buffering litmus test that plain stores fail.
# narrow_call_callee.c and narrow_call_caller.c are the two sides of calls with _Bool, char and short parameters and
# results (#5557, #5669): the caller extends each such argument to 32 bits by the parameter's type and each such result
# from al or ax, direct, variadic and through pointers, in registers and on the stack. Each file is built by wavefront,
# clang -O0 and -O2 and gcc -O0 and -O2, and all 25 pairings, linked with clang's narrow_call_main.c, must print the
# same values; both files are checked at every tile target too.
# vector_mul.c covers ordinary integer GCC/clang vector multiplication (#5573): signed and unsigned byte, short,
# int, long and long long lanes at 8, 16, 32 and 64 bytes, vector by vector, vector by scalar on both sides,
# compound assignment and nested expressions.
# vector_div.c covers ordinary float and double GCC/clang vector division (#5573): 8, 16, 32 and 64-byte
# vectors, vector by vector, vector by scalar on both sides, compound assignment and nested expressions; 8-byte
# divides also check MXCSR so absent lanes cannot raise FE_INVALID.
# vector_divmod.c covers ordinary integer GCC/clang vector division and remainder (#5573): signed and unsigned
# byte, short, int, long, long long lanes at 8, 16, 32 and 64 bytes, vector by vector, scalar on both sides,
# compound assignment and nested expressions, with defined-behavior inputs (nonzero divisors, no signed min/-1).
# vector_arith.c covers the rest of the supported ordinary vector arithmetic slice (#5573): integer + - * / % & | ^,
# scalar and per-lane shifts, unary - and ~, comparisons, compound assignments and scalar broadcasts at 8, 16, 32 and
# 64 bytes; float and double + - * /, unary minus, all comparisons (including signed zero, infinity and NaN) and
# comparison result types and composition at 4, 8, 16, 32 and 64 bytes, with defined operands (signed arithmetic in
# range, nonzero divisors, shift counts below the lane width).
# baseline_isa.c covers what baseline x86-64 has no instruction for (#5981): 32-bit lane multiplication, 64-bit lane
# comparisons over every pair of 64 edge values, population counts beside live registers, and floor and ceil of edge
# values in every rounding mode, which its harness sets, so the units link with -lm.
# float128.c checks IEEE binary128 (__float128, #5600) through libgcc's soft-float routines: q/Q literals, arithmetic,
# NaN-exact comparisons, truth, conversions to and from every integer width, __int128, float, double and long double,
# compound assignment, ++/--, file-scope, static and local initializers folded in binary128, _Generic, pointers, XMM
# arguments and results (also on the stack and through va_arg), struct { __float128 } by value and calls to and from
# the clang-built harness; at every tile target too. float128_gnu.c, compiled by wavefront and by gcc, checks the
# spellings clang lacks (_Float128, the f128/F128 suffix), pasted and stringized binary128 tokens and conversions
# between __float128 and the complex types; mixing __float128 with complex arithmetic, a binary128 imaginary constant
# and _Complex __float128 must fail with a diagnostic and no object, in functions and static initializers alike.
# unwind.c (#5615) is compiled with the C++ harness unwind_main.cpp: a throw through its ordinary C frames must
# unwind to the caller's handler, and backtrace() from a callback must walk through the wavefront frames.
# request_align.c (#5571) checks `_Alignas` and `aligned` on members, typedefs, globals, static, thread-local and
# automatic objects against clang; unwind.c's uw_aligned throws and walks through a frame realigned for its local.
# Its support boundary is pinned too: each refusal (a request above 4096 or not a power of two, an over-aligned local
# in a variadic function or beside over 96 bytes of stack arguments) fails with its diagnostic and no object, and
# the largest supported cases run as clang's.
# complex.c (#5562) covers float, double and long double _Complex: SysV argument and return classes (long double
# _Complex returns in st(0) and st(1)), imaginary constants, GNU __real__/__imag__ (parts as lvalues and rvalues,
# real operands and their +0 imaginary parts, static folding and integer constant expressions), + - * / with complex
# and real operands (two complex operands multiply and divide through libgcc's __mul?c3/__div?c3 as clang -O0 does,
# Annex G infinities included), == and !=, unary operators, conversions, conditions, compound assignment and static,
# automatic and braced initializers. __STDC_NO_COMPLEX__ stays undefined; integer imaginary constants (including in
# unevaluated sizeof/_Alignof/_Generic/__typeof__ operands), _Complex or GNU __complex__/__complex with an integer
# type, imaginary constants in #if and __real__/__imag__ of pointers or aggregates are refused with a diagnostic and
# no object, while dormant macro bodies, skipped groups and stringized and unused macro arguments compile.
# predefines.c (#5611) checks the ordinary floating-point DECIMAL_DIG/__FLT16_* predefines, the long-double
# __LDBL_*/__DECIMAL_DIG__/__SIZEOF_FLOAT128__ and <float.h> LDBL_* values, types and spellings, the x86-64 target,
# atomic, integer-width and common supported predefines against clang's values, and the check below keeps the
# unsupported capability macros (redefine_extname, asm flag outputs/DWARF CFI, #embed, segment asm) absent.
# inline_linkage_a/b/c/d.c and inline_linkage.h are ordinary C99 multi-TU fixtures (#5605): a pure `inline` definition
# has no external definition and calls the external one, while `extern inline` and plain file-scope declarations make
# the definition external. They check bindings against clang, both ordinary and `--wf-opt -O2` cold/batch objects,
# batch order and preamble-pool isolation, every tile target, cross-linkings, and that linking without an external
# definition fails like clang.
# attr_cleanup.c (#5572) runs cleanup(fn) on every way out of a scope (closing brace, return of each value class,
# break, continue, goto both ways, switch, do-while) and attr_init.c checks constructor/destructor priorities,
# section(...) objects walked through __start_/__stop_, integer mode(...) typedefs and an ifunc; both at every tile
# target too.
# auto_type.c covers GNU __auto_type (#5576): objects at file scope, in blocks and in for-init clauses take their
# initializer's type after lvalue, array and function conversions, statement-expression initializers and the
# temporaries of a type-generic MAX macro and block-local arrays in a statement expression's last expression
# included, at every tile target too. A declaration without a name and an
# initializer, a braced, void or bit-field initializer, or a pointer declarator is refused with a diagnostic and no
# object.
set -eu
cc="$1"; clang="${2:-clang}"
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
units="
addr_const
agg_copy
anon_member
array_param
array_typedef_ptr
attr_cleanup
attr_init
atomic_layout
atomic_rmw
auto_type
baseline_isa
bitfield_promote
bool_conversion
builtins
brace_depth
enum_scope
enum_type
call_abi
call_conversion
callee_save
case_range
complex
const_fold
char_const
char_const_crlf
char_residual
cl_elide
compact_encode
cond
decl_list
decl_phrase
counter_args
counter_if
def_burst
def_burst_crlf
declarator_types
dense
digraph
elide
empty_asm
esc_range
expr_depth
expr_type
expr_types
float128
float_init
fn_designator
fn_typedef
fnptr_result
fn_typedef_decl
fold64
fold_reloc
for_scope
func_name
gnu_field_designator
gnu_asm
hide_chain
holes
i128_array
if_depth
index_first
init_addr
init_arith
init_string
kr_call
label_diff
lazy_member
line
line_marker
lit_prefix
literals
local_init
local_sizeof
long_double
long_double_conv
long_string
macro_nest
memb_sat
narrow_cast
nested_regs
numeric_literals
packed_bitfield
paren_depth
paren_str
pointee_addr
pp_tmpl
pragma_op
pragma_pack_body
predefines
prefetch
builtin_args
request_align
return_expressions
scalar_excess
sizeof_operand
spell_batch
splice_skip
splice_skip_crlf
open_string
open_string_crlf
splice_escape
splice_escape_crlf
splice_stringize
splice_stringize_crlf
hash_line
hash_line_crlf
splice_token
splice_token_crlf
static_linkage
static_lit
str_char
str_int
str_lit
str_prefix
str_subscript
stray
stream_depth
string_value
switch_table
t1l_pp
tag_scope
tiles
tls_addr
tls_label
two_phase
type_quals
ucn
uint_fold
unity
unity_grow
va_opt
vector_arith
vector_div
vector_divmod
vector_mul
wide
zero_fill
"
tiled="
agg_copy
array_param
attr_cleanup
attr_init
atomic_layout
auto_type
baseline_isa
bitfield_promote
brace_depth
call_abi
call_conversion
callee_save
char_const
char_const_crlf
complex
const_fold
char_residual
cl_elide
compact_encode
counter_args
counter_if
decl_list
decl_phrase
def_burst
def_burst_crlf
declarator_types
dense
digraph
elide
empty_asm
enum_scope
enum_type
expr_depth
expr_type
expr_types
float128
float_init
fn_designator
fn_typedef
fnptr_result
fn_typedef_decl
fold64
fold_reloc
for_scope
func_name
gnu_asm
hide_chain
i128_array
index_first
init_addr
init_arith
init_string
kr_call
label_diff
lazy_member
line
line_marker
lit_prefix
local_init
local_sizeof
long_double
long_double_conv
macro_nest
narrow_cast
nested_regs
numeric_literals
paren_depth
paren_str
pointee_addr
pp_tmpl
pragma_op
scalar_excess
sizeof_operand
spell_batch
splice_skip
splice_skip_crlf
open_string
open_string_crlf
splice_escape
splice_escape_crlf
splice_stringize
splice_stringize_crlf
hash_line
hash_line_crlf
splice_token
splice_token_crlf
static_linkage
static_lit
stream_depth
str_subscript
string_value
switch_table
t1l_pp
tag_scope
tiles
tls_addr
tls_label
two_phase
type_quals
unity
va_opt
zero_fill
vector_arith
vector_div
vector_divmod
vector_mul
stray
"
src() { case "$1" in *_crlf) echo "$out/$1.c" ;; *) echo "$here/$1.c" ;; esac; }
crlf() { awk '{ printf "%s\r\n", $0 }' "$1" > "$2"; }
for unit in $units; do
    case "$unit" in
        *_crlf)
            crlf "$here/${unit%_crlf}.c" "$out/$unit.c"
            for h in "$here/${unit%_crlf}"*.h; do [ -e "$h" ] && crlf "$h" "$out/$(basename "$h")"; done
            ;;
    esac
done
# The units, and later the tile targets, are independent: they run in one background stripe per CPU (#5466), each
# unit's messages kept in its own file and printed in the list's order, so the output is the same as one by one.
stripes=$(nproc 2> /dev/null || echo 4)
value_unit()
{
    unit=$1
    oracle_flags=
    case "$unit" in
        float_init) oracle_flags=-ffp-contract=off ;;
    esac
    {
        "$clang" -w $oracle_flags -c "$(src "$unit")" -o "$out/$unit-clang.o" &&
            "$clang" -w -c "$here/${unit%_crlf}_main.c" -o "$out/$unit-main.o" &&
            "$clang" -pthread "$out/$unit-main.o" "$out/$unit-clang.o" -lm -o "$out/$unit-clang" &&
            "$out/$unit-clang" > "$out/$unit-clang.txt" &&
            "$cc" -c -w "$(src "$unit")" -o "$out/$unit-wf.o" &&
            "$clang" -pthread "$out/$unit-main.o" "$out/$unit-wf.o" -lm -o "$out/$unit-wf"
    } > "$out/$unit.msg" 2>&1 || { echo "$unit: a build or the clang run failed" >> "$out/$unit.msg"; echo 1 > "$out/$unit.bad"; return 0; }
    if ! "$out/$unit-wf" > "$out/$unit-wf.txt"; then echo "$unit: the wavefront build exited non-zero" >> "$out/$unit.msg"; echo 1 > "$out/$unit.bad"; return 0; fi
    if ! cmp -s "$out/$unit-clang.txt" "$out/$unit-wf.txt"; then
        {
            echo "$unit: values differ from clang's (clang <, wavefront >):"
            diff "$out/$unit-clang.txt" "$out/$unit-wf.txt" | head -20 || true
        } >> "$out/$unit.msg"
        echo 1 > "$out/$unit.bad"
    fi
}
stripe=0
while [ "$stripe" -lt "$stripes" ]; do
    (
        i=0
        for unit in $units; do
            if [ $((i % stripes)) -eq "$stripe" ]; then value_unit "$unit"; fi
            i=$((i + 1))
        done
    ) &
    stripe=$((stripe + 1))
done
wait
bad=0
count=0
for unit in $units; do
    count=$((count + 1))
    cat "$out/$unit.msg"
    if [ -e "$out/$unit.bad" ]; then bad=$((bad + 1)); fi
done
# Compiler-capability macros for features Wavefront does not implement must stay undefined (#5611): the
# redefine_extname pragma is refused (tests/wavefront/pragma/check.sh), and asm flag outputs/DWARF CFI, #embed and
# segment-asm helpers are not supported. clang defines these macros, so check through the wavefront driver alone.
printf '#if defined(__PRAGMA_REDEFINE_EXTNAME) || defined(__GCC_ASM_FLAG_OUTPUTS__) || defined(__GCC_HAVE_DWARF2_CFI_ASM) || defined(__STDC_EMBED_FOUND__) || defined(__SEG_FS) || defined(__SEG_GS)\n#error unsupported capability macro defined\n#endif\nint predefines_absent;\n' > "$out/predefines_absent.c"
if ! "$cc" -c -w "$out/predefines_absent.c" -o "$out/predefines_absent.o"; then
    echo "predefines: an unsupported compiler-capability macro is defined"
    bad=$((bad + 1))
fi
# A string literal in parentheses initializes a character array as the bare literal does (#5892): the same object, so
# the same section bytes, offsets and symbol sizes.
cat > "$out/paren_str_same.c" <<'EOF'
char a[] = P("ab");
char b[] = P("cd");
static char c[] = P("ef");
char d[4] = P("gh");
unsigned long n = sizeof a;
const char e[] = P(P("i" "j"));
__WCHAR_TYPE__ w[] = P(L"kl");
char f[] = {P("mn"),};
char g[][4] = {P("op"), {P("q")}};
struct { char s[4]; int n; } r[] = {P("r"), 1, {P("s"), 2}};
_Thread_local char t[] = P("tu");
char* p = c;
EOF
if ! "$cc" -c -w '-DP(s)=(s)' "$out/paren_str_same.c" -o "$out/paren_str_same_paren.o" ||
   ! "$cc" -c -w '-DP(s)=s' "$out/paren_str_same.c" -o "$out/paren_str_same_bare.o" ||
   ! cmp "$out/paren_str_same_paren.o" "$out/paren_str_same_bare.o"; then
    echo "paren_str: parentheses around a string literal initializer change the object"
    bad=$((bad + 1))
fi
# A literal in parentheses that doesn't fit the array's element type is refused, as clang refuses it: outside braces, and
# in braces where its address doesn't fit the element (#5892).
while IFS= read -r body; do
    printf '%s\n' "$body" > "$out/paren_str_bad.c"
    rm -f "$out/paren_str_bad.o"
    if "$clang" -w -c "$out/paren_str_bad.c" -o "$out/paren_str_bad_clang.o" 2> /dev/null; then
        echo "paren_str: clang compiles $body"
        bad=$((bad + 1))
    fi
    if "$cc" -c -w "$out/paren_str_bad.c" -o "$out/paren_str_bad.o" > "$out/paren_str_bad.txt" 2>&1 ||
       [ -e "$out/paren_str_bad.o" ] || ! grep -q "wavefront compile failed" "$out/paren_str_bad.txt"; then
        echo "paren_str: not refused with a diagnostic and no object: $body"
        bad=$((bad + 1))
    fi
done <<'UNITS'
float a[] = ("ab");
float a[3] = ("ab");
_Bool a[3] = ("ab");
long a[] = ("ab");
char a[] = (L"ab");
int a[] = ("ab");
int a[4] = (("a" "b"));
short a[] = (L"ab");
int a[] = (u"ab");
char a[2][4] = ("ab");
char a[][4] = ("ab");
char* a[2] = ("ab");
struct { int s[4]; } a = {("ab")};
int a[2][4] = {("ab")};
struct { char s[4]; } a = {(L"ab")};
char a[2][4] = {(L"ab")};
struct { unsigned s[4]; } a = {(L"ab")};
struct { int s[4]; } a = {(U"ab")};
struct { short s[4]; } a = {(u"ab")};
void f(void) { float a[] = ("ab"); }
void f(void) { float a[3] = {("ab")}; }
void f(void) { struct { float f[3]; } a = {("ab")}; }
void f(void) { char a[] = (L"ab"); }
void f(void) { int a[4] = ("ab"); }
void f(void) { static float a[3] = ("ab"); }
void f(void) { static _Thread_local char a[3] = (L"ab"); }
void f(void) { (void)(float[]){("ab")}; }
UNITS
# Unknown ordinary __builtin_* names (#5565): every undeclared one is refused with its own diagnostic and no object
# instead of compiling to an undefined call. Supported builtins stay accepted (builtins.c, prefetch.c), and an unused
# macro body, skipped group, stringized name or explicitly declared user function named __builtin_* still compiles.
cat > "$out/unknown_builtin_ok.c" <<'EOF'
#define DORMANT_BUILTIN __builtin_constant_p(1)
#if 0
int skipped_builtin = __builtin_constant_p(1);
#endif
#define STRINGIZE(x) #x
static const char* builtin_spelled = STRINGIZE(__builtin_constant_p(1));
static const char* builtin_literal = "__builtin_constant_p";
int __builtin_declared_extra(int x) { return x + 1; }
int call_declared_extra(int x) { return __builtin_declared_extra(x); }
int unknown_builtin_ok(void) { return (builtin_spelled != 0) + (builtin_literal != 0) + call_declared_extra(2); }
EOF
if ! "$cc" -c -w "$out/unknown_builtin_ok.c" -o "$out/unknown_builtin_ok.o"; then
    echo "unknown_builtin: dormant or declared __builtin_* names must still compile"
    bad=$((bad + 1))
fi
while IFS='|' read -r name body; do
    printf '%s\n' "$body" > "$out/unknown_builtin.c"
    rm -f "$out/unknown_builtin.o"
    status=0
    "$cc" -c -w "$out/unknown_builtin.c" -o "$out/unknown_builtin.o" > "$out/unknown_builtin.txt" 2>&1 || status=$?
    if [ "$status" -eq 0 ] || [ -e "$out/unknown_builtin.o" ] ||
       ! grep -q "unknown builtin" "$out/unknown_builtin.txt" ||
       ! grep -qF "'$name'" "$out/unknown_builtin.txt"; then
        echo "unknown_builtin: $name was not refused with its diagnostic and no object (exit $status)"
        cat "$out/unknown_builtin.txt"
        bad=$((bad + 1))
    fi
done <<'UNITS'
__builtin_constant_p|int f(int x) { return __builtin_constant_p(x); }
__builtin_constant_p|int gi = __builtin_constant_p(1);
__builtin_constant_p|int f(void) { return sizeof(__builtin_constant_p(1)); }
__builtin_constant_p|double gd = __builtin_constant_p(1);
__builtin_alloca|int f(int x) { char *p = __builtin_alloca(x); return p != 0; }
__builtin_types_compatible_p|int f(void) { return __builtin_types_compatible_p(int, long); }
__builtin_choose_expr|int f(int x) { return __builtin_choose_expr(1, x, 0); }
__builtin_add_overflow|int f(int x) { int r; return __builtin_add_overflow(x, 1, &r); }
__builtin_clzl|int f(unsigned long x) { return __builtin_clzl(x); }
__builtin_memcpy|void f(char *d, const char *s) { __builtin_memcpy(d, s, 4); }
__builtin_isfinite|int f(double x) { return __builtin_isfinite(x); }
__builtin_abs|int f(int x) { return __builtin_abs(x); }
__builtin_printf|int f(void) { return __builtin_printf("x"); }
__builtin_expect_with_probability|int f(int x) { return __builtin_expect_with_probability(x, 1, 0.5); }
__builtin_ia32_pause|void f(void) { __builtin_ia32_pause(); }
__builtin_not_a_real_builtin|int f(int x) { return __builtin_not_a_real_builtin(x); }
__builtin_not_a_real_builtin|void f(void) { (void)__builtin_not_a_real_builtin; }
__builtin_not_a_real_builtin|int f(void) { int (*p)(void) = __builtin_not_a_real_builtin; return p != 0; }
UNITS
# 8-byte float and double vector divides load MOVQ and must not evaluate the absent upper lanes as 0/0: check
# MXCSR exception flags with FE_INVALID unmasked around each actual divide.
cat > "$out/vector_div_fenv.c" <<'EOF'
#include <stdio.h>
#include <xmmintrin.h>
void vd_f2_div(const float*, const float*, float*);
void vd_d1_div(const double*, const double*, double*);
int main(void)
{
    const float fa[2] = { 10.0f, 20.0f };
    const float fb[2] = { 2.0f, 5.0f };
    const double da[1] = { 10.0 };
    const double db[1] = { 4.0 };
    float fo[2] = { 0.0f };
    double dout[1] = { 0.0 };
    const unsigned saved = _mm_getcsr();
    const unsigned armed = saved & ~0xbfu;
    _mm_setcsr(armed);
    vd_f2_div(fa, fb, fo);
    const unsigned f_flags = _mm_getcsr() & 0x3fu;
    _mm_setcsr(armed);
    vd_d1_div(da, db, dout);
    const unsigned d_flags = _mm_getcsr() & 0x3fu;
    _mm_setcsr(saved);
    printf("f2_flags=%u d1_flags=%u\n", f_flags, d_flags);
    return 0;
}
EOF
if [ -f "$out/vector_div-wf.o" ] &&
   "$clang" -w -c "$out/vector_div_fenv.c" -o "$out/vector_div_fenv.o" &&
   "$clang" -pthread "$out/vector_div_fenv.o" "$out/vector_div-wf.o" -o "$out/vector_div_fenv" &&
   "$out/vector_div_fenv" > "$out/vector_div_fenv.txt" &&
   [ "$(cat "$out/vector_div_fenv.txt")" = "f2_flags=0 d1_flags=0" ]; then :; else
    echo "vector_div: 8-byte vector divide raised an FP exception from an absent lane"
    cat "$out/vector_div_fenv.txt" 2> /dev/null || true
    bad=$((bad + 1))
fi
# Unsupported vector element types for `/`, `%`, `/=` and `%=` are refused with a diagnostic, as are wider-lane
# (`__int128`, long double, `__float128`) shifts and comparisons (including comparison result type inference in
# `sizeof`). clang accepts the __int128 cases, long double divisions and long double/__float128 comparisons; it rejects
# floating-point `%` and long double/__float128 shifts as C does.
printf 'typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_bin(V1i a, V1i b) { return a / b; }\n' > "$out/vd_i128_div.c"
printf 'typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_rem(V1i a, V1i b) { return a %% b; }\n' > "$out/vd_i128_rem.c"
printf 'typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_assign(V1i a, V1i b) { a /= b; return a; }\n' > "$out/vd_i128_div_assign.c"
printf 'typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_assign(V1i a, V1i b) { a %%= b; return a; }\n' > "$out/vd_i128_rem_assign.c"
printf 'typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_bin(V1i a, int s) { return a << s; }\n' > "$out/vd_i128_shl.c"
printf 'typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_bin(V1i a, V1i b) { return a >> b; }\n' > "$out/vd_i128_shr_vec.c"
printf 'typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_bin(V1i a, V1i b) { return a < b; }\n' > "$out/vd_i128_lt.c"
printf 'typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_bin(V1i a, V1i b) { return a == b; }\n' > "$out/vd_i128_eq.c"
printf 'typedef __int128 V1i __attribute__((vector_size(16)));\nint vd_bin(V1i a, V1i b) { return (int)sizeof(a < b); }\n' > "$out/vd_i128_sizeof_lt.c"
printf 'typedef long double V1ld __attribute__((vector_size(16)));\nV1ld vd_bin(V1ld a, V1ld b) { return a / b; }\n' > "$out/vd_ld_div.c"
printf 'typedef long double V1ld __attribute__((vector_size(16)));\nV1ld vd_assign(V1ld a, V1ld b) { a /= b; return a; }\n' > "$out/vd_ld_div_assign.c"
printf 'typedef long double V1ld __attribute__((vector_size(16)));\nV1ld vd_rem(V1ld a, V1ld b) { return a %% b; }\n' > "$out/vd_ld_rem.c"
printf 'typedef long double V1ld __attribute__((vector_size(16)));\nV1ld vd_bin(V1ld a, V1ld b) { return a < b; }\n' > "$out/vd_ld_lt.c"
printf 'typedef long double V1ld __attribute__((vector_size(16)));\nV1ld vd_bin(V1ld a, int s) { return a << s; }\n' > "$out/vd_ld_shl.c"
printf 'typedef __float128 V1q __attribute__((vector_size(16)));\nV1q vd_bin(V1q a, V1q b) { return a < b; }\n' > "$out/vd_q_lt.c"
printf 'typedef __float128 V1q __attribute__((vector_size(16)));\nV1q vd_bin(V1q a, int s) { return a << s; }\n' > "$out/vd_q_shl.c"
printf 'typedef float V4f __attribute__((vector_size(16)));\nV4f vd_rem(V4f a, V4f b) { return a %% b; }\n' > "$out/vd_float_rem.c"
for vd_case in i128_div i128_rem i128_div_assign i128_rem_assign i128_shl i128_shr_vec i128_lt i128_eq i128_sizeof_lt ld_div ld_div_assign ld_rem ld_lt ld_shl q_lt q_shl float_rem; do
    vd_clang_ok=1
    vd_diag="vector division of this element type is not supported"
    case "$vd_case" in
        i128_rem) vd_diag="vector remainder of this element type is not supported" ;;
        i128_rem_assign) vd_diag="vector remainder of this element type is not supported" ;;
        i128_shl | i128_shr_vec | ld_shl | q_shl) vd_diag="vector shift of this element type is not supported" ;;
        i128_lt | i128_eq | i128_sizeof_lt | ld_lt | q_lt) vd_diag="vector comparison of this element type is not supported" ;;
        ld_div_assign) vd_clang_ok=1 ;;
    esac
    case "$vd_case" in
        ld_rem) vd_diag="vector remainder of this element type is not supported" ;;
        float_rem) vd_diag="vector remainder of floating-point element type is not supported" ;;
    esac
    case "$vd_case" in
        ld_shl | q_shl | ld_rem | float_rem) vd_clang_ok=0 ;;
    esac
    if [ "$vd_clang_ok" -eq 1 ] &&
       ! "$clang" -w -c "$out/vd_$vd_case.c" -o "$out/vd_$vd_case-clang.o" 2> /dev/null; then
        echo "vector_div: clang refuses supported $vd_case fixture"
        bad=$((bad + 1))
    fi
    rm -f "$out/vd_$vd_case.o"
    status=0
    "$cc" -c -w "$out/vd_$vd_case.c" -o "$out/vd_$vd_case.o" > "$out/vd_$vd_case.txt" 2>&1 || status=$?
    if [ "$status" -eq 0 ] || [ -e "$out/vd_$vd_case.o" ] ||
       ! grep -q "$vd_diag" "$out/vd_$vd_case.txt"; then
        echo "vector_div: $vd_case was not refused with its diagnostic (exit $status)"
        cat "$out/vd_$vd_case.txt"
        bad=$((bad + 1))
    fi
done
# atomic_rmw.c's ar_mixed_exact holds the two forms clang 23 lowers against C17 6.5.16.2p3 (#5570), so the clang
# differential cannot check them: an explicit harness asserts the expression results and stored values.
cat > "$out/atomic_mixed_exact.c" <<'EOF'
#include <stdio.h>
void ar_mixed_exact(long out[4]);
int main(void)
{
    long v[4] = { 0, 0, 0, 0 };
    ar_mixed_exact(v);
    printf("%ld %ld %ld %ld\n", v[0], v[1], v[2], v[3]);
    return 0;
}
EOF
if [ -f "$out/atomic_rmw-wf.o" ] &&
   "$clang" -w -c "$out/atomic_mixed_exact.c" -o "$out/atomic_mixed_exact.o" &&
   "$clang" -pthread "$out/atomic_mixed_exact.o" "$out/atomic_rmw-wf.o" -o "$out/atomic_mixed_exact" &&
   "$out/atomic_mixed_exact" > "$out/atomic_mixed_exact.txt" &&
   [ "$(cat "$out/atomic_mixed_exact.txt")" = "139 139 10 10" ]; then :; else
    echo "atomic_rmw: _Atomic int 240 -= 100.75 and _Atomic long -6 *= -1.75 must give 139 139 10 10"
    cat "$out/atomic_mixed_exact.txt" 2> /dev/null || true
    bad=$((bad + 1))
fi
# Atomic compound assignment computes in an integer of at most 64 bits, float or double: a long double or
# wider-than-64-bit operand, and an operator C does not allow on a floating operand, is refused with a diagnostic
# instead of silently running through the other emitters.
printf '_Atomic int atm_a; void atm_f(void) { atm_a *= (__int128)2; }\n' > "$out/atm_int128.c"
printf '_Atomic long atm_a; void atm_f(void) { atm_a /= (long double)2; }\n' > "$out/atm_ld.c"
printf '_Atomic double atm_a; void atm_f(void) { atm_a += (long double)2; }\n' > "$out/atm_fp_ld.c"
printf '_Atomic float atm_a; void atm_f(void) { atm_a *= (__int128)2; }\n' > "$out/atm_fp_int128.c"
printf '_Atomic double atm_a; void atm_f(void) { atm_a %%= 2; }\n' > "$out/atm_fp_mod.c"
for atm_case in atm_int128 atm_ld atm_fp_ld atm_fp_int128 atm_fp_mod; do
    rm -f "$out/$atm_case.o"
    status=0
    "$cc" -c -w "$out/$atm_case.c" -o "$out/$atm_case.o" > "$out/$atm_case.txt" 2>&1 || status=$?
    if [ "$status" -eq 0 ] || [ -e "$out/$atm_case.o" ] ||
       ! grep -q "atomic compound assignment with a long double, wider-than-64-bit or invalid operand is not supported" "$out/$atm_case.txt"; then
        echo "atomic_rmw: $atm_case was not refused with its support-boundary diagnostic (exit $status)"
        cat "$out/$atm_case.txt"
        bad=$((bad + 1))
    fi
done
# #5308: directive names after phase-2 splices and after phase-3 whitespace or comments between '#' and the name, in
# skipped and active groups, LF and CRLF. Compiling with the wavefront driver must match clang and gcc in both exit
# status and global symbol set.
if command -v gcc > /dev/null 2>&1 && command -v nm > /dev/null 2>&1; then
    splice_dir="$out/splice_5308"
    mkdir -p "$splice_dir"
    splice_check()
    {
        name=$1
        text=$2
        printf '%b' "$text" > "$splice_dir/$name.c"
        crlf "$splice_dir/$name.c" "$splice_dir/${name}_crlf.c"
        for variant in "$name" "${name}_crlf"; do
            for tool in wf clang gcc; do
                case "$tool" in
                    wf) exe="$cc" ;;
                    clang) exe="$clang" ;;
                    gcc) exe=gcc ;;
                esac
                rc=0
                "$exe" -std=c17 -w -c "$splice_dir/$variant.c" -o "$splice_dir/$variant.$tool.o" > "$splice_dir/$variant.$tool.log" 2>&1 || rc=$?
                printf '%s\n' "$rc" > "$splice_dir/$variant.$tool.rc"
                if [ "$rc" -eq 0 ]; then
                    nm -g --defined-only "$splice_dir/$variant.$tool.o" | awk '{print $NF}' | LC_ALL=C sort > "$splice_dir/$variant.$tool.syms"
                else
                    : > "$splice_dir/$variant.$tool.syms"
                fi
            done
            if ! cmp -s "$splice_dir/$variant.wf.rc" "$splice_dir/$variant.clang.rc" ||
               ! cmp -s "$splice_dir/$variant.wf.syms" "$splice_dir/$variant.clang.syms" ||
               ! cmp -s "$splice_dir/$variant.wf.rc" "$splice_dir/$variant.gcc.rc" ||
               ! cmp -s "$splice_dir/$variant.wf.syms" "$splice_dir/$variant.gcc.syms"; then
                echo "splice_5308 $variant: exit status or defined symbols differ from clang/gcc"
                echo "  statuses: wavefront $(cat "$splice_dir/$variant.wf.rc") clang $(cat "$splice_dir/$variant.clang.rc") gcc $(cat "$splice_dir/$variant.gcc.rc")"
                echo "  symbols: wavefront [$(tr '\n' ' ' < "$splice_dir/$variant.wf.syms")] clang [$(tr '\n' ' ' < "$splice_dir/$variant.clang.syms")] gcc [$(tr '\n' ' ' < "$splice_dir/$variant.gcc.syms")]"
                bad=$((bad + 1))
            fi
        done
    }
    splice_check split '#if 0\n#endi\\\nf\nint good;\n'
    splice_check split_hash '#if 0\n#\\\nendif\nint good;\n'
    splice_check split_else '#if 0\nint bad;\n#el\\\nse\nint good;\n#endif\n'
    splice_check split_elif '#if 0\nint bad;\n#e\\\nlif 1\nint good;\n#endif\n'
    splice_check split_nested '#if 0\n#if 1\nint bad;\n#endi\\\nf\nint bad2;\n#el\\\nse\nint good;\n#endif\n'
    splice_check split_double '#if 0\n#en\\\n\\\ndif\nint good;\n'
    splice_check split_double_hash '#if 0\n#\\\n\\\nendif\nint good;\n'
    splice_check split_spaced '#if 0\n  #  endi\\\nf\nint good;\n'
    splice_check split_ifdef '#if 0\n#ifd\\\nef X\nint bad;\n#endif\nint good;\n'
    splice_check split_boundary '#if 0\n/*.....................................................*/\n#endi\\\nf\nint good;\n'
    splice_check split_boundary_hash '#if 0\n/*..........................................................*/\n#endi\\\nf\nint good;\n'
    splice_check negative_5293 '#if 0\n#define X 1 \\\n#endif\nint bad;\n#endif\nint good;\n'
    splice_check positive_5293 '#if 0\n  /* c */ \\\n  #endif\nint good;\n'
    splice_check gap_ff '#if 0\n#\fendif\nint good;\n'
    splice_check gap_vt '#if 0\n#\vendif\nint good;\n'
    splice_check gap_comment '#if 0\n#/* c */endif\nint good;\n'
    splice_check gap_comment_ml '#if 0\n#/* c\nd */endif\nint good;\n'
    splice_check gap_comment_else '#if 0\nint bad;\n#\f/* c */el\\\nif 1\nint good;\n#endif\n'
    splice_check gap_comment_nested '#if 0\n#/* c */if 1\nint bad;\n#/* c */endi\\\nf\nint bad2;\n#/* c */el\\\nse\nint good;\n#endif\n'
    splice_check gap_comment_splice '#if 0\n#/\\\n*c*/endif\nint good;\n'
    splice_check gap_line_comment '#if 0\n#// endif\n#endif\nint good;\n'
    splice_check active_comment_if '#/* c */if 1\nint good;\n#\f/* c */endif\n'
    splice_check active_comment_define '#/* c */define X 1\nint good = X;\n'
    splice_check active_split_comment '#/* c */def\\\nine X 1\nint good = X;\n'
    splice_check negative_unterminated_comment 'int good;\n#/* unterminated\n'
    splice_check negative_unterminated_comment_eof 'int good;\n#/* unterminated'
    splice_check negative_unterminated_comment_splice 'int good;\n#\\\n/* unterminated\n'
    # #5775: a splice right after an escape's backslash. The macro body lost the rest of its file with exit 0. The
    # escaped backslash and quote in the refusals close the string early, so that its last quote opens another.
    splice_check escape_define '#define S "a\\\\\nb"\nint before = 1;\nint main(void) { return 0; }\nint after = 2;\n'
    splice_check escape_define_quote '#define S "p\\\\\n"q" /* " */\nint before = 1;\nint after = 2;\n'
    splice_check escape_define_char "#define C '\\\\\\\\\\nn'\\nint before = C;\\nint after = 2;\\n"
    splice_check escape_line '#line 7 "a\\\\\nb"\nint after = 2;\n'
    splice_check escape_skipped '#if 0\n"a\\\\\n#endif\n#define S "p\\\\\n"q"\n#endif\nint after;\n'
    splice_check escape_refused 'const char s[] = "p\\\\\n\\"q";\nint after = 2;\n'
    splice_check escape_refused_later 'const char s[] = "p\\\\\n\\"q"; const char t[] = "x";\nint after = 2;\n'
    splice_check escape_refused_wide 'const int s[] = L"p\\\\\n\\"q";\nint after = 2;\n'
    splice_check escape_refused_open 'const char s[] = "p\\\\\nq;\nconst char t[] = "x";\n'
fi
# #5894: a string literal its logical line leaves open. Each row is a printf %b text, compiled as LF and as CRLF: a refuse
# row must fail in clang and fail here with the diagnostic and no object; an accept row must define clang's symbols, with
# their sizes. Without the check the string ran to the next quote and the declarations between them were lost.
open_string_bad=0
open_string_rows=0
open_string_syms() { nm -S --defined-only "$1" | awk '$NF !~ /^\.L/ { print $NF, (NF > 3 ? $2 : "") }' | LC_ALL=C sort; }
while IFS='|' read -r want body; do
    printf '%b' "$body" > "$out/open_string_lf.c"
    crlf "$out/open_string_lf.c" "$out/open_string_cr.c"
    for variant in lf cr; do
        open_string_rows=$((open_string_rows + 1))
        unit="$out/open_string_$variant"
        rm -f "$unit.o" "$unit-clang.o"
        status=0
        "$cc" -std=c17 -w -c "$unit.c" -o "$unit.o" > "$unit.txt" 2>&1 || status=$?
        clang_status=0
        "$clang" -std=c17 -w -c "$unit.c" -o "$unit-clang.o" 2> /dev/null || clang_status=$?
        ok=1
        if [ "$want" = refuse ]; then
            if [ "$clang_status" -eq 0 ] || [ "$status" -ne 1 ] || [ -e "$unit.o" ] ||
               ! grep -q "missing terminating '\"' character" "$unit.txt"; then ok=0; fi
        elif [ "$clang_status" -ne 0 ] || [ "$status" -ne 0 ] ||
             [ "$(open_string_syms "$unit.o")" != "$(open_string_syms "$unit-clang.o")" ]; then
            ok=0
        fi
        if [ "$ok" -eq 0 ]; then
            echo "open_string ($variant): want $want, exit $status, clang $clang_status: $body"
            cat "$unit.txt"
            open_string_bad=$((open_string_bad + 1))
        fi
    done
done <<'UNITS'
refuse|const char s[] = "abc;\nint lost = 1;\nconst char t[] = "x";\nint after;\n
refuse|const char s[] = "abc\ndef";\nint after;\n
refuse|const char s[] = "a\\";\nconst char t[] = "x";\n
refuse|const char s[] = "a\\\\\n";\nint after;\n
refuse|const char s[] = "abc\\\ndef;\nconst char t[] = "x";\n
refuse|const char s[] = "abc\\ \ndef;\nconst char t[] = "x";\n
refuse|const int s[] = L"abc;\nconst char t[] = "x";\n
refuse|const char s[] = u8"abc;\nconst char t[] = "x";\n
refuse|int a;\nconst char *s = "
refuse|const char s[] = "abc\\"
refuse|int f(const char *);\nint g(void) { return f("abc);\n}\nconst char t[] = "x";\n
refuse|#define Q "abc\nconst char s[] = Q;\nconst char t[] = "x";\n
refuse|#define Q "abc\\"\nconst char s[] = Q;\nconst char t[] = "x";\n
refuse|#define Q "\nconst char s[] = Q;\nconst char t[] = "x";\n
refuse|#define Q "ab\\\nc\nconst char s[] = Q;\nconst char t[] = "x";\n
refuse|#define Q L"abc\nconst int s[] = Q;\nconst char t[] = "x";\n
refuse|#define Q(a) a "abc\nconst char s[] = Q("z");\nconst char t[] = "x";\n
refuse|#define I(x) x\nconst char s[] = I("abc\n);\nconst char t[] = "x";\n
refuse|#define E(x)\nE("abc);\nconst char t[] = "x";\n
refuse|#define J(a, b) a##b\nconst char s[] = J("abc\n, x);\nconst char t[] = "x";\n
refuse|#if "abc\n#endif\nconst char t[] = "x";\n
refuse|#if 0 && "abc\n#endif\nconst char t[] = "x";\n
refuse|#if 0\n#elif "abc\n#endif\nconst char t[] = "x";\n
refuse|#define Q "abc\n#if Q\n#endif\nconst char t[] = "x";\n
refuse|#if __has_include("abc.h)\n#endif\nconst char t[] = "x";\n
refuse|#ident "abc\nconst char t[] = "x";\n
accept|const char s[] = "abc\\\ndef";\nint after;\n
accept|const char s[] = "abc\\ \t\ndef";\nint after;\n
accept|#define Q "abc\\ \ndef"\nconst char s[] = Q;\nint after;\n
accept|const char s[] = "a\tb";\nint after;\n
accept|#if 0\n"abc\n#endif\nconst char t[] = "x";\nint after;\n
accept|#if 0\n#error don"t\n#endif\nconst char t[] = "x";\nint after;\n
accept|#if 1\n#elif "abc\n#endif\nconst char t[] = "x";\nint after;\n
accept|// "abc\nconst char t[] = "x";\n/* "abc\n*/ int after;\n
accept|#warning don"t\nconst char t[] = "x";\nint after;\n
accept|#pragma x "abc\nconst char t[] = "x";\nint after;\n
accept|#undef X "abc\n#ifdef X "abc\n#else "abc\n#endif "abc\nconst char t[] = "x";\nint after;\n
accept|#define Q "abc\n#define F(a) a "abc\nconst char t[] = "x";\nint after;\n
accept|#define E(x)\n#define Q "abc\nE(Q)\nconst char t[] = "x";\nint after;\n
accept|#define E(x)\nE("abc\n)\nconst char t[] = "x";\nint after;\n
accept|#define E(x)\nE(L"abc)\n)\nconst char t[] = "x";\nint after;\n
accept|#define E(x)\n#if 1 E("abc")\nint in;\n#endif\nint after;\n
UNITS
# The open quote and its newline on both sides of a 64-byte block edge, plain and with an escape, which take different
# paths, and the same positions closed or in a discarded argument, which compile.
open_pad=0
while [ "$open_pad" -lt 72 ]; do
    pad=$(printf '%*s' "$open_pad" '')
    printf '%sconst char s[] = "abcdefgh;\nint lost = 1;\nconst char t[] = "x";\nint after;\n' "$pad" > "$out/open_edge_plain.c"
    printf '%sconst char s[] = "abc\\tefgh;\nint lost = 1;\nconst char t[] = "x";\nint after;\n' "$pad" > "$out/open_edge_escape.c"
    printf '#define E(x)\n%sE("abcdefgh)\n) const char s[] = "abcdefgh"\n; const char t[] = "x"\n; int after;\n' "$pad" > "$out/open_edge_accept.c"
    for unit in plain escape; do
        open_string_rows=$((open_string_rows + 1))
        rm -f "$out/open_edge.o"
        status=0
        "$cc" -w -c "$out/open_edge_$unit.c" -o "$out/open_edge.o" > "$out/open_edge.txt" 2>&1 || status=$?
        if [ "$status" -ne 1 ] || [ -e "$out/open_edge.o" ] || ! grep -q "missing terminating '\"' character" "$out/open_edge.txt"; then
            echo "open_string: a $unit open string behind $open_pad blanks was not refused (exit $status)"
            open_string_bad=$((open_string_bad + 1))
        fi
    done
    open_string_rows=$((open_string_rows + 1))
    if ! "$cc" -w -c "$out/open_edge_accept.c" -o "$out/open_edge.o" > "$out/open_edge.txt" 2>&1 ||
       [ "$(nm --defined-only "$out/open_edge.o" | awk '$NF !~ /^\.L/ { print $NF }' | LC_ALL=C sort | tr '\n' ' ')" != "after s t " ]; then
        echo "open_string: closed and discarded strings behind $open_pad blanks did not compile"
        cat "$out/open_edge.txt"
        open_string_bad=$((open_string_bad + 1))
    fi
    open_pad=$((open_pad + 1))
done
# The same in an included header, whose text lies above the unit's: an open string and a stray byte keep their message.
printf '#include "open_string.h"\n' > "$out/open_string_hdr.c"
for body in '"abc;|missing terminating '"'\"'"' character' "1 @ 2;|stray '@' in program"; do
    open_string_rows=$((open_string_rows + 1))
    printf 'const char *s = %s\n' "${body%%|*}" > "$out/open_string.h"
    status=0
    "$cc" -w -c "$out/open_string_hdr.c" -o "$out/open_edge.o" > "$out/open_edge.txt" 2>&1 || status=$?
    if [ "$status" -ne 1 ] || ! grep -qF "${body#*|}" "$out/open_edge.txt"; then
        echo "open_string: a header was not refused with: ${body#*|} (exit $status)"
        cat "$out/open_edge.txt"
        open_string_bad=$((open_string_bad + 1))
    fi
done
if [ "$open_string_bad" -ne 0 ]; then
    echo "open_string: $open_string_bad of $open_string_rows cases differ"
    bad=$((bad + 1))
fi
if command -v nm > /dev/null 2>&1; then
    for kept in un_b_kept un_b_kept_decl un_b_inh_live un_b_inh_ext_live; do
        if ! nm "$out/unity-wf.o" | grep -q " t $kept\$"; then echo "unity: $kept must be STB_LOCAL in the object"; bad=$((bad + 1)); fi
    done
    for dropped in un_b_inh_dead un_b_inh_ext_dead; do
        if nm "$out/unity-wf.o" | grep -q " $dropped\$"; then echo "unity: $dropped was unreferenced and must be omitted"; bad=$((bad + 1)); fi
    done
    for sl_loc in sl_plain sl_void sl_ext_def sl_ext_proto sl_called_early sl_fp_sig sl_kr sl_empty_proto sl_block_ext sl_block_shadow sl_sinl_live sl_plain_to_inl_live sl_used_on_proto sl_used_on_def sl_used_inl sl_ret_fp; do
        if ! nm "$out/static_linkage-wf.o" | grep -q " t $sl_loc\$"; then echo "static_linkage: $sl_loc must be STB_LOCAL (t)"; bad=$((bad + 1)); fi
        if ! nm "$out/static_linkage-clang.o" | grep -q " t $sl_loc\$"; then echo "static_linkage: clang oracle mismatch for $sl_loc"; bad=$((bad + 1)); fi
    done
    if ! nm "$out/static_linkage-wf.o" | grep -q " d sl_obj_ext\$"; then echo "static_linkage: sl_obj_ext must be STB_LOCAL (d)"; bad=$((bad + 1)); fi
    for sl_glob in sl_gnu_inl sl_plain_global sl_check_int sl_check_fp; do
        if ! nm "$out/static_linkage-wf.o" | grep -q " T $sl_glob\$"; then echo "static_linkage: $sl_glob must be STB_GLOBAL (T)"; bad=$((bad + 1)); fi
    done
    for sl_dead in sl_sinl_dead sl_plain_to_inl_dead; do
        if nm "$out/static_linkage-wf.o" | grep -q " $sl_dead\$"; then echo "static_linkage: $sl_dead was unreferenced and must be omitted"; bad=$((bad + 1)); fi
    done
fi
# Multi-TU link, warm-engine isolation, header-replay and preamble-pool isolation (#5394):
mkdir -p "$out/sl_iso/pool" "$out/sl_iso/nopool" "$out/sl_iso/cold" "$out/sl_iso/clang"
cat > "$out/sl_iso/sl_iso_1.c" <<'EOF'
#include "static_linkage_hdr.h"
int sl_never_defined(int x);
static int sl_warm_iso(void);
int sl_warm_iso(void) { return 11; }
int slh_plain(int x) { return x + 10; }
extern int slh_extern(int x) { return x + 11; }
int slh_inl_live(int x) { return x + 12; }
int slh_inl_dead(int x) { return sl_never_defined(x + 1); }
int slh_kept(int x) { return x + 13; }
int sl_tu1(int x) { return slh_plain(x) + slh_extern(x) + slh_inl_live(x) + sl_warm_iso(); }
EOF
cat > "$out/sl_iso/sl_iso_2.c" <<'EOF'
#include "static_linkage_hdr.h"
int sl_never_defined(int x);
int slh_plain(int x) { return x + 20; }
extern int slh_extern(int x) { return x + 21; }
int slh_inl_live(int x) { return x + 22; }
int slh_inl_dead(int x) { return sl_never_defined(x + 2); }
int slh_kept(int x) { return x + 23; }
int sl_tu2(int x) { return slh_plain(x) + slh_extern(x) + slh_inl_live(x); }
EOF
cat > "$out/sl_iso/sl_iso_3.c" <<'EOF'
#include "static_linkage_hdr.h"
int sl_never_defined(int x);
int slh_plain(int x) { return x + 30; }
extern int slh_extern(int x) { return x + 31; }
int slh_inl_live(int x) { return x + 32; }
int slh_inl_dead(int x) { return sl_never_defined(x + 3); }
int slh_kept(int x) { return x + 33; }
int sl_tu3(int x) { return slh_plain(x) + slh_extern(x) + slh_inl_live(x); }
EOF
cat > "$out/sl_iso/sl_iso_4.c" <<'EOF'
int sl_warm_iso(void) { return 44; }
int slh_plain(int x) { return x + 400; }
EOF
cat > "$out/sl_iso/sl_iso_main.c" <<'EOF'
#include <stdio.h>
int sl_tu1(int x);
int sl_tu2(int x);
int sl_tu3(int x);
int sl_warm_iso(void);
int slh_plain(int x);
int main(void) { printf("%d %d %d %d %d\n", sl_tu1(5), sl_tu2(5), sl_tu3(5), sl_warm_iso(), slh_plain(5)); return 0; }
EOF
sl_iso_tus="$out/sl_iso/sl_iso_1.c $out/sl_iso/sl_iso_2.c $out/sl_iso/sl_iso_3.c $out/sl_iso/sl_iso_4.c"
(cd "$out/sl_iso/pool" && "$cc" -c -w "-I$here" $sl_iso_tus)
(cd "$out/sl_iso/nopool" && "$cc" -c -w --no-preamble-pool "-I$here" $sl_iso_tus)
for tu in sl_iso_1 sl_iso_2 sl_iso_3 sl_iso_4; do
    "$cc" -c -w "-I$here" "$out/sl_iso/$tu.c" -o "$out/sl_iso/cold/$tu.o"
    "$clang" -w -c "-I$here" "$out/sl_iso/$tu.c" -o "$out/sl_iso/clang/$tu.o"
    if ! cmp -s "$out/sl_iso/pool/$tu.o" "$out/sl_iso/cold/$tu.o"; then echo "static_linkage iso: pooled $tu.o differs from cold"; bad=$((bad + 1)); fi
    if ! cmp -s "$out/sl_iso/nopool/$tu.o" "$out/sl_iso/cold/$tu.o"; then echo "static_linkage iso: nopool $tu.o differs from cold"; bad=$((bad + 1)); fi
done
if command -v nm > /dev/null 2>&1; then
    for tu in sl_iso_1 sl_iso_2 sl_iso_3; do
        for sym in slh_plain slh_extern slh_inl_live slh_kept; do
            if ! nm "$out/sl_iso/pool/$tu.o" | grep -q " t $sym\$"; then echo "static_linkage iso: $tu.o $sym must be STB_LOCAL"; bad=$((bad + 1)); fi
        done
        if nm "$out/sl_iso/pool/$tu.o" | grep -q " slh_inl_dead\$"; then echo "static_linkage iso: $tu.o slh_inl_dead must be omitted"; bad=$((bad + 1)); fi
    done
    if ! nm "$out/sl_iso/pool/sl_iso_1.o" | grep -q " t sl_warm_iso\$"; then echo "static_linkage iso: sl_iso_1.o sl_warm_iso must be STB_LOCAL"; bad=$((bad + 1)); fi
    for sym in sl_warm_iso slh_plain; do
        if ! nm "$out/sl_iso/pool/sl_iso_4.o" | grep -q " T $sym\$"; then echo "static_linkage iso: sl_iso_4.o $sym leaked STB_LOCAL across TUs"; bad=$((bad + 1)); fi
    done
fi
"$clang" -w -c "$out/sl_iso/sl_iso_main.c" -o "$out/sl_iso/sl_iso_main.o"
"$clang" "$out/sl_iso/sl_iso_main.o" "$out/sl_iso/clang/sl_iso_1.o" "$out/sl_iso/clang/sl_iso_2.o" "$out/sl_iso/clang/sl_iso_3.o" "$out/sl_iso/clang/sl_iso_4.o" -o "$out/sl_iso/run-clang"
"$clang" "$out/sl_iso/sl_iso_main.o" "$out/sl_iso/pool/sl_iso_1.o" "$out/sl_iso/pool/sl_iso_2.o" "$out/sl_iso/pool/sl_iso_3.o" "$out/sl_iso/pool/sl_iso_4.o" -o "$out/sl_iso/run-wf"
"$out/sl_iso/run-clang" > "$out/sl_iso/clang.txt"
if ! "$out/sl_iso/run-wf" > "$out/sl_iso/wf.txt" || ! cmp -s "$out/sl_iso/clang.txt" "$out/sl_iso/wf.txt"; then
    echo "static_linkage iso: linked multi-TU output differs from clang"
    bad=$((bad + 1))
fi
# C99 6.7.4p7 inline definitions in ordinary multi-TU fixtures (#5605).
inl="$out/inline_linkage"
mkdir -p "$inl/cold" "$inl/clang" "$inl/opt" "$inl/optbatch" "$inl/batch" "$inl/rev" "$inl/nopool" "$inl/tiles"
inl_cc="$cc"
case "$inl_cc" in
    /*) ;;
    */*) inl_cc="$(cd "$(dirname "$inl_cc")" && pwd)/$(basename "$inl_cc")" ;;
    *) inl_cc="$(command -v "$inl_cc")" ;;
esac
inl_tus="inline_linkage_a inline_linkage_b inline_linkage_c inline_linkage_d"
inl_src=""
inl_src_rev=""
for tu in $inl_tus; do
    inl_src="$inl_src $here/$tu.c"
    inl_src_rev="$here/$tu.c $inl_src_rev"
done
inl_ok=1
for tu in $inl_tus; do
    if ! "$inl_cc" -std=c99 -c -w "-I$here" "$here/$tu.c" -o "$inl/cold/$tu.o"; then
        echo "inline_linkage: wavefront compile failed for $tu.c"
        bad=$((bad + 1))
        inl_ok=0
    fi
    if ! "$inl_cc" --wf-opt -O2 -std=c99 -c -w "-I$here" "$here/$tu.c" -o "$inl/opt/$tu.o"; then
        echo "inline_linkage: --wf-opt compile failed for $tu.c"
        bad=$((bad + 1))
        inl_ok=0
    fi
    if ! "$clang" -std=c99 -O0 -w -c "-I$here" "$here/$tu.c" -o "$inl/clang/$tu.o"; then
        echo "inline_linkage: clang compile failed for $tu.c"
        bad=$((bad + 1))
        inl_ok=0
    fi
done
if ! "$clang" -std=c99 -w -c "$here/inline_linkage_main.c" -o "$inl/main.o"; then
    echo "inline_linkage: clang compile failed for inline_linkage_main.c"
    bad=$((bad + 1))
    inl_ok=0
fi
if [ "$inl_ok" -eq 1 ]; then
    if ! "$clang" "$inl/main.o" "$inl/cold/inline_linkage_a.o" "$inl/cold/inline_linkage_b.o" \
                "$inl/cold/inline_linkage_c.o" "$inl/cold/inline_linkage_d.o" -o "$inl/run-wf" ||
       ! "$clang" "$inl/main.o" "$inl/opt/inline_linkage_a.o" "$inl/opt/inline_linkage_b.o" \
                 "$inl/opt/inline_linkage_c.o" "$inl/opt/inline_linkage_d.o" -o "$inl/run-opt" ||
       ! "$clang" "$inl/main.o" "$inl/clang/inline_linkage_a.o" "$inl/clang/inline_linkage_b.o" \
                 "$inl/clang/inline_linkage_c.o" "$inl/clang/inline_linkage_d.o" -o "$inl/run-clang"; then
        echo "inline_linkage: multi-TU link failed"
        bad=$((bad + 1))
    elif ! "$inl/run-wf" > "$inl/wf.txt" || ! "$inl/run-opt" > "$inl/opt.txt" ||
         ! "$inl/run-clang" > "$inl/clang.txt" ||
         ! cmp -s "$inl/clang.txt" "$inl/wf.txt" || ! cmp -s "$inl/clang.txt" "$inl/opt.txt"; then
        echo "inline_linkage: linked multi-TU output differs from clang or --wf-opt"
        bad=$((bad + 1))
    fi
    if ! "$clang" "$inl/main.o" "$inl/clang/inline_linkage_a.o" "$inl/clang/inline_linkage_b.o" \
                "$inl/cold/inline_linkage_c.o" "$inl/clang/inline_linkage_d.o" -o "$inl/run-cross-wf-caller" ||
       ! "$clang" "$inl/main.o" "$inl/cold/inline_linkage_a.o" "$inl/cold/inline_linkage_b.o" \
                 "$inl/clang/inline_linkage_c.o" "$inl/cold/inline_linkage_d.o" -o "$inl/run-cross-clang-caller" ||
       ! "$inl/run-cross-wf-caller" > "$inl/cross-wf-caller.txt" ||
       ! "$inl/run-cross-clang-caller" > "$inl/cross-clang-caller.txt" ||
       ! cmp -s "$inl/wf.txt" "$inl/cross-wf-caller.txt" ||
       ! cmp -s "$inl/wf.txt" "$inl/cross-clang-caller.txt"; then
        echo "inline_linkage: cross-linked multi-TU output differs"
        bad=$((bad + 1))
    fi
    if command -v nm > /dev/null 2>&1; then
        inl_expect_sym()
        {
            obj="$1"
            sym="$2"
            want="$3"
            got=$(nm -P "$obj" 2> /dev/null | awk -v s="$sym" '$1 == s { print $2; exit }')
            if [ -z "$got" ]; then got="-"; fi
            if [ "$got" != "$want" ]; then
                echo "inline_linkage: $(basename "$obj") $sym is $got, expected $want"
                bad=$((bad + 1))
            fi
        }
        for kind in cold clang opt; do
            obj="$inl/$kind/inline_linkage_a.o"
            for spec in il_provider:T il_twice:T il_plus_seven:T il_zero:T il_plain_extern:T il_static_local:t il_unused_ext:- il_extern_here:-; do
                inl_expect_sym "$obj" "${spec%:*}" "${spec#*:}"
            done
            obj="$inl/$kind/inline_linkage_b.o"
            for spec in il_extern_here_caller:T il_extern_here:T il_twice:U il_plus_seven:U il_zero:U il_plain_extern:U il_static_local:t il_unused_ext:-; do
                inl_expect_sym "$obj" "${spec%:*}" "${spec#*:}"
            done
            obj="$inl/$kind/inline_linkage_c.o"
            for spec in il_caller:T il_twice:U il_plus_seven:U il_zero:U il_extern_here:U il_plain_extern:U il_static_local:t il_unused_ext:-; do
                inl_expect_sym "$obj" "${spec%:*}" "${spec#*:}"
            done
            obj="$inl/$kind/inline_linkage_d.o"
            for spec in il_direct:T il_predecl:T il_direct_caller:T; do
                inl_expect_sym "$obj" "${spec%:*}" "${spec#*:}"
            done
        done
    fi
    if ! (cd "$inl/batch" && "$inl_cc" -std=c99 -c -w "-I$here" $inl_src); then
        echo "inline_linkage: batch compile failed"
        bad=$((bad + 1))
    fi
    if ! (cd "$inl/optbatch" && "$inl_cc" --wf-opt -O2 -std=c99 -c -w "-I$here" $inl_src); then
        echo "inline_linkage: --wf-opt batch compile failed"
        bad=$((bad + 1))
    fi
    for tu in $inl_tus; do
        if ! cmp -s "$inl/optbatch/$tu.o" "$inl/opt/$tu.o"; then
            echo "inline_linkage: --wf-opt batch $tu.o differs from its cold compile"
            bad=$((bad + 1))
        fi
    done
    if ! (cd "$inl/rev" && "$inl_cc" -std=c99 -c -w "-I$here" $inl_src_rev); then
        echo "inline_linkage: reverse batch compile failed"
        bad=$((bad + 1))
    fi
    if ! (cd "$inl/nopool" && "$inl_cc" -std=c99 -c -w --no-preamble-pool "-I$here" $inl_src); then
        echo "inline_linkage: no-pool batch compile failed"
        bad=$((bad + 1))
    fi
    for tu in $inl_tus; do
        for variant in batch rev nopool; do
            if ! cmp -s "$inl/$variant/$tu.o" "$inl/cold/$tu.o"; then
                echo "inline_linkage: $variant $tu.o differs from its cold compile"
                bad=$((bad + 1))
            fi
        done
    done
    t=16
    while [ "$t" -le 80 ]; do
        for tu in $inl_tus; do
            if ! "$inl_cc" --tile-target "$t" -std=c99 -c -w "-I$here" "$here/$tu.c" -o "$inl/tiles/$tu-$t.o" 2> /dev/null ||
               ! cmp -s "$inl/tiles/$tu-$t.o" "$inl/cold/$tu.o"; then
                echo "inline_linkage: $tu.c tile target $t differs from default"
                bad=$((bad + 1))
            fi
        done
        t=$((t + 1))
    done
    cat > "$inl/only.c" <<'EOF'
#include "inline_linkage.h"

int main(void)
{
    return il_twice(21);
}
EOF
    if "$inl_cc" -std=c99 -c -w "-I$here" "$inl/only.c" -o "$inl/only-wf.o" &&
       "$inl_cc" --wf-opt -O2 -std=c99 -c -w "-I$here" "$inl/only.c" -o "$inl/only-opt.o" &&
       "$clang" -std=c99 -O0 -w -c "-I$here" "$inl/only.c" -o "$inl/only-clang.o"; then
        if "$clang" "$inl/only-wf.o" -o "$inl/only-wf" 2> /dev/null; then
            echo "inline_linkage: pure inline definition linked without an external definition"
            bad=$((bad + 1))
        fi
        if "$clang" "$inl/only-opt.o" -o "$inl/only-opt" 2> /dev/null; then
            echo "inline_linkage: --wf-opt pure inline definition linked without an external definition"
            bad=$((bad + 1))
        fi
        if "$clang" "$inl/only-clang.o" -o "$inl/only-clang" 2> /dev/null; then
            echo "inline_linkage: clang oracle linked a pure inline definition"
            bad=$((bad + 1))
        fi
        if command -v nm > /dev/null 2>&1; then
            inl_expect_sym "$inl/only-wf.o" il_twice U
            inl_expect_sym "$inl/only-opt.o" il_twice U
            inl_expect_sym "$inl/only-clang.o" il_twice U
        fi
    else
        echo "inline_linkage: pure inline compile failed"
        bad=$((bad + 1))
    fi
else
    echo "inline_linkage: some fixture objects were not built"
fi
if command -v readelf > /dev/null 2>&1; then
    readelf -Wr "$out/fold_reloc-wf.o" > "$out/fold_reloc.rela"
    awk '/^Relocation section '\''\.rela\.text'\''/{p=1;next} /^Relocation section /{p=0} p' "$out/fold_reloc.rela" > "$out/fold_reloc.rela.text"
    awk '/^Relocation section '\''\.rela\.data'\''/{p=1;next} /^Relocation section /{p=0} p' "$out/fold_reloc.rela" > "$out/fold_reloc.rela.data"
    for folded in st_bwd st_bwd_2 st_bwd_8 st_fwd st_inl st_addr_target st_aliased st_even st_odd; do
        if grep -Eq "[[:space:]]${folded}([[:space:]]|$)" "$out/fold_reloc.rela.text"; then
            echo "fold_reloc: .rela.text still holds a relocation to STB_LOCAL .text symbol $folded"
            bad=$((bad + 1))
        fi
    done
    for kept_plt in glob_same_tu weak_same_tu weak_alias_fn ext_fn; do
        if ! grep -Eq "R_X86_64_PLT32[[:space:]].*[[:space:]]${kept_plt}([[:space:]]|$)" "$out/fold_reloc.rela.text"; then
            echo "fold_reloc: .rela.text lost R_X86_64_PLT32 relocation for $kept_plt"
            bad=$((bad + 1))
        fi
    done
    for kept_pc in glob_same_tu st_data st_bss; do
        if ! grep -Eq "R_X86_64_PC32[[:space:]].*[[:space:]]${kept_pc}([[:space:]]|$)" "$out/fold_reloc.rela.text"; then
            echo "fold_reloc: .rela.text lost R_X86_64_PC32 relocation for $kept_pc"
            bad=$((bad + 1))
        fi
    done
    for kept_data in st_bwd st_fwd; do
        if ! grep -Eq "R_X86_64_64[[:space:]].*[[:space:]]${kept_data}([[:space:]]|$)" "$out/fold_reloc.rela.data"; then
            echo "fold_reloc: .rela.data lost R_X86_64_64 relocation for $kept_data"
            bad=$((bad + 1))
        fi
    done
    printf 'static int fr_z(int x) { return x + 7; }\nint fr_zero_entry(int x) { return fr_z(x) + fr_z(x + 1); }\n' > "$out/fold_zero.c"
    "$cc" -c -w "$out/fold_zero.c" -o "$out/fold_zero-wf.o"
    readelf -Wr "$out/fold_zero-wf.o" > "$out/fold_zero.rela"
    awk '/^Relocation section '\''\.rela\.text'\''/{p=1;next} /^Relocation section /{p=0} p' "$out/fold_zero.rela" > "$out/fold_zero.rela.text"
    if grep -Eq 'R_X86_64_(PLT32|PC32)' "$out/fold_zero.rela.text"; then
        echo "fold_reloc: all-static unit still emitted PC32/PLT32 relocations in .rela.text"
        bad=$((bad + 1))
    fi
fi
# A thread-local object's address constants are relocations against .tdata, and none against .data (#5850), also in a
# batch whose earlier unit had some.
cat > "$out/tls_rela.c" <<'EOF'
int tr_x = 5;
int* tr_f(void) { static _Thread_local int* t[] = { &tr_x }; return t[0]; }
EOF
printf 'int tr_n = 1;\n_Thread_local int tr_t = 2;\n' > "$out/tls_none.c"
if (cd "$out" && rm -f tls_rela.o tls_none.o && "$cc" -c -w tls_rela.c tls_none.c); then
    if command -v readelf > /dev/null 2>&1; then
        readelf -Wr "$out/tls_rela.o" > "$out/tls_rela.txt"
        if ! grep -q "'\.rela\.tdata' .* contains 1 entry" "$out/tls_rela.txt" || grep -q "'\.rela\.data'" "$out/tls_rela.txt" ||
           readelf -Wr "$out/tls_none.o" | grep -q "'\.rela\.t\{0,1\}data'"; then
            echo "tls_addr: a thread-local object's relocation is not in .rela.tdata alone"
            cat "$out/tls_rela.txt"
            bad=$((bad + 1))
        fi
    fi
else
    echo "tls_addr: the batch did not compile"
    bad=$((bad + 1))
fi
for tls_unit in tls_addr tls_label; do
    if ! "$cc" --wf-opt -O2 -c -w "$here/$tls_unit.c" -o "$out/$tls_unit-opt.o" ||
       ! "$clang" -pthread "$out/$tls_unit-main.o" "$out/$tls_unit-opt.o" -o "$out/$tls_unit-opt" ||
       ! "$out/$tls_unit-opt" > "$out/$tls_unit-opt.txt" || ! cmp -s "$out/$tls_unit-clang.txt" "$out/$tls_unit-opt.txt"; then
        echo "$tls_unit: --wf-opt -O2 failed or its values differ from clang's"
        bad=$((bad + 1))
    fi
done
if command -v objdump > /dev/null 2>&1; then
    objdump -d --no-show-raw-insn "$out/callee_save-wf.o" > "$out/callee_save.dis"
    for spec in cs_use0_big:0 cs_use0_med:0 cs_use1_big:1 cs_use1_med:1 cs_use2_big:2 cs_use2_med:2 cs_use3_big:3 cs_use3_med:3 cs_use4_big:4 cs_use5_big:5 cs_multi_ret_zero:0 cs_variadic_odd:0 cs_cmpxchg16b_zero:0 cs_cpuid_zero:0 cs_borderline_mops:5 cs_flushed_large_frame:5 cs_flushed_small_frame:5; do
        fn="${spec%:*}"
        want="${spec#*:}"
        got=$(awk -v fn="$fn" '
            $0 ~ ("<" fn ">:") { infn = 1; inpro = 1; np = 0; nr = 0; nrun = 0; next }
            infn && /^$/ { infn = 0; inpro = 0 }
            infn {
                if (inpro) {
                    if ($0 ~ /push.*%rbp/ || $0 ~ /mov.*%rsp,%rbp/) next
                    if ($0 ~ /push.*%(rbx|r12|r13|r14|r15)/) { np++; next }
                    inpro = 0
                }
                if ($0 ~ /mov[[:space:]]+-0x[0-9a-f]+\(%rbp\),%(rbx|r12|r13|r14|r15)$/) { nrun++; next }
                if ($0 ~ /[[:space:]]leaveq?$/) { nr = nrun; nrun = 0; next }
                nrun = 0
            }
            END { printf "%d:%d\n", np + 0, nr + 0 }
        ' "$out/callee_save.dis")
        if [ "$got" != "$want:$want" ]; then
            echo "callee_save: $fn emitted pushes:reloads=$got, expected $want:$want"
            bad=$((bad + 1))
        fi
    done
    objdump -d "$out/fold64-wf.o" > "$out/fold64.asm"
    awk '/<f_sizeof_div>:/{p=1;next} /^[0-9a-f]+ </{p=0} p' "$out/fold64.asm" > "$out/f_sizeof_div.asm"
    awk '/<f_long_mod>:/{p=1;next} /^[0-9a-f]+ </{p=0} p' "$out/fold64.asm" > "$out/f_long_mod.asm"
    awk '/<f_idx_enum>:/{p=1;next} /^[0-9a-f]+ </{p=0} p' "$out/fold64.asm" > "$out/f_idx_enum.asm"
    awk '/<f_idx_neg>:/{p=1;next} /^[0-9a-f]+ </{p=0} p' "$out/fold64.asm" > "$out/f_idx_neg.asm"
    awk '/<f_bf_const>:/{p=1;next} /^[0-9a-f]+ </{p=0} p' "$out/fold64.asm" > "$out/f_bf_const.asm"
    if grep -Eq '[[:space:]]i?div' "$out/f_sizeof_div.asm"; then
        echo "fold64: f_sizeof_div still emits div/idiv"
        bad=$((bad + 1))
    fi
    if grep -Eq '[[:space:]](i?div|movabs)' "$out/f_long_mod.asm"; then
        echo "fold64: f_long_mod still emits div/idiv/movabs"
        bad=$((bad + 1))
    fi
    if grep -Eq '[[:space:]]imul' "$out/f_idx_enum.asm" || grep -Eq '[[:space:]]imul' "$out/f_idx_neg.asm"; then
        echo "fold64: f_idx_enum or f_idx_neg still emits imul"
        bad=$((bad + 1))
    fi
    if grep -Eq '[[:space:]](pushq?[[:space:]]+%(rax|rcx|rdx|r11)|shl)' "$out/f_bf_const.asm"; then
        echo "fold64: f_bf_const still emits bitfield scratch push or shift"
        bad=$((bad + 1))
    fi
    objdump -d "$out/pointee_addr-wf.o" > "$out/pointee_addr.asm"
    for fn in pa_reg_arrow pa_reg_index pa_reg_paren_arrow pa_reg_paren_index pa_reg_dbl_paren_arrow pa_reg_dbl_paren_index pa_reg_deref pa_overflow_exact64; do
        awk -v f="<$fn>:" '$0 ~ f {p=1; next} /^$/ {p=0} p' "$out/pointee_addr.asm" > "$out/pa_fn.asm"
        if ! grep -Eq 'mov[[:space:]]+%rdi,%rbx' "$out/pa_fn.asm"; then
            echo "pointee_addr: $fn failed to keep pointer param p in %rbx"
            bad=$((bad + 1))
        fi
    done
    for fn in pa_stack_bare pa_stack_paren pa_stack_dbl_paren pa_stack_outer_sub1 pa_stack_outer_sub2 pa_stack_inner_amp pa_stack_later_amp pa_stack_typeof_cast pa_overflow_63_plus_p pa_overflow_65_plus_q; do
        awk -v f="<$fn>:" '$0 ~ f {p=1; next} /^$/ {p=0} p' "$out/pointee_addr.asm" > "$out/pa_fn.asm"
        if ! grep -Eq 'mov[[:space:]]+%rdi,-0x[0-9a-f]+\(%rbp\)' "$out/pa_fn.asm"; then
            echo "pointee_addr: $fn failed to spill address-taken param p to stack frame"
            bad=$((bad + 1))
        fi
    done
    objdump -d --no-show-raw-insn "$out/nested_regs-wf.o" > "$out/nested_regs.dis"
    for spec in nr_for_inside:3 nr_nested_warm:5 nr_sibling_fors_reuse:3 nr_peak_after_pop:4 nr_volatile_nested_zero:0 nr_addr_taken_nested:3; do
        fn="${spec%:*}"
        want="${spec#*:}"
        got=$(awk -v fn="$fn" '
            $0 ~ ("<" fn ">:") { infn = 1; inpro = 1; np = 0; nr = 0; nrun = 0; next }
            infn && /^$/ { infn = 0; inpro = 0 }
            infn {
                if (inpro) {
                    if ($0 ~ /push.*%rbp/ || $0 ~ /mov.*%rsp,%rbp/) next
                    if ($0 ~ /push.*%(rbx|r12|r13|r14|r15)/) { np++; next }
                    inpro = 0
                }
                if ($0 ~ /mov[[:space:]]+-0x[0-9a-f]+\(%rbp\),%(rbx|r12|r13|r14|r15)$/) { nrun++; next }
                if ($0 ~ /[[:space:]]leaveq?$/) { nr = nrun; nrun = 0; next }
                nrun = 0
            }
            END { printf "%d:%d\n", np + 0, nr + 0 }
        ' "$out/nested_regs.dis")
        if [ "$got" != "$want:$want" ]; then
            echo "nested_regs: $fn emitted pushes:reloads=$got, expected $want:$want"
            bad=$((bad + 1))
        fi
    done
    for fn in nr_for_inside nr_nested_warm nr_sibling_fors_reuse; do
        body_rbp=$(awk -v fn="$fn" '
            $0 ~ ("<" fn ">:") { infn = 1; next }
            infn && /^$/ { infn = 0 }
            infn && /\(%rbp\)/ {
                if ($0 ~ /mov[[:space:]]+-0x[0-9a-f]+\(%rbp\),%(rbx|r12|r13|r14|r15)$/) next
                cnt++
            }
            END { printf "%d\n", cnt + 0 }
        ' "$out/nested_regs.dis")
        if [ "$body_rbp" -ne 0 ]; then
            echo "nested_regs: $fn still touched (%rbp) $body_rbp times in body"
            bad=$((bad + 1))
        fi
    done
    objdump -d "$out/compact_encode-wf.o" > "$out/compact_encode.asm"
    if grep -q '(bad)' "$out/compact_encode.asm"; then
        echo "compact_encode: objdump reported (bad) instruction"
        bad=$((bad + 1))
    fi
    awk '/<ce_mov_imm_forms>:/{p=1;next} /^$/{p=0} p' "$out/compact_encode.asm" > "$out/ce_mov.asm"
    if ! grep -Eq '[[:space:]]xor[[:space:]]+%[a-z0-9]+,%[a-z0-9]+' "$out/ce_mov.asm"; then
        echo "compact_encode: ce_mov_imm_forms did not emit xor zeroing"
        bad=$((bad + 1))
    fi
    awk '/<ce_cmp_zero_ccs>:/{p=1;next} /^$/{p=0} p' "$out/compact_encode.asm" > "$out/ce_cmp.asm"
    if ! grep -Eq '[[:space:]]83[[:space:]]f[8-9a-f][[:space:]]00' "$out/ce_cmp.asm"; then
        echo "compact_encode: ce_cmp_zero_ccs did not emit imm8 0x83 cmp \$0x0"
        bad=$((bad + 1))
    fi
    awk '/<ce_r13_r12_bases>:/{p=1;next} /^$/{p=0} p' "$out/compact_encode.asm" > "$out/ce_r13.asm"
    if ! grep -Eq '0x0\(%r13\)' "$out/ce_r13.asm" || ! grep -Eq '[[:space:]]24[[:space:]].*\(%rsp\)' "$out/ce_r13.asm"; then
        echo "compact_encode: ce_r13_r12_bases missing 0x0(%r13) or (%rsp) SIB 0x24 encoding"
        bad=$((bad + 1))
    fi
    awk '/<ce_imm8_alu>:/{p=1;next} /^$/{p=0} p' "$out/compact_encode.asm" > "$out/ce_imm8.asm"
    if ! grep -Eq '[[:space:]]83[[:space:]]' "$out/ce_imm8.asm" || ! grep -Eq '[[:space:]]6b[[:space:]]' "$out/ce_imm8.asm"; then
        echo "compact_encode: ce_imm8_alu missing imm8 0x83 or imul 0x6b encoding"
        bad=$((bad + 1))
    fi
    awk '/<ce_byte_regs_rex40>:/{p=1;next} /^$/{p=0} p' "$out/compact_encode.asm" > "$out/ce_byte.asm"
    if grep -Eq '%[abcd]h([,[:space:]]|$)' "$out/ce_byte.asm"; then
        echo "compact_encode: ce_byte_regs_rex40 dropped required REX 0x40 on byte register"
        bad=$((bad + 1))
    fi
fi
# An #if line holding more tokens than the macro expander (524,288) must fail and say so, not evaluate a truncated
# condition (#5364). clang has no answer to compare with: it overflows its stack on this line.
awk 'BEGIN { n = 270000; printf "#define IFD_ONE 1\n#if "; for (i = 0; i < n; i++) printf "("; printf "IFD_ONE"; for (i = 0; i < n; i++) printf ")"; printf "\nint x;\n#endif\n" }' > "$out/if_cap.c"
if "$cc" -c -w "$out/if_cap.c" -o "$out/if_cap.o" > "$out/if_cap.txt" 2>&1; then
    echo "if_cap: an #if line past the expander's token capacity compiled, and must fail"
    bad=$((bad + 1))
elif ! grep -q 'token capacity' "$out/if_cap.txt"; then
    echo "if_cap: an #if line past the expander's token capacity failed without its diagnostic"
    cat "$out/if_cap.txt"
    bad=$((bad + 1))
fi
# A bit-field wider than its type is refused, as clang refuses it (C17 6.7.2.1p4): the packed split load and store
# paths of #5558 shifted past 31 bits on such a field (#5790, a libFuzzer finding).
for body in 'struct A { unsigned a : 33; }; int f(struct A* p) { return p->a; }' \
            'struct __attribute__((packed)) A { unsigned char x : 3; unsigned c : 64; }; void f(struct A* p) { p->c = 1; }' \
            'struct A { char a : 9; }; int f(struct A* p) { return p->a; }' \
            'struct A { short a : 17; }; int f(struct A* p) { return p->a; }' \
            'struct A { long a : 65; }; long f(struct A* p) { return p->a; }'; do
    printf '%s\n' "$body" > "$out/bf_wide.c"
    if "$cc" -c -w "$out/bf_wide.c" -o "$out/bf_wide.o" > "$out/bf_wide.txt" 2>&1; then
        echo "bf_wide: a bit-field wider than its type compiled, and must fail: $body"
        bad=$((bad + 1))
    elif ! grep -q 'width of bit-field exceeds the width of its type' "$out/bf_wide.txt"; then
        echo "bf_wide: a bit-field wider than its type failed without its diagnostic: $body"
        cat "$out/bf_wide.txt"
        bad=$((bad + 1))
    elif "$clang" -c -w "$out/bf_wide.c" -o "$out/bf_wide.o" > /dev/null 2>&1; then
        echo "bf_wide: clang compiles a case meant to be refused: $body"
        bad=$((bad + 1))
    fi
done
refused=0
nrefuse=0
while IFS= read -r body; do
    nrefuse=$((nrefuse + 1))
    printf '%s\n' "$body" > "$out/refuse.c"
    if "$cc" -c -w "$out/refuse.c" -o "$out/refuse.o" > "$out/refuse.txt" 2>&1; then
        echo "refusal $nrefuse compiled, and must fail: $body"
    elif ! grep -q 'string literal' "$out/refuse.txt"; then
        echo "refusal $nrefuse failed without the string literal diagnostic: $body"
        cat "$out/refuse.txt"
    else
        refused=$((refused + 1))
    fi
done <<'UNITS'
int x = "abc"[4];
int x = "abc"[-1];
int x[] = { 1, "7"[2] };
int x = L"ab"[3];
int x = "ab" "c"[4];
int x = "ab"["c"[0]];
int x = ("abc")[4];
int x = 4["abc"];
int x = *("abc" + 4);
double x = ("abc")[4];
double x = 4["abc"] + 0.5;
enum { E = ("abc")[4] };
enum { E = (2 + 2)["abc"] };
int x[1.0["abc"]];
void f(void) { switch (0) { case "abc"[9]: break; } }
unsigned short x[] = u"\x10000";
unsigned x[] = U"\x100000000";
const void* x = u"a" "\x12345";
unsigned long x = sizeof(u"\x10000");
const void* x = u"a" U"b";
const void* x = u8"a" L"b";
int f(void) { return sizeof(L"a" u"b"); }
const char x[] = "\x100";
const char x[] = "a\x4142z";
const char x[] = "\777";
const char x[] = u8"\x100";
const char x[] = u8"a\x4142z";
const char x[] = u8"\777";
const char* x = "a" "\x1ff";
unsigned long x = sizeof("\400");
const char x[] = "\u00e9\x100";
const char x[] = "\u00e9\400";
const char x[] = "\x100000000";
const char* f(void) { return "\x1ff"; }
UNITS
if [ "$refused" -ne "$nrefuse" ]; then bad=$((bad + 1)); fi
# _Pragma operands the engine refuses (#5303): each fails with a diagnostic naming _Pragma and writes no object.
while IFS= read -r body; do
    printf '%b\n' "$body" > "$out/pragma_refuse.c"
    rm -f "$out/pragma_refuse.o"
    if "$cc" -c -w "$out/pragma_refuse.c" -o "$out/pragma_refuse.o" > "$out/refuse.txt" 2>&1; then
        echo "_Pragma refusal compiled, and must fail: $body"
        bad=$((bad + 1))
    elif ! grep -q '_Pragma' "$out/refuse.txt" || [ -e "$out/pragma_refuse.o" ]; then
        echo "_Pragma refusal failed without its diagnostic or left an object: $body"
        bad=$((bad + 1))
    fi
done <<'UNITS'
_Pragma("once") int x;
_Pragma("push_macro(\"X\")") int x;
_Pragma("pop_macro(\"X\")") int x;
_Pragma(1) int x;
int x = 1 _Pragma("pack(1)") + 2;
int x; _Pragma
UNITS
# Address expressions no relocation can hold (#5577): each must fail with the engine's diagnostic and leave no object.
addr_refused=0
addr_nrefuse=0
while IFS= read -r body; do
    addr_nrefuse=$((addr_nrefuse + 1))
    printf 'static int arr[4];\nstatic int brr[4];\n%s\n' "$body" > "$out/addr_refuse.c"
    rm -f "$out/addr_refuse.o"
    if "$cc" -c -w "$out/addr_refuse.c" -o "$out/addr_refuse.o" > "$out/addr_refuse.txt" 2>&1; then
        echo "address refusal $addr_nrefuse compiled, and must fail: $body"
        bad=$((bad + 1))
    elif ! grep -q 'not a compile-time constant' "$out/addr_refuse.txt" || [ -e "$out/addr_refuse.o" ]; then
        echo "address refusal $addr_nrefuse failed without its diagnostic or left an object: $body"
        cat "$out/addr_refuse.txt"
        bad=$((bad + 1))
    else
        addr_refused=$((addr_refused + 1))
    fi
done <<'UNITS'
int x = (int)(long)&arr[1];
unsigned long t = (unsigned long)&arr[1] | 1;
long d = &arr[1] - &brr[0];
int c = &arr[1] < &brr[0];
long m = (long)&arr[1] * 2;
int* q = &arr[1] + (long)&arr[0];
short s = (long)arr;
int* r = -arr;
int f(void) { static long d = (char*)&arr[1] - (char*)&brr[1]; return (int)d; }
int x = (int)(long)&"XY"[1];
const char* p = &("XY"[0] + 1);
const char* p = &+"XY"[1];
const char* p = &"XY"[arr[0]];
double x = arr[1];
double x = arr[1] + 0.5;
double x = &arr[1];
double x = "ab";
double x = (long)"ab";
double x = ("ab" + arr[0])[1];
double x = 1 ? arr[1] : 2.0;
int x = 1.5 + arr[1];
double y = 1.5; double x = y;
double g(void); double x = g();
double g(int); double x = g(3) * 0.5;
double x[2] = {1, arr[1]};
struct { float f; } x = {arr[1]};
void f(void) { static double x = arr[1]; }
_Complex double x = arr[1];
int x = *(unsigned char*)"ab";
double x = ({ 3; });
int x = ({ 3; });
int g(int); int x = g(3);
int x = + +;
int x = 3 *;
double g(void); double x = 1 ? 1 : g();
long x = 1 ? 1 : arr[1] * 0.5;
double x = + +;
double x = 3 *;
_Thread_local int t; _Thread_local int* p = &t;
_Thread_local int t[2]; _Thread_local int* p = t;
_Thread_local int t[2]; int* p = t + 1;
UNITS
if [ "$addr_refused" -ne "$addr_nrefuse" ]; then bad=$((bad + 1)); fi
# GNU __auto_type (#5576): forms it cannot deduce from must fail with a diagnostic and leave no object.
auto_refused=0
auto_nrefuse=0
while IFS= read -r body; do
    auto_nrefuse=$((auto_nrefuse + 1))
    printf '%b\n' "$body" > "$out/auto_refuse.c"
    rm -f "$out/auto_refuse.o"
    if "$cc" -c -w "$out/auto_refuse.c" -o "$out/auto_refuse.o" > "$out/auto_refuse.txt" 2>&1; then
        echo "__auto_type refusal $auto_nrefuse compiled, and must fail: $body"
        bad=$((bad + 1))
    elif ! grep -q '__auto_type' "$out/auto_refuse.txt" || [ -e "$out/auto_refuse.o" ]; then
        echo "__auto_type refusal $auto_nrefuse failed without its diagnostic or left an object: $body"
        cat "$out/auto_refuse.txt"
        bad=$((bad + 1))
    else
        auto_refused=$((auto_refused + 1))
    fi
done <<'UNITS'
int f(void) { __auto_type x; return 0; }
__auto_type g;
int f(void) { __auto_type x = { 1 }; return 0; }
void f(void) { __auto_type x = (void)0; }
struct S { int a; unsigned bf : 3; } s;\nint f(void) { __auto_type x = s.bf; return x; }
struct S { int a; unsigned bf : 3; };\nint f(struct S* p) { __auto_type x = (p->bf); return x; }
int f(int* q) { __auto_type *x = q; return *x; }
UNITS
if [ "$auto_refused" -ne "$auto_nrefuse" ]; then bad=$((bad + 1)); fi
# IEEE binary128 spellings clang does not accept (#5600): float128_gnu.c, built by wavefront and by gcc, must print
# the same values.
if command -v gcc > /dev/null 2>&1; then
    if ! gcc -std=gnu17 -w "$here/float128_gnu.c" -o "$out/float128_gnu-gcc" ||
        ! "$out/float128_gnu-gcc" > "$out/float128_gnu-gcc.txt"; then
        echo "float128_gnu: the gcc build or run failed"
        bad=$((bad + 1))
    elif ! "$cc" -c -w "$here/float128_gnu.c" -o "$out/float128_gnu-wf.o" ||
        ! gcc "$out/float128_gnu-wf.o" -o "$out/float128_gnu-wf" ||
        ! "$out/float128_gnu-wf" > "$out/float128_gnu-wf.txt"; then
        echo "float128_gnu: the wavefront build or run failed"
        bad=$((bad + 1))
    elif ! cmp -s "$out/float128_gnu-gcc.txt" "$out/float128_gnu-wf.txt"; then
        echo "float128_gnu: values differ from gcc's (gcc <, wavefront >):"
        diff "$out/float128_gnu-gcc.txt" "$out/float128_gnu-wf.txt" | head -20 || true
        bad=$((bad + 1))
    fi
fi
# GNU label differences (#5857), described at the top.
ldiff="$out/label_diff"
mkdir -p "$ldiff/cold" "$ldiff/batch"
printf 'int f(int x) { static const int t[] = { &&a - &&b, &&b - &&a }; static const unsigned s[] = { &&b - &&a }; static const long w = &&b - &&a; goto *(&&a + t[x]); a: x += 3; b: return x + s[0] - (int)w; }\n' > "$ldiff/ld_norel.c"
printf 'int g(int x) { static const void *const t[] = { &&a, &&b }; static const int d = &&b - &&a; goto *t[x]; a: x += d; b: return x; }\n' > "$ldiff/ld_mix.c"
cp "$here/label_diff.c" "$ldiff/"
if ! (cd "$ldiff/batch" && "$inl_cc" -c -w ../ld_norel.c ../label_diff.c ../ld_mix.c); then
    echo "label_diff: the batch compile failed"
    bad=$((bad + 1))
fi
for tu in ld_norel label_diff ld_mix; do
    if ! (cd "$ldiff/cold" && "$inl_cc" -c -w "../$tu.c") || ! cmp -s "$ldiff/cold/$tu.o" "$ldiff/batch/$tu.o"; then
        echo "label_diff: $tu.o from a batch differs from its cold compile"
        bad=$((bad + 1))
    fi
done
if readelf -SW "$ldiff/cold/ld_norel.o" | grep -q '\.rela\.data' ||
   [ "$(readelf -rW "$ldiff/cold/ld_mix.o" | grep -c R_X86_64_64)" != 2 ]; then
    echo "label_diff: a label difference has a relocation, or an address lacks one"
    bad=$((bad + 1))
fi
while IFS='|' read -r msg decl; do
    printf '#define P v = v * 33u + (v >> 7); v ^= v << 5;\n#define P8 P P P P P P P P\n#define P64 P8 P8 P8 P8 P8 P8 P8 P8\n#define P512 P64 P64 P64 P64 P64 P64 P64 P64\nunsigned f(unsigned v) { %s; if (v > 9) goto *(void *)(long)v; a: P8 b: P512 P512 c: return v + sizeof t; }\n' "$decl" > "$ldiff/refuse.c"
    rm -f "$ldiff/refuse.o"
    status=0
    "$cc" -c -w "$ldiff/refuse.c" -o "$ldiff/refuse.o" > "$ldiff/refuse.txt" 2>&1 || status=$?
    if [ -z "$msg" ]; then
        if [ "$status" -ne 0 ]; then echo "label_diff: a valid initializer is refused: $decl"; cat "$ldiff/refuse.txt"; bad=$((bad + 1)); fi
    elif [ "$status" -eq 0 ] || [ -e "$ldiff/refuse.o" ] || ! grep -qF -- "$msg" "$ldiff/refuse.txt"; then
        echo "label_diff: not refused with \"$msg\" and no object (exit $status): $decl"
        cat "$ldiff/refuse.txt"
        bad=$((bad + 1))
    fi
done <<'UNITS'
|static const int t[] = { &&c - &&a, &&a - &&c }
|static const unsigned t[] = { &&a - &&b, (unsigned long)(&&c - &&a), (int)(unsigned)(&&b - &&c) }
|static const int t[] = { (&&a + 4) - &&b, +(&&b - &&a) }
does not fit its initializer element|static const int t[] = { (&&b + 0x7fffffff) - &&a }
needs a 4- or 8-byte integer element|static const short t[] = { &&b - &&a }
needs a 4- or 8-byte integer element|static const unsigned short t[] = { &&a - &&b }
needs a 4- or 8-byte integer element|static const char t[] = { &&a - &&a }
unsupported cast|static const int t[] = { (short)(&&b - &&a) }
unsupported cast|static const long t[] = { (long)(int)(&&b - &&a) }
narrowed difference|static const long t[] = { (int)(&&b - &&a) }
narrowed difference|static const unsigned long t[] = { (unsigned)(&&a - &&b) }
unsupported operation|static const int t[] = { &&b - &&a + 1 }
unsupported operation|static const int t[] = { 1 + (&&b - &&a) }
unsupported operation|static const int t[] = { &&b - &&a - 1 }
narrower than a pointer|static const int t[] = { &&a }
narrower than a pointer|static const int t[] = { (int)&&a }
narrower than a pointer|static const short t[] = { &&a + 1 }
unexpected token|static const void *const t[] = { &&a 5 }
unexpected token|static const int t[] = { &&a - &&b 5 }
unsupported operation|static const long t[] = { &&a + &&b }
unsupported operation|static const long t[] = { &&a - &&b - &&c }
unsupported operation|static const long t[] = { 1 - (&&a - &&b) }
unsupported operation|static const int t[] = { (&&a - &&b) / 4 }
unsupported operation|static const int t[] = { (&&a - &&b) * 2 }
unsupported operation|static const int t[] = { &&a - &&b > 0 }
unsupported operation|static const int t[] = { (int *)&&a - (int *)&&b }
it tests a difference|static const int t[] = { (&&a - &&b) ? 1 : 2 }
needs a 4- or 8-byte integer element|static const _Bool t[] = { &&a - &&b }
needs a 4- or 8-byte integer element|static const struct { int x : 20; } t[] = { &&a - &&b }
needs a 4- or 8-byte integer element|static void *const t[] = { &&a - &&b }
floating object|static const double t[] = { &&a - &&b }
use of undeclared label 'nowhere'|static const int t[] = { &&a - &&nowhere }
UNITS
printf 'int f(void) { a: return 0; }\nint t[] = { &&a - &&a };\n' > "$ldiff/file.c"
if "$cc" -c -w "$ldiff/file.c" -o "$ldiff/file.o" > "$ldiff/file.txt" 2>&1 || ! grep -q 'outside of a function body' "$ldiff/file.txt"; then
    echo "label_diff: a file-scope label address is not refused"
    bad=$((bad + 1))
fi
# There is no complex binary128 type (#5600): a mix of __float128 and a complex operand, in a function's expression
# or folded in a static initializer (separate paths), a binary128 imaginary constant and _Complex __float128 must fail
# with a diagnostic and leave no object. Each row is one unit (printf %b, so \n ends a line).
f128cx_refused=0
f128cx_nrefuse=0
while IFS= read -r body; do
    f128cx_nrefuse=$((f128cx_nrefuse + 1))
    printf '%b\n' "$body" > "$out/f128cx_refuse.c"
    rm -f "$out/f128cx_refuse.o"
    if "$cc" -c -w "$out/f128cx_refuse.c" -o "$out/f128cx_refuse.o" > "$out/f128cx_refuse.txt" 2>&1; then
        echo "complex binary128 refusal $f128cx_nrefuse compiled, and must fail: $body"
        bad=$((bad + 1))
    elif ! grep -Eq '__float128 operand|binary128 imaginary|_Complex is supported only' "$out/f128cx_refuse.txt" ||
        [ -e "$out/f128cx_refuse.o" ]; then
        echo "complex binary128 refusal $f128cx_nrefuse failed without its diagnostic or left an object: $body"
        cat "$out/f128cx_refuse.txt"
        bad=$((bad + 1))
    else
        f128cx_refused=$((f128cx_refused + 1))
    fi
done <<'UNITS'
_Complex double f(_Complex double z, __float128 q) { return z + q; }
_Complex long double f(__float128 q, _Complex long double z) { return q * z; }
void f(_Complex double* z, __float128 q) { *z /= q; }
int f(_Complex float z, __float128 q) { return z == q; }
_Complex double f(void) { _Complex double z = 1.0i + 0.5q; return z; }
_Complex double g = 1.0i + (__float128)2;
static _Complex long double g = 2.5q - 1.0i;
_Complex double g = 1 ? 1.0i : 2.0q;
int f(void) { static _Complex double s = 1.0i + 0.5q; return s != 0; }
_Complex double g = 1.0qi;
_Complex double f(void) { return 2.0Qi; }
_Complex __float128 x;
typedef __float128 Q;\nint f(void) { return sizeof(_Complex Q); }
UNITS
if [ "$f128cx_refused" -ne "$f128cx_nrefuse" ]; then bad=$((bad + 1)); fi
cc_refused=0
cc_nrefuse=0
while IFS= read -r body; do
    cc_nrefuse=$((cc_nrefuse + 1))
    printf '%s\n' "$body" | sed 's/@@/\n/g' > "$out/cc_refuse.c"
    if "$clang" -w -c "$out/cc_refuse.c" -o "$out/cc_refuse.o" 2> /dev/null; then
        echo "character constant refusal $cc_nrefuse: clang accepts it: $body"
    elif "$cc" -c -w "$out/cc_refuse.c" -o "$out/cc_refuse.o" > "$out/cc_refuse.txt" 2>&1; then
        echo "character constant refusal $cc_nrefuse compiled, and must fail: $body"
    elif ! grep -Eq 'escape sequence|character|hex digits' "$out/cc_refuse.txt"; then
        echo "character constant refusal $cc_nrefuse failed without its diagnostic: $body"
        cat "$out/cc_refuse.txt"
    else
        cc_refused=$((cc_refused + 1))
    fi
done <<'UNITS'
int x = '\x100';
int x = '\400';
int x = 'é';
int x = '\u00e9';
int x = '\u0041';
int x = '\x';
int x = u'ab';
int x = U'ab';
int x = L'ab';
int x = u'\U0001F600';
int x = u'😀';
int x = u'\x10000';
int x = L'\x100000000';
int x = U'\U00110000';
int x = U'\ud800';
int x = U'\u12';
int x = u8'\x61';
int x = u8'a';
int x = u'\xffffa';
int x = '\x41' + '\xff\xffa';
int x = '';
int x = ''';
int x = 'a;
int x = 'a\';
int x = '@@';
int x = '\\@@@@';
void f(void) { switch (0) { case L'ab': break; } }
long x[] = { 1, u'\x12345' };
#if u'ab'@@#endif
#if 1 + '\x100'@@#endif
#if '''@@#endif
#if 'a@@#endif
#define B u'ab'@@int x = B;
#define B '\x1\@@00'@@int x = B;
#define B '''@@int x = B;
#define B 'a@@int x = B;
UNITS
if [ "$cc_refused" -ne "$cc_nrefuse" ]; then bad=$((bad + 1)); fi
# An incomplete 0x/0b pp-number is valid only in preprocessing (#5448): stringizing keeps its spelling
# (str_int.c), but one that survives into code or #if is refused as clang refuses it.
num_refused=0
num_nrefuse=0
while IFS= read -r body; do
    num_nrefuse=$((num_nrefuse + 1))
    printf '%s\n' "$body" | sed 's/@@/\n/g' > "$out/num_refuse.c"
    rm -f "$out/num_refuse.o"
    if "$clang" -w -c "$out/num_refuse.c" -o "$out/num_refuse.o" 2> /dev/null; then
        echo "incomplete pp-number refusal $num_nrefuse: clang accepts it: $body"
    elif rm -f "$out/num_refuse.o"; "$cc" -c -w "$out/num_refuse.c" -o "$out/num_refuse.o" > "$out/num_refuse.txt" 2>&1; then
        echo "incomplete pp-number refusal $num_nrefuse compiled, and must fail: $body"
    elif ! grep -Eq 'invalid suffix|invalid digit' "$out/num_refuse.txt" || [ -e "$out/num_refuse.o" ]; then
        echo "incomplete pp-number refusal $num_nrefuse failed without its diagnostic: $body"
        cat "$out/num_refuse.txt"
    else
        num_refused=$((num_refused + 1))
    fi
done <<'UNITS'
int x = 0x;
int x = 0b;
int x = 0X;
int x = 0B;
#if 0x@@#endif
#if 0b@@#endif
#define B 0x@@int x = B;
#define B 0b@@int x = B;
UNITS
if [ "$num_refused" -ne "$num_nrefuse" ]; then bad=$((bad + 1)); fi
# Malformed numeric constants (#5719) are refused when they become tokens, with clang's ordinary numeric-literal
# diagnostic. Every row is refused by clang under -std=c17; wavefront's diagnostic must be the same first error and
# no object may remain. The valid neighbours are covered by numeric_literals.c.
num_diag_refused=0
num_diag_nrefuse=0
while IFS= read -r body; do
    num_diag_nrefuse=$((num_diag_nrefuse + 1))
    printf '%s\n' "$body" | sed 's/@@/\n/g' > "$out/num_diag.c"
    rm -f "$out/num_diag.o"
    clang_out=$("$clang" -std=c17 -c -w "$out/num_diag.c" -o "$out/num_diag.o" 2>&1) && clang_status=0 || clang_status=$?
    clang_msg=$(printf '%s\n' "$clang_out" | sed -n 's/^[^:]*:[0-9]*:[0-9]*: error: //p' | head -1)
    rm -f "$out/num_diag.o"
    wf_status=0
    wf_out=$("$cc" -std=c17 -c -w "$out/num_diag.c" -o "$out/num_diag.o" 2>&1) || wf_status=$?
    wf_msg=$(printf '%s\n' "$wf_out" | sed -n 's/^.*wavefront compile failed ([^)]*): //p' | head -1)
    if [ "$clang_status" -eq 0 ] || [ -z "$clang_msg" ]; then
        echo "numeric literal diagnostic $num_diag_nrefuse: clang accepts or gives no error: $body"
        bad=$((bad + 1))
    elif [ "$wf_status" -eq 0 ] || [ -e "$out/num_diag.o" ] || [ "$wf_msg" != "$clang_msg" ]; then
        echo "numeric literal diagnostic $num_diag_nrefuse: clang '$clang_msg', wavefront '$wf_msg' (exit $wf_status): $body"
        cat "$wf_out"
        bad=$((bad + 1))
    else
        num_diag_refused=$((num_diag_refused + 1))
    fi
done <<'UNITS'
int x = 0x1g;
int x = 0xg1;
int x = 0x1_;
int x = 0b12;
int x = 08;
int x = 09;
int x = 0789;
int x = 12q;
int x = 123abc;
int x = 1e;
int x = 1.5x;
int x = 0x;
int x = 0b;
int x = 0x1p;
int x = 1e+;
int x = 1.5e;
int x = 0x1.;
int x = 0x.p1;
int x = 078e;
int x = 08u;
int x = 0789L;
int x = 1lul;
int x = 1u2;
int x = 1.2.3;
int x = 1..2;
int x = 1e+2.3;
int x = 0x1p+1.2;
int x = 1234567890123456789012345;
#if 0x1g@@#endif
#if 1e@@#endif
#define B 0b12@@int x = B;
#define B 0x1p@@#if B@@#endif
int x = sizeof(1.5x);
int x = sizeof(0x1g);
_Static_assert(0x1g, "");
_Static_assert(1.5x, "");
int f(void) { return 08; }
int f(void) { switch (0) { case 1.5x: return 1; } return 0; }
UNITS
if [ "$num_diag_refused" -ne "$num_diag_nrefuse" ]; then bad=$((bad + 1)); fi
printf 'int x = L\047\351\351\047;\n' > "$out/cc_refuse.c"
if "$cc" -c -w "$out/cc_refuse.c" -o "$out/cc_refuse.o" > /dev/null 2>&1; then echo "character constant: a prefixed one holding a byte that is not UTF-8 compiled, and must fail"; bad=$((bad + 1)); fi
for p in u U L; do
    printf 'int x = %s\047\351\047;\n' "$p" > "$out/cc_refuse.c"
    if "$cc" -c -w "$out/cc_refuse.c" -o "$out/cc_refuse.o" > /dev/null 2>&1; then echo "character constant: $p'' holding one byte that is not UTF-8 compiled, and must fail"; bad=$((bad + 1)); fi
done
# A plain constant holding one byte that is not UTF-8 is that byte as a signed char (#5451), on the lexer's 3-byte path
# and off it, in case labels, static initializers and #if. char_raw.c is written here, since the byte is not UTF-8; its
# values must be clang's.
printf '%b' 'int cr_raw(int i)\n{\n    int r = 0;\n    switch (i)\n    {\n    case 0: r = \047\351\047; break;\n    case 1: r = \047\200\047 + 1; break;\n    case 2: r=\047\377\047; break;\n    case 3: r = (\047\351\047 < 0); break;\n    case 4: r = \047a\351\047; break;\n    default: r = -1000; break;\n    }\n    return r;\n}\nint cr_raw_case(int v)\n{\n    int r = 0;\n    switch (v)\n    {\n    case \047\351\047: r = 1; break;\n    case \047\200\047: r = 2; break;\n    default: r = -1; break;\n    }\n    return r;\n}\nconst long cr_raw_long[] = { \047\351\047, \047\200\047, 1 };\nconst int cr_raw_int[] = { \047\351\047, \047\377\047 };\nconst signed char cr_raw_schar = \047\351\047;\nunsigned cr_raw_pp(void)\n{\n    unsigned r = 0;\n#if \047\351\047 == -23\n    r |= 1u;\n#endif\n#if \047\200\047 < 0\n    r |= 2u;\n#endif\n    return r;\n}\n' > "$out/char_raw.c"
cat > "$out/char_raw_main.c" <<'EOF'
#include <stdio.h>
int cr_raw(int);
int cr_raw_case(int);
unsigned cr_raw_pp(void);
extern const long cr_raw_long[3];
extern const int cr_raw_int[2];
extern const signed char cr_raw_schar;
int main(void)
{
    for (int i = 0; i < 6; i += 1)
    {
        printf("raw %d %d\n", i, cr_raw(i));
    }
    printf("case %d %d %d %d\n", cr_raw_case(-23), cr_raw_case(233), cr_raw_case(-128), cr_raw_case(128));
    printf("long %ld %ld %ld int %d %d schar %d pp 0x%x\n", cr_raw_long[0], cr_raw_long[1], cr_raw_long[2], cr_raw_int[0], cr_raw_int[1], cr_raw_schar, cr_raw_pp());
    return 0;
}
EOF
"$clang" -w -c "$out/char_raw_main.c" -o "$out/char_raw_main.o"
"$clang" -w -c "$out/char_raw.c" -o "$out/char_raw-clang.o"
"$clang" "$out/char_raw_main.o" "$out/char_raw-clang.o" -o "$out/char_raw-clang"
"$out/char_raw-clang" > "$out/char_raw-clang.txt"
if ! "$cc" -c -w "$out/char_raw.c" -o "$out/char_raw-wf.o"; then
    echo "char_raw: the wavefront build failed"
    bad=$((bad + 1))
else
    "$clang" "$out/char_raw_main.o" "$out/char_raw-wf.o" -o "$out/char_raw-wf"
    if ! "$out/char_raw-wf" > "$out/char_raw-wf.txt" || ! cmp -s "$out/char_raw-clang.txt" "$out/char_raw-wf.txt"; then
        echo "char_raw: values differ from clang's (clang <, wavefront >):"
        diff "$out/char_raw-clang.txt" "$out/char_raw-wf.txt" | head -20 || true
        bad=$((bad + 1))
    fi
fi
while IFS= read -r body; do
    printf '%s\n' "$body" | sed 's/@@/\n/g' > "$out/cc_accept.c"
    if ! "$clang" -w -c "$out/cc_accept.c" -o "$out/cc_accept.o" 2> /dev/null; then
        echo "character constant acceptance: clang refuses it: $body"
        bad=$((bad + 1))
    elif ! "$cc" -c -w "$out/cc_accept.c" -o "$out/cc_accept.o" > "$out/cc_accept.txt" 2>&1; then
        echo "character constant acceptance: refused, and must compile: $body"
        bad=$((bad + 1))
    fi
done <<'UNITS'
#define B '\x100'@@int x;
#define B u'ab'@@int y = 1;
#define B '''@@int y = 1;
#define B 'a@@int y = 1;
#if 0@@int x = u'ab';@@#endif@@int y;
#if 0@@int x = '';@@#endif@@int y;
#if 0@@int x = ''';@@#endif@@int y;
#if 0@@int x = 'a;@@#endif@@int y;
UNITS
stray_bad=0
nstray=0
while IFS= read -r body; do
    nstray=$((nstray + 1))
    printf '%b\n' "$body" > "$out/stray.c"
    if "$clang" -w -c "$out/stray.c" -o "$out/stray.o" 2> /dev/null; then
        echo "stray row $nstray: clang accepts it: $body"
        stray_bad=$((stray_bad + 1))
    fi
    status=0
    "$cc" -c -w "$out/stray.c" -o "$out/stray.o" > "$out/stray.txt" 2>&1 || status=$?
    if [ "$status" -eq 0 ] || ! grep -Eq "stray '(.|%:)' in program" "$out/stray.txt"; then
        echo "stray row $nstray: not refused with the stray diagnostic (exit $status): $body"
        stray_bad=$((stray_bad + 1))
    fi
done <<'UNITS'
int g(void) { return 1 @ 2; }
int g(void) { return 1 ` 2; }
int g(void) { return 1 \\ 2; }
int x @;
int @x;
struct s { int a; ` };
int f(int a) { return (a @ 1); }
#define M(x) (x @ 1)\nint f(int a) { return M(a); }
#define M(x) (x ` 1)\nint f(int a) { return M(a); }
#define AT @\nint g(void) { return 1 AT 2; }
#define BS(x) x \\ 1\nint f(int a) { return BS(a); }
#define A 1 @ 2\n#if A\n#endif
#define E(x)\nint x = E(1) @;
int x = 1;\n\\ int y;
#define ID(x) x\nint f(void) { return ID(1 @ 2); }
#define ID(x) x\nint f(void) { return ID(1 ` 2); }
#define ID(x) x\nint f(void) { return ID(1 \\ 2); }
#define P(x) x\n#define O P(@)\nint x = O;
#if 1 @ 2\n#endif
#define ID(x) x\n#if ID(1 @ 2)\n#endif
#define C(a,b) a##b\nint x = C(1, @);
#line 1 @\nint x;
int g(void) { return 1 # 2\n; }
int g(void) { return 1 %: 2\n; }
int x = 1 ## 2;
int t = 2; #define Q 7\nint q = Q;
int t = 2; %:define Q 7\nint q = Q;
int t = 2; #if 0\nint q;
int t; /* c\n */ #define Q 7\nint q = Q;
int t; \\\n #define Q 7\nint q = Q;
int t; \\\n /* c */ \\\n #define Q 7\nint q = Q;
int t; \\\n#define Q 7\nint q = Q;
int t; \\\r\n#define Q 7\nint q = Q;
#define E\nE #define Q 7\nint q = Q;
#define H #\nint x = H;
#define H # ## #\nint x = H;
#define H %:\nint f(void) { return H 1; }
#define ID(x) x\nint x = ID(#) 1;
#define H #\n#if H\n#endif
UNITS
# 60,000 directives behind comments after one token (#5912): each check goes on from the last one, not from the token.
awk 'BEGIN { print "int hash_first = 1;"; for (i = 0; i < 60000; i++) { print "/* c */ #define HASH_MANY " i % 7 } print "int hash_last = HASH_MANY;" }' > "$out/hash_many.c"
status=0
timeout 10 "$cc" -c -w "$out/hash_many.c" -o "$out/hash_many.o" > "$out/hash_many.txt" 2>&1 || status=$?
if [ "$status" -ne 0 ]; then
    echo "hash_many: 60,000 directives behind comments did not compile in 10 seconds (exit $status)"
    stray_bad=$((stray_bad + 1))
fi
# Units of one process (#5912): the place that one unit's last check recorded lies in a comment of the next one. Two
# units share hash_line.h, whose text the second may take from the first. In each order every object must be the one
# that the unit gives alone.
printf 'int hash_a; int hash_aa;\n/* c */ #define HASH_A 1\n' > "$out/hash_a.c"
printf '/* a comment longer than the first unit is, with words after its end */ #define HASH_B 2\nint hash_b = HASH_B;\n' > "$out/hash_b.c"
cat > "$out/hash_c.c" <<'EOF'
#define D(x) 1
#define hl_header_(n) hash_c
/* c */ #define HL_COUNT 4
/* c */ #include "hash_line.h"
/* c */ #define HASH_C HL_HEADER
int hash_c_returned = HASH_C;
EOF
{
    echo '/* a longer unit, whose text puts the header at another place */ #define HASH_D 5'
    cat "$out/hash_c.c"
    echo '/* c */ #undef HL_HEADER'
    echo 'int hash_d = HASH_D;'
} > "$out/hash_d.c"
for unit in a b c d; do
    if ! "$cc" -c -w -I"$here" "$out/hash_$unit.c" -o "$out/hash_$unit-alone.o"; then stray_bad=$((stray_bad + 1)); fi
done
for order in "a b c d" "d c b a" "c d c a d b"; do
    {
        echo '#buster-wf-manifest-v1'
        n=0
        for unit in $order; do
            n=$((n + 1))
            printf 'job %s\nsrc %s\nobj %s\ndep \ntarget \n' "$n" "$out/hash_$unit.c" "$out/hash_man-$n.o"
        done
    } > "$out/hash.man"
    status=0
    "$cc" -c -w -I"$here" "@$out/hash.man" > "$out/hash_man.txt" 2>&1 || status=$?
    n=0
    for unit in $order; do
        n=$((n + 1))
        if [ "$status" -ne 0 ] || ! cmp -s "$out/hash_man-$n.o" "$out/hash_$unit-alone.o"; then
            echo "hash_man: unit $unit, number $n of the batch '$order', differs from the unit alone (exit $status)"
            cat "$out/hash_man.txt"
            stray_bad=$((stray_bad + 1))
        fi
    done
done
# After an #include, a '#' behind a number, whose token doesn't name its place, is still no directive (#5912).
echo '1 +' > "$out/hash_one.h"
printf 'int hash_sum =\n#include "hash_one.h"\n5 /* c */ #define HASH_AFTER 7\n;\nint hash_after = HASH_AFTER;\n' > "$out/hash_int.c"
status=0
"$cc" -c -w "$out/hash_int.c" -o "$out/hash_int.o" > "$out/hash_int.txt" 2>&1 || status=$?
if [ "$status" -eq 0 ] || ! grep -q "stray '#' in program" "$out/hash_int.txt" || "$clang" -c -w "$out/hash_int.c" -o "$out/hash_int.o" 2> /dev/null; then
    echo "hash_int: a '#' behind a number after an #include is taken for a directive (exit $status)"
    cat "$out/hash_int.txt"
    stray_bad=$((stray_bad + 1))
fi
# A lone CR ends a line to clang, so a '#' behind it starts a directive.
printf 'int cr_first = 1;\r#define CR_VALUE 2\nint cr_last = CR_VALUE;\n' > "$out/hash_cr.c"
for cr in "$clang" "$cc"; do
    if ! "$cr" -c -w "$out/hash_cr.c" -o "$out/hash_cr.o" > "$out/hash_cr.txt" 2>&1; then
        echo "hash_cr: $cr refuses a directive behind a lone CR"
        cat "$out/hash_cr.txt"
        stray_bad=$((stray_bad + 1))
    fi
done
if [ "$stray_bad" -ne 0 ]; then bad=$((bad + 1)); fi
printf 'int caf\303\251 = 1;\n' > "$out/stray.c"
status=0
"$cc" -c -w "$out/stray.c" -o "$out/stray.o" > "$out/stray.txt" 2>&1 || status=$?
if [ "$status" -eq 0 ] || ! grep -q "non-ASCII character" "$out/stray.txt"; then
    echo "stray: a non-ASCII identifier was not refused with the engine's diagnostic (exit $status)"
    bad=$((bad + 1))
fi
printf '#define ID(x) x\nint x = ID(\303\251);\n' > "$out/stray.c"
status=0
"$cc" -c -w "$out/stray.c" -o "$out/stray.o" > "$out/stray.txt" 2>&1 || status=$?
if [ "$status" -eq 0 ] || ! grep -q "non-ASCII character" "$out/stray.txt"; then
    echo "stray: a non-ASCII macro argument was not refused with the engine's diagnostic (exit $status)"
    bad=$((bad + 1))
fi
# A leading-zero or character literal in a macro body must keep its spelling without charging the fixed i64 pool
# when no `#` ever stringizes it (#5448 review): 1,080 function-like macros x 128 `0x1` tokens = 138,240 > the pool.
awk 'BEGIN { for (i = 0; i < 1080; i++) { e = "0x1"; for (j = 1; j < 128; j++) e = e " + 0x1"; print "#define H" i "() (" e ")"; print "#if H" i "() != 128"; print "#error bad"; print "#endif" } print "int str_pool_main(void) { return 0; }" }' > "$out/str_pool.c"
if ! "$clang" -nostdinc -w -c "$out/str_pool.c" -o "$out/str_pool-clang.o"; then
    echo "str_pool: clang refuses the generated non-stringizing hex macros"
    bad=$((bad + 1))
elif ! timeout 30 "$cc" -nostdinc -w -c "$out/str_pool.c" -o "$out/str_pool-wf.o" 2> "$out/str_pool.txt"; then
    echo "str_pool: a non-stringizing hex macro charged the i64 literal pool ($(head -1 "$out/str_pool.txt"))"
    bad=$((bad + 1))
fi
# A unity unit with >50K distinct 9..24 B identifiers must grow 2 MiB T1M (shift=15 -> 16) cleanly (#5371).
mkdir -p "$out/t1m_grow"
awk 'BEGIN { for (i = 0; i < 18000; i++) printf "static int med_ident_%05d = %d;\n", i, i; print "int t1m_sum_a(void) { return med_ident_00000 + med_ident_17999; }" }' > "$out/t1m_grow/u_a.c"
awk 'BEGIN { for (i = 18000; i < 36000; i++) printf "static int med_ident_%05d = %d;\n", i, i; print "int t1m_sum_b(void) { return med_ident_18000 + med_ident_35999; }" }' > "$out/t1m_grow/u_b.c"
awk 'BEGIN { for (i = 36000; i < 52500; i++) printf "static int med_ident_%05d = %d;\n", i, i; print "int t1m_sum_c(void) { return med_ident_36000 + med_ident_52499; }" }' > "$out/t1m_grow/u_c.c"
printf '#include "u_a.c"\n#include "u_b.c"\n#include "u_c.c"\nint t1m_grow_check(void) { return t1m_sum_a() + t1m_sum_b() + t1m_sum_c() + med_ident_00001 + med_ident_52498; }\n' > "$out/t1m_grow/unity_grow.c"
printf '#include <stdio.h>\nint t1m_grow_check(void);\nint main(void) { printf("%%d\\n", t1m_grow_check()); return 0; }\n' > "$out/t1m_grow/main.c"
if ! "$clang" -O0 -w -c "$out/t1m_grow/main.c" -o "$out/t1m_grow/main.o" || \
   ! "$clang" -O0 -w -c -I"$out/t1m_grow" "$out/t1m_grow/unity_grow.c" -o "$out/t1m_grow/u-clang.o" || \
   ! "$clang" -no-pie "$out/t1m_grow/u-clang.o" "$out/t1m_grow/main.o" -o "$out/t1m_grow/run-clang"; then
    echo "t1m_grow: clang failed to build the >50K medium-ident unity check"
    bad=$((bad + 1))
elif ! timeout 30 "$cc" -c -w -I"$out/t1m_grow" "$out/t1m_grow/unity_grow.c" -o "$out/t1m_grow/u-wf.o" 2> "$out/t1m_grow/wf.txt" || \
     ! "$clang" -no-pie "$out/t1m_grow/u-wf.o" "$out/t1m_grow/main.o" -o "$out/t1m_grow/run-wf" || \
     ! "$out/t1m_grow/run-clang" > "$out/t1m_grow/out-clang.txt" || \
     ! "$out/t1m_grow/run-wf" > "$out/t1m_grow/out-wf.txt" || \
     ! cmp -s "$out/t1m_grow/out-wf.txt" "$out/t1m_grow/out-clang.txt" || \
     [ "$(cat "$out/t1m_grow/out-wf.txt")" != "212996" ]; then
    echo "t1m_grow: >50K medium-ident unity T1M grow check failed ($(head -1 "$out/t1m_grow/wf.txt"))"
    bad=$((bad + 1))
fi
# Batch compile of unity_grow.c starts at batch inl_tok_cap=4096 / inl_def_cap=256 and must grow the packed
# deferred store via wf_grow_inl_cold to produce a byte-identical object to the single-TU compile (#5487).
mkdir -p "$out/unity_grow_batch"
if ! (cd "$out/unity_grow_batch" && timeout 30 "$cc" -c -w "$here/literals.c" "$here/unity_grow.c" 2> "$out/unity_grow_batch/wf.txt") || \
   ! cmp -s "$out/unity_grow_batch/unity_grow.o" "$out/unity_grow-wf.o"; then
    echo "unity_grow: batch compile across wf_grow_inl_cold failed or differed from single-TU object ($(head -1 "$out/unity_grow_batch/wf.txt" 2>/dev/null || true))"
    bad=$((bad + 1))
fi
# #line line-number arithmetic saturates at INT32_MAX instead of signed overflow (#5527). clang extends past
# INT32_MAX, so this unit checks the engine's documented saturation rather than a clang differential.
line_sat_bad=0
cat > "$out/line_sat_main.c" <<'EOF'
#include <stdio.h>
int line_sat_huge_first(void);
int line_sat_huge_next(void);
int line_sat_max_first(void);
int line_sat_max_next(void);
int main(void)
{
    printf("%d %d %d %d\n", line_sat_huge_first(), line_sat_huge_next(), line_sat_max_first(), line_sat_max_next());
    return 0;
}
EOF
if ! "$cc" -c -w "$here/line_sat.c" -o "$out/line_sat-wf.o" ||
   ! "$clang" -w -c "$out/line_sat_main.c" -o "$out/line_sat-main.o" ||
   ! "$clang" -pthread "$out/line_sat-main.o" "$out/line_sat-wf.o" -o "$out/line_sat" ||
   ! "$out/line_sat" > "$out/line_sat.txt" ||
   [ "$(cat "$out/line_sat.txt")" != "2147483647 2147483647 2147483647 2147483647" ]; then
    echo "line_sat: #line saturation check failed"
    line_sat_bad=$((line_sat_bad + 1))
fi
refuse_bad=0
refuse_cases=9
case_n=1
while [ "$case_n" -le "$refuse_cases" ]; do
    if "$clang" -w -c -DCASE="$case_n" "$here/elide_refuse.c" -o "$out/refuse.o" 2> /dev/null; then
        echo "elide_refuse.c case $case_n: clang accepts it"
        refuse_bad=$((refuse_bad + 1))
    fi
    status=0
    timeout 10 "$cc" -c -w -DCASE="$case_n" "$here/elide_refuse.c" -o "$out/refuse.o" 2> "$out/refuse.txt" || status=$?
    if [ "$status" -eq 0 ] || [ "$status" -eq 124 ] || ! grep -q "initializer for aggregate with no elements requires explicit braces" "$out/refuse.txt"; then
        echo "elide_refuse.c case $case_n: not refused with the diagnostic (exit $status)"
        refuse_bad=$((refuse_bad + 1))
    fi
    case_n=$((case_n + 1))
done
deep_bad=0
for depth in 256 257 300 511 512 513 1000; do
    awk -v d="$depth" 'BEGIN { e = "0"; for (i = 0; i < d; i++) e = "(" e " + 1)"; printf "int f(void) { return %s; }\n", e }' > "$out/deep.c"
    if ! "$clang" -w -c "$out/deep.c" -o "$out/deep.o" 2> /dev/null; then echo "paren depth $depth: clang refuses it"; deep_bad=$((deep_bad + 1)); fi
    status=0
    "$cc" -c -w "$out/deep.c" -o "$out/deep.o" 2> "$out/deep.txt" || status=$?
    if [ "$status" -eq 0 ] || ! grep -q "parentheses nested 256 or more levels deep" "$out/deep.txt"; then
        echo "paren depth $depth: not refused with the diagnostic (exit $status)"
        deep_bad=$((deep_bad + 1))
    fi
done
awk 'BEGIN { printf "#define F(x) x + 1\nint f(void) { return "; for (i = 0; i < 600; i++) printf "F("; printf "0"; for (i = 0; i < 600; i++) printf ")"; printf "; }\n" }' > "$out/macro_deep.c"
if ! "$clang" -w -c "$out/macro_deep.c" -o "$out/macro_deep.o"; then echo "macro_deep: clang refuses the 600-deep nest"; refuse_bad=$((refuse_bad + 1)); fi
status=0
"$cc" -c -w "$out/macro_deep.c" -o "$out/macro_deep.o" 2> "$out/macro_deep.txt" || status=$?
if [ "$status" -eq 0 ] || ! grep -q "macro expansion capacity exceeded" "$out/macro_deep.txt"; then
    echo "macro_deep: the 600-deep nest was not refused with the capacity diagnostic (exit $status)"
    refuse_bad=$((refuse_bad + 1))
fi
# A function-like macro's '#' must name a parameter (C17 6.10.3.2); clang refuses it too.
printf '#define BAD(x) x # 1\nint f(void) { return BAD(1); }\n' > "$out/macro_hash.c"
if ! "$clang" -w -c "$out/macro_hash.c" -o "$out/macro_hash.o" 2> /dev/null; then :; else echo "macro_hash: clang accepts it"; refuse_bad=$((refuse_bad + 1)); fi
status=0
"$cc" -c -w "$out/macro_hash.c" -o "$out/macro_hash.o" 2> "$out/macro_hash.txt" || status=$?
if [ "$status" -eq 0 ] || ! grep -q "not followed by a macro parameter" "$out/macro_hash.txt"; then
    echo "macro_hash: '#' without a parameter was not refused with its diagnostic (exit $status)"
    refuse_bad=$((refuse_bad + 1))
fi
# A #line filename that does not close on its line (at the end of the file, before a newline, after an escaped
# backslash) is refused with clang's diagnostic; it was scanned to the source arena's capacity, and a batch or the
# fuzzer's reused engine then decoded it over its own source (#5761's merge-queue fuzz campaign).
line_open_n=0
for body in '#line 7 "\\\\' '#line 7 "ab\nint x;\n' '#line 7 "a\\\\b' '#define F "f\nint y;\n#line 3 F\nint x;\n'; do
    line_open_n=$((line_open_n + 1))
    printf "$body" > "$out/line_open.c"
    if "$clang" -w -c "$out/line_open.c" -o "$out/line_open.o" 2> /dev/null; then echo "line_open case $line_open_n: clang accepts it"; refuse_bad=$((refuse_bad + 1)); fi
    status=0
    timeout 10 "$cc" -c -w "$out/line_open.c" -o "$out/line_open.o" 2> "$out/line_open.txt" || status=$?
    if [ "$status" -eq 0 ] || [ "$status" -eq 124 ] || ! grep -q "invalid filename for #line directive" "$out/line_open.txt"; then
        echo "line_open case $line_open_n: not refused with the diagnostic (exit $status)"
        refuse_bad=$((refuse_bad + 1))
    fi
done
# Malformed `__VA_OPT__` replacement lists (#5599): each is refused by clang and must fail with its diagnostic.
vo_refused=0
vo_nrefuse=0
while IFS= read -r body; do
    vo_nrefuse=$((vo_nrefuse + 1))
    printf '%s\n' "$body" | sed 's/@@/\n/g' > "$out/va_opt_refuse.c"
    rm -f "$out/va_opt_refuse.o"
    if ! "$clang" -w -c "$out/va_opt_refuse.c" -o "$out/va_opt_refuse_clang.o" 2> /dev/null; then :; else echo "va_opt refusal $vo_nrefuse: clang accepts it: $body"; refuse_bad=$((refuse_bad + 1)); fi
    if "$cc" -c -w "$out/va_opt_refuse.c" -o "$out/va_opt_refuse.o" > "$out/va_opt_refuse.txt" 2>&1; then
        echo "va_opt refusal $vo_nrefuse compiled, and must fail: $body"
        refuse_bad=$((refuse_bad + 1))
    elif ! grep -Eq "missing '\(' following __VA_OPT__|missing '\)' after|nested within|cannot appear at (start|end) of __VA_OPT__|not followed by a macro parameter" "$out/va_opt_refuse.txt" || [ -e "$out/va_opt_refuse.o" ]; then
        echo "va_opt refusal $vo_nrefuse failed without its diagnostic or left an object: $body"
        cat "$out/va_opt_refuse.txt"
        refuse_bad=$((refuse_bad + 1))
    else
        vo_refused=$((vo_refused + 1))
    fi
done <<'UNITS'
#define F(...) __VA_OPT__@@int f(void) { return F(1); }
#define F(...) __VA_OPT__ +@@int f(void) { return F(1); }
#define F(...) __VA_OPT__(x@@int f(void) { return F(1); }
#define F(...) __VA_OPT__((x)@@int f(void) { return F(1); }
#define F(...) __VA_OPT__(a __VA_OPT__(b))@@int f(void) { return F(1); }
#define F(...) __VA_OPT__((__VA_OPT__(b)))@@int f(void) { return F(1); }
#define F(...) __VA_OPT__(## x)@@int f(void) { return F(1); }
#define F(...) __VA_OPT__(x ##)@@int f(void) { return F(1); }
#define F(...) __VA_OPT__(#x)@@int f(void) { return F(1); }
#define F(...) #__VA_OPT__(x)@@int f(void) { return F(1); }
UNITS
if [ "$vo_refused" -ne "$vo_nrefuse" ]; then refuse_bad=$((refuse_bad + 1)); fi
# A macro that doubles its argument must fail the expansion capacity instead of compiling truncated tokens or
# spending seconds on exponential work (#5468).
awk 'BEGIN { printf "#define P(x) ((x) + (x))\nint f(void) { return "; for (i = 0; i < 30; i++) printf "P("; printf "0"; for (i = 0; i < 30; i++) printf ")"; printf "; }\n" }' > "$out/macro_explode.c"
status=0
timeout 10 "$cc" -c -w "$out/macro_explode.c" -o "$out/macro_explode.o" 2> "$out/macro_explode.txt" || status=$?
if [ "$status" -eq 0 ] || [ "$status" -eq 124 ] || ! grep -q "macro expansion capacity exceeded" "$out/macro_explode.txt"; then
    echo "macro_explode: exponential macro expansion was not refused with the capacity diagnostic (exit $status)"
    refuse_bad=$((refuse_bad + 1))
fi
expr_bad=0
for case in tern:64 tern:968 tern:2000 gnu:64 andor:64 assign:64 unary:64 cast:16; do
    awk -v k="${case%%:*}" -v d="${case#*:}" 'BEGIN {
        e = ""
        if (k == "tern") { for (i = 0; i < d; i++) e = e "x ? 1 : "; e = e "0" }
        if (k == "gnu") { for (i = 0; i < d; i++) e = e "x ?: "; e = e "0" }
        if (k == "andor") { for (i = 0; i < d; i++) e = e "x " (i % 2 ? "||" : "&&") " ("; e = e "1"; for (i = 0; i < d; i++) e = e ")" }
        if (k == "assign") { for (i = 0; i < d; i++) e = e "g[" i "] = "; e = e "x" }
        if (k == "unary") { for (i = 0; i < d; i++) e = e "~"; e = e "x" }
        if (k == "cast") { for (i = 1; i < d; i++) e = e "(int)"; e = e "(signed char)x" }
        printf "int g[%d];\nint f(int x) { return %s; }\n", d, e }' > "$out/expr.c"
    if ! "$clang" -w -c "$out/expr.c" -o "$out/expr.o" 2> /dev/null; then echo "expression depth $case: clang refuses it"; expr_bad=$((expr_bad + 1)); fi
    status=0
    timeout 10 "$cc" -c -w "$out/expr.c" -o "$out/expr.o" 2> "$out/expr.txt" || status=$?
    if [ "$status" -eq 0 ] || [ "$status" -eq 124 ] || ! grep -q "expression stack capacity exceeded" "$out/expr.txt"; then
        echo "expression depth $case: not refused with the diagnostic (exit $status)"
        expr_bad=$((expr_bad + 1))
    fi
done
brace_bad=0
for depth in 254 255 256 257 300 511 512 1000; do
    for locals in 0 1; do
        awk -v d="$depth" -v l="$locals" 'BEGIN {
            printf "int main(void) { int r = 0;\n"
            for (i = 1; i <= d; i++) { if (l) printf "{ int v = %d; ", i; else printf "{ " }
            if (!l) printf "r = 1; "
            for (i = 1; i <= d; i++) { if (l) printf "r += v; } "; else printf "} " }
            printf "\nreturn r == %d ? 0 : 1; }\n", l ? d * (d + 1) / 2 : 1 }' > "$out/braces.c"
        if ! "$clang" -w "$out/braces.c" -o "$out/braces" 2> /dev/null || ! "$out/braces"; then echo "brace depth $depth/$locals: clang refuses it"; brace_bad=$((brace_bad + 1)); fi
        status=0
        timeout 60 "$cc" -c -w "$out/braces.c" -o "$out/braces.o" 2> "$out/braces.txt" || status=$?
        if [ "$status" -eq 0 ] || ! grep -q "braces nested 255 or more levels deep" "$out/braces.txt"; then
            echo "brace depth $depth/$locals: not refused with the diagnostic (exit $status)"
            brace_bad=$((brace_bad + 1))
        fi
    done
done
closer_bad=0
printf 'int f(void) { return 1); }\n' > "$out/unmatched_paren.c"
if ! "$clang" -w -c "$out/unmatched_paren.c" -o "$out/unmatched_paren.o" 2> /dev/null; then :; else echo "unmatched closer: clang accepts unmatched ')'"; closer_bad=$((closer_bad + 1)); fi
status=0
"$cc" -c -w "$out/unmatched_paren.c" -o "$out/unmatched_paren.o" 2> "$out/unmatched_paren.txt" || status=$?
if [ "$status" -eq 0 ] || ! grep -qF "unmatched closing ')'" "$out/unmatched_paren.txt" || grep -qF "parentheses nested" "$out/unmatched_paren.txt"; then
    echo "unmatched closer: ')' was not refused with its own diagnostic (exit $status)"
    closer_bad=$((closer_bad + 1))
fi
printf 'int f(void) { return 1; } }\n' > "$out/unmatched_brace.c"
if ! "$clang" -w -c "$out/unmatched_brace.c" -o "$out/unmatched_brace.o" 2> /dev/null; then :; else echo "unmatched closer: clang accepts unmatched '}'"; closer_bad=$((closer_bad + 1)); fi
status=0
"$cc" -c -w "$out/unmatched_brace.c" -o "$out/unmatched_brace.o" 2> "$out/unmatched_brace.txt" || status=$?
if [ "$status" -eq 0 ] || ! grep -qF "unmatched closing '}'" "$out/unmatched_brace.txt" || grep -qF "braces nested" "$out/unmatched_brace.txt"; then
    echo "unmatched closer: '}' was not refused with its own diagnostic (exit $status)"
    closer_bad=$((closer_bad + 1))
fi
# Same-tile wrap after an unmatched closer: a later opener brings the depth byte back to 0 (or 255 for braces),
# setting the depth-limit flag too; the first fault in token order must still be the unmatched closer.
printf 'int f(void) { return 1) + (2; }\n' > "$out/unmatched_paren_after.c"
if ! "$clang" -w -c "$out/unmatched_paren_after.c" -o "$out/unmatched_paren_after.o" 2> /dev/null; then :; else echo "unmatched closer: clang accepts ')' followed by '('"; closer_bad=$((closer_bad + 1)); fi
status=0
"$cc" -c -w "$out/unmatched_paren_after.c" -o "$out/unmatched_paren_after.o" 2> "$out/unmatched_paren_after.txt" || status=$?
if [ "$status" -eq 0 ] || ! grep -qF "unmatched closing ')'" "$out/unmatched_paren_after.txt" || grep -qF "parentheses nested" "$out/unmatched_paren_after.txt"; then
    echo "unmatched closer: ')' with a later '(' was not refused as the first fault (exit $status)"
    closer_bad=$((closer_bad + 1))
fi
printf 'int f(void) { } } } { int x; }\n' > "$out/unmatched_brace_after.c"
if ! "$clang" -w -c "$out/unmatched_brace_after.c" -o "$out/unmatched_brace_after.o" 2> /dev/null; then :; else echo "unmatched closer: clang accepts '}' with a later '{'"; closer_bad=$((closer_bad + 1)); fi
status=0
"$cc" -c -w "$out/unmatched_brace_after.c" -o "$out/unmatched_brace_after.o" 2> "$out/unmatched_brace_after.txt" || status=$?
if [ "$status" -eq 0 ] || ! grep -qF "unmatched closing '}'" "$out/unmatched_brace_after.txt" || grep -qF "braces nested" "$out/unmatched_brace_after.txt"; then
    echo "unmatched closer: '}' with a later '{' was not refused as the first fault (exit $status)"
    closer_bad=$((closer_bad + 1))
fi
# The reverse order: real opening overflow first, then a later unmatched close; the nesting limit stays the error.
awk 'BEGIN { printf "int main(void) { int r = 0; "; for (i = 0; i < 254; i++) printf "{ "; printf "r = 1; "; for (i = 0; i < 254; i++) printf "} "; printf "} }\n" }' > "$out/brace_limit_first.c"
if ! "$clang" -w -c "$out/brace_limit_first.c" -o "$out/brace_limit_first.o" 2> /dev/null; then :; else echo "brace depth and closer: clang accepts the mixed case"; closer_bad=$((closer_bad + 1)); fi
status=0
"$cc" -c -w "$out/brace_limit_first.c" -o "$out/brace_limit_first.o" 2> "$out/brace_limit_first.txt" || status=$?
if [ "$status" -eq 0 ] || ! grep -qF "braces nested 255 or more levels deep" "$out/brace_limit_first.txt" || grep -qF "unmatched closing" "$out/brace_limit_first.txt"; then
    echo "brace depth and closer: limit followed by unmatched '}' was not reported as the first fault (exit $status)"
    closer_bad=$((closer_bad + 1))
fi
# An unclosed array-parameter bracket is diagnosed instead of swallowing the next parameter (#5531).
printf 'int f(int a, const unsigned char t[static 16, int b) { return a + b; }\n' > "$out/array_param_unclosed.c"
if ! "$clang" -w -c "$out/array_param_unclosed.c" -o "$out/array_param_unclosed.o" 2> /dev/null; then :; else echo "array_param_unclosed: clang accepts it"; closer_bad=$((closer_bad + 1)); fi
status=0
"$cc" -c -w "$out/array_param_unclosed.c" -o "$out/array_param_unclosed.o" 2> "$out/array_param_unclosed.txt" || status=$?
if [ "$status" -eq 0 ] || ! grep -qF "array parameter has no closing ']'" "$out/array_param_unclosed.txt"; then
    echo "array_param_unclosed: not refused with its diagnostic (exit $status)"
    closer_bad=$((closer_bad + 1))
fi
# Inline asm templates outside the supported set, and file-scope asm, are rejected with a diagnostic naming the
# template instead of being silently dropped (#5574). clang must accept each fixture.
asm_refuse()
{
    name=$1
    body=$2
    tmpl=$3
    printf '%s\n' "$body" > "$out/$name.c"
    rm -f "$out/$name.o"
    if ! "$clang" -w -c "$out/$name.c" -o "$out/$name-clang.o" 2> /dev/null; then
        echo "asm $name: clang refuses the fixture"
        closer_bad=$((closer_bad + 1))
        return
    fi
    status=0
    "$cc" -c -w "$out/$name.c" -o "$out/$name.o" > "$out/$name.txt" 2>&1 || status=$?
    if [ "$status" -eq 0 ] || [ -e "$out/$name.o" ] ||
       ! grep -qF "unsupported inline assembly" "$out/$name.txt" ||
       ! grep -qF -- "$tmpl" "$out/$name.txt"; then
        echo "asm $name: not refused with '$tmpl' unsupported inline assembly (exit $status)"
        cat "$out/$name.txt"
        closer_bad=$((closer_bad + 1))
    fi
}
asm_refuse asm_bswap 'int f(int x) { __asm__ volatile("bswap %0" : "+r"(x)); return x; }' 'bswap %0'
asm_refuse asm_xchg 'int f(int x, int y) { int a = x; int b = y; __asm__ volatile("xchgl %0, %1" : "+r"(a), "+r"(b)); return a + b; }' 'xchgl %0, %1'
asm_refuse asm_cpuid_plus 'unsigned f(void) { unsigned a = 0; __asm__ volatile("cpuid" : "+a"(a) : : "rbx", "rcx", "rdx"); return a; }' 'cpuid'
asm_refuse asm_addl 'int f(int a, int b) { int r; __asm__("addl %2, %1; movl %1, %0" : "=r"(r) : "r"(a), "r"(b)); return r; }' 'addl %2, %1; movl %1, %0'
asm_refuse asm_keyword_bswap 'int f(int x) { asm volatile("bswap %0" : "+r"(x)); return x; }' 'bswap %0'
asm_refuse asm_file_scope '__asm__(".globl asm_file_symbol");' '.globl asm_file_symbol'
asm_refuse asm_file_scope_keyword 'asm(".globl asm_file_symbol2");' '.globl asm_file_symbol2'
asm_refuse asm_fabs_constraint 'int f(int x) { __asm__("fabs" : "+r"(x)); return x; }' 'fabs'
asm_refuse asm_fabs_arity 'long double f(long double x) { __asm__("fabs" : "+t"(x) : "r"(1)); return x; }' 'fabs'
asm_refuse asm_fistpll_arity 'long long f(long double x) { long long r; __asm__("fistpll %0" : "=m"(r) : "t"(x), "r"(1)); return r; }' 'fistpll %0'
asm_refuse asm_fprem_arity 'long double f(long double x, long double y) { unsigned short fpsr; __asm__("fprem1; fnstsw %%ax" : "+t"(x), "=a"(fpsr) : "u"(y), "r"(1)); return x; }' 'fprem1; fnstsw %%ax'
# Templates are matched whole, with their operand constraints and types: these near misses of musl's forms used to be
# compiled by a prefix or substring match as if they were musl's (#5574).
asm_refuse asm_xadd_spelling 'int f(int *p, int x) { __asm__ volatile("lock ; xaddl %0, %1" : "=r"(x), "=m"(*p) : "0"(x) : "memory"); return x; }' 'lock ; xaddl %0, %1'
asm_refuse asm_cmpxchg_constraints 'int f(int *p, int t, int s) { __asm__ volatile("lock ; cmpxchg %2, %1" : "=a"(t), "+m"(*p) : "r"(s), "0"(t) : "memory"); return t; }' 'lock ; cmpxchg %2, %1'
asm_refuse asm_cmpxchg_char 'char f(char *p, char t, char s) { __asm__ volatile("lock ; cmpxchg %3, %1" : "=a"(t), "=m"(*p) : "a"(t), "r"(s) : "memory"); return t; }' 'lock ; cmpxchg %3, %1'
asm_refuse asm_incl_long 'void f(long *p) { __asm__ volatile("lock ; incl %0" : "=m"(*p) : "m"(*p) : "memory"); }' 'lock ; incl %0'
asm_refuse asm_bsf_short 'short f(short x) { short r; __asm__("bsf %1,%0" : "=r"(r) : "r"(x)); return r; }' 'bsf %1,%0'
asm_refuse asm_syscall_plain_r 'long f(long n, long x) { long r; __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(1L), "S"(2L), "d"(3L), "r"(x) : "rcx", "r11", "memory"); return r; }' 'syscall'
asm_refuse asm_cpuid_three 'unsigned f(void) { unsigned a, b, c; __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c) : "a"(0u) : "rdx"); return a ^ b ^ c; }' 'cpuid'
asm_refuse asm_pause_operand 'void f(int x) { __asm__ volatile("pause" : : "r"(x)); }' 'pause'
asm_refuse asm_goto_pause 'void f(void) { __asm__ goto("pause" : : : : done); done:; }' 'pause'
# An empty template is held to the same rule (#5856): these forms, which clang accepts, used to compile to nothing. gcc
# refuses some of them or gives another value for the rest.
asm_empty_refuse() { asm_refuse "asm_empty_$1" "$2" "''"; }
asm_empty_refuse goto 'int f(int x) { __asm__ goto("" : : : : done); x += 1; done: return x; }'
asm_empty_refuse float_double 'double f(float x) { double r; __asm__("" : "=x"(r) : "0"(x)); return r; }'
asm_empty_refuse double_float 'float f(double x) { float r; __asm__("" : "=r"(r) : "0"(x)); return r; }'
asm_empty_refuse long_int128 '__int128 f(long x) { __int128 r; __asm__("" : "=r"(r) : "0"(x)); return r; }'
asm_empty_refuse signed_bit_field 'struct S { int b : 5; }; int f(struct S *s) { int r; __asm__("" : "=r"(r) : "0"(s->b)); return r; }'
asm_empty_refuse memory_copy 'int f(int x) { int r = 0; __asm__("" : "=m"(r) : "0"(x)); return r; }'
asm_empty_refuse alternatives 'int f(int x) { int r; __asm__("" : "=r,m"(r) : "0,0"(x)); return r; }'
asm_empty_refuse mixed_tie 'int f(int x) { int r; __asm__("" : "=r"(r) : "0m"(x)); return r; }'
asm_empty_refuse reads_register 'int f(void) { int r; __asm__("" : "=a"(r)); return r; }'
asm_empty_refuse reads_variable 'long f(void) { register long sp __asm__("rsp"); __asm__("" : "=r"(sp)); return sp; }'
asm_empty_refuse variable_tie 'int f(int x) { register int v __asm__("ebx") = x; int r; __asm__("" : "=r"(r) : "0"(v)); return r; }'
asm_empty_refuse shared_register 'int f(int x, int y) { __asm__("" : "+a"(x) : "a"(y)); return x; }'
asm_empty_refuse constraint 'int f(int x) { __asm__("" : : "p"(&x)); return x; }'
asm_empty_refuse operands 'int f(int x) { __asm__("" : : "r"(x), "r"(x), "r"(x), "r"(x), "r"(x), "r"(x), "r"(x), "r"(x), "m"(x), "m"(x), "m"(x), "m"(x), "m"(x), "m"(x), "m"(x), "m"(x), "m"(x)); return x; }'
# Complex types (#5562): __STDC_NO_COMPLEX__ stays undefined and <complex.h> compiles; complex.c checks the values.
# Integer imaginary constants (also in unevaluated operands), _Complex or GNU __complex__/__complex with an integer
# type, imaginary constants in #if and __real__/__imag__ of pointers or aggregates are refused with a diagnostic and
# no object, while dormant macro bodies, skipped groups, stringized and unused macro arguments stay accepted.
complex_bad=0
mkdir -p "$out/complex"
cat > "$out/complex/macro.c" <<'EOF'
#ifdef __STDC_NO_COMPLEX__
#error __STDC_NO_COMPLEX__ must stay undefined
#endif
#include <complex.h>
double complex complex_header_value(double complex z) { return z * I + conj(z); }
EOF
if ! "$cc" -c -w "$out/complex/macro.c" -o "$out/complex/macro.o"; then
    echo "complex: __STDC_NO_COMPLEX__ is defined or <complex.h> failed to compile"
    complex_bad=$((complex_bad + 1))
fi
cat > "$out/complex/dormant.c" <<'EOF'
#define DORMANT_IMAGINARY 1i
#define DORMANT_COMPLEX _Complex int
#if 0
int _Complex skipped_complex;
double skipped_imaginary = __real__ skipped_complex;
#endif
int complex_dormant(void) { return 1; }
EOF
if ! "$cc" -c -w "$out/complex/dormant.c" -o "$out/complex/dormant.o"; then
    echo "complex: dormant macro bodies or skipped groups failed to compile"
    complex_bad=$((complex_bad + 1))
fi
cat > "$out/complex/boundary.c" <<'EOF'
#define STR_IMAG(x) #x
#define WRAP_STR_IMAG(x) STR_IMAG(x)
#define IGNORE_IMAG(x) 0
#define IMAG_VALUE 1i
const char *complex_str_a = STR_IMAG(1i);
const char *complex_str_b = STR_IMAG(1.0iF);
const char *complex_str_c = STR_IMAG(1e+5i);
const char *complex_str_d = STR_IMAG(0x1.0p0i);
const char *complex_str_e = WRAP_STR_IMAG(IMAG_VALUE);
const char *complex_str_float = STR_IMAG(1.0f);
const char *complex_str_float_space = STR_IMAG(1.0 f);
const char *complex_str_real = STR_IMAG(__real__);
const char *complex_str_imag = STR_IMAG(__imag__);
const char *complex_str_real_short = STR_IMAG(__real);
const char *complex_str_imag_short = STR_IMAG(__imag);
const char *complex_str_kw = STR_IMAG(__complex__);
const char *complex_str_kw_short = STR_IMAG(__complex);
#define COMPLEX_REAL __real__
#define COMPLEX_IMAG __imag__
#define COMPLEX_KW __complex__
#define COMPLEX_KW_SHORT __complex
double complex_macro_real(double _Complex z);
double complex_macro_real(double _Complex z) { return COMPLEX_REAL z + COMPLEX_IMAG z; }
__complex__ double complex_macro_kw(COMPLEX_KW double z);
__complex__ double complex_macro_kw(COMPLEX_KW double z) { return z; }
_Static_assert(sizeof(__complex__ double) == 16, "GNU __complex__ double");
_Static_assert(sizeof(COMPLEX_KW_SHORT double) == 16, "GNU __complex double");
int complex_unused_arg = IGNORE_IMAG(1i);
#define i
double complex_float_space = 1.0 i;
#undef i
EOF
if ! "$cc" -c -w "$out/complex/boundary.c" -o "$out/complex/boundary.o" ||
   ! "$clang" -std=gnu17 -w -c "$out/complex/boundary.c" -o "$out/complex/boundary-clang.o"; then
    echo "complex: stringized or unused imaginary macro arguments failed to compile with wavefront and clang"
    complex_bad=$((complex_bad + 1))
fi
complex_refuse()
{
    name=$1
    want=$2
    body=$3
    printf '%s\n' "$body" | sed 's/@@/\n/g' > "$out/complex/refuse.c"
    rm -f "$out/complex/refuse.o"
    status=0
    "$cc" -c -w "$out/complex/refuse.c" -o "$out/complex/refuse.o" > "$out/complex/refuse.txt" 2>&1 || status=$?
    if [ "$status" -eq 0 ] || [ -e "$out/complex/refuse.o" ] || ! grep -qF -- "$want" "$out/complex/refuse.txt"; then
        echo "complex $name: not refused with '$want' (exit $status)"
        cat "$out/complex/refuse.txt"
        complex_bad=$((complex_bad + 1))
    fi
}
complex_refuse complex_int '_Complex' 'int _Complex x;'
complex_refuse complex_alone '_Complex' '_Complex x;'
complex_refuse complex_kw_int '_Complex' '__complex__ int x;'
complex_refuse complex_kw_int_short '_Complex' '__complex int x;'
complex_refuse complex_kw_after '_Complex' 'int __complex__ unsigned long long x;'
complex_refuse complex_kw_local '_Complex' 'int f(void) { __complex__ int x = 1; return x; }'
complex_refuse complex_kw_param '_Complex' 'int f(__complex int x) { return 0; }'
complex_refuse complex_kw_member '_Complex' 'struct S { __complex__ int m; };'
complex_refuse complex_kw_typedef '_Complex' 'typedef __complex__ int CI;'
complex_refuse imag_int 'imaginary' 'double _Complex x = 1i;'
complex_refuse imag_int_local 'imaginary' 'double f(void) { double _Complex z = 2j; return z; }'
complex_refuse imag_macro_int 'imaginary' '#define X 3i@@double _Complex f(void) { return X; }'
complex_refuse imag_sizeof 'integer imaginary' 'int x = sizeof(1i);'
complex_refuse imag_sizeof_long 'integer imaginary' 'int f(void) { return sizeof(1iL); }'
complex_refuse imag_alignof 'integer imaginary' 'int f(void) { return _Alignof(1i); }'
complex_refuse imag_generic 'integer imaginary' 'int f(void) { return _Generic(1i, default: 0); }'
complex_refuse imag_typeof 'integer imaginary' '__typeof__(1i) x;'
complex_refuse imag_sizeof_real 'integer imaginary' 'int f(void) { return sizeof(__real__ 1i); }'
complex_refuse imag_array_size 'integer imaginary' 'int a[sizeof(1i)];'
complex_refuse imag_sizeof_binary128 'binary128 imaginary' 'int x = sizeof(1.0qi);'
complex_refuse imag_if 'imaginary' '#if 1.0iF@@int x;@@#endif'
complex_refuse imag_if_exp_signed 'imaginary' '#if 1e+5i@@int x;@@#endif'
complex_refuse real_pointer 'invalid operand' 'double f(double *p) { return __real__ p; }'
complex_refuse imag_pointer 'invalid operand' 'double f(double *p) { return __imag__ p; }'
complex_refuse real_struct 'invalid operand' 'struct S { int a; }; double f(struct S s) { return __real__ s; }'
bad=$((bad + complex_bad))
# The GNU alternate keyword is mode-sensitive (#5588): strict C17 keeps `asm` an identifier while __asm__ stays
# available, and GNU modes still accept `asm` barriers and renames.
mkdir -p "$out/asm_ident"
if ! "$clang" -std=c17 -w -c "$here/asm_ident.c" -o "$out/asm_ident/asm_ident-clang.o" ||
   ! "$clang" -w -c "$here/asm_ident_main.c" -o "$out/asm_ident/asm_ident-main.o" ||
   ! "$clang" -pthread "$out/asm_ident/asm_ident-main.o" "$out/asm_ident/asm_ident-clang.o" -o "$out/asm_ident/run-clang" ||
   ! "$out/asm_ident/run-clang" > "$out/asm_ident/clang.txt" ||
   ! "$cc" -std=c17 -c -w "$here/asm_ident.c" -o "$out/asm_ident/asm_ident-wf.o" ||
   ! "$clang" -pthread "$out/asm_ident/asm_ident-main.o" "$out/asm_ident/asm_ident-wf.o" -o "$out/asm_ident/run-wf" ||
   ! "$out/asm_ident/run-wf" > "$out/asm_ident/wf.txt" ||
   ! cmp -s "$out/asm_ident/clang.txt" "$out/asm_ident/wf.txt"; then
    echo "asm_ident: strict C17 identifier or __asm__ check failed"
    bad=$((bad + 1))
fi
if ! "$cc" -std=gnu17 -c -w "$here/gnu_asm.c" -o "$out/asm_ident/gnu_asm-wf.o" ||
   ! "$clang" -w -c "$here/gnu_asm_main.c" -o "$out/asm_ident/gnu_asm-main.o" ||
   ! "$clang" -pthread "$out/asm_ident/gnu_asm-main.o" "$out/asm_ident/gnu_asm-wf.o" -o "$out/asm_ident/gnu_asm-wf" ||
   ! "$out/asm_ident/gnu_asm-wf" > "$out/asm_ident/gnu_asm-wf.txt" ||
   ! cmp -s "$out/gnu_asm-clang.txt" "$out/asm_ident/gnu_asm-wf.txt"; then
    echo "asm_ident: GNU mode asm keyword check failed"
    bad=$((bad + 1))
fi
# GNU old-style field designators (#5591): accepted in GNU modes, refused in strict C; C17 designators remain
# accepted in every mode.
printf 'struct GfdStrict { int a; int b[2]; };\nstruct GfdStrict gfd_strict = { b: { [1] = 7 }, a: 1 };\n' > "$out/old_designator.c"
printf 'struct GfdStrictLocal { int a; int b[2]; };\nint gfd_strict_local(void) { struct GfdStrictLocal v = { b: { [0] = 3 }, a: 2 }; return v.a + v.b[0]; }\n' > "$out/old_designator_local.c"
for mode in c99 c11 c17; do
    for unit in old_designator old_designator_local; do
        rm -f "$out/$unit.o"
        if "$cc" -std=$mode -w -c "$out/$unit.c" -o "$out/$unit.o" > "$out/$unit.txt" 2>&1; then
            echo "old_designator: GNU field: value compiled in strict -std=$mode ($unit)"
            bad=$((bad + 1))
        elif ! grep -q 'GNU old-style field designator' "$out/$unit.txt" || [ -e "$out/$unit.o" ]; then
            echo "old_designator: strict -std=$mode refusal lacked its diagnostic or left an object ($unit)"
            cat "$out/$unit.txt"
            bad=$((bad + 1))
        fi
    done
done
for mode in gnu99 gnu11 gnu17; do
    for unit in old_designator old_designator_local; do
        if ! "$cc" -std=$mode -w -c "$out/$unit.c" -o "$out/$unit.o"; then
            echo "old_designator: GNU field: value refused in -std=$mode ($unit)"
            bad=$((bad + 1))
        fi
    done
done
printf 'struct GfdC17 { int a; int b[2]; };\nstruct GfdC17 gfd_c17 = { .b = { [1] = 7 }, .a = 1 };\nint gfd_c17_local(void) { struct GfdC17 v = { .a = 2, .b = { [0] = 4 } }; return v.a + v.b[0]; }\n' > "$out/c17_designator.c"
for mode in c99 c11 c17 gnu99 gnu11 gnu17; do
    if ! "$cc" -std=$mode -w -c "$out/c17_designator.c" -o "$out/c17_designator.o"; then
        echo "c17_designator: .field/[index] initializer refused in -std=$mode"
        bad=$((bad + 1))
    fi
done
# Function definitions without a return type are implicit int, removed in C99: clang 23 refuses them in
# every language mode these drivers accept (C99, C11 and C17, strict and GNU), and the engine must refuse
# them with a diagnostic and no object instead of silently dropping the function (#5584). K&R identifier-list
# definitions are included, and explicit `int` prototype and K&R definitions are valid controls.
implicit_bad=0
for src in \
    'main() { return 0; }' \
    'main(void) { return 0; }' \
    'f(int x) { return x; }' \
    'static f(void) { return 7; }' \
    '*f(void) { return 0; }' \
    'f(a) int a; { return a; }' \
    'f(a) a; { return a; }' \
    'f(a, b) int a; int b; { return a + b; }'
do
    for mode in c99 gnu99 c11 gnu11 c17 gnu17; do
        printf '%s\n' "$src" > "$out/implicit_int.c"
        rm -f "$out/implicit_int.o"
        if "$clang" -std="$mode" -w -c "$out/implicit_int.c" -o "$out/implicit_int.o" > /dev/null 2>&1; then
            echo "implicit int: clang accepts [$src] in -std=$mode"
            implicit_bad=$((implicit_bad + 1))
        fi
        rm -f "$out/implicit_int.o"
        status=0
        "$cc" -std="$mode" -w -c "$out/implicit_int.c" -o "$out/implicit_int.o" > "$out/implicit_int.txt" 2>&1 || status=$?
        if [ "$status" -eq 0 ] || [ -e "$out/implicit_int.o" ] || ! grep -q 'no return type' "$out/implicit_int.txt"; then
            echo "implicit int: not refused with the return-type diagnostic in -std=$mode (exit $status): $src"
            cat "$out/implicit_int.txt"
            implicit_bad=$((implicit_bad + 1))
        fi
    done
done
for mode in c99 gnu99 c11 gnu11 c17 gnu17; do
    cat > "$out/explicit_int.c" <<'EOF'
int explicit_kr(a) int a; { return a + 2; }
int main(void) { return explicit_kr(40) != 42; }
EOF
    if ! "$clang" -std="$mode" -w -c "$out/explicit_int.c" -o "$out/explicit_int-clang.o" 2> /dev/null; then
        echo "explicit int control: clang refuses it in -std=$mode"
        implicit_bad=$((implicit_bad + 1))
    elif ! "$cc" -std="$mode" -c "$out/explicit_int.c" -o "$out/explicit_int-wf.o" 2> "$out/explicit_int.txt"; then
        echo "explicit int control: wavefront refuses it in -std=$mode"
        cat "$out/explicit_int.txt"
        implicit_bad=$((implicit_bad + 1))
    elif ! "$clang" -pthread "$out/explicit_int-wf.o" -o "$out/explicit_int-wf" || ! "$out/explicit_int-wf"; then
        echo "explicit int control: linked program failed in -std=$mode"
        implicit_bad=$((implicit_bad + 1))
    elif command -v nm > /dev/null 2>&1 &&
         { ! nm -g --defined-only "$out/explicit_int-wf.o" | grep -q ' T main$' ||
           ! nm -g --defined-only "$out/explicit_int-wf.o" | grep -q ' T explicit_kr$'; }; then
        echo "explicit int control: main or explicit_kr symbol missing in -std=$mode"
        implicit_bad=$((implicit_bad + 1))
    fi
done
# Long double literals in a shared header survive header recording/replay in one batch and match cold compiles (#5559).
ld_hdr="$out/ld_hdr"
mkdir -p "$ld_hdr/batch" "$ld_hdr/ref"
cat > "$ld_hdr/ld_hdr.h" <<'EOF'
#ifndef LD_HDR_H
#define LD_HDR_H
#define LD_HDR_VALUE 0.1L
static inline long double ld_hdr_mix(long double x) { return x + LD_HDR_VALUE * 3; }
#endif
EOF
cat > "$ld_hdr/ld_hdr_a.c" <<'EOF'
#include "ld_hdr.h"
long double ldh_a(void) { return ld_hdr_mix(1.0L / 3); }
EOF
cat > "$ld_hdr/ld_hdr_b.c" <<'EOF'
#include "ld_hdr.h"
long double ldh_b(void) { return ld_hdr_mix(1e4000L); }
long double ldh_c(void) { return 3.141592653589793238462643383279502884L; }
EOF
cat > "$ld_hdr/ld_hdr_main.c" <<'EOF'
#include <stdio.h>
long double ldh_a(void);
long double ldh_b(void);
long double ldh_c(void);
int main(void)
{
    printf("%La %La %La\n", ldh_a(), ldh_b(), ldh_c());
    return 0;
}
EOF
if (cd "$ld_hdr/batch" && "$cc" -c -w -I"$ld_hdr" "$ld_hdr/ld_hdr_a.c" "$ld_hdr/ld_hdr_b.c"); then
    for tu in ld_hdr_a ld_hdr_b; do
        if ! "$cc" -c -w -I"$ld_hdr" "$ld_hdr/$tu.c" -o "$ld_hdr/$tu.cold.o"; then
            echo "long_double header: cold $tu compile failed"
            bad=$((bad + 1))
        elif ! cmp -s "$ld_hdr/batch/$tu.o" "$ld_hdr/$tu.cold.o"; then
            echo "long_double header: batch $tu.o differs from its cold compile"
            bad=$((bad + 1))
        fi
    done
    "$clang" -w -c "$ld_hdr/ld_hdr_main.c" -o "$ld_hdr/ld_hdr_main.o"
    if "$clang" -pthread "$ld_hdr/ld_hdr_main.o" "$ld_hdr/batch/ld_hdr_a.o" "$ld_hdr/batch/ld_hdr_b.o" -o "$ld_hdr/run-wf" &&
       "$ld_hdr/run-wf" > "$ld_hdr/wf.txt"; then
        "$clang" -O0 -w -I"$ld_hdr" -c "$ld_hdr/ld_hdr_a.c" -o "$ld_hdr/ref/ld_hdr_a.o"
        "$clang" -O0 -w -I"$ld_hdr" -c "$ld_hdr/ld_hdr_b.c" -o "$ld_hdr/ref/ld_hdr_b.o"
        "$clang" -pthread "$ld_hdr/ld_hdr_main.o" "$ld_hdr/ref/ld_hdr_a.o" "$ld_hdr/ref/ld_hdr_b.o" -o "$ld_hdr/run-ref"
        if ! "$ld_hdr/run-ref" > "$ld_hdr/ref.txt" || ! cmp -s "$ld_hdr/ref.txt" "$ld_hdr/wf.txt"; then
            echo "long_double header: values differ from clang's"
            diff "$ld_hdr/ref.txt" "$ld_hdr/wf.txt" | head -10 || true
            bad=$((bad + 1))
        fi
    else
        echo "long_double header: wavefront build or run failed"
        bad=$((bad + 1))
    fi
else
    echo "long_double header: batch compile failed"
    bad=$((bad + 1))
fi
# variadic_long_double (#5575): the caller and callee sides of calls to variadic functions with long-double fixed
# parameters and trailing long-double arguments. Each side is built by wavefront, clang at -O0 and -O2 and, where
# installed, gcc at -O0 and -O2; every pairing of a callee build with a caller build must print what clang -O0 with
# clang -O0 prints. Both files are checked at every tile target too.
vld="$out/variadic_long_double"
mkdir -p "$vld"
vld_bad=0
vld_pairs=0
vld_builds="wf clang-O0 clang-O2"
if command -v gcc > /dev/null 2>&1; then vld_builds="$vld_builds gcc-O0 gcc-O2"; fi
vld_ready=1
"$clang" -std=c17 -w -c "$here/variadic_long_double_main.c" -o "$vld/main.o" || vld_ready=0
for vld_side in callee caller; do
    for vld_b in $vld_builds; do
        case "$vld_b" in
            wf) "$cc" -std=c17 -c -w "$here/variadic_long_double_$vld_side.c" -o "$vld/$vld_side-$vld_b.o" || vld_ready=0 ;;
            clang-*) "$clang" -std=c17 -w "-${vld_b#clang-}" -c "$here/variadic_long_double_$vld_side.c" -o "$vld/$vld_side-$vld_b.o" || vld_ready=0 ;;
            gcc-*) gcc -std=c17 -w "-${vld_b#gcc-}" -c "$here/variadic_long_double_$vld_side.c" -o "$vld/$vld_side-$vld_b.o" || vld_ready=0 ;;
        esac
    done
done
if [ "$vld_ready" -eq 1 ] && "$clang" "$vld/main.o" "$vld/callee-clang-O0.o" "$vld/caller-clang-O0.o" -o "$vld/run-ref" && "$vld/run-ref" > "$vld/ref.txt"; then
    for vld_callee in $vld_builds; do
        for vld_caller in $vld_builds; do
            vld_pairs=$((vld_pairs + 1))
            vld_run="$vld/run-$vld_callee-$vld_caller"
            if ! "$clang" "$vld/main.o" "$vld/callee-$vld_callee.o" "$vld/caller-$vld_caller.o" -o "$vld_run" 2> "$vld_run.log"; then
                echo "variadic_long_double: callee $vld_callee with caller $vld_caller does not link"
                head -5 "$vld_run.log"
                vld_bad=$((vld_bad + 1))
            elif ! "$vld_run" > "$vld_run.txt" 2> /dev/null || ! cmp -s "$vld/ref.txt" "$vld_run.txt"; then
                echo "variadic_long_double: callee $vld_callee with caller $vld_caller differs from clang -O0 with clang -O0 (reference <, pairing >):"
                diff "$vld/ref.txt" "$vld_run.txt" | head -10 || true
                vld_bad=$((vld_bad + 1))
            fi
        done
    done
    t=16
    while [ "$t" -le 80 ]; do
        for vld_side in callee caller; do
            "$cc" --tile-target "$t" -std=c17 -c -w "$here/variadic_long_double_$vld_side.c" -o "$vld/$vld_side-$t.o" 2> /dev/null || true
            if ! cmp -s "$vld/$vld_side-$t.o" "$vld/$vld_side-wf.o"; then echo "variadic_long_double_$vld_side.c: tile target $t gives another object"; vld_bad=$((vld_bad + 1)); fi
        done
        t=$((t + 1))
    done
else
    echo "variadic_long_double: a build or the reference run failed"
    vld_bad=$((vld_bad + 1))
fi
# kr_declarator (#5859) and proto_declarator (#5880, #5881): the caller and callee sides of calls to old-style and to
# prototyped definitions whose parameters have full declarators, paired as variadic_long_double.
krd_bad=0
krd_pairs=0
krd_builds="wf clang-O0 clang-O2"
if command -v gcc > /dev/null 2>&1; then krd_builds="$krd_builds gcc-O0 gcc-O2"; fi
for krd_name in kr_declarator proto_declarator; do
    krd="$out/$krd_name"
    mkdir -p "$krd"
    krd_ready=1
    "$clang" -std=c17 -w -c "$here/${krd_name}_main.c" -o "$krd/main.o" || krd_ready=0
    for krd_side in callee caller; do
        for krd_b in $krd_builds; do
            case "$krd_b" in
                wf) "$cc" -std=c17 -c -w "$here/${krd_name}_$krd_side.c" -o "$krd/$krd_side-$krd_b.o" || krd_ready=0 ;;
                clang-*) "$clang" -std=c17 -w "-${krd_b#clang-}" -c "$here/${krd_name}_$krd_side.c" -o "$krd/$krd_side-$krd_b.o" || krd_ready=0 ;;
                gcc-*) gcc -std=c17 -w "-${krd_b#gcc-}" -c "$here/${krd_name}_$krd_side.c" -o "$krd/$krd_side-$krd_b.o" || krd_ready=0 ;;
            esac
        done
    done
    if [ "$krd_ready" -eq 1 ] && "$clang" "$krd/main.o" "$krd/callee-clang-O0.o" "$krd/caller-clang-O0.o" -o "$krd/run-ref" && "$krd/run-ref" > "$krd/ref.txt"; then
        for krd_callee in $krd_builds; do
            for krd_caller in $krd_builds; do
                krd_pairs=$((krd_pairs + 1))
                krd_run="$krd/run-$krd_callee-$krd_caller"
                if ! "$clang" "$krd/main.o" "$krd/callee-$krd_callee.o" "$krd/caller-$krd_caller.o" -o "$krd_run" 2> "$krd_run.log"; then
                    echo "$krd_name: callee $krd_callee with caller $krd_caller does not link"
                    head -5 "$krd_run.log"
                    krd_bad=$((krd_bad + 1))
                elif ! "$krd_run" > "$krd_run.txt" 2> /dev/null || ! cmp -s "$krd/ref.txt" "$krd_run.txt"; then
                    echo "$krd_name: callee $krd_callee with caller $krd_caller differs from clang -O0 with clang -O0 (reference <, pairing >):"
                    diff "$krd/ref.txt" "$krd_run.txt" | head -10 || true
                    krd_bad=$((krd_bad + 1))
                fi
            done
        done
        t=16
        while [ "$t" -le 80 ]; do
            for krd_side in callee caller; do
                "$cc" --tile-target "$t" -std=c17 -c -w "$here/${krd_name}_$krd_side.c" -o "$krd/$krd_side-$t.o" 2> /dev/null || true
                if ! cmp -s "$krd/$krd_side-$t.o" "$krd/$krd_side-wf.o"; then echo "${krd_name}_$krd_side.c: tile target $t gives another object"; krd_bad=$((krd_bad + 1)); fi
            done
            t=$((t + 1))
        done
    else
        echo "$krd_name: a build or the reference run failed"
        krd_bad=$((krd_bad + 1))
    fi
done
krd="$out/kr_declarator"
# Malformed declarations in an old-style definition's list (#5859): clang refuses each, and wavefront must fail with the
# given diagnostic and leave no object. The same definition with a valid list compiles.
while IFS='|' read -r krd_decl krd_want; do
    printf 'int f(a, b) %s { return b; }\n' "$krd_decl" > "$krd/refuse.c"
    rm -f "$krd/refuse.o"
    if "$clang" -std=c17 -w -c "$krd/refuse.c" -o "$krd/refuse.o" 2> /dev/null; then krd_clang=ok; else krd_clang=refused; fi
    rm -f "$krd/refuse.o"
    krd_status=0
    "$cc" -std=c17 -w -c "$krd/refuse.c" -o "$krd/refuse.o" > "$krd/refuse.txt" 2>&1 || krd_status=$?
    if [ -z "$krd_want" ]; then
        if [ "$krd_clang" != ok ] || [ "$krd_status" -ne 0 ] || [ ! -e "$krd/refuse.o" ]; then
            echo "kr_declarator: valid control not compiled (clang $krd_clang, wavefront exit $krd_status): $krd_decl"
            krd_bad=$((krd_bad + 1))
        fi
    elif [ "$krd_clang" != refused ] || [ "$krd_status" -eq 0 ] || [ -e "$krd/refuse.o" ] || ! grep -qF "$krd_want" "$krd/refuse.txt"; then
        echo "kr_declarator: not refused with [$krd_want] (clang $krd_clang, wavefront exit $krd_status): $krd_decl"
        cat "$krd/refuse.txt"
        krd_bad=$((krd_bad + 1))
    fi
done <<'EOF'
int (*a)(int), b;|
int a[3]; int b;|
int a b; int b;|malformed parameter declaration
int a = 3; int b;|malformed parameter declaration
int *; int a, b;|malformed parameter declaration
int a, ; int b;|malformed parameter declaration
int (*a)[3] b;|malformed parameter declaration
int a[3; int b;|array parameter has no closing ']'
EOF
# A declaration list of 60 function pointers is about 720 tokens long. Tile targets that end inside it, up to its far
# end, must not cut it from its body: every object is the default target's (#5859).
awk 'BEGIN {
    printf "int before;\nint krd_long("
    for (i = 0; i < 60; i += 1) printf "%sf%d", i ? ", " : "", i
    print ")"
    for (i = 0; i < 60; i += 1) printf "int (*f%d)(int, int*);\n", i
    print "{ return f59(1, 0) * 10 + (*f0)(2, 0); }"
}' > "$krd/long.c"
"$clang" -std=c17 -w -c "$krd/long.c" -o "$krd/long-clang.o" || krd_bad=$((krd_bad + 1))
"$cc" -std=c17 -w -c "$krd/long.c" -o "$krd/long-wf.o" || krd_bad=$((krd_bad + 1))
t=100
while [ "$t" -le 900 ]; do
    rm -f "$krd/long-t.o"
    "$cc" --tile-target "$t" -std=c17 -w -c "$krd/long.c" -o "$krd/long-t.o" 2> /dev/null || true
    if ! cmp -s "$krd/long-t.o" "$krd/long-wf.o"; then echo "kr_declarator: long declaration list: tile target $t gives another object"; krd_bad=$((krd_bad + 1)); fi
    t=$((t + 10))
done
# Prototype parameter lists (#5880, #5881). Each definition with a list that can't be read must fail with the given
# diagnostic and leave no object, as clang refuses it; one with no diagnostic must compile and define f.
while IFS='|' read -r pd_unit pd_want; do
    pd_dir="$out/proto_declarator"
    printf 'typedef int T; typedef int F(int); typedef int A[3];\n%s\n' "$pd_unit" > "$pd_dir/refuse.c"
    rm -f "$pd_dir/refuse.o"
    if "$clang" -std=c17 -w -c "$pd_dir/refuse.c" -o "$pd_dir/refuse.o" 2> /dev/null; then pd_clang=ok; else pd_clang=refused; fi
    rm -f "$pd_dir/refuse.o"
    pd_status=0
    "$cc" -std=c17 -w -c "$pd_dir/refuse.c" -o "$pd_dir/refuse.o" > "$pd_dir/refuse.txt" 2>&1 || pd_status=$?
    if [ -z "$pd_want" ]; then
        if [ "$pd_clang" != ok ] || [ "$pd_status" -ne 0 ] || ! nm "$pd_dir/refuse.o" 2> /dev/null | grep -q ' T f$'; then
            echo "proto_declarator: valid control not compiled (clang $pd_clang, wavefront exit $pd_status): $pd_unit"
            krd_bad=$((krd_bad + 1))
        fi
    elif [ "$pd_clang" != refused ] || [ "$pd_status" -eq 0 ] || [ -e "$pd_dir/refuse.o" ] || ! grep -qF "$pd_want" "$pd_dir/refuse.txt"; then
        echo "proto_declarator: not refused with [$pd_want] (clang $pd_clang, wavefront exit $pd_status): $pd_unit"
        cat "$pd_dir/refuse.txt"
        krd_bad=$((krd_bad + 1))
    fi
done <<'EOF'
int f(int (*g)(int), int k) { return g(k); }|
int f(int g(T), int (k)) { return g(k); }|
int f(a, b) int a, b; { return a + b; }|
int f(int (*(*(*g)(int (*)(int (int))))[2])(int), int k) { return (*g(0))[1](k); }|
int f(int k k2) { return k; }|malformed parameter declaration
int f(int (*g)(int) k) { return 1; }|malformed parameter declaration
int f(int k = 3) { return k; }|malformed parameter declaration
int f(int 3) { return 1; }|malformed parameter declaration
int f(int k; int j) { return k; }|malformed parameter declaration
int f(int (g[3])(int), int k) { return k; }|malformed parameter declaration
int f(int g(int)(int), int k) { return k; }|malformed parameter declaration
int f(int g(int)[3], int k) { return k; }|malformed parameter declaration
int f(int (g(int))[3], int k) { return k; }|malformed parameter declaration
int f(F g[3], int k) { return k; }|malformed parameter declaration
int f(F g(int), int k) { return k; }|malformed parameter declaration
int f(A g(int), int k) { return k; }|malformed parameter declaration
int f(int g(int (*)(int 3)), int k) { return k; }|malformed parameter declaration
int f(int g[3, int k) { return k; }|array parameter has no closing ']'
int f(unknown *p, int k) { return k; }|parameter has no known type
int f(unknown p, int k) { return k; }|parameter has no known type
int f(int k, unknown) { return k; }|parameter has no known type
int f(unknown, int k) { return k; }|parameter has no known type
int f(, int k) { return k; }|parameter has no known type
int f(int (*g)(unknown *), int k) { return k; }|parameter has no known type
int f(int k,) { return k; }|parameter list ends in a comma
int f(int k, ..., int j) { return k; }|'...' does not end
int f(int k) + { return k; }|expected a function body
EOF
# narrow_call (#5557, #5669): each side of a call is built by wavefront, by clang at -O0 and -O2 and, where installed,
# by gcc at -O0 and -O2; every pairing of a callee build with a caller build must print what clang -O0 with clang -O0
# prints. Both files are checked at every tile target too. -std=c17 keeps their unprototyped declarations (gcc 15's
# default is C23, where () declares no parameters).
nc="$out/narrow_call"
mkdir -p "$nc"
nc_bad=0
nc_pairs=0
nc_builds="wf clang-O0 clang-O2"
if command -v gcc > /dev/null 2>&1; then nc_builds="$nc_builds gcc-O0 gcc-O2"; fi
nc_ready=1
"$clang" -std=c17 -w -c "$here/narrow_call_main.c" -o "$nc/main.o" || nc_ready=0
for nc_side in callee caller; do
    for nc_b in $nc_builds; do
        case "$nc_b" in
            wf) "$cc" -std=c17 -c -w "$here/narrow_call_$nc_side.c" -o "$nc/$nc_side-$nc_b.o" || nc_ready=0 ;;
            clang-*) "$clang" -std=c17 -w "-${nc_b#clang-}" -c "$here/narrow_call_$nc_side.c" -o "$nc/$nc_side-$nc_b.o" || nc_ready=0 ;;
            gcc-*) gcc -std=c17 -w "-${nc_b#gcc-}" -c "$here/narrow_call_$nc_side.c" -o "$nc/$nc_side-$nc_b.o" || nc_ready=0 ;;
        esac
    done
done
if [ "$nc_ready" -eq 1 ] && "$clang" "$nc/main.o" "$nc/callee-clang-O0.o" "$nc/caller-clang-O0.o" -o "$nc/run-ref" && "$nc/run-ref" > "$nc/ref.txt"; then
    for nc_callee in $nc_builds; do
        for nc_caller in $nc_builds; do
            nc_pairs=$((nc_pairs + 1))
            nc_run="$nc/run-$nc_callee-$nc_caller"
            if ! "$clang" "$nc/main.o" "$nc/callee-$nc_callee.o" "$nc/caller-$nc_caller.o" -o "$nc_run" 2> "$nc_run.log"; then
                echo "narrow_call: callee $nc_callee with caller $nc_caller does not link"
                head -5 "$nc_run.log"
                nc_bad=$((nc_bad + 1))
            elif ! "$nc_run" > "$nc_run.txt" 2> /dev/null || ! cmp -s "$nc/ref.txt" "$nc_run.txt"; then
                echo "narrow_call: callee $nc_callee with caller $nc_caller differs from clang -O0 with clang -O0 (reference <, pairing >):"
                diff "$nc/ref.txt" "$nc_run.txt" | head -10 || true
                nc_bad=$((nc_bad + 1))
            fi
        done
    done
    t=16
    while [ "$t" -le 80 ]; do
        for nc_side in callee caller; do
            "$cc" --tile-target "$t" -std=c17 -c -w "$here/narrow_call_$nc_side.c" -o "$nc/$nc_side-$t.o" 2> /dev/null || true
            if ! cmp -s "$nc/$nc_side-$t.o" "$nc/$nc_side-wf.o"; then echo "narrow_call_$nc_side.c: tile target $t gives another object"; nc_bad=$((nc_bad + 1)); fi
        done
        t=$((t + 1))
    done
    # Access widths (#5747): narrow_width.c's char and short arguments read volatile and _Atomic objects whole, so its
    # nw_ functions have no byte or word load from memory.
    if command -v objdump > /dev/null 2>&1; then
        if "$cc" -std=c17 -c -w "$here/narrow_width.c" -o "$nc/width.o"; then
            objdump -d --no-show-raw-insn "$nc/width.o" > "$nc/width.dis"
            nw_fns=$(grep -c '<nw_[a-z0-9_]*>:' "$nc/width.dis")
            nw_narrow=$(awk '/^[0-9a-f]+ <nw_/ { p = 1; next } /^[0-9a-f]+ </ { p = 0 } p && /mov[sz][bw][lqw]?[[:space:]]+[^,]*\(/' "$nc/width.dis")
            if [ "$nw_fns" -ne 7 ] || [ -n "$nw_narrow" ]; then
                echo "narrow_call: narrow_width.c ($nw_fns of 7 functions found) reads a volatile or _Atomic object narrower than it is:"
                printf '%s\n' "$nw_narrow"
                nc_bad=$((nc_bad + 1))
            fi
        else
            echo "narrow_call: narrow_width.c does not compile"
            nc_bad=$((nc_bad + 1))
        fi
    fi
else
    echo "narrow_call: a build or the reference run failed"
    nc_bad=$((nc_bad + 1))
fi
stripe=0
while [ "$stripe" -lt "$stripes" ]; do
    (
        t=$((16 + stripe))
        while [ "$t" -le 80 ]; do
            for unit in $tiled; do
                "$cc" --tile-target "$t" -c -w "$(src "$unit")" -o "$out/$unit-$t.o" 2>> "$out/tile-$t.msg" || true
                if ! cmp -s "$out/$unit-$t.o" "$out/$unit-wf.o"; then echo "$unit.c: tile target $t gives another object" >> "$out/tile-$t.msg"; echo >> "$out/tile-$t.bad"; fi
            done
            t=$((t + stripes))
        done
    ) &
    stripe=$((stripe + 1))
done
wait
targets=0
builds=0
t=16
while [ "$t" -le 80 ]; do
    for unit in $tiled; do
        builds=$((builds + 1))
    done
    if [ -e "$out/tile-$t.msg" ]; then cat "$out/tile-$t.msg"; fi
    if [ -e "$out/tile-$t.bad" ]; then targets=$((targets + $(wc -l < "$out/tile-$t.bad"))); fi
    t=$((t + 1))
done
# Ordinary C/C++ unwind interoperability (#5615): the production driver must emit a CIE and one FDE per ordinary
# function, so a C++ exception thrown from a callback unwinds through the C frames and backtrace() walks them.
unwind_bad=0
cxx="${clang}++"
if [ ! -x "$cxx" ]; then
    cxx=$(command -v clang++ 2> /dev/null || true)
fi
if [ -z "$cxx" ]; then
    echo "unwind: clang++ is missing, so the C++ throw/backtrace fixture cannot be built"
    unwind_bad=$((unwind_bad + 1))
else
    "$clang" -w -c "$here/unwind.c" -o "$out/unwind-clang.o"
    "$cc" -c -w "$here/unwind.c" -o "$out/unwind-wf.o"
    "$cxx" -O1 -w -c "$here/unwind_main.cpp" -o "$out/unwind-main.o"
    "$cxx" -no-pie "$out/unwind-main.o" "$out/unwind-clang.o" -o "$out/unwind-clang"
    "$cxx" -no-pie "$out/unwind-main.o" "$out/unwind-wf.o" -o "$out/unwind-wf"
    if ! "$out/unwind-clang" > "$out/unwind-clang.txt" || ! "$out/unwind-wf" > "$out/unwind-wf.txt"; then
        echo "unwind: a C or C++ executable failed"
        cat "$out/unwind-clang.txt" "$out/unwind-wf.txt"
        unwind_bad=$((unwind_bad + 1))
    elif ! cmp -s "$out/unwind-clang.txt" "$out/unwind-wf.txt" || ! grep -qx 'unwind ok' "$out/unwind-wf.txt"; then
        echo "unwind: the wavefront object did not unwind like clang's"
        cat "$out/unwind-clang.txt" "$out/unwind-wf.txt"
        unwind_bad=$((unwind_bad + 1))
    fi
    if command -v readelf > /dev/null 2>&1; then
        if ! readelf -SW "$out/unwind-wf.o" | grep -q '\.eh_frame ' ||
           ! readelf -SW "$out/unwind-wf.o" | grep -q '\.rela\.eh_frame'; then
            echo "unwind: the wavefront object has no .eh_frame/.rela.eh_frame section"
            unwind_bad=$((unwind_bad + 1))
        elif ! readelf --debug-dump=frames "$out/unwind-wf.o" > "$out/unwind.frames" 2> "$out/unwind.frames.err" || [ -s "$out/unwind.frames.err" ]; then
            echo "unwind: readelf rejected the wavefront frame records"
            cat "$out/unwind.frames.err"
            unwind_bad=$((unwind_bad + 1))
        elif [ "$(grep -c ' FDE cie=' "$out/unwind.frames")" -lt 7 ]; then
            echo "unwind: expected an FDE for every ordinary wavefront function"
            unwind_bad=$((unwind_bad + 1))
        fi
    fi
fi
# Requested alignment's support boundary (#5571): a valid request above 4096, and a local aligned above 16 in a
# variadic function or in one with over 96 bytes of stack arguments, compile under clang but must fail here with their
# own diagnostic and no object; a request that is not a power of two fails under both. The largest supported cases
# (4096, and 96 bytes of stack arguments beside a 64-byte-aligned local) must compile and run as clang's do.
align_bad=0
align_cases=0
while IFS='|' read -r clang_ok diag src; do
    [ -n "$src" ] || continue
    align_cases=$((align_cases + 1))
    printf '%s\n' "$src" > "$out/align_refuse.c"
    rm -f "$out/align_refuse.o"
    clang_status=0
    "$clang" -w -c "$out/align_refuse.c" -o "$out/align_refuse.o" > /dev/null 2>&1 || clang_status=$?
    if { [ "$clang_ok" = yes ] && [ "$clang_status" -ne 0 ]; } || { [ "$clang_ok" = no ] && [ "$clang_status" -eq 0 ]; }; then
        echo "align refusal: clang's status $clang_status is not the case's ($clang_ok): $src"
        align_bad=$((align_bad + 1))
    fi
    rm -f "$out/align_refuse.o"
    status=0
    "$cc" -w -c "$out/align_refuse.c" -o "$out/align_refuse.o" > "$out/align_refuse.txt" 2>&1 || status=$?
    if [ "$status" -eq 0 ] || [ -e "$out/align_refuse.o" ] || ! grep -qF "$diag" "$out/align_refuse.txt"; then
        echo "align refusal: not refused with '$diag' (exit $status): $src"
        cat "$out/align_refuse.txt"
        align_bad=$((align_bad + 1))
    fi
done <<'ALIGN_CASES'
yes|requested alignment above 4096 is not supported|int g __attribute__((aligned(8192))) = 1;
yes|requested alignment above 4096 is not supported|static _Alignas(8192) char b[4]; char *f(void) { return b; }
yes|requested alignment above 4096 is not supported|struct S { char c; _Alignas(8192) char d; }; int f(void) { return (int)sizeof(struct S); }
yes|a local aligned above 16 bytes in a variadic function is not supported|int f(int n, ...) { _Alignas(32) char b[4]; b[0] = (char)n; return b[0]; }
yes|a local aligned above 16 bytes in a variadic function is not supported|struct __attribute__((aligned(64))) L { int v; }; int f(int n, ...) { struct L l = { n }; return l.v; }
yes|over 96 bytes of stack arguments is not supported|struct B { long v[13]; }; long f(struct B s) { _Alignas(32) char b[4]; b[0] = 1; return s.v[12] + b[0]; }
no|requested alignment is not a power of 2|static _Alignas(48) char b[4]; char *f(void) { return b; }
no|requested alignment is not a power of 2|int g __attribute__((aligned(24))) = 1;
ALIGN_CASES
cat > "$out/align_edge.c" <<'ALIGN_EDGE'
struct AlignEdge
{
    long v[12];
};
_Alignas(4096) int align_edge_page = 3;
long align_edge_args(struct AlignEdge s, long tail)
{
    _Alignas(64) char b[3];
    b[0] = (char)((unsigned long)b % 64u + (unsigned long)&align_edge_page % 4096u);
    return s.v[0] + s.v[11] + tail + b[0] + align_edge_page;
}
ALIGN_EDGE
cat > "$out/align_edge_main.c" <<'ALIGN_EDGE_MAIN'
#include <stdio.h>
struct AlignEdge
{
    long v[12];
};
long align_edge_args(struct AlignEdge s, long tail);
int main(void)
{
    struct AlignEdge s = { { 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 20 } };
    printf("%ld\n", align_edge_args(s, 5));
    return 0;
}
ALIGN_EDGE_MAIN
align_cases=$((align_cases + 1))
if ! "$cc" -w -c "$out/align_edge.c" -o "$out/align_edge-wf.o" 2> "$out/align_edge.txt" ||
   ! "$clang" -w -c "$out/align_edge.c" -o "$out/align_edge-clang.o" ||
   ! "$clang" -w -c "$out/align_edge_main.c" -o "$out/align_edge_main.o" ||
   ! "$clang" -no-pie "$out/align_edge_main.o" "$out/align_edge-wf.o" -o "$out/align_edge-wf" ||
   ! "$clang" -no-pie "$out/align_edge_main.o" "$out/align_edge-clang.o" -o "$out/align_edge-clang" ||
   [ "$("$out/align_edge-wf")" != "$("$out/align_edge-clang")" ] || [ "$("$out/align_edge-wf")" != 38 ]; then
    echo "align boundary: 4096 and 96 bytes of stack arguments beside a 64-byte-aligned local do not run as clang's"
    cat "$out/align_edge.txt"
    align_bad=$((align_bad + 1))
fi
echo "value fixtures: $bad of $count units differ from clang or compile a refusal ($refused of $nrefuse refused, $cc_refused of $cc_nrefuse character constant, $num_refused of $num_nrefuse incomplete pp-number and $num_diag_refused of $num_diag_nrefuse numeric-literal refusals); $unwind_bad unwind cases fail; $vld_bad variadic_long_double checks of $vld_pairs pairings fail; $refuse_bad of $refuse_cases elide_refuse.c cases fail; $deep_bad paren depth cases fail; $brace_bad brace depth cases fail; $closer_bad unmatched closer cases fail; $expr_bad expression depth cases fail; $line_sat_bad line saturation cases fail; $implicit_bad implicit-int function definition cases fail; $align_bad of $align_cases requested alignment boundary cases fail; $krd_bad kr_declarator and proto_declarator checks of $krd_pairs pairings fail; $nc_bad narrow_call checks of $nc_pairs pairings fail; $targets of $builds tile builds differ from the default"
[ "$bad" -eq 0 ] && [ "$unwind_bad" -eq 0 ] && [ "$vld_bad" -eq 0 ] && [ "$refuse_bad" -eq 0 ] && [ "$deep_bad" -eq 0 ] && [ "$brace_bad" -eq 0 ] && [ "$closer_bad" -eq 0 ] && [ "$expr_bad" -eq 0 ] && [ "$line_sat_bad" -eq 0 ] && [ "$implicit_bad" -eq 0 ] && [ "$align_bad" -eq 0 ] && [ "$krd_bad" -eq 0 ] && [ "$nc_bad" -eq 0 ] && [ "$targets" -eq 0 ]
