// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The value fixtures' suite (#4961, #5992), which tests/compiler/gates_fixtures.c includes: `wf_gates --fixture values`.
// Each unit of src/samples/compiler/values, built by the wavefront production driver and by clang and linked with the
// same clang-built harness, must print the same values. The other checks compile units that must be refused, or read
// the objects.
//
// To add a unit: NAME.c and NAME_main.c in that directory, and its line in wf_vl_units. To add a refusal: a row of its table.
// Everything runs as jobs on every CPU, each in a directory of its own; the objects of the units are shared.
#include <regex.h>

// ---------------------------------------------------------------------------
// 1. The units
// ---------------------------------------------------------------------------

typedef struct WfVlUnit WfVlUnit;
struct WfVlUnit
{
    // NAME_crlf is NAME.c with CR LF line ends, written with its NAME*.h headers to the shared directory; it uses NAME_main.c.
    const char* name;
    // Every tile target from 16 to 80 must give the default target's object.
    bool tiled;
};

// Value fixtures (#4961): each unit's functions, built by the wavefront production driver and by clang and linked
// with the same clang-built harness, must print the same values. For tiles.c, dense.c, pp_tmpl.c, two_phase.c,
// unity.c, zero_fill.c, counter_if.c, counter_args.c, splice_skip.c, splice_escape.c, splice_stringize.c, hash_line.c
// splice_comment.c and splice_token.c (LF and CRLF), t1l_pp.c and hide_chain.c every tile target from 16 to 80 must give the default
// target's object. unity.c links only if the functions nothing names are left out, and its two `used` functions must
// be in the object. elide.c is checked at every tile target too, and each case of elide_refuse.c must be refused
// within 10 seconds with clang's diagnostic, as clang refuses it (#5375). if_depth.c nests #if conditions past the
// general evaluator's old limits (#5374, #5364).
// cl_elide.c, unsized array compound literals of aggregates under brace elision (#5421), is checked at every
// tile target too.
// scalar_excess.c's braced scalars hold excess values, which clang discards (#5422).
// anon_member.c's braces initialize anonymous struct and union members, not their first fields (#5474).
// agg_copy.c copies aggregates of 8 to 72 bytes at every copy site and zeroes 8 to 520 bytes, with guard bytes around
// each destination: copies of 9 to 64 bytes are 8-byte moves and zeroing of 16 to 504 goes through xmm15, both with
// overlapping tails (#5287); also checked at every tile target, since its copies to stack arguments mix ordinary mops
// with raw ones.
// macro_nest.c nests function-like invocations in arguments past the 16 prescans the expander once kept (#5378); a
// nest 600 deep, which clang compiles, needs more scratch than the expander has and must fail with its diagnostic
// instead of compiling an argument cut short. A function-like macro's '#' without a parameter is refused with clang's
// diagnostic (#5468).
// A unit named X_crlf is X.c with CR LF line ends, written with its X*.h headers to the scratch directory; it uses
// X_main.c.
// digraph.c (#5303) holds digraphs as punctuators and directive introducers (active, skipped, in a header included
// twice), in stringizing and pasting; also at every tile target.
// pragma_op.c (#5303) holds the _Pragma operator in declarations, statements and expressions, also at every tile target;
// a _Pragma that acts on the preprocessor (once, push_macro, pop_macro) or whose operand isn't a string literal must
// fail with a diagnostic.
// def_burst.c (LF and CRLF) exercises consecutive #define bursts across T1S/T1M/T1L/>56B tiers, duplicate-in-burst
// last-write-wins transitions, comment/splice gaps, keyword define/undef, and header bursts (#5271).
// lit_prefix.c places L, u, U and u8 literals so that each prefix ends a lexer tile at some target, which must leave
// the prefix to the next tile with its literal (#5452); it is checked at every tile target too.
// paren_depth.c nests parentheses 255 deep and is checked at every tile target too; at 256 and beyond, where the tile's byte paren depth would wrap, the engine
// must fail with its diagnostic while clang compiles the unit (#5373).
// brace_depth.c nests compound statements 253 deep in function bodies and is checked at every tile target too; at 254
// and beyond, with and without a local per level, where the tile's byte brace depth reaches the control stack's 255
// sentinel or wraps, the engine must fail with its diagnostic while clang compiles and runs the unit (#5418).
// An unmatched ')' or '}' is refused as an unmatched closing delimiter, not as a nesting-depth limit (#5468), even
// when a later opener wraps the depth byte in the same scan; the first token-order fault decides the diagnostic.
// pragma_pack_body.c puts #pragma pack inside struct bodies; each struct keeps the packing of its opening brace,
// as clang does (#5430).
// line.c checks direct and macro-expanded #line leading-zero decimal line numbers (0007, 0010, 0009 and a
// 70-zero spelling) against clang (#5448). line_sat.c checks that huge and maximum #line operands saturate at
// INT32_MAX instead of overflowing when lines move on (#5527).
// A #line filename that does not close on its line is refused with clang's "invalid filename for #line directive"
// (#5761's merge-queue fuzz campaign).
// line_marker.c checks GNU line markers `# N "file" [flags]` in the main file and in an included header against
// clang (#5613).
// directive_name.c has null directives, blanks and splices around macro names, the forms of a parameter list and names that
// are no identifiers in skipped groups, beside the directive name refusal rows (#6340).
// directive_text.c puts strings in #line, in #include through a macro and in spliced #if and #elif lines, whose text
// is copied to a buffer before it is lexed (#6240), and macros in __has_include (#6208).
// numeric_literals.c holds valid C17 constants beside #5719's malformed shapes and malformed pp-numbers kept only in
// stringizing, skipped groups and unused macro bodies; its values match clang's, and the suite refuses the malformed
// shapes with clang's ordinary numeric-literal diagnostic.
// str_char.c stringizes character constants, which keep their exact spelling, prefix and escapes included, in
// arguments and replacement lists and through nested expanded operands (#5448).
// str_int.c stringizes hex, octal and binary constants written in an argument or a replacement list, which keep their
// spelling at every macro level (#5448).
// spell_batch.c's spelled literals are restored in batches (#5704): 133 in one tile, so a batch passes 64 entries and
// carries the rest, cold fallbacks on both sides of the flush, and the last batch is a partial chunk of fast and cold
// lanes whose last literal is the last byte of spell_batch_tail.h; checked at every tile target too.
// str_lit.c stringizes literals the engine keeps in its pools (suffixed and wide integers, floating constants, u, U and
// negative character constants, and plain integers and character constants in a replacement list), which keep their
// exact spelling at every macro level (#5448); the suite also generates a non-stringizing 138,240-literal TU to check
// that ordinary 32-bit macro-body literals do not consume the fixed i64 pool.
// str_prefix.c stringizes string literals, which keep their encoding prefix and spacing, in arguments and replacement
// lists (#5448).
// stray.c keeps '@', '`', '\\' and non-ASCII bytes where clang accepts them, including discarded, stringized and
// expanded macro arguments and a '\' in a replacement list; each stray refusal row (printf %b, so \\n ends a line) puts
// one, or a '#' or '%:' that starts no directive (#5912), in active code, a used macro's body, a macro argument that
// survives, or a #if line, clang refuses it, and the engine must fail with its stray diagnostic; a non-ASCII byte in an
// identifier or a used macro argument must fail with the engine's own (#5450).
// addr_const.c initializes static objects from address constants that are cast, offset, subtracted, compared or
// tested for truth, and each case of the address refusal list below, which clang refuses too, must fail with the
// engine's not-a-compile-time-constant diagnostic and leave no object (#5577). It also takes the address of string
// literals' elements, plain and wide, by subscript, dereference and offset (#5860).
// tls_addr.c (#5850) initializes thread-local objects at file and block scope from address constants: objects, string
// literals, functions, compound literals and labels, in scalars, arrays and structures. It prints them beside the .data
// objects at the same offsets, in two threads; it is checked at every tile target too. The tls_addr checks also want
// every such relocation in .rela.tdata with none in .rela.data, in a batch as well, and an address of a thread-local
// object refused.
// tls_label.c (#5850, #5857) has label tables, thread-local and shared, whose relocations have the same indexes in their
// sections' tables, and replaces elements of each: addresses by null, another label or a difference, and back. It is
// checked at every tile target, and with tls_addr.c through buster-opt -O2, whose functions fall back to this lowering.
// label_diff.c (#5857) initializes static objects with differences of GNU label addresses, `&&a - &&b`: int, long and
// unsigned tables, casts, structures, ranges, thread-local objects, later initializers that replace them, differences
// past 127 and 32767, and more tables in one tile than one function's fix-ups. Every tile target too. The check below
// requires no relocation for a difference and a batch's objects to be the cold ones, and refuses what clang refuses:
// elements of one or two bytes, arithmetic on a difference, a widened one and an address in a narrow element.
// narrow_cast.c initializes static objects, enumerators and case labels through narrowing integer casts, which
// convert their operand to the cast type before the object's, integer or floating (#5449).
// bitfield_promote.c checks ordinary integer promotions of unsigned bit-field values: widths 1, 3 and 31 promote
// to signed int and width 32 stays unsigned int in unary, comparison, division and long/double widenings (#5582), and in
// the types of operands that are not evaluated, for every width class (#6302, #6024).
// packed_bitfield.c holds char, short, int and long bit-fields of packed structs whose bits cross the end of their
// unit: each is read and written in full, never past its last byte, which its harness puts before a PROT_NONE page
// (#5558).
// return_bounds.c returns structures of 1 to 16 bytes in general registers from either end of a page between two PROT_NONE ones:
// no load may leave the structure (#6257). The opt gate runs it through buster-opt -O2, too. The check of its object below wants
// each byte loaded once, as a volatile object's must be, and an _Atomic object of up to 8 bytes in one load.
// record_layout.c holds structs and unions whose members are nested, anonymous or bit-fields, with packed, `aligned`
// and `#pragma pack`: sizes, alignments, offsets, initializers and values passed to and from clang's main (#6117, #6118,
// #6119); checked at every tile target too.
// bitfield_bounds.c reads and writes bit-fields of packed structs and unions whose bits need one to seven bytes, fewer
// than their type's unit has, right before a PROT_NONE page: no access may leave the record (#6006). Every tile target too.
// bitfield_neighbours.c does the same with the member before a run of bit-fields, or behind it, on a page without access:
// no access may leave the run (#6255). Every tile target too.
// bitfield_cond.c has a bit-field of each width as the condition of `if`, `while`, `for` and `do`, with each of its bits
// alone set (#6260). Every tile target too.
// call_conversion.c checks ordinary function calls through function pointers convert each argument to the parameter
// types of variables, struct members, array elements, callback parameters, typedefs, dereferences and address-of
// expressions, including variadic, struct-returning and long double calls (#5586); checked at every tile target too.
// kr_call.c checks old-style (K&R) function definitions after a call in the same unit: the call applies default
// argument promotions, definitions keep their declared parameter types after queued functions flush, and promoted
// float parameters are converted at entry both from SSE registers and from stack slots past the eighth FP argument
// (#5614); checked at every tile target too.
// kr_declarator_callee.c and kr_declarator_caller.c are the two sides of calls to old-style definitions whose
// parameters have full declarators (#5859): pointers to functions (prototyped, unprototyped, variadic) and to arrays,
// arrays and functions adjusted to pointers, several declarators in one declaration, any declaration order, promoted
// char, short and float parameters, and more than six integer and eight floating arguments. Every pairing of the two
// built by wavefront, clang and gcc must print the same, and both are checked at every tile target too.
// proto_declarator_callee.c and proto_declarator_caller.c are the same for prototyped definitions (#5880, #5881): named
// and abstract declarators, functions and arrays adjusted to pointers, names in parentheses, typedef names in a list
// and as a parameter's name, and block-scope prototypes, members and pointers to functions with such lists. Lists that
// can't be read must fail the compile, each with its diagnostic and no object.
// fn_typedef_decl.c checks functions declared through function typedefs (#5740): `F f;`, `extern F f;`, `static F g, h;`,
// declarator lists, attributes, asm labels and block-scope declarations (also hiding a local object) declare functions
// with no storage whose calls convert arguments by the typedef's parameters; checked at every tile target too.
// fn_designator.c checks plain and lazy function designators with nonempty parameter lists: _Generic matches their
// function pointer types, and pointer assignment/calls keep the declared parameters, including a ten-parameter plain
// function, at every tile target too.
// fn_declarators.c declares objects, members, locals, parameters and functions with a function inside another declarator,
// `short (*(*p)(int))[5]` (#6041, #5960), and through `__typeof__` of a function (#6042), calls through each and asks for its
// type; at every tile target too.
// one_reader.c (#6202) has what one reader of declarators gets right in every place: functions declared through a typedef anywhere in
// a list (#5784), sizes in type names that are computed once (#6223), `__typeof__` of an expression whose type has a variable size
// (#6227) and 63 parentheses around a name; at every tile target too.
// fnptr_result.c calls functions that return a pointer to a function returning void, however they are reached (#5829); at
// every tile target too.
// high_fn_arg.c passes a function above 4 GiB to every kind of parameter that is a pointer to a function (#5524); the
// optimizing path passed the low 32 bits of it to `int g(int)`.
// fn_typedef.c checks that a function typedef names a function type (#5598): `*p` on an `F*` (tables, members,
// `**p`) calls the function, and a parameter declared `F f` is adjusted to the pointer; at every tile target too.
// va_opt.c checks C23 `__VA_OPT__` in variadic macro replacement lists (#5599): empty and comma-only variable
// arguments, parameters inside and beside it, stringizing, pasting and placemarkers at its edges, spacing seen by a
// later stringize, GNU named variadic parameters, #if and compile-time expressions, and a discarded `__COUNTER__`
// taking no value; it is checked at every tile target too. Its malformed forms (missing '(' or ')', nesting, '##' at
// either end, '#' before a non-parameter) are refused with clang's diagnostics.
// gnu_va_comma.c checks GNU `, ## __VA_ARGS__` and named GNU variadic `, ## tail` comma elision and retained-comma
// whitespace (#6799): omitted vs explicitly empty vs expands-to-empty arguments, both spacing directions across
// definition and invocation, standard variadic controls, zero-fixed-parameter variadics, raw substitution and recursion
// hide sets, duplicate uses, `__VA_OPT__` and `__COUNTER__` interactions, digraph `%:%:`, and `#if` counts; checked at
// every tile target too.
// va_comma_raw.c checks GNU `, ## __VA_ARGS__` and named `, ## args` raw substitution and rescan hide sets (#6980):
// omitted, explicitly empty, expands-to-empty, one, several and long (15/17/65-token) variable arguments, zero/one/two/15/16
// fixed parameters, self and mutual recursion, `#__VA_ARGS__` and `__VA_OPT__` beside it, compiled `BUSTER_WF_BC_VA_COMMA`
// fast plans for logging macros, `__COUNTER__` rollback, keyword macros, call-forming tail hazards, `#if`, and header
// re-inclusion; checked at every tile target and under `-std=c17`.
// const_fold.c does integer arithmetic on constants beside the same on values read from memory, at the edges of every width
// and sign, and operations that a constant leaves without effect (#5829); at every tile target too.
// local_sizeof.c takes sizeof and _Alignof of locals in constant expressions: array bounds, enumerators, case labels,
// designators, bit-field widths and the types a body declares (#5958); at every tile target too.
// enum_scope.c checks block-scoped enumeration constants (#5595) and for_scope.c checks that each loop body opens its
// own scope, so a body declaration can shadow the loop variable (#5596), and that the condition of a `do` stands outside
// it (#6202). tag_scope.c checks scoped struct, union and enum tags, including lazy file-scope layouts and pointers
// declared before a shadowing local definition (#5597), and tags defined in the braces of another type or of an initializer (#6202).
// late_type.c has objects at file scope whose type is complete only after them, and arrays that a second declaration gives a
// size or that never get one (#6154).
// enum_type.c checks GCC/clang enumeration type selection and enumerator values outside int, 64-bit values included
// (#5602), and `packed` enums (#6691).
// expr_depth.c (#5437) nests conditional operators, GNU ?:, && and ||, assignments and unary operators 63 deep and
// casts 15 deep, as deep as the expression evaluator's stacks hold, and is checked at every tile target too;
// one more of each, and the 968- and 2000-term ?: chains that once hung the compile, must fail within 10 seconds with
// its diagnostic while clang compiles the unit.
// stream_depth.c's file-scope initializers are longer than a tile and checked at every tile target too: the tile
// after one stops inside them must start at the braces still open, not at depth 0 (#5453).
// stream_self.c's initializers, longer than a tile, name the object that they initialize (#6178).
// Each one-line unit in the refusal list subscripts a string literal in a constant expression in a way the engine
// does not fold (#5343), or holds a wide literal clang refuses (#5345): a \x escape too wide for its code unit, or
// adjacent pieces with two encoding prefixes, or holds a narrow or u8 literal's \x or octal escape past a byte, which
// clang refuses (#5429). Each must fail with a diagnostic instead of compiling. str_subscript.c also writes the element
// in every other way and in floating initializers (#5979), at every tile target too. esc_range.c also checks GNU \e and
// \E as ESC (27) in narrow, u8 and wide string literals (#5610).
// char_const.c is checked at every tile target too, LF and CRLF. Each unit of the character constant refusal list
// (#5419), whose lines are joined at @@, is refused by clang and must fail with a diagnostic; each of the acceptance
// list compiles under clang and must compile, since a constant clang refuses in an unused macro body or a skipped
// #if group is never decoded. The refusal list includes an empty constant, ''', a raw newline between quotes, and
// constants cut short at a newline.
// char_residual.c (#5451), checked at every tile target too, holds u'a' and U'a' where the lexer's 3-byte path read
// them, and negative constants of macro bodies in long arrays and #if; prefixed constants holding one byte that is not
// UTF-8 must fail, and char_raw.c, written here, holds plain ones, whose values must be clang's.
// uint_fold.c folds unsigned and 64-bit integer constant expressions in static initializers, case labels, enumerators
// and array sizes with C's types, and matches case values outside int32_t in a long switch (#5495).
// array_param.c parses C17 6.7.6.3 array parameter static/const/restrict/volatile qualifiers and [*] prototypes without
// creating phantom parameters or shifting later SysV ABI registers, and matches clang at every tile target (#5531). An
// array-parameter bracket with no closing ']' before its parameter boundary is refused with its diagnostic, not swallowed.
// array_typedef_ptr.c takes pointers to arrays named through a typedef (va_list*, jmp_buf*, a row pointer) and spelled
// out, and pointers to those pointers, in locals, globals, typedefs, members and parameters (#5589).
// hash_line.c (LF and CRLF, #5912) puts a '#' behind white space, comments and splices, where it starts a directive, and
// behind tokens, in macro arguments and in object-like bodies, where it is a punctuator that `#` spells.
// splice_escape.c (LF and CRLF, #5775) puts a splice right after an escape's backslash, in every kind of literal, macro
// bodies and arguments, #if, #line and skipped groups; at every tile target too. The splice_5308 cases include it.
// splice_stringize.c (LF and CRLF, #5893) puts splices in the operand of #: inside plain and prefixed strings, and
// between tokens with and without white space beside them, through nested and variadic macros; at every tile target too.
// open_string.c (LF and CRLF, #5894) holds strings a line leaves open where clang accepts them, and strings continued
// with a splice that has blanks before its newline; at every tile target too. The open_string rows below must be refused
// with clang's diagnostic or compile to clang's symbols, LF and CRLF, and a sweep moves an open string's quote and
// newline over a 64-byte block edge.
// splice_comment.c (LF and CRLF, #5968, #5969, #5970) puts splices in comment ends and openers, before a #define's name and
// in pragmas; at every tile target too. A sweep moves them over the edges of a 64-byte block.
// splice_digraph.c (#5937) cuts digraphs. A unit named X_blank is X.c with blanks behind each splice's backslash, which clang
// and gcc accept (#5980), and uses X_main.c. The splice_5308 rows hold block comments that never close too (#6185).
// The splice_5308 cases (#5308) compile spliced or comment-spaced skipped directives and compare the wavefront driver's
// exit status and global symbols with clang's and gcc's, LF and CRLF.
// lazy_member.c exercises lazy per-struct eng->members population, <=4-field small-struct bypass, forced 4,096-slot
// member_l1 evictions, designated initializers, anonymous flattening, and __attribute__((packed)) updates (#5487).
// nested_room.c has a record inside another whose members fill their table up to four entries, before the outer one's others are added.
// gnu_asm.c checks the GNU `asm` keyword and empty inline-asm barriers keep operand values and renames (#5588);
// asm_ident.c is compiled as strict C17 to check that `asm` stays an ordinary identifier while __asm__ works (#5588).
// Unsupported ordinary inline-asm templates and file-scope asm are refused with a diagnostic naming the template
// (#5574), as are near misses of musl's templates (matched whole, with their constraints and operand types);
// gnu_asm.c checks musl's atomics and the accepted cpuid forms against clang.
// empty_asm.c checks `asm` statements with an empty template (#5856): a matrix of matching, in-out, memory and input
// constraints over the scalar, pointer, floating, struct and vector types and storage classes, crossed and named ties,
// one evaluation of each operand in order, bit-fields, register variables and the Linux and benchmark idioms; at every
// tile target too. The forms outside it are refused, below.
// syscalls.c makes system calls as musl's headers write them, with zero to six arguments, and reads the thread pointer (#6094).
// asm_atomics.c has musl's other templates (#6094): the atomics, in four threads too, bit scans, and the mathematics' SSE instructions.
// memb_sat.c has 42,000 struct fields (600 x 70), more than the 32,768 places that eng->members starts with at most, and verifies exact
// offsets after member_l1 eviction across structs in front of, at and behind the growth (#5487, #6592).
// unity_grow.c grows the packed deferred inline store past its batch initial 4,096-dword / 256-def caps (#5487).
// deferred_asm_asc.c and deferred_asm_desc.c check deferred-inline emission across the 64-entry worklist threshold
// with default- and hidden-visibility __asm__ labels in ascending (single-tile/tiled) and descending far_store unity order (#6506).
// prefetch.c checks that __builtin_prefetch evaluates its argument expressions for their side effects (#5592).
// builtin_args.c checks that va_end evaluates its argument and __builtin_expect its second one, once each, without
// disturbing the first one's value (#5862), and that __builtin_nondeterministic_value evaluates none (#6088).
// static_lit.c holds static compound literals that name more compound literals (#5443): chains three deep, a member or
// element selected after the literal, grouped literals and members, array-member decay and pointer arithmetic with
// casts, and the plain and literal siblings after it; checked at every tile target too.
// init_walk.c has 108 initializers in static and automatic objects whose values replace earlier ones, change a union's
// member, go behind a union or into anonymous members, or fill GNU ranges (#6113, #6114, #6115, #6120, #6205);
// init_range_gnu.c, against gcc, has ranges of addresses, labels and values with side effects (#5760).
// init_none.c has members `[0]`, whose values are dropped, and flexible ones (#6495).
// init_outer.c has arrays of 20 or more elements that outer designators come back to in other orders (#6254).
// later_types.c has structures and prototypes, its own and a header's, whose sizes ask for a type that a later declaration completes (#6490).
// init_places.c has what one walk decides for static and automatic objects and for counts (#6202): 40 structures inside one another,
// braces around anonymous members (#6890), unions that start with unnamed bits, stand in a row or inside another one (#6912), the parts of
// complex numbers (#6913), and values that replace others; at every tile target too.
// init_variables.c has initializers of the scalars and structures that buster-opt keeps in variables, and constants in ordinary code (#6202).
// literal_place.c has static objects that get a string literal's address through `const` ones, whose initializers are read again (#7010).
// open_array.c holds arrays of unknown size and flexible array members that name compound literals (#5851): each literal
// lies outside them, also in initializers longer than a tile, whose objects are the same at every tile target.
// open_array_types.c declares types inside an initializer that is read twice; its object must be that of the same arrays
// with sizes, which are read once, and both units' objects must be the same from a batch.
// str_address.c takes the address of string literals, which is a pointer to their array (#6167).
// block_extern.c declares objects in a block first and in the file after it (#6154).
// stringize_escape.c has backslashes outside of literals in the operand of # (#5917).
// for_extension_gnu.c, against gcc, has `__extension__` in front of the declaration that starts a `for`, which clang refuses.
// open_array_gnu.c, compiled by wavefront and by gcc, has compound literals with a flexible array member, which gcc
// accepts and clang refuses. Its block-scope static objects are wavefront's own extension, which neither accepts: their
// values are the fixture's, and no evidence of conformance.
// overflow.c has __builtin_add_overflow and its like for each pair of integer types and each type of the result (#5638).
// builtins.c checks the supported ordinary builtins still compile and run, including <math.h> signbit and its
// __builtin_signbit* expansion, while unknown __builtin_* calls are refused with a diagnostic naming the builtin
// and no object (#5565). math_rel.c checks the six C17 unordered-aware floating-point comparison builtins
// (__builtin_isgreater..__builtin_isunordered), <math.h> macros, __has_builtin queries, usual real conversions,
// single evaluation, FE_INVALID == 0 on quiet NaNs, unevaluated contexts and constant initializers (#6742);
// math_rel_atomic.c checks wide _Atomic loads (exact __atomic_load counts and arg-0 sequence-point order), assignment
// operands, ordinary wide lvalues and immediates.
// case_range.c checks GNU case ranges over signed, unsigned, promoted and 64-bit switch types (#5569).
// switch_table.c checks jump-table dispatch (#5744) at each edge of its rule (48 cases, a span of 10 times the values
// covered, 4096 entries), with holes, ranges, fall through, nesting and every selector width; also at every tile target.
// switch_i128.c checks 128-bit switch dispatch (#6239) on signed and unsigned __int128: high-64-bit discrimination,
// negative and extreme constants, GNU ranges (empty, full, wide and boundary-crossing), enums, fall through, nesting,
// loops with mutation, constant selectors, >= 48 cases, pointers and globals; also at every tile target.
// long_double.c checks long double floating literals (#5559): type in sizeof/_Generic, 80-bit values, conversions,
// global/static/local initializers and prototyped calls, at every tile target too.
// long_double_conv.c checks ordinary scalar long-double conversions (#5575): every integer width/signedness and
// float/double to and from long double through x87 conversions, _Bool and conditional truth, bit-fields (including
// automatic initialization and compound assignment), __int128 compound assignment, floating casts in integer
// constant expressions (enums, array bounds, case labels and _Static_assert), assignments, arguments, returns and
// conditional arms, at every tile target too.
// i128_array.c checks one-dimensional signed and unsigned __int128 array elements (#5575): subscript expressions have
// 16-byte width and __int128/unsigned __int128 type in _Generic for file-scope and local arrays, and values with
// nonzero high 64 bits round-trip through array stores and loads with both 64-bit halves preserved, without going
// through floating point; checked at every tile target too.
// variadic_long_double_callee.c and variadic_long_double_caller.c are the two sides of variadic calls with
// long double fixed parameters and trailing long-double arguments (#5575): each listed source type converts to the
// named parameter types, each trailing long double crosses in a 16-byte stack slot, and the callee reads both fixed
// and va_arg long doubles (mixed with int, double and __int128 arguments and va_copy). Each file is built by
// wavefront, clang -O0 and -O2 and gcc -O0 and -O2, and all 25 pairings, linked with clang's main, must print the
// same values; both files are checked at every tile target too.
// aligned_args_callee.c and aligned_args_caller.c are the two sides of calls with arguments whose types are aligned to more
// than 16 bytes (#6029): named and variadic, first in the argument area, after eightbytes that leave a gap and more than 255
// eightbytes into it, at eight depths of the stack, and in the callee beside locals that need more, less and as much. Every
// pairing must print the same values, and each parameter's address must be a multiple of its alignment.
// double_vector_callee.c and double_vector_caller.c are the two sides of calls with vectors of one double (#6048), named,
// variadic and in structures, unions and arrays. A pairing without gcc also returns the vector itself, which clang and
// wavefront do in xmm0 and gcc in memory.
// aligned_results_callee.c and aligned_results_caller.c are the two sides of calls whose result is in memory and of a type
// aligned to more than 16 bytes (#6043), wherever such a call can stand in an expression, at eight depths of the stack and in
// functions whose frame can't be realigned too. Every pairing must print the same values, and each result's address must be a
// multiple of its alignment.
// target_vec_abi_callee.c and target_vec_abi_caller.c are the two sides of calls to functions with __attribute__((target(...)))
// returning 32- and 64-byte vectors (#6793), directly, through function pointers, variadic, with cleanup, and always_inline;
// -DTVA_WIDE_ARGS also pairs wide vector arguments and struct-wrapped vector returns against clang.
// bool_conversion.c converts every store, ++/--, compound assignment and initializer to a _Bool object, array element,
// pointer target or bit-field to 0 or 1 (#5563, #5593).
// expr_type.c checks ordinary expression typing in _Generic controlling expressions (#5583) and __typeof__ (#5604):
// lvalue conversion, integer promotions, usual arithmetic conversions, pointer/array/function typing, casts, shifts,
// comparisons, conditionals, comma, calls, member access and string literals. declarator_types.c checks function
// definitions and prototypes returning pointers to arrays, multi-dimensional and struct arrays, static and typedef
// array returns, pointer-to-array objects and function-returning-function-pointer controls (#5594).
// types.c computes with types that have a row in the unit's table, and by the rules that are written once (#6202): enums that
// a pointer names before their bodies, typedefs' alignments, vectors, `_Atomic` pointers, `?:` and pointer steps.
// redeclare.c has names that are declared more than once at file scope (#6202, T4): what their composite type is, seen from another
// unit too, functions declared through a typedef anywhere in a list, and which of two bodies counts. scopes.c has names that blocks
// and parameter lists declare again: which declaration each use means.
// block_linkage.c has objects and functions that blocks declare: which object that is, and its type and its name behind the block.
// init_string.c and init_arith.c cover the short string initializer and constant arithmetic slices of #5578:
// brace-enclosed strings for declared and unsized arrays (file-scope, static locals, automatic, nested members and rows
// with trailing commas, and compound literals), the address of a string literal, and mixed floating/integer constant
// expressions converted only after evaluation.
// long_tokens.c has names that differ behind their 255th character only, and `#`, `##` and __FILE__ on both sides of the
// preprocessor's buffers of 256, 1,024 and 4,096 bytes and far beyond them (#5971, #6175). Names of
// 65,535 characters, whose length just fits its 16 bits, are written by wf_vl_long_names.
// long_string.c initializes character arrays from literals of more than 4,096 characters (one long literal,
// concatenated pieces, escapes, a universal character name cut by the array's end, wide), unsized, larger and
// shorter, at file scope, as locals and as struct members (#5606).
// paren_str.c initializes character arrays from string literals in parentheses (#5892), directly and by macros, nested,
// concatenated and with every prefix, at file scope, `static`, thread-local, automatic, as rows, members and compound
// literals, and from bare literals in rows of 1, 2 and 4 bytes under brace elision; at every tile target too. Its
// file-scope forms are also compiled with and without the parentheses, which must give the same object, symbol sizes
// included. Arrays of _Bool and of an enumeration take literals their own way, and bare literals of another type are
// refused (#5977).
// string_value.c completes arrays of unknown size from a string literal in the later declarators of a list and through
// typedefs (#5938), and starts character-array members, rows and elements with a subscripted literal, `"abc"[2]`, which
// is a character and not the whole string (#5939), at file scope, `static`, thread-local and automatic; at every tile
// target too.
// expr_types.c reports the size, alignment and _Generic association of expressions that are not evaluated: `++*p`,
// `_Generic(...)`, statement expressions, builtins, long chains (#6003) and operands 12 to 40 deep in one another (#6967); at every
// tile target too.
// offsetof_index.c has __builtin_offsetof with subscripts that vary (#6109), at every tile target too.
// vla_scope.c has arrays of variable length (#5560): their storage, left in every way 20,000 times, and vla_types.c variably
// modified types: sizes at run time, steps over arrays of such sizes, typedefs, casts and parameters. vla_align.c asks for more
// alignment than the stack's (#5994). All at every tile target too; what the engine leaves out is refused below.
// edge_borrow.c has loops with more floating-point values than registers and a 16-byte one among them, whose register the
// optimizer borrows on the back edge (#6100).
// declared_scope.c has variables that only their declaration defines, and labels that enter their scope behind it (#5601).
// homes_start.c has loops with more variables than registers, which one block writes together: in pairs from one constant, as
// copies, and with addresses of local arrays, and a switch on a constant among them (#5601).
// pragma_in_body.c has `#pragma STDC` and `#pragma pack` inside functions (#6124), and declarations after them (#6139), at every
// tile target too.
// omitted_init.c has `c ?: b` in floating and address initializers (#6101), at every tile target too.
// case_conditional.c has case labels with a `?:` in them (#6079), at every tile target too, where the optimizer ended the
// label at the first colon, and `c ?: b` in integer constants, which neither compiler read.
// stmt_expr_goto.c jumps out of statement expressions with values live around them (#6051), in loops, and prints how far the
// stack pointer has moved; at every tile target too. The computed gotos that the engine cannot tell apart are refused below.
// stmt_expr_jump.c breaks and continues out of statement expressions (#6253) across loops, switches, nested expressions,
// cleanups and variable-length arrays, checking values, cleanup order and stack-pointer movement; at every tile target too.
// stmt_expr_return.c returns from inside statement expressions (#6035), under every kind of statement and with every kind
// of type, and stmt_expr_live.c while other values are live around them; both check the callee-saved registers, and at
// every tile target too.
// stmt_expr_value.c ends statement expressions in statements that hold compound literals, `({ (int){7}; })` (#6020), of
// every kind of type, after statements that end in a `}` and beside live values; at every tile target too.
// always_inline.c calls always_inline functions (#5830), whose bodies are expanded where they stand: parameters and
// results of every kind of type, names the caller shares, and bodies that stay calls. always_inline_needed.c makes them C17
// inline definitions without an external one, as always_inline_c99.c's are, which have loops and early returns: those
// programs link only if every call is expanded, as do always_inline_paren.c (parenthesised/dereferenced/address-of
// calls `(f)(x)`, `(*f)(x)`, `(&f)(x)`, #6151) and always_inline_scope.c, whose bodies close blocks in the scope of the
// caller's cleanup variables and tags (#6199) and have arrays of variable length (#5560). All at every tile target.
// inline_waiting.c has C17 inline definitions that a later declaration gives an external one, among functions that wait (#6172); at every tile target too.
// dead_code.c has code that can't run (#6319) before and between code that uses the same strings, constants, static objects and
// tables, and around the ends of such code, which is longer than the buffer of micro-ops; at every tile target too. What it
// leaves in the object is checked by references/dead_code.txt.
// generic_const.c puts _Generic in constant expressions of every kind (#6052), at every tile target too; a selection whose
// result expression is no constant, or that picks nothing, is refused.
// sizeof_operand.c gives sizeof and _Alignof operands that go on after their parentheses, `sizeof (a)[i]` (#5989), in
// functions and constant expressions; at every tile target too.
// index_first.c writes subscripts with the index first, `(i + 1)[p]` (#5982), and asks their types, over every kind of
// index, pointer and element; at every tile target too.
// assign_operand.c uses assignments, compound assignments, ++ and -- on double, float, _Bool and narrow objects as operands
// (#5751), with every arithmetic right side and up to three operands waiting to their left; at every tile target too.
// list_commas.c has commas in the parentheses and subscripts, and between the `?` and `:`, of elements, arguments and declarators (#6717, #6727);
// at every tile target too.
// loop_return.c returns from loops without braces that end their function (#6715); at every tile target too.
// modifiable.c stores to, steps and addresses what looks like a value or a `const` object and is none (#6496), and has each kind of the short
// statements that go around the walk over an expression; at every tile target too.
// comma_inside.c has commas and colons in the braces and brackets of a _Generic's associations and of arguments; at every tile target too.
// init_again.c runs initializer lists again with a goto, which read what their objects have from the last time (#6323); at every tile target too.
// transparent_union.c passes pointers and numbers for parameters of a transparent union, as bind and accept have (#6261); at every tile target too.
// value_type.c uses the value of an assignment to a narrow object, and of unary +, - and ~ on a _Bool or an atomic object, in each
// context that takes one (#5741, #5839, #5853); at every tile target too.
// compound_wide.c has every compound assignment operator with a right operand wider than the object (#6060).
// deep_operand.c has assignments, steps, shifts, divisions, subscripts, struct, vector and __int128 operands with up to 12
// operands waiting to their left (#5852); at every tile target too.
// elvis_wide.c has GNU `a ?: b` with an __int128, long double, __float128 or complex `a` (#6111).
// static_int128.c has static initializers with a 128-bit operand or object (#6011).
// ternary_wide.c has `c ? a : b` with an __int128 arm and one of every other kind of arithmetic type (#6181).
// init_addr.c covers the ordinary static object/array/member address-constant slice of #5578 with real objects:
// &, *, [], ., ->, pointer casts and parentheses in combinations, parenthesized element addresses, commutative
// subscripts, cast null-free member chains and static-local forms, all compared with the runtime object addresses.
// decl_list.c covers #5609: every declarator in a mixed file-scope comma-separated list keeps its own function or
// object type and initializer, including arrays of function pointers and pointers to arrays.
// decl_phrase.c covers #5928: prototypes, typedefs, `extern` objects and inline functions with types, pointers,
// qualifiers, tags and attribute lists in every place in front of and behind the name, their types by _Generic and
// their calls; also checked at every tile target.
// type_quals.c covers #5959: `const` and `volatile` at every level of a pointer, and `signed char` and `long long` behind
// one, as _Generic sees them in declarations at every scope, parameters, members, typedefs, calls and expressions, and
// #6008: `restrict` there, and the qualifiers of a function type's parameters and result; also checked at every tile target.
// func_name.c covers the ordinary __func__, __FUNCTION__ and __PRETTY_FUNCTION__ name, const array type
// (`sizeof`, `_Alignof`, `_Generic`, `__typeof__`) and static-initializer semantics of #5561, including
// conditional address initializers, using defined non-crashing checks only.
// atomic_layout.c covers the compile-time `_Atomic` slice of #5570: `_Atomic T`, `T _Atomic` and `_Atomic(T)` in
// file-scope/static/local/typedef/parameter/struct-member/array/pointer forms, type names (`sizeof`/`_Alignof`) and
// the <stdatomic.h> typedefs have clang's x86-64 atomic size and alignment. atomic_rmw.c covers the ordinary `_Atomic`
// read-modify-write slice: `++`, `--` and compound assignment on integer, float and double objects in all declaration
// forms, members, array elements, pointer dereferences and shared globals across four pthreads, floating operands on
// integer objects, seq_cst stores, and a store-buffering litmus test that plain stores fail. atomic_paths.c reaches an
// `_Atomic` scalar of each kind by eleven kinds of expression and in inlined functions; wf_opt_atomic reads the locks from its
// object (#6229). atomic_objects.c has pointers, __int128, long double, __float128, complex numbers, structs of 1 to 40 bytes and
// unions behind _Atomic (#5754), reached the same ways, with every byte of each object printed, padding included, updates in four
// threads and objects at the end of a page; the instructions and libatomic's functions are read from its object as well.
// atomic_members.c reads members behind atomic pointers of 320 structs before and after the tables of structs and members grow.
// extra/atomic_exact_main.c has C17's results for atomic_exact.c, where clang 23's aren't. compare_exchange.c has __atomic_compare_exchange_n at every width, which writes `*expected` only when it
// fails (#6259), with operands, arguments and stepped variables that wait for its value.
// volatile_unused.c has volatile objects whose value nobody uses, in 134 functions (#6230): its main closes the objects' pages and prints every
// access of each function in order.
// narrow_call_callee.c and narrow_call_caller.c are the two sides of calls with _Bool, char and short parameters and
// results (#5557, #5669): the caller extends each such argument to 32 bits by the parameter's type and each such result
// from al or ax, direct, variadic and through pointers, in registers and on the stack. Each file is built by wavefront,
// clang -O0 and -O2 and gcc -O0 and -O2, and all 25 pairings, linked with clang's narrow_call_main.c, must print the
// same values; both files are checked at every tile target too.
// Packed enums (#6691) and a struct of them cross in both directions as well.
// vector_cast.c covers casts between a vector and an integer of its size (#6038), in both directions and with every
// kind of operand, static objects included, and `+`, `-`, unary `-`, scalar broadcasts and subscripts of __int128, long
// double and __float128 lanes. extra/vector_incdec.c, compiled by wavefront and by gcc, checks `++` and `--` on vectors,
// which clang refuses in C.
// local_vector_size.c has typedefs in functions beside others that are vectors.
// stack_args_dense.c fills the encoder's tables by calls that all have an argument on the stack.
// vector_init.c has lists whose first value is a vector, for a vector object, and vectors among the values of other lists.
// union_cast.c covers GNU C's casts to a union (#6241): every kind of member, wherever such a cast can stand. array_literal.c
// covers arrays in functions that a compound literal of their type initializes (#6192), which is GNU C too, and literal_init.c
// static objects of every kind (#6664). What clang refuses of these is refused below. array_static.c has the static arrays that a
// literal or an earlier declaration sizes, and those of complex numbers; empty_init.c has `{}` for a scalar inside an object, also
// behind an earlier value (#6388).
// vector_mul.c covers ordinary integer GCC/clang vector multiplication (#5573): signed and unsigned byte, short,
// int, long and long long lanes at 8, 16, 32 and 64 bytes, vector by vector, vector by scalar on both sides,
// compound assignment and nested expressions.
// vector_div.c covers ordinary float and double GCC/clang vector division (#5573): 8, 16, 32 and 64-byte
// vectors, vector by vector, vector by scalar on both sides, compound assignment and nested expressions; 8-byte
// divides also check MXCSR so absent lanes cannot raise FE_INVALID.
// vector_divmod.c covers ordinary integer GCC/clang vector division and remainder (#5573): signed and unsigned
// byte, short, int, long, long long lanes at 8, 16, 32 and 64 bytes, vector by vector, scalar on both sides,
// compound assignment and nested expressions, with defined-behavior inputs (nonzero divisors, no signed min/-1).
// vector_arith.c covers the rest of the supported ordinary vector arithmetic slice (#5573): integer + - * / % & | ^,
// scalar and per-lane shifts, unary - and ~, comparisons, compound assignments and scalar broadcasts at 8, 16, 32 and
// 64 bytes; float and double + - * /, unary minus, all comparisons (including signed zero, infinity and NaN) and
// comparison result types and composition at 4, 8, 16, 32 and 64 bytes, with defined operands (signed arithmetic in
// range, nonzero divisors, shift counts below the lane width).
// vector_places.c has vector_size in every place of a declaration and of a type name (#5573): objects, lists, members, parameters, results,
// typedefs and type names, at file scope and in blocks, and the scalars that may stand beside a vector. vector_large.c has vectors of
// 128, 256 and 4,096 bytes: arithmetic, casts, shuffles, calls, objects and their alignment.
// complex_to_scalar.c has complex values where a real type stands without a cast: initializers, assignments and arguments (#5573).
// baseline_isa.c covers what baseline x86-64 has no instruction for (#5981): 32-bit lane multiplication, 64-bit lane
// comparisons over every pair of 64 edge values, population counts beside live registers, and floor and ceil of edge
// values in every rounding mode, which its harness sets, so the units link with -lm.
// float128.c checks IEEE binary128 (__float128, #5600) through libgcc's soft-float routines: q/Q literals, arithmetic,
// NaN-exact comparisons, truth, conversions to and from every integer width, __int128, float, double and long double,
// compound assignment, ++/--, file-scope, static and local initializers folded in binary128, _Generic, pointers, XMM
// arguments and results (also on the stack and through va_arg), struct { __float128 } by value and calls to and from
// the clang-built harness; at every tile target too. float128_gnu.c, compiled by wavefront and by gcc, checks the
// spellings clang lacks (_Float128, the f128/F128 suffix), pasted and stringized binary128 tokens and conversions
// between __float128 and the complex types; mixing __float128 with complex arithmetic, a binary128 imaginary constant
// and _Complex __float128 must fail with a diagnostic and no object, in functions and static initializers alike.
// unwind.c (#5615) is compiled with the C++ harness unwind_main.cpp: a throw through its ordinary C frames must
// unwind to the caller's handler, and backtrace() from a callback must walk through the wavefront frames.
// returns_twice.c (#6090) has values that only a second return needs, for a function that its declaration alone says returns twice.
// request_align.c (#5571) checks `_Alignas` and `aligned` on members, typedefs, globals, static, thread-local and
// automatic objects against clang; unwind.c's uw_aligned throws and walks through a frame realigned for its local.
// Its support boundary is pinned too: each refusal (a request above 4096 or not a power of two, an over-aligned local
// in a variadic function or beside over 96 bytes of stack arguments) fails with its diagnostic and no object, and
// the largest supported cases run as clang's.
// paren_declarators.c (#5835, #5836): parenthesized declarators of members, locals and typedefs, and sizeof of a
// compound literal.
// complex.c (#5562) covers float, double and long double _Complex: SysV argument and return classes (long double
// _Complex returns in st(0) and st(1)), imaginary constants, GNU __real__/__imag__ (parts as lvalues and rvalues,
// real operands and their +0 imaginary parts, static folding and integer constant expressions), + - * / with complex
// and real operands (two complex operands multiply and divide through libgcc's __mul?c3/__div?c3 as clang -O0 does,
// Annex G infinities included), == and !=, unary operators, conversions, conditions, compound assignment and static,
// automatic and braced initializers. __STDC_NO_COMPLEX__ stays undefined; integer imaginary constants (including in
// unevaluated sizeof/_Alignof/_Generic/__typeof__ operands), _Complex or GNU __complex__/__complex with an integer
// type, imaginary constants in #if and __real__/__imag__ of pointers or aggregates are refused with a diagnostic and
// no object, while dormant macro bodies, skipped groups and stringized and unused macro arguments compile.
// predefines.c (#5611) checks the ordinary floating-point DECIMAL_DIG predefines, the long-double
// __LDBL_*/__DECIMAL_DIG__/__SIZEOF_FLOAT128__ and <float.h> LDBL_* values, types and spellings, the x86-64 target,
// atomic, integer-width and common supported predefines against clang's values, and the check below keeps the
// unsupported capability macros (redefine_extname, asm flag outputs/DWARF CFI, #embed, segment asm) absent.
// inline_linkage_a/b/c/d.c and inline_linkage.h are ordinary C99 multi-TU fixtures (#5605): a pure `inline` definition
// has no external definition and calls the external one, while `extern inline` and plain file-scope declarations make
// the definition external. They check bindings against clang, both ordinary and `--wf-opt -O2` cold/batch objects,
// batch order and headers on demand and in full, every tile target, cross-linkings, and that linking without an external
// definition fails like clang.
// always_linkage_a/b.c and always_linkage.h are the same with always_inline (#6080): every direct call has the body of its
// own unit, an address is the external definition's, a declaration behind the calls makes one, and a function that nobody
// defines needs none. Objects of clang, buster-cc and buster-opt -O2 are linked in every pairing.
// attr_cleanup.c (#5572) runs cleanup(fn) on every way out of a scope (closing brace, return of each value class,
// break, continue, goto both ways, switch, do-while) and attr_init.c checks constructor/destructor priorities,
// section(...) objects walked through __start_/__stop_, integer mode(...) typedefs and an ifunc; both at every tile
// target too.
// attr_place.c (#6176) has attributes behind a declarator's `*`, in its parentheses and in front of later declarators, own_align.c
// (#6063) `_Alignof` of objects and members with an alignment of their own.
// auto_type.c covers GNU __auto_type (#5576): objects at file scope, in blocks and in for-init clauses take their
// initializer's type after lvalue, array and function conversions, statement-expression initializers and the
// temporaries of a type-generic MAX macro and block-local arrays in a statement expression's last expression
// included, at every tile target too. A declaration without a name and an
// initializer, a braced, void or bit-field initializer, or a pointer declarator is refused with a diagnostic and no
// object.
// limits.c (#5607) has C17 5.2.4.1's limits: 127 parameters and arguments of ten types between our code and clang's, in a prototype,
// an old-style definition and `...`, a macro with 127 parameters, 63 struct definitions inside one another, and 12 pointers, arrays
// and functions in a declarator. wf_vl_limits has the last sizes that are taken and the first that aren't.
static const WfVlUnit wf_vl_units[] = {
    { "always_inline", true },
    { "always_inline_c99", true },
    { "always_inline_needed", true },
    { "always_inline_paren", true },
    { "always_inline_scope", true },
    { "addr_const", false },
    { "agg_copy", true },
    { "anon_member", false },
    { "array_literal", true },
    { "array_static", true },
    { "array_param", true },
    { "array_typedef_ptr", false },
    { "asm_atomics", true },
    { "asm_lea", true },
    { "asm_multi", true },
    { "assign_operand", true },
    { "attr_cleanup", true },
    { "attr_front", true },
    { "attr_init", true },
    { "attr_place", true },
    { "atomic_128", true },
    { "atomic_family", true },
    { "sync_builtins", true },
    { "atomic_layout", true },
    { "atomic_members", true },
    { "atomic_builtin_args", false },
    { "atomic_objects", true },
    { "atomic_paths", false },
    { "atomic_rmw", false },
    { "compare_exchange", false },
    { "stdatomic_c11", true },
    { "auto_type", true },
    { "baseline_isa", true },
    { "bitfield_bounds", true },
    { "block_extern", true },
    { "bitfield_neighbours", true },
    { "bitfield_cond", true },
    { "bitfield_promote", true },
    { "bool_conversion", false },
    { "builtins", false },
    { "builtin_convert", true },
    { "overflow", true },
    { "one_reader", true },
    { "own_align", true },
    { "builtin_types", true },
    { "later_types", true },
    { "library_builtins", true },
    { "brace_depth", true },
    { "enum_scope", true },
    { "enum_type", true },
    { "call_abi", true },
    { "call_conversion", true },
    { "callee_save", true },
    { "case_conditional", true },
    { "case_range", false },
    { "comma_inside", true },
    { "complex", true },
    { "complex_to_scalar", true },
    { "complex_fold", true },
    { "const_arith", true },
    { "const_fold", true },
    { "const_ptr", true },
    { "const_ptr_addr", true },
    { "const_contexts", true },
    { "const_values", true },
    { "char_const", true },
    { "char_const_crlf", true },
    { "char_residual", true },
    { "cl_elide", true },
    { "compact_encode", true },
    { "compound_wide", false },
    { "cond", false },
    { "dead_code", true },
    { "decl_list", true },
    { "decl_phrase", true },
    { "counter_args", true },
    { "counter_if", true },
    { "def_burst", true },
    { "def_burst_crlf", true },
    { "declarator_types", true },
    { "declared_scope", false },
    { "deep_operand", true },
    { "deep_pointers", true },
    { "deferred_asm_asc", true },
    { "deferred_asm_desc", false },
    { "dense", true },
    { "digraph", true },
    { "directive_name", true },
    { "directive_text", true },
    { "edge_borrow", false },
    { "fenv_compare", true },
    { "elide", true },
    { "elvis_wide", false },
    { "empty_asm", true },
    { "esc_range", false },
    { "expr_depth", true },
    { "expr_type", true },
    { "expr_types", true },
    { "float128", true },
    { "float_init", true },
    { "float_once", true },
    { "fn_declarators", true },
    { "fn_designator", true },
    { "fn_typedef", true },
    { "fnptr_result", true },
    { "half_float_fn_type", false },
    { "fn_typedef_decl", true },
    { "fold64", true },
    { "fold_reloc", true },
    { "for_scope", true },
    { "func_name", true },
    { "function_name_sum", true },
    { "function_step", true },
    { "function_truth", true },
    { "generic_arms", true },
    { "generic_const", true },
    { "gnu_field_designator", false },
    { "gnu_asm", true },
    { "gnu_va_comma", true },
    { "homes_start", false },
    { "hide_chain", true },
    { "high_fn_arg", false },
    { "holes", false },
    { "i128_array", true },
    { "if_depth", false },
    { "index_first", true },
    { "inline_waiting", true },
    { "init_addr", true },
    { "empty_init", true },
    { "open_array_len", true },
    { "init_again", true },
    { "init_arith", true },
    { "init_none", true },
    { "init_outer", true },
    { "init_places", true },
    { "init_range_struct", true },
    { "init_string", true },
    { "init_str_reuse", true },
    { "init_variables", true },
    { "init_walk", true },
    { "kr_call", true },
    { "label_table", true },
    { "label_diff", true },
    { "late_type", true },
    { "lazy_member", true },
    { "limits", true },
    { "limits_held", true },
    { "line", true },
    { "line_marker", true },
    { "literal_init", true },
    { "literal_place", true },
    { "lit_prefix", true },
    { "list_commas", true },
    { "literals", false },
    { "local_init", true },
    { "local_sizeof", true },
    { "local_vector_size", true },
    { "loop_return", true },
    { "long_double", true },
    { "long_double_conv", true },
    { "long_string", false },
    { "long_tokens", true },
    { "macro_nest", true },
    { "math_rel", true },
    { "math_rel_atomic", true },
    { "many_waiting", true },
    { "kept_sizes", true },
    { "memb_sat", false },
    { "nan_fold", true },
    { "narrow_cast", true },
    { "nested_regs", true },
    { "numeric_literals", true },
    { "offsetof_index", true },
    { "omitted_init", true },
    { "overloadable", true },
    { "packed_bitfield", false },
    { "paren_depth", true },
    { "paren_str", true },
    { "pointee_addr", true },
    { "pointer_params", false },
    { "pp_called_results", true },
    { "pp_empty_operand", true },
    { "pp_grow", true },
    { "pp_hidden_time", true },
    { "pp_late", true },
    { "pp_made_names", true },
    { "pp_cut_call", true },
    { "pp_moved_ends", true },
    { "pp_nested_change", true },
    { "pp_open_call", true },
    { "pp_order", true },
    { "pp_read_again", true },
    { "pp_replaced", true },
    { "pp_runs", true },
    { "pp_spill", false },
    { "pp_tmpl", true },
    { "pp_unused_counter", true },
    { "pp_waiting_operand", true },
    { "pragma_in_body", true },
    { "pragma_op", true },
    { "pragma_pack_body", false },
    { "predefines", false },
    { "prefetch", false },
    { "prototypes", true },
    { "prototypes_gnu", true },
    { "builtin_args", false },
    { "paren_declarators", false },
    { "record_layout", true },
    { "redeclare", true },
    { "list_names", true },
    { "read_again", true },
    { "unread_operands", true },
    { "hidden_scopes", true },
    { "later_tags", true },
    { "request_align", false },
    { "returns_twice", true },
    { "return_bounds", false },
    { "return_expressions", false },
    { "scalar_excess", true },
    { "block_linkage", true },
    { "scopes", true },
    { "sizeof_operand", true },
    { "spell_batch", true },
    { "splice_skip", true },
    { "splice_skip_crlf", true },
    { "splice_skip_blank", true },
    { "open_array", true },
    { "open_array_types", true },
    { "open_string", true },
    { "open_string_crlf", true },
    { "open_string_blank", true },
    { "dollar_names", true },
    { "condition_groups", true },
    { "constant_arm", false },
    { "operand_blanks", true },
    { "pp_number", true },
    { "splice_comment", true },
    { "splice_comment_crlf", true },
    { "splice_comment_blank", true },
    { "splice_digraph", true },
    { "splice_digraph_crlf", true },
    { "splice_digraph_blank", true },
    { "splice_escape", true },
    { "splice_escape_crlf", true },
    { "splice_escape_blank", true },
    { "splice_stringize", true },
    { "splice_stringize_crlf", true },
    { "splice_stringize_blank", true },
    { "hash_line", true },
    { "hash_line_crlf", true },
    { "hash_line_blank", true },
    { "members", true },
    { "modifiable", true },
    { "nested_room", true },
    { "specifiers", true },
    { "splice_token", true },
    { "splice_token_crlf", true },
    { "splice_token_blank", true },
    { "stack_args_dense", true },
    { "static_int128", false },
    { "static_linkage", true },
    { "static_lit", true },
    { "stmt_expr_goto", true },
    { "stmt_expr_jump", true },
    { "stmt_expr_live", true },
    { "stmt_expr_return", true },
    { "stmt_expr_value", true },
    { "param_align", true },
    { "str_address", true },
    { "str_char", false },
    { "str_int", false },
    { "str_lit", false },
    { "str_prefix", false },
    { "str_subscript", true },
    { "stray", true },
    { "stream_depth", true },
    { "stream_self", true },
    { "string_value", true },
    { "stringize_escape", true },
    { "switch_i128", true },
    { "switch_table", true },
    { "syscalls", true },
    { "sysv_deep_abi", true },
    { "sysv_packed_abi", true },
    { "t1l_pp", true },
    { "tag_scope", true },
    { "tgmath_ctrl", true },
    { "ternary_wide", false },
    { "tiles", true },
    { "tls_addr", true },
    { "tls_label", true },
    { "transparent_union", true },
    { "two_phase", true },
    { "type_quals", true },
    { "union_cast", true },
    { "types", true },
    { "ucn", false },
    { "uint_fold", false },
    { "unity", true },
    { "unity_grow", false },
    { "va_opt", true },
    { "va_comma_raw", true },
    { "value_type", true },
    { "vector_arith", true },
    { "vector_cast", true },
    { "vector_init", true },
    { "vector_div", true },
    { "vector_divmod", true },
    { "vector_large", true },
    { "vector_mul", true },
    { "vector_places", true },
    { "x86_builtins", true },
    { "wide", false },
    { "zero_fill", true },
    { "aligned_compound", true },
    { "vla_align", true },
    { "vla_scope", true },
    { "vla_types", true },
    { "volatile_unused", true },
};

// ---------------------------------------------------------------------------
// 2. Jobs and paths
// ---------------------------------------------------------------------------

#define BUSTER_WF_VL_FIRST_TILE 16u
#define BUSTER_WF_VL_TILES 65u

// The suite's temporary directory. A job's own, fx->out, is inside it.
static char wf_vl_shared_dir[PATH_MAX];

typedef void WfVlJob(WfFx* fx, uint32_t index);

typedef struct WfVlBoard WfVlBoard;
struct WfVlBoard
{
    uint32_t next;
    // By job: its failures and 1, or 0 where it didn't end.
    uint32_t done[];
};

// A path in one of 16 buffers used in turn.
__attribute__((format(printf, 1, 2))) static const char* wf_vl_path(const char* format, ...)
{
    static char paths[16][BUSTER_WF_FX_PATH];
    static uint32_t next;
    char* const path = paths[next % 16u];
    next += 1u;
    va_list args;
    va_start(args, format);
    vsnprintf(path, BUSTER_WF_FX_PATH, format, args);
    va_end(args);
    return path;
}

// A file of src/samples/compiler/values, and one that the suite's jobs share.
#define BUSTER_WF_VL_SOURCE(fx, format, ...) wf_vl_path("%s/src/samples/compiler/values/" format, (fx)->repo __VA_OPT__(, ) __VA_ARGS__)
#define BUSTER_WF_VL_SHARED(format, ...) wf_vl_path("%s/" format, wf_vl_shared_dir __VA_OPT__(, ) __VA_ARGS__)

// Runs COUNT jobs in a process for each CPU, each job in a directory of its own, and prints their messages in order.
static void wf_vl_run(WfFx* fx, const char* stage, uint32_t count, WfVlJob* job)
{
    const size_t size = sizeof(WfVlBoard) + count * sizeof(uint32_t);
    WfVlBoard* const board = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    const uint32_t workers = sched_getaffinity(0, sizeof(cpus), &cpus) == 0 ? (uint32_t)CPU_COUNT(&cpus) : 4u;
    pid_t pids[CPU_SETSIZE];
    if (wf_fx_need(fx, board != MAP_FAILED ? 0 : 1, "the jobs' board"))
    {
        fflush(stdout);
        for (uint32_t w = 0u; w < workers; w += 1u)
        {
            pids[w] = wf_fork_worker();
            if (pids[w] == 0)
            {
                for (uint32_t i = __atomic_fetch_add(&board->next, 1u, __ATOMIC_RELAXED); i < count; i = __atomic_fetch_add(&board->next, 1u, __ATOMIC_RELAXED))
                {
                    WfFx own = *fx;
                    own.bad = 0u;
                    snprintf(own.out, sizeof(own.out), "%.3900s/%s-%u", wf_vl_shared_dir, stage, i);
                    wf_fx_out(&own, own.log, "log.txt");
                    const int out = open(BUSTER_WF_VL_SHARED("%s-%u.txt", stage, i), O_WRONLY | O_CREAT | O_TRUNC, 0644);
                    if (out >= 0 && dup2(out, STDOUT_FILENO) >= 0 && mkdir(own.out, 0755) == 0)
                    {
                        job(&own, i);
                        fflush(stdout);
                        board->done[i] = own.bad + 1u;
                    }
                    if (out >= 0)
                    {
                        close(out);
                    }
                }
                _exit(0);
            }
        }
        for (uint32_t w = 0u; w < workers; w += 1u)
        {
            (void)wf_wait_proc(pids[w]);
        }
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            wf_fx_print_file(BUSTER_WF_VL_SHARED("%s-%u.txt", stage, i));
            if (board->done[i] == 0u)
            {
                wf_fx_fail(fx, "%s job %u did not end", stage, i);
            }
            else
            {
                fx->bad += board->done[i] - 1u;
            }
        }
        munmap(board, size);
    }
}

// The length of the unit's name without its _crlf or _blank, which names a copy that the suite writes.
static size_t wf_vl_stem(const char* name)
{
    const size_t n = strlen(name);
    const bool crlf = n > 5u && strcmp(name + n - 5u, "_crlf") == 0;
    const bool blank = n > 6u && strcmp(name + n - 6u, "_blank") == 0;
    return n - (crlf ? 5u : (blank ? 6u : 0u));
}

// For the batch suite: all value units that are files, in one process, where each is a neighbour of the others: in this order, backwards
// and shuffled, with the headers on demand and in full (buster-wf --check-batch).
static void wf_vl_one_batch(WfFx* fx)
{
    static char sources[BUSTER_WF_FX_COUNT(wf_vl_units)][BUSTER_WF_FX_PATH];
    const char* argv[BUSTER_WF_FX_COUNT(wf_vl_units) + 5u] = { fx->extra, "--check-batch", "-w", "-c" };
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_vl_units); i += 1u)
    {
        const char* const name = wf_vl_units[i].name;
        if (wf_vl_stem(name) == strlen(name))
        {
            snprintf(sources[count], sizeof(sources[count]), "%s/src/samples/compiler/values/%s.c", fx->repo, name);
            argv[4u + count] = sources[count];
            count += 1u;
        }
    }
    const bool ran = wf_fx_need(fx, wf_run_proc((char* const*)argv, NULL, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "the value units as one batch");
    printf("batch of all value units: %u failures over %u units\n", ran ? 0u : 1u, count);
}

// Where the unit's source is: with CR LF line ends, or blanks behind its splices' backslashes, it was written to the shared directory.
static const char* wf_vl_unit_source(const WfFx* fx, const char* name)
{
    return wf_vl_stem(name) != strlen(name) ? BUSTER_WF_VL_SHARED("%s.c", name) : BUSTER_WF_VL_SOURCE(fx, "%s.c", name);
}

// ---------------------------------------------------------------------------
// 3. Texts, programs and objects
// ---------------------------------------------------------------------------

// Whether a line of the text matches the extended regular expression.
static bool wf_vl_matches(const char* text, const char* pattern)
{
    regex_t regex;
    if (regcomp(&regex, pattern, REG_EXTENDED | REG_NOSUB | REG_NEWLINE) != 0)
    {
        // A wrong pattern would match nothing, which some checks want: the job dies instead, which is a failure.
        fprintf(stderr, "wf_gates --fixture values: wrong pattern: %s\n", pattern);
        abort();
    }
    const bool found = regexec(&regex, text, 0u, NULL, 0) == 0;
    regfree(&regex);
    return found;
}

// The whole file, NUL-terminated, to be freed; NULL where it can't be read.
static char* wf_vl_read(const char* path)
{
    char* text = NULL;
    struct stat st;
    const int fd = open(path, O_RDONLY);
    if (fd >= 0 && fstat(fd, &st) == 0)
    {
        text = malloc((size_t)st.st_size + 1u);
        size_t n = 0u;
        ssize_t got = 1;
        while (text != NULL && got > 0 && n < (size_t)st.st_size)
        {
            got = read(fd, text + n, (size_t)st.st_size - n);
            n += got > 0 ? (size_t)got : 0u;
        }
        if (text != NULL)
        {
            text[n] = '\0';
        }
    }
    if (fd >= 0)
    {
        close(fd);
    }
    return text;
}

static bool wf_vl_log_matches(const WfFx* fx, const char* pattern)
{
    char* const text = wf_vl_read(fx->log);
    const bool found = text != NULL && wf_vl_matches(text, pattern);
    free(text);
    return found;
}

// Runs both programs: they must exit 0 and print the same, which must be EXPECTED where that isn't NULL. WANT_TEXT gets the
// reference's output, where it isn't NULL.
static void wf_vl_same_programs(WfFx* fx, const char* what, const char* want_exe, const char* got_exe, const char* expected, const char* want_text)
{
    char want[BUSTER_WF_FX_PATH], got[BUSTER_WF_FX_PATH];
    int want_rc;
    int got_rc;
    snprintf(want, sizeof(want), "%s", want_text != NULL ? want_text : wf_dr_at(fx, "want.txt"));
    wf_fx_out(fx, got, "got.txt");
    if (!wf_fx_programs_agree(want_exe, want, &want_rc, got_exe, got, &got_rc))
    {
        wf_fx_fail(fx, "%s: the program exits %d and the reference %d, not both 0, or they differ. Lines, reference first:", what, got_rc, want_rc);
        FILE* const a = fopen(want, "r");
        FILE* const b = fopen(got, "r");
        uint32_t shown = 0u;
        bool more = a != NULL && b != NULL;
        while (more && shown < 10u)
        {
            char left[1024] = "";
            char right[1024] = "";
            const bool has_left = fgets(left, sizeof(left), a) != NULL;
            const bool has_right = fgets(right, sizeof(right), b) != NULL;
            more = has_left || has_right;
            if (more && strcmp(left, right) != 0)
            {
                printf("< %s%s> %s%s", left, strchr(left, '\n') != NULL ? "" : "\n", right, strchr(right, '\n') != NULL ? "" : "\n");
                shown += 1u;
            }
        }
        if (a != NULL)
        {
            fclose(a);
        }
        if (b != NULL)
        {
            fclose(b);
        }
    }
    else if (expected != NULL)
    {
        char* const text = wf_vl_read(got);
        if (text == NULL || strcmp(text, expected) != 0)
        {
            wf_fx_fail(fx, "%s: the program prints %s, not %s", what, text != NULL ? text : "nothing", expected);
        }
        free(text);
    }
}

// The program must exit 0 and print EXPECTED: for what clang is no reference of.
static void wf_vl_prints(WfFx* fx, const char* what, const char* exe, const char* expected)
{
    const char* const out = wf_dr_at(fx, "printed.txt");
    const int rc = BUSTER_WF_FX_RUN(NULL, out, exe);
    char* const text = wf_vl_read(out);
    if (rc != 0 || text == NULL || strcmp(text, expected) != 0)
    {
        wf_fx_fail(fx, "%s: exit %d and [%s], not [%s]", what, rc, text != NULL ? text : "", expected);
    }
    free(text);
}

static void wf_vl_same_object(WfFx* fx, const char* what, const char* want, const char* got)
{
    if (!wf_files_equal(want, got))
    {
        wf_fx_fail(fx, "%s gives another object", what);
    }
}

static bool wf_vl_holds_line(const WfFxLines* lines, const char* text)
{
    return lines->count > 0u && bsearch(&text, lines->line, lines->count, sizeof(*lines->line), wf_cmp_strptr) != NULL;
}

// The object's symbols must have the kinds that the text lists, NAME:KIND at spaces: nm's letters (lower case where local), or -
// for a name that isn't in the table.
static void wf_vl_need_symbols(WfFx* fx, const char* what, const char* object, const char* wanted)
{
    WfFxLines kinds = wf_fx_view(object, WF_FX_KINDS);
    char list[2048];
    snprintf(list, sizeof(list), "%s", wanted);
    if (!kinds.ok)
    {
        wf_fx_fail(fx, "%s: no object to read", what);
    }
    for (char* item = strtok(list, " "); item != NULL && kinds.ok; item = strtok(NULL, " "))
    {
        char* const colon = strchr(item, ':');
        const char want = colon[1];
        char got = '-';
        *colon = '\0';
        const size_t n = strlen(item);
        for (uint32_t i = 0u; i < kinds.count; i += 1u)
        {
            if (strncmp(kinds.line[i], item, n) == 0 && kinds.line[i][n] == ' ')
            {
                got = kinds.line[i][n + 1u];
            }
        }
        if (got != want)
        {
            wf_fx_fail(fx, "%s: %s is %c, not %c", what, item, got, want);
        }
    }
    wf_fx_free(&kinds);
}

// ---------------------------------------------------------------------------
// 4. Refusals
// ---------------------------------------------------------------------------

typedef struct WfVlRow WfVlRow;
struct WfVlRow
{
    const char* text;
    // Must be in the refusal's messages, besides the group's pattern.
    const char* message;
    // A valid neighbour: it must compile.
    bool compiles;
};

typedef enum WfVlClang WfVlClang;
enum WfVlClang
{
    WF_VL_CLANG_AGREES,  // refuses what must be refused and compiles the rest
    WF_VL_CLANG_ACCEPTS, // compiles every row: the refusals are the engine's limits
    WF_VL_CLANG_UNASKED,
};

// Each row is a unit: PREFIX, its text and SUFFIX (a newline where NULL). buster-cc must refuse it with a message that matches
// PATTERN and not NOT, and leave no object. A row that compiles must leave an object, and DEFINES in it.
typedef struct WfVlGroup WfVlGroup;
struct WfVlGroup
{
    const char* name;
    const WfVlRow* rows;
    uint32_t count;
    WfVlClang clang;
    const char* pattern;
    const char* not;
    const char* prefix;
    const char* suffix;
    const char* standard;
    const char* defines;
    // In seconds, or 0 for BUSTER_WF_FX_TIMEOUT.
    uint32_t limit;
    // The optimizer refuses each function before it comes to the error, so --opt-strict isn't asked.
    bool unoptimized;
};

// Where C asks for an integer constant expression. A name in an operand that is not evaluated doesn't count.
static const WfVlRow wf_vl_not_constant[] = {
    { "enum { V = n };", "'n'", false },
    { "enum { V = missing };", "undeclared identifier 'missing'", false },
    { "enum { V = 1 + n * 0 };", "'n'", false },
    { "enum { V = n ? 1 : 2 };", "'n'", false },
    { "enum { V = 1 ? n : 2 };", "'n'", false },
    { "enum { V = 1 && n };", "'n'", false },
    { "enum { V = 0 ?: n };", "'n'", false },
    { "enum { V = (0 && n) + (1 || n) + (1 ? 3 : n) + (0 ? n : 4) + (5 ?: n) + sizeof(n) };", NULL, true },
    { "int a[n];", "'n'", false },
    { "int a[missing];", "undeclared identifier 'missing'", false },
    { "int a[2][n + 1];", "'n'", false },
    { "extern int a[n];", "'n'", false },
    { "typedef int T[n];", "'n'", false },
    { "int (*p)[n];", "'n'", false },
    { "int v = sizeof(int[n]);", "the size of a variably modified type is not a constant expression", false },
    // An error in a body that is read for the initializer, whose first reading is taken back.
    { "struct B { _Alignas(n) char c; }; int v = sizeof(struct B) + 1;", "'n'", false },
    { "int v = 2 + sizeof(enum { A = 4 / n });", "'n'", false },
    { "int f(int ()(int)); int v = 1 + _Generic(&f, int (*)(int): 1, default: 2);", NULL, false },
    { "int a[1 || n];", NULL, true },
    { "struct S { int a[n]; } s;", "'n'", false },
    { "struct S { int x : n + 1; } s;", "'n'", false },
    { "int a[4] = {[n] = 1};", "'n'", false },
    { "int a[4] = {[0 ... n] = 1};", "'n'", false },
    { "int v = __builtin_offsetof(struct { int a[4]; }, a[n]);", "'n'", false },
    { "_Static_assert(n == 0, \"\");", "'n'", false },
    { "_Alignas(n + 8) int v;", "'n'", false },
    { "int v __attribute__((aligned(n + 8)));", "'n'", false },
    { "_Alignas(*&n) int v;", "'n'", false },
    { "int f(int i) { switch (i) { case n: return 1; } return 0; }", "'n'", false },
    { "int f(int i) { switch (i) { case 1 ... n: return 1; } return 0; }", "'n'", false },
    { "int f(int i) { enum { V = i }; return V; }", "'i'", false },
    { "int f(int i) { struct { int x : i; } s; return sizeof s; }", "'i'", false },
    { "int f(int i) { static int a[i]; return sizeof a; }", "automatic storage duration", false },
    { "int f(int i) { int a[4] = {[i] = 1}; return a[0]; }", "'i'", false },
    { "int f(int i) { int a[missing]; return i; }", "undeclared identifier 'missing'", false },
    { "enum { V = 1 || missing };", "undeclared identifier 'missing'", false },
    { "enum { V = 0 && missing };", "undeclared identifier 'missing'", false },
    { "enum { V = 1 ? 3 : missing };", "undeclared identifier 'missing'", false },
    { "enum { V = 5 ?: missing };", "undeclared identifier 'missing'", false },
    { "enum { V = 1 || (n + missing) };", "undeclared identifier 'missing'", false },
    { "int a[1 || missing];", "undeclared identifier 'missing'", false },
    { "struct S { int a[1 || missing]; } s;", "undeclared identifier 'missing'", false },
    { "_Static_assert(1 || missing, \"\");", "undeclared identifier 'missing'", false },
    { "int f(int i) { switch (i) { case 1 || missing: return 1; } return 0; }", "undeclared identifier 'missing'", false },
    { "int f(int i) { int a[1 || missing]; return i; }", "undeclared identifier 'missing'", false },
    { "unsigned long f(int i) { return __builtin_offsetof(struct { int a[4]; }, a[i || missing]); }", "undeclared identifier 'missing'", false },
    { "unsigned long f(int i) { return __builtin_offsetof(struct { int a[4]; }, a[1 || missing]); }", "undeclared identifier 'missing'", false },
    { "int f(int i) { switch (i) { case 1 || i: return 1; } return sizeof(int[1 || i]); }", NULL, true },
    { "int f(int n, int a[n], int b[static 2], int c[*]); int g(int m, int a[m]) { return a[0]; }", NULL, true },
};

// An object that is const has a value for clang, and for the engine (#6202); gcc refuses these.
static const WfVlRow wf_vl_const_object[] = {
    { "enum { V = k };", NULL, true },
    { "int a[k];", NULL, true },
    { "struct S { int a[k]; } s;", NULL, true },
    { "int f(int i) { switch (i) { case k: return 1; } return 0; }", NULL, true },
};

// A definition with an empty list, which clang compares with nothing behind it. gcc and C17 6.7.6.3p15 have it take no parameters, but gcc
// forgets that where `()` declares the function as well.
static const WfVlRow wf_vl_no_parameters[] = {
    { "int f() { return 0; } int f(int);", NULL, false },
    { "int f() { return 0; } int f(double);", NULL, false },
    { "static int f() { return 0; } static int f(int); int g(void) { return f(1); }", NULL, false },
    { "static inline int f() { return 0; } static inline int f(int);", NULL, false },
    { "double f() { return 0; } double f(int);", NULL, false },
    { "struct S { int a[9]; } f() { return (struct S){ { 0 } }; } struct S f(int);", NULL, false },
    { "int (*f())(int) { return 0; } int (*f(int))(int);", NULL, false },
    { "typedef int F(int); int f() { return 0; } F f;", NULL, false },
    { "int f() { return 0; } int f(void); int f(); int f(void);", NULL, true },
    { "double f() { return 0; } double f(void); int g(void) { return f(); }", NULL, true },
    { "int f() { return 0; } int f(); int f(int);", NULL, true },
    { "double f() { return 0; } double f(); double f(int);", NULL, true },
    { "int f(); int f() { return 0; } int f(int);", NULL, true },
    { "int f() { return 0; } int g(void) { return f(1) + f(); }", NULL, true },
    { "int g(void) { int h(); return 1; } int f() { return 0; } int f(int);", NULL, false },
};

// A function with 1,792 tags uses a struct whose list has 112 more and needs another such struct, and so on. The names of each are hidden while
// the next one is read (wf_hide_scopes): the last chain that has room, and one more.
// Prototypes without an array wait for that, and the bodies of the unit's own structures don't (wf_is_own_text_cold).
static const WfVlRow wf_vl_hidden_scopes[] = {
    { "Z(1, 0) Z(2, 1) Z(3, 2) Z(4, 3) Z(5, 4) Z(6, 5) Z(7, 6) Z(8, 7) Z(9, 8) Z(10, 9) Z(11, 10) Z(12, 11) Z(13, 12) Z(14, 13) Z(15, 14) Z(16, 15) Z(17, 16) Z(18, 17) Z(19, 18) Z(20, 19) Z(21, 20)\nint f(void) { TAGS return sizeof(struct Z21); }", NULL, true },
    { "Y(1, 0) Y(2, 1) Y(3, 2) Y(4, 3) Y(5, 4) Y(6, 5) Y(7, 6) Y(8, 7) Y(9, 8) Y(10, 9) Y(11, 10) Y(12, 11) Y(13, 12) Y(14, 13) Y(15, 14) Y(16, 15) Y(17, 16) Y(18, 17) Y(19, 18) Y(20, 19)\nint f(void) { TAGS return sizeof(__typeof__(Y20) *); }", NULL, true },
    { "Y(1, 0) Y(2, 1) Y(3, 2) Y(4, 3) Y(5, 4) Y(6, 5) Y(7, 6) Y(8, 7) Y(9, 8) Y(10, 9) Y(11, 10) Y(12, 11) Y(13, 12) Y(14, 13) Y(15, 14) Y(16, 15) Y(17, 16) Y(18, 17) Y(19, 18) Y(20, 19) Y(21, 20) Y(22, 21) Y(23, 22) Y(24, 23) Y(25, 24) Y(26, 25) Y(27, 26) Y(28, 27) Y(29, 28) Y(30, 29) Y(31, 30) Y(32, 31) Y(33, 32) Y(34, 33) Y(35, 34) Y(36, 35) Y(37, 36) Y(38, 37) Y(39, 38) Y(40, 39) Y(41, 40)\nstruct S { int (*f)(__typeof__(Y41) *); };\nint f(void) { TAGS return sizeof(__typeof__(Y41) *); }", NULL, false },
};

// The most subscripts that vary in one __builtin_offsetof, whose value offsetof_index.c checks, and one more.
static const WfVlRow wf_vl_offsetof_indexes[] = {
    { "unsigned long f(int n) { return __builtin_offsetof(T, s[n][n][n][n][n][n][n].m[n][1]); }", NULL, true },
    { "unsigned long f(int n) { return __builtin_offsetof(T, s[n][n][n][n][n][n][n].m[n][n]); }", NULL, false },
};

static const WfVlRow wf_vl_deep_constant[] = {
    { "enum { V = OR_64(OR_64(5)) };", NULL, true },
    { "enum { V = 0 ?: OR_64(OR_64(5)) };", NULL, true },
    { "enum { V = 1 + (OR_64(OR_64(5))) };", NULL, true },
    { "enum { V = OR_256(OR_256(5)) };", NULL, false },
    { "enum { V = OR_256(0 ? 1 : OR_256(5)) };", NULL, false },
    { "enum { V = !NOT_64(NOT_64(NOT_64(NOT_64(5)))) };", NULL, true },
    { "enum { V = !NOT_256(NOT_256(NOT_256(NOT_256(5)))) };", NULL, false },
    { "enum { V = (int)NOT_256(NOT_256(NOT_256(NOT_256(5)))) };", NULL, false },
    { "int f(int i) { switch (i) { case 0 ?: OR_256(OR_256(5)): return 1; } return 0; }", NULL, false },
};

// Constants in the sizes of types in constants, each with a reader of its own on the thread's stack (#6967): the last that fits, one more, and
// many more. 100 of them were a crash.
static const WfVlRow wf_vl_deep_types[] = {
    { "int a = SAME_16(SAME_16(SAME_16(1)));", NULL, true },
    { "int a = SAME(SAME_16(SAME_16(SAME_16(1))));", NULL, false },
    { "int f(void) { return sizeof(char[SAME_16(SAME_16(SAME_16(SAME_16(SAME_16(SAME_16(SAME_16(1))))))) + 1]); }", NULL, false },
};

static const WfVlRow wf_vl_deep_initializer[] = {
    { "int* p = OR_256(OR_64(OR_64(OR_64(OR_16(OR_16(OR_16(OR_4(OR_4(OR_4(0 ?: 0 ?: 0 ?: a))))))))));", NULL, true },
    { "int* p = OR_256(OR_256(a));", NULL, false },
    { "long v = OR_256(OR_256((long)a));", NULL, false },
    { "int* p = 1 ? OR_256(OR_256(a)) : 0;", NULL, false },
    { "double p = 1.0 + (OR_256(OR_64(OR_64(OR_64(OR_16(OR_16(OR_16(OR_4(OR_4(OR_4(0 ?: 0 ?: 0 ?: 2.5)))))))))));", NULL, true },
    { "double p = OR_256(OR_256(2.5));", NULL, false },
    { "double p = 1.0 + (1.0 + (OR_256(OR_64(OR_64(OR_64(OR_16(OR_16(OR_16(OR_4(OR_4(OR_4(0 ?: 0 ?: 0 ?: 2.5))))))))))));", NULL, false },
    { "int v = OR_256(OR_256(2.5));", NULL, false },
};

static const WfVlRow wf_vl_computed_goto[] = {
    { "int f(int i) { void* t[2] = {&&in, &&out}; int r = id(1) + ({ goto *t[i]; in: 3; }); return r; out: return 9; }", NULL, false },
    { "int f(int i) { return id(1) + ({ int k = id(2) + ({ goto *(i ? &&a : &&b); a: 3; }); b: k; }); }", NULL, false },
    { "int f(int i) { return id(1) + ({ goto *(i ? &&a : &&b); a: i = 3; b: i; }); }", NULL, true },
    { "int f(int i) { int r = id(1) + ({ goto *(i ? &&a : &&b); 3; }); a: return r; b: return 9; }", NULL, true },
    { "int f(int i) { void* t[2] = {&&in, &&out}; int r = ({ goto *t[i]; in: 3; }); return r; out: return 9; }", NULL, true },
    { "enum { A, B }; int f(int i) { void* p = &&out; int r = id(1) + ({ switch (i) { case 0 ? A : B: goto *p; } 3; }); return r; out: return 9; }", NULL, true },
};

// Variably modified types where C has none, and jumps into their scopes (#5560).
static const WfVlRow wf_vl_variable_array[] = {
    { "void f(int n) { int a[n] = {1}; }", "cannot be initialized", false },
    { "void f(int n) { static int a[n]; }", "automatic storage duration", false },
    { "void f(int n) { static _Thread_local int a[n]; }", "automatic storage duration", false },
    { "void f(int n) { extern int (*p)[n]; }", "no linkage", false },
    { "void f(int n) { goto l; int a[n]; l:; a[0] = 1; }", "a jump into the scope", false },
    { "void f(int n) { goto l; int (*p)[n]; l:; }", "a jump into the scope", false },
    { "void f(int n) { goto l; typedef int T[n]; l:; }", "a jump into the scope", false },
    { "void f(int n) { if (n > 3) goto l; for (int a[n], i = 0; i < 2; i++) { l: a[0] = i; } }", "a jump into the scope", false },
    { "void f(int n) { for (int a[n], i = 0; i < 2; i++) if (n) a[0] = i; else l:; goto l; }", "a jump into the scope", false },
    { "void f(int n) { switch (n) { case 0:; int a[n]; default: a[0] = 1; } }", "a jump into the scope", false },
    { "void f(int n) { switch (n) { case 0: { int a[n]; case 2: a[0] = 1; } case 1:; } }", "a jump into the scope", false },
    { "void f(int n) { switch (n) for (int a[n], i = 0; i < 2; i++) case 1: a[0] = i; }", "a jump into the scope", false },
    { "void f(int n) { switch (n) { case 0: { int a[n]; switch (n) { case 2: a[0] = 1; default:; } } case 1:; } }", NULL, true },
    { "int f(int n) { int a[n]; a[0] = 1; return _Generic(a[0], default: 3, long: 4) + _Generic(a, long: 1, default: 2); }", NULL, true },
    { "void f(int n) { for (int a[n], i = 0; i < 2; i++) if (n) a[0] = i; else goto l; l:; }", NULL, true },
    { "void f(int n) { l:; int a[n]; a[0] = 0; if (n--) goto l; }", NULL, true },
    // These are not labels in the VM scope. Only the statement after that scope defines L (#6582).
    { "void f(int n) { if (n) goto L; { int a[n]; struct S { int L:3; }; } L: ; }", NULL, true },
    { "void f(int n) { if (n) goto L; { int a[n]; typedef int L; n += _Generic(n,L:1,default:0); } L: ; }", NULL, true },
    { "void f(int n) { if (n) goto L; { int a[n]; enum {L=2}; switch (n) { case 1 ? L : 3: ; } } L: ; }", NULL, true },
    { "int a[n];", "not a constant", false },
    { "typedef int T[n];", "not a constant", false },
    { "void f(int n) { struct { int a[n]; } s; }", "not a constant", false },
    { "void f(int n) { static int b = sizeof(int[n]); }", "not a constant expression", false },
    { "void f(int n) { switch (n) { case sizeof(int[n]):; } }", "not a constant", false },
    { "void f(int n) { enum { A = sizeof(int[n]) }; }", "not a constant", false },
    { "void f(int n) { _Static_assert(sizeof(int[n]) == 0, \"\"); }", "not a constant", false },
    { "void f(double n) { int a[n]; }", "not an integer", false },
    { "void f(int n) { int a[missing]; }", "undeclared identifier 'missing'", false },
    { "int* f(int n) { return (int[n]){1}; }", "compound literal of variable length", false },
    { "void f(int n) { int a[n]; a[0] = 1; int (*p)[n] = &a; p++; }", NULL, true },
    { "void f(int n, int a[n][n]); void g(int n) { void h(int k, int b[k][k]); int a[n][n]; f(n, a); h(n, a); }", NULL, true },
};

// GNU C's and C23's uses of them that the engine leaves out. C17 has none of these.
static const WfVlRow wf_vl_variable_limit[] = {
    { "void f(int n) { static void* t[] = { &&x }; { int a[n]; a[0] = 1; goto *t[0]; } x:; }", "computed goto that may leave", false },
    { "void f(int n) { int a[n] = {}; }", "cannot be initialized", false },
    { "void g(char**); void f(int n) { __attribute__((cleanup(g))) char* p = 0; char a[n]; a[0] = 0; }", NULL, true },
};

static const WfVlRow wf_vl_paren_str[] = {
    { "float a[] = (\"ab\");", NULL, false },
    { "float a[3] = (\"ab\");", NULL, false },
    { "_Bool a[3] = (\"ab\");", NULL, false },
    { "long a[] = (\"ab\");", NULL, false },
    { "char a[] = (L\"ab\");", NULL, false },
    { "int a[] = (\"ab\");", NULL, false },
    { "int a[4] = ((\"a\" \"b\"));", NULL, false },
    { "short a[] = (L\"ab\");", NULL, false },
    { "int a[] = (u\"ab\");", NULL, false },
    { "char a[2][4] = (\"ab\");", NULL, false },
    { "char a[][4] = (\"ab\");", NULL, false },
    { "char* a[2] = (\"ab\");", NULL, false },
    { "struct { int s[4]; } a = {(\"ab\")};", NULL, false },
    { "int a[2][4] = {(\"ab\")};", NULL, false },
    { "struct { char s[4]; } a = {(L\"ab\")};", NULL, false },
    { "char a[2][4] = {(L\"ab\")};", NULL, false },
    { "struct { unsigned s[4]; } a = {(L\"ab\")};", NULL, false },
    { "struct { int s[4]; } a = {(U\"ab\")};", NULL, false },
    { "struct { short s[4]; } a = {(u\"ab\")};", NULL, false },
    { "void f(void) { float a[] = (\"ab\"); }", NULL, false },
    { "void f(void) { float a[3] = {(\"ab\")}; }", NULL, false },
    { "void f(void) { struct { float f[3]; } a = {(\"ab\")}; }", NULL, false },
    { "void f(void) { char a[] = (L\"ab\"); }", NULL, false },
    { "void f(void) { int a[4] = (\"ab\"); }", NULL, false },
    { "void f(void) { static float a[3] = (\"ab\"); }", NULL, false },
    { "void f(void) { static _Thread_local char a[3] = (L\"ab\"); }", NULL, false },
    { "void f(void) { (void)(float[]){(\"ab\")}; }", NULL, false },
    // Bare literals (#5977).
    { "int a[4] = \"ab\";", NULL, false },
    { "float a[3] = \"ab\";", NULL, false },
    { "double a[] = \"ab\";", NULL, false },
    { "double a[2] = \"ab\";", NULL, false },
    { "_Bool a[3] = \"ab\";", NULL, false },
    { "char a[] = L\"ab\";", NULL, false },
    { "int a[] = u\"ab\";", NULL, false },
    { "int a[] = U\"ab\";", NULL, false },
    { "unsigned a[] = L\"ab\";", NULL, false },
    { "short a[] = u\"ab\";", NULL, false },
    { "char* a[2] = \"ab\";", NULL, false },
    { "char a[2][4] = \"ab\";", NULL, false },
    { "char a[][4] = \"ab\";", NULL, false },
    { "_Atomic char a[3] = \"ab\";", NULL, false },
    { "typedef float T[]; T a = \"ab\";", NULL, false },
    { "struct S { int x; }; struct S a[] = \"ab\";", NULL, false },
    { "_Thread_local float a[3] = \"ab\";", NULL, false },
    { "int a[2][4] = {\"ab\"};", NULL, false },
    { "int a[2][4] = {[1] = \"ab\"};", NULL, false },
    { "char a[] = {L\"ab\"};", NULL, false },
    { "float a[3] = {\"ab\"};", NULL, false },
    { "struct { int s[4]; } a = {\"ab\"};", NULL, false },
    { "struct { long s[4]; } a = {\"ab\"};", NULL, false },
    { "struct { long s[4]; } a = {(\"ab\")};", NULL, false },
    { "struct { float f[3]; } a = {{\"ab\"}};", NULL, false },
    { "struct { char s[4]; } a = {.s = L\"ab\"};", NULL, false },
    { "struct { int k; int s[]; } a = {1, \"ab\"};", NULL, false },
    { "int* p = (int[4]){\"ab\"};", NULL, false },
    { "int n = sizeof((char[]){L\"ab\"});", NULL, false },
    { "void f(void) { float a[3] = \"ab\"; }", NULL, false },
    { "void f(void) { char a[] = L\"ab\"; }", NULL, false },
    { "void f(void) { int a[] = \"ab\"; }", NULL, false },
    { "void f(void) { long a[2] = \"ab\"; }", NULL, false },
    { "void f(void) { double a[] = \"ab\"; }", NULL, false },
    { "void f(void) { _Atomic char a[4] = \"ab\"; }", NULL, false },
    { "void f(void) { static _Atomic signed char a[] = {\"ab\"}; }", NULL, false },
    { "void f(void) { _Bool a[3] = \"ab\"; }", NULL, false },
    { "void f(void) { char a[][4] = \"ab\"; }", NULL, false },
    { "void f(void) { typedef float T[]; T a = \"ab\"; }", NULL, false },
    { "void f(void) { static int a[4] = \"ab\"; }", NULL, false },
    { "void f(void) { static char a[] = L\"ab\"; }", NULL, false },
    { "void f(void) { static struct { int s[4]; } a = {\"ab\"}; }", NULL, false },
    { "void f(void) { int a[4] = {\"ab\"}; }", NULL, false },
    { "void f(void) { float a[] = {\"ab\"}; }", NULL, false },
    { "void f(void) { char a[4] = {(L\"ab\")}; }", NULL, false },
    { "void f(void) { int a[2][4] = {\"ab\"}; }", NULL, false },
    { "void f(void) { struct { int s[4]; } a = {\"ab\"}; }", NULL, false },
    { "void f(void) { struct { int s[4]; } a = {(\"ab\")}; }", NULL, false },
    { "void f(void) { struct { long s[4]; } a = {.s = \"ab\"}; }", NULL, false },
    { "void f(void) { struct { char s[4]; } a = {{L\"ab\"}}; }", NULL, false },
    { "void f(void) { (void)(float[]){\"ab\"}; }", NULL, false },
    { "void f(void) { (void)(char[4]){L\"ab\"}; }", NULL, false },
    { "void f(void) { for (int a[4] = \"ab\"; a[0];) a[0] = 0; }", NULL, false },
    // Behind `__extension__`, `_Generic`, and `__builtin_choose_expr` (#6722).
    { "int a[4] = __extension__ \"ab\";", NULL, false },
    { "int a[4] = _Generic(0, int: \"ab\");", NULL, false },
    { "int a[4] = __builtin_choose_expr(1, \"ab\", 0);", NULL, false },
    { "int a[4] = { _Generic(0, int: \"ab\") };", NULL, false },
    { "char a[8] = _Generic(0, int: L\"ab\", double: \"cd\");", NULL, false },
    { "char a[8] = __builtin_choose_expr(1, L\"ab\", \"cd\");", NULL, false },
    { "void f(void) { int a[4] = __extension__ \"ab\"; }", NULL, false },
    { "void f(void) { int a[4] = _Generic(0, int: \"ab\"); }", NULL, false },
    { "void f(void) { int a[4] = __builtin_choose_expr(1, \"ab\", 0); }", NULL, false },
    { "void f(void) { char a[4] = { _Generic(0, int: L\"ab\") }; }", NULL, false },
    { "void f(void) { struct { int s[4]; } x = { _Generic(0, int: \"ab\") }; }", NULL, false },
    { "void f(void) { struct { int s[4]; } x = { __builtin_choose_expr(1, \"ab\", 0) }; }", NULL, false },
};

// Non-literal or malformed `__extension__`, `_Generic`, and `__builtin_choose_expr` array initializers (#6722).
static const WfVlRow wf_vl_wrapped_str[] = {
    { "char a[8] = _Generic(0, double: \"ab\");", "no association of a _Generic has the type of its controlling expression", false },
    { "char a[8] = __builtin_choose_expr(1.5, \"ab\", \"cd\");", "the first operand of __builtin_choose_expr is not an integer constant expression", false },
    { "char a[8] = __builtin_choose_expr(1, \"ab\", undeclared_6722);", "use of undeclared identifier 'undeclared_6722'", false },
    { "char a[8] = __builtin_choose_expr(1, \"ab\");", "__builtin_choose_expr takes a condition and two expressions", false },
    { "char a[8] = __extension__ (char*)\"ab\";", "an array needs an initializer list, a string literal or a compound literal of its own type", false },
    { "char a[8] = _Generic(0, int: \"ab\" + 0);", "an array needs an initializer list, a string literal or a compound literal of its own type", false },
    { "char a[8] = (__extension__ \"ab\")[1];", "an array needs an initializer list, a string literal or a compound literal of its own type", false },
    { "void f(int x) { char a[8] = __builtin_choose_expr(x, \"ab\", \"cd\"); }", "the first operand of __builtin_choose_expr is not an integer constant expression", false },
    { "void f(void) { char a[8] = __builtin_choose_expr(1, \"ab\", undeclared_6722); }", "use of undeclared identifier 'undeclared_6722'", false },
    { "void f(int x) { char a[8] = __builtin_choose_expr(1, \"ab\", __builtin_choose_expr(x, \"c\", \"d\")); }", "the first operand of __builtin_choose_expr is not an integer constant expression", false },
    { "struct S { int x; } s; char a[8] = __builtin_choose_expr(1, \"abc\", (int)s);", "a struct or union value cannot be converted to a scalar type", false },
    { "struct S { int x; } s; void f(void) { char a[8] = __builtin_choose_expr(1, \"abc\", (int)s); }", "a struct or union value cannot be converted to a scalar type", false },
    { "struct S { int x; } s; struct I { char c[8]; }; struct O { struct I in; int y; }; void f(void) { struct O o = { __builtin_choose_expr(1, \"abc\", (int)s), 1 }; }", "a struct or union value cannot be converted to a scalar type", false },
    { "struct S { int x; } s; char a[8] = __builtin_choose_expr(1, \"abc\", (double)s);", "a struct or union value cannot be converted to a scalar type", false },
    { "struct S { int x; } s; char a[8] = __builtin_choose_expr(1, \"abc\", (void*)s);", "a struct or union value cannot be converted to a scalar type", false },
    { "struct S { int x; } s; char a[8] = __builtin_choose_expr(1, \"abc\", (_Complex double)s);", "a struct or union value cannot be converted to a scalar type", false },
    { "_Complex double z; char a[8] = __builtin_choose_expr(1, \"abc\", (void*)z);", "a floating value and a pointer cannot be converted to each other", false },
    { "void* p; char a[8] = __builtin_choose_expr(1, \"abc\", (_Complex double)p);", "a floating value and a pointer cannot be converted to each other", false },
    { "typedef int V __attribute__((vector_size(16))); V v; char a[8] = __builtin_choose_expr(1, \"abc\", (int)v);", "a vector converts only to and from a vector or an integer of its size", false },
    { "struct S { int x; } s; int f(void) { return (int)sizeof((int)s); }", "a struct or union value cannot be converted to a scalar type", false },
    { "struct S { int x; } s; char a[8] = __builtin_choose_expr(1, \"abc\", __builtin_choose_expr(1, 0, (int)s));", "a struct or union value cannot be converted to a scalar type", false },
    { "struct S { int x; } s; void f(void) { char a[8] = __builtin_choose_expr(1, \"abc\", ({ (int)s; })); }", "a struct or union value cannot be converted to a scalar type", false },
    { "void f(void) { char a[8] = ({ \"abc\"; }); }", "an array needs an initializer list, a string literal or a compound literal of its own type", false },
    { "char a[8] = __builtin_choose_expr(0 ? 1, 0 : 1, \"abc\", undeclared_6722);", "use of undeclared identifier 'undeclared_6722'", false },
};

static const WfVlRow wf_vl_builtins[] = {
    { "int f(int x) { char *p = __builtin_alloca(x); return p != 0; }", "'__builtin_alloca'", false },
    { "int f(int x) { int r; return __builtin_sadd_overflow(x, 1, &r); }", "'__builtin_sadd_overflow'", false },
    { "int f(long x) { return __builtin_clrsbl(x); }", "'__builtin_clrsbl'", false },
    { "int f(double x) { return __builtin_isfinite(x); }", "'__builtin_isfinite'", false },
    { "int f(const char* s) { return __builtin_strlenx(s); }", "'__builtin_strlenx'", false },
    { "int f(int x) { return __builtin_expect_with_probability(x, 1, 0.5); }", "'__builtin_expect_with_probability'", false },
    { "void f(void) { __builtin_ia32_pause(); }", "'__builtin_ia32_pause'", false },
    { "int f(int x) { return __builtin_not_a_real_builtin(x); }", "'__builtin_not_a_real_builtin'", false },
    { "void f(void) { (void)__builtin_not_a_real_builtin; }", "'__builtin_not_a_real_builtin'", false },
    { "int f(void) { int (*p)(void) = __builtin_not_a_real_builtin; return p != 0; }", "'__builtin_not_a_real_builtin'", false },
};

// Names of the __sync, __atomic and __c11_atomic families that the engine doesn't lower (#5565), and made-up ones.
static const WfVlRow wf_vl_atomic_builtins[] = {
    { "int f(int *p) { return __sync_nonsense(p); }", "'__sync_nonsense'", false },
    { "int f(int *p) { return __atomic_nonsense(p); }", "'__atomic_nonsense'", false },
    { "int f(_Atomic int *p) { return __c11_nonsense(p); }", "'__c11_nonsense'", false },
    { "int g; int f(void) { return sizeof(__sync_nonsense(&g)); }", "'__sync_nonsense'", false },
    { "#if 0\nint g = __sync_nonsense(1);\n#endif\n#define S(x) #x\nconst char *s = S(__sync_nonsense(1));", NULL, true },
    { "int __sync_nonsense(int); int f(int x) { return __sync_nonsense(x); }", NULL, true },
    { "int f(int *p) { __sync_synchronize(); return __atomic_fetch_add(p, 1, 5); }", NULL, true },
    { "int f(int *p) { int y; __atomic_load(p, &y, 5); return y; }", NULL, true },
    { "int g = __atomic_always_lock_free(4, 0); double d = __atomic_always_lock_free(4, 0); enum { V = __atomic_always_lock_free(4, 0) };", NULL, true },
};

// The engine's own calls of libatomic's functions (#5754) declare nothing, in front of the program's or behind it.
static const WfVlRow wf_vl_atomic_functions[] = {
    { "__int128 g(_Atomic __int128 *p) { return *p; }\n__int128 f(__int128 *p) { return __atomic_load_16(p, 5); }", "'__atomic_load_16'", false },
    { "__int128 f(__int128 *p) { return __atomic_load_16(p, 5); }\n__int128 g(_Atomic __int128 *p) { return *p; }", "'__atomic_load_16'", false },
    { "void f(_Atomic __int128 *p, __int128 *q) { *p = 1; __atomic_store_16(q, 1, 5); }", "'__atomic_store_16'", false },
    { "void g(_Atomic __int128 *p) { *p += 1; }\n__int128 f(__int128 *p) { return __atomic_fetch_add_16(p, 1, 5); }", "'__atomic_fetch_add_16'", false },
    { "__int128 g(_Atomic __int128 *p) { return *p; }\nvoid __atomic_load(unsigned long, const void *, void *, int);\nvoid f(int *p, int *q) { __atomic_load(4, p, q, 5); }", NULL, true },
    { "void __atomic_load(unsigned long, const void *, void *, int);\nvoid f(int *p, int *q) { __atomic_load(4, p, q, 5); }\n__int128 g(_Atomic __int128 *p) { return *p; }", NULL, true },
};

// Operand types that __atomic_* value builtins must refuse on both drivers instead of silently emitting a narrower access (#6679),
// plus valid controls (including 16-byte integers and confirming libatomic's *_16 calls don't declare those names).
static const WfVlRow wf_vl_atomic_operands[] = {
    { "struct S16 { long a, b; }; struct S16 f(struct S16 *p) { return __atomic_load_n(p, 0); }", "atomic builtin operand type is not supported", false },
    { "struct S16 { long a, b; }; void f(struct S16 *p, struct S16 v) { __atomic_store_n(p, v, 0); }", "atomic builtin operand type is not supported", false },
    { "struct S16 { long a, b; }; struct S16 f(struct S16 *p, struct S16 v) { return __atomic_exchange_n(p, v, 0); }", "atomic builtin operand type is not supported", false },
    { "struct S16 { long a, b; }; _Bool f(struct S16 *p, struct S16 *e, struct S16 d) { return __atomic_compare_exchange_n(p, e, d, 0, 0, 0); }", "atomic builtin operand type is not supported", false },
    { "struct S16 { long a, b; }; void f(struct S16 *p) { (void)__atomic_fetch_add(p, 1, 0); }", "atomic builtin operand type is not supported", false },
    { "struct S4 { int a; }; struct S4 f(struct S4 *p) { return __atomic_load_n(p, 0); }", "atomic builtin operand type is not supported", false },
    { "struct S24 { long a, b, c; }; struct S24 f(struct S24 *p) { return __atomic_load_n(p, 0); }", "atomic builtin operand type is not supported", false },
    { "long double f(long double *p) { return __atomic_load_n(p, 0); }", "atomic builtin operand type is not supported", false },
    { "void f(long double *p, long double v) { __atomic_store_n(p, v, 0); }", "atomic builtin operand type is not supported", false },
    { "long double f(long double *p, long double v) { return __atomic_exchange_n(p, v, 0); }", "atomic builtin operand type is not supported", false },
    { "_Bool f(long double *p, long double *e, long double d) { return __atomic_compare_exchange_n(p, e, d, 0, 0, 0); }", "atomic builtin operand type is not supported", false },
    { "long double f(long double *p) { return __atomic_fetch_add(p, 1, 0); }", "atomic builtin operand type is not supported", false },
    { "__float128 f(__float128 *p) { return __atomic_load_n(p, 0); }", "atomic builtin operand type is not supported", false },
    { "void f(__float128 *p, __float128 v) { __atomic_store_n(p, v, 0); }", "atomic builtin operand type is not supported", false },
    { "__float128 f(__float128 *p, __float128 v) { return __atomic_exchange_n(p, v, 0); }", "atomic builtin operand type is not supported", false },
    { "_Bool f(__float128 *p, __float128 *e, __float128 d) { return __atomic_compare_exchange_n(p, e, d, 0, 0, 0); }", "atomic builtin operand type is not supported", false },
    { "__float128 f(__float128 *p) { return __atomic_fetch_add(p, 1, 0); }", "atomic builtin operand type is not supported", false },
    { "typedef int V4 __attribute__((vector_size(16))); V4 f(V4 *p) { return __atomic_load_n(p, 0); }", "atomic builtin operand type is not supported", false },
    { "typedef int V4 __attribute__((vector_size(16))); void f(V4 *p, V4 v) { __atomic_store_n(p, v, 0); }", "atomic builtin operand type is not supported", false },
    { "double _Complex f(double _Complex *p) { return __atomic_load_n(p, 0); }", "atomic builtin operand type is not supported", false },
    { "void f(void *p) { (void)__atomic_load_n(p, 0); }", "atomic builtin operand type is not supported", false },
    { "void f(void *p) { __atomic_store_n(p, 1, 0); }", "atomic builtin operand type is not supported", false },
    { "int f(int x) { return __atomic_load_n(x, 0); }", "atomic builtin requires a pointer to an object", false },
    { "void f(int x) { __atomic_store_n(x, 1, 0); }", "atomic builtin requires a pointer to an object", false },
    { "int f(int x) { return __atomic_fetch_add(x, 1, 0); }", "atomic builtin requires a pointer to an object", false },
    { "int f(int (*fp)(void)) { return __atomic_load_n(fp, 0); }", "atomic builtin requires a pointer to an object", false },
    { "float f(float *p) { return __atomic_fetch_add(p, 1.0f, 0); }", "atomic builtin operand type is not supported", false },
    { "double f(double *p) { return __atomic_fetch_or(p, 1, 0); }", "atomic builtin operand type is not supported", false },
    { "_Bool f(float *p, float *e, float d) { return __atomic_compare_exchange_n(p, e, d, 0, 0, 0); }", "atomic builtin operand type is not supported", false },
    { "unsigned __int128 g(unsigned __int128 *p) { return __atomic_load_n(p, 0); }\nunsigned __int128 f(unsigned __int128 *p) { return __atomic_load_16(p, 0); }", "'__atomic_load_16'", false },
    { "unsigned __int128 f(unsigned __int128 *p) { return __atomic_load_16(p, 0); }\nunsigned __int128 g(unsigned __int128 *p) { return __atomic_load_n(p, 0); }", "'__atomic_load_16'", false },
    { "void g(unsigned __int128 *p, unsigned __int128 v) { __atomic_store_n(p, v, 0); }\nvoid f(unsigned __int128 *p, unsigned __int128 v) { __atomic_store_16(p, v, 0); }", "'__atomic_store_16'", false },
    { "void f(unsigned __int128 *p, unsigned __int128 v) { __atomic_store_16(p, v, 0); }\nvoid g(unsigned __int128 *p, unsigned __int128 v) { __atomic_store_n(p, v, 0); }", "'__atomic_store_16'", false },
    { "unsigned __int128 f(unsigned __int128 *p, unsigned __int128 v) { __atomic_store_n(p, v, 0); return __atomic_fetch_add(p, v, 0) + __atomic_load_n(p, 0); }", NULL, true },
    { "float f(float *p, float v) { __atomic_store_n(p, v, 0); return __atomic_load_n(p, 0); }", NULL, true },
    { "void *f(void **p) { return __atomic_load_n(p, 0); }", NULL, true },
    { "int (*f(int (**pp)(void)))(void) { return __atomic_load_n(pp, 0); }", NULL, true },
    { "int f(int n) { return __atomic_always_lock_free(n, 0); }", "constant size", false },
    { "int f(void) { return __atomic_always_lock_free(4, 1); }", "pointer operand", false },
    { "int *f(int **p) { return __atomic_and_fetch(p, 1, 5); }", "atomic builtin operand type is not supported", false },
    { "void f(int *p, long *q) { __atomic_load(p, q, 5); }", "incompatible pointee types", false },
    { "void f(void *p, void *q) { __atomic_load(p, q, 5); }", "atomic builtin operand type is not supported", false },
    { "struct E {}; void f(struct E *p, struct E *q) { __atomic_load(p, q, 5); }", "atomic builtin operand type is not supported", false },
    { "int f(int x) { return __atomic_test_and_set(x, 5); }", "atomic builtin requires a pointer to an object", false },
    { "void f(int x) { __atomic_clear(x, 5); }", "atomic builtin requires a pointer to an object", false },
    { "int f(int x) { return (int)sizeof(__atomic_test_and_set(x, 5)); }", "atomic builtin requires a pointer to an object", false },
    { "int f(int *p, long *q) { return (int)sizeof(__atomic_compare_exchange(p, q, p, 0, 5, 5)); }", "incompatible pointee types", false },
    { "int f(int **p) { return (int)sizeof(__atomic_and_fetch(p, 1, 5)); }", "atomic builtin operand type is not supported", false },
    { "int f(int n) { return (int)sizeof(__atomic_always_lock_free(n, 0)); }", "constant size", false },
    { "int f(int *p, int *q) { return (int)sizeof(__atomic_compare_exchange(p, q, p, 0, 5, 5)) + (int)sizeof(__atomic_and_fetch(p, 1, 5)); }", NULL, true },
    { "struct S { int x; }; int f(struct S s) { return __atomic_is_lock_free(4, s); }", "pointer operand", false },
    { "int f(int x) { return __atomic_is_lock_free(4, x); }", "pointer operand", false },
    { "int f(void) { return __atomic_is_lock_free(4, 1); }", "pointer operand", false },
    { "struct S { int x; }; int f(unsigned long n, struct S s) { return __atomic_is_lock_free(n, s); }", "pointer operand", false },
    { "int f(unsigned long n, int x) { return __atomic_is_lock_free(n, x); }", "pointer operand", false },
    { "int f(int x) { return (int)sizeof(__atomic_is_lock_free(4, x)); }", "pointer operand", false },
    { "int f(int *p) { return __atomic_is_lock_free((void *)4, p); }", "incompatible argument type for atomic builtin", false },
    { "int f(int *p) { return (int)sizeof(__atomic_is_lock_free((void *)4, p)); }", "incompatible argument type for atomic builtin", false },
    { "void f(const int *p) { __atomic_store_n(p, 1, 5); }", "const-qualified", false },
    { "int f(const int *p) { return __atomic_fetch_add(p, 1, 5); }", "const-qualified", false },
    { "_Bool f(int *p, const int *e) { return __atomic_compare_exchange_n(p, e, 1, 0, 5, 5); }", "incompatible pointee type", false },
    { "_Bool f(int *p, volatile int *e) { return __atomic_compare_exchange_n(p, e, 1, 0, 5, 5); }", "incompatible pointee type", false },
    { "_Bool f(int *p, _Atomic int *e) { return __atomic_compare_exchange_n(p, e, 1, 0, 5, 5); }", "incompatible pointee type", false },
    { "_Bool f(long *p, long long *e) { return __atomic_compare_exchange_n(p, e, 1, 0, 5, 5); }", "incompatible pointee type", false },
    { "void f(const int *p, int *v) { __atomic_store(p, v, 5); }", "const-qualified", false },
    { "int f(const int *p) { return __atomic_and_fetch(p, 1, 5); }", "const-qualified", false },
    { "int f(const char *p) { return __atomic_test_and_set(p, 5); }", "const-qualified", false },
    { "void f(const char *p) { __atomic_clear(p, 5); }", "const-qualified", false },
    { "void f(int *p, const int *r) { __atomic_load(p, r, 5); }", "incompatible pointee types", false },
    { "void f(int *p, const int *v) { __atomic_store(p, v, 5); }", "incompatible pointee types", false },
    { "void f(int *p, volatile int *r) { __atomic_load(p, r, 5); }", "incompatible pointee types", false },
    { "void f(int *p, _Atomic int *r) { __atomic_load(p, r, 5); }", "incompatible pointee types", false },
    { "void f(long *p, long long *r) { __atomic_load(p, r, 5); }", "incompatible pointee types", false },
    { "void f(int *p, unsigned int *r) { __atomic_load(p, r, 5); }", "incompatible pointee types", false },
    { "void f(int *p, int *v, const int *r) { __atomic_exchange(p, v, r, 5); }", "incompatible pointee types", false },
    { "_Bool f(int *p, const int *e, int *d) { return __atomic_compare_exchange(p, e, d, 0, 5, 5); }", "incompatible pointee types", false },
    { "int f(const int *p) { return (int)sizeof(__atomic_and_fetch(p, 1, 5)); }", "const-qualified", false },
    { "int f(int *p, const int *e, int *d) { return (int)sizeof(__atomic_compare_exchange(p, e, d, 0, 5, 5)); }", "incompatible pointee types", false },
    { "void f(int *p, float *r) { __atomic_load(p, r, 5); }", "incompatible pointee types", false },
    { "struct S { int x; }; struct T { int x; }; void f(struct S *p, struct T *v) { __atomic_store(p, v, 5); }", "incompatible pointee types", false },
    { "void f(unsigned char *p, _Bool *v, unsigned char *r) { __atomic_exchange(p, v, r, 5); }", "incompatible pointee types", false },
    { "_Bool f(int **p, unsigned long *e, int **d) { return __atomic_compare_exchange(p, e, d, 0, 5, 5); }", "incompatible pointee types", false },
    { "int f(int *p, float *e, int *d) { return (int)sizeof(__atomic_compare_exchange(p, e, d, 0, 5, 5)); }", "incompatible pointee types", false },
    { "int f(_Atomic int *p) { return __atomic_load_n(p, 5); }", "atomic builtin operand type is not supported", false },
    { "int f(_Atomic int *p) { return __atomic_and_fetch(p, 1, 5); }", "atomic builtin operand type is not supported", false },
    { "void f(_Atomic int *p, int *r) { __atomic_load(p, r, 5); }", "atomic builtin operand type is not supported", false },
    { "int f(int *p) { return __atomic_load_n(p, p); }", "incompatible memory order type for atomic builtin", false },
    { "int f(int *p) { return __atomic_load_n(p, 5, ); }", "unexpected ')' after ','", false },
    { "int f(const int *p, int *const q, void *vp) { int r; int v = 1; __atomic_load(p, &r, 5); __atomic_load(p, vp, 5); __atomic_store(q, &v, 5); return __atomic_load_n(p, 5) + r; }", NULL, true },
    { "int f(_Atomic char *p, void (*fp)(void)) { __atomic_clear(p, 5); __atomic_clear(fp, 5); return __atomic_test_and_set(p, 5) + __atomic_test_and_set(fp, 5); }", NULL, true },
    { "void vfn(void); int f(void) { __atomic_clear(vfn, 0); return __atomic_test_and_set(vfn, 0); }", NULL, true },
    { "void vfn(void); int f(void) { return __atomic_is_lock_free(4, vfn); }", "pointer operand", false },
    { "void vfn(void); int f(void) { return __atomic_always_lock_free(4, vfn); }", "pointer operand", false },
    { "int f(int *p, int *e) { return __atomic_compare_exchange_n(p, e, 1, 0, 0); }", "too few arguments", false },
    { "int f(int *p, int *e) { return __atomic_compare_exchange_n(p, e, 1, 0, 0, 0, 0); }", "too many arguments", false },
    { "int f(int *p) { return __atomic_load_n(p); }", "too few arguments", false },
    { "int f(int *p) { return __atomic_load_n(p, 0, 0); }", "too many arguments", false },
    { "void f(int *p) { __atomic_store_n(p, 1); }", "too few arguments", false },
    { "void f(void) { __sync_synchronize(1); }", "too many arguments", false },
    { "int f(int **p) { return (int)sizeof(__atomic_fetch_or(p, 1, 0)); }", "atomic builtin operand type is not supported", false },
    { "int f(const int *p) { return (int)sizeof(__atomic_fetch_add(p, 1, 0)); }", "const-qualified", false },
    { "int f(int *p) { return (int)sizeof(__atomic_load_n(p)); }", "too few arguments", false },
    { "int f(int *p, int *e) { return (int)sizeof(__atomic_compare_exchange_n(p, e, 1, 0, 0)); }", "too few arguments", false },
    { "int f(void) { return (int)sizeof(__sync_synchronize(1)); }", "too many arguments", false },
    { "float f(float *p) { return __sync_fetch_and_add(p, 1.0f); }", "atomic builtin operand type is not supported", false },
    { "double f(double *p) { return __sync_lock_test_and_set(p, 1.0); }", "atomic builtin operand type is not supported", false },
    { "struct S4 { int a; }; struct S4 f(struct S4 *p, struct S4 v) { return __sync_lock_test_and_set(p, v); }", "atomic builtin operand type is not supported", false },
    { "struct S16 { long a, b; }; void f(struct S16 *p) { __sync_lock_release(p); }", "atomic builtin operand type is not supported", false },
    { "void f(void *p) { __sync_lock_release(p); }", "atomic builtin operand type is not supported", false },
    { "int *f(int **p) { return __sync_fetch_and_or(p, 1); }", "incompatible value type for atomic builtin", false },
    { "int *f(int **p) { return __sync_nand_and_fetch(p, 1); }", "incompatible value type for atomic builtin", false },
    { "int *f(int **p, double *d) { return __sync_val_compare_and_swap(p, *p, d); }", "incompatible value type for atomic builtin", false },
    { "int f(int *p, int *q) { return __sync_fetch_and_add(p, q); }", "incompatible value type for atomic builtin", false },
    { "_Bool f(int **p) { return __sync_bool_compare_and_swap(p, 123, 456); }", "incompatible value type for atomic builtin", false },
    { "int f(const int *p) { return __sync_fetch_and_add(p, 1); }", "const-qualified", false },
    { "int f(const int *p) { return (int)sizeof(__sync_fetch_and_add(p, 1)); }", "const-qualified", false },
    { "int f(_Atomic int *p) { return __sync_fetch_and_add(p, 1); }", "atomic builtin operand type is not supported", false },
    { "int f(_Atomic int *p) { return (int)sizeof(__sync_fetch_and_add(p, 1)); }", "atomic builtin operand type is not supported", false },
    { "int f(int *p) { return (int)sizeof(__sync_fetch_and_add(p, 1, 0, 0, 0, 0, 0, 0, undef_sym)); }", "undeclared identifier", false },
    { "int f(int *p) { return (int)sizeof(__sync_fetch_and_add(p, 1, )); }", "unexpected ')' after ','", false },
    { "int f(int x) { return __sync_fetch_and_add(x, 1); }", "atomic builtin requires a pointer to an object", false },
    { "int f(int (*fp)(void)) { return __sync_lock_test_and_set(fp, 0); }", "atomic builtin requires a pointer to an object", false },
    { "int f(int *p) { return __sync_fetch_and_add(p); }", "too few arguments to function call", false },
    { "_Bool f(int *p) { return __sync_bool_compare_and_swap(p, 1); }", "too few arguments to function call", false },
    { "void f(void) { __sync_lock_release(); }", "too few arguments to function call", false },
    { "__int128 f(__int128 *p) { return __sync_fetch_and_add(p, 1); }", "__sync builtin on 16-byte operand requires cmpxchg16b", false },
    { "void f(__int128 *p) { __sync_lock_release(p); }", "__sync builtin on 16-byte operand requires cmpxchg16b", false },
    { "int f(int x) { return (int)sizeof(__sync_bool_compare_and_swap(x, 1, 2)); }", "atomic builtin requires a pointer to an object", false },
    { "int f(void *p) { return (int)sizeof(__sync_lock_release(p)); }", "atomic builtin operand type is not supported", false },
    { "int f(float *p) { return (int)sizeof(__sync_fetch_and_add(p, 1.0f)); }", "atomic builtin operand type is not supported", false },
    { "int f(int **p) { return (int)sizeof(__sync_fetch_and_or(p, 1)); }", "incompatible value type for atomic builtin", false },
    { "struct S { int x; }; int f(int *p, struct S s) { return (int)sizeof(__sync_bool_compare_and_swap(p, s, 1)); }", "cannot be converted to a scalar type", false },
    { "int f(int *p) { return (int)sizeof(__sync_fetch_and_add(p)); }", "too few arguments to function call", false },
    { "int f(int *p) { __typeof__(__sync_bool_compare_and_swap(p, 1, 2)) b = 1; return (int)sizeof(__sync_val_compare_and_swap(p, 1, 2)) + _Generic(__sync_bool_compare_and_swap(p, 1, 2), _Bool: 10, default: 0) + (int)b; }", NULL, true },
    { "int *f(int **p) { return __sync_fetch_and_or(p, (int *)0); }", NULL, true },
    { "int f(int *p) { return __sync_fetch_and_add(p, 1) + __sync_nand_and_fetch(p, 3); }", NULL, true },
};

// C11 __c11_atomic_* operand, const-ness, expected-pointer, arity, constant-expr and unevaluated checks (#5565).
static const WfVlRow wf_vl_c11_atomic_operands[] = {
    { "int f(int *p) { return __c11_atomic_load(p, 5); }", "atomic builtin requires a pointer to an _Atomic object", false },
    { "void f(int *p) { __c11_atomic_init(p, 1); }", "atomic builtin requires a pointer to an _Atomic object", false },
    { "void f(const _Atomic(int) *p) { __c11_atomic_store(p, 1, 5); }", "atomic builtin requires a pointer to a non-const _Atomic object", false },
    { "void f(const _Atomic(int) *p) { __c11_atomic_init(p, 1); }", "atomic builtin requires a pointer to a non-const _Atomic object", false },
    { "int f(const _Atomic(int) *p) { return __c11_atomic_exchange(p, 1, 5); }", "atomic builtin requires a pointer to a non-const _Atomic object", false },
    { "void f(_Atomic(void*) *p) { (void)__c11_atomic_fetch_add(p, 1, 5); }", "atomic builtin operand type is not supported", false },
    { "struct Open; void f(_Atomic(struct Open*) *p) { (void)__c11_atomic_fetch_add(p, 1, 5); }", "atomic builtin operand type is not supported", false },
    { "void f(_Atomic(int*) *p) { (void)__c11_atomic_fetch_or(p, 1, 5); }", "atomic builtin operand type is not supported", false },
    { "void f(_Atomic(int*) *p, int *q) { (void)__c11_atomic_fetch_add(p, q, 5); }", "atomic pointer fetch delta requires an arithmetic type", false },
    { "void f(_Atomic(float) *p) { (void)__c11_atomic_fetch_add(p, 1.0f, 5); }", "atomic builtin operand type is not supported", false },
    { "_Bool f(_Atomic(int) *p, int e) { return __c11_atomic_compare_exchange_strong(p, e, 1, 5, 5); }", "incompatible pointee type", false },
    { "_Bool f(_Atomic(int) *p, double *e) { return __c11_atomic_compare_exchange_strong(p, e, 1, 5, 5); }", "incompatible pointee type", false },
    { "_Bool f(_Atomic(int) *p, _Atomic(int) *e) { return __c11_atomic_compare_exchange_strong(p, e, 1, 5, 5); }", "incompatible pointee type", false },
    { "_Bool f(_Atomic(long) *p, long long *e) { return __c11_atomic_compare_exchange_strong(p, e, 1, 5, 5); }", "incompatible pointee type", false },
    { "_Bool f(_Atomic(int) *p, unsigned int *e) { return __c11_atomic_compare_exchange_strong(p, e, 1, 5, 5); }", "incompatible pointee type", false },
    { "_Bool f(_Atomic(int) *p, const int *e) { return __c11_atomic_compare_exchange_strong(p, e, 1, 5, 5); }", "incompatible pointee type", false },
    { "_Bool f(_Atomic(int) *p, volatile int *e) { return __c11_atomic_compare_exchange_strong(p, e, 1, 5, 5); }", "incompatible pointee type", false },
    { "_Bool f(_Atomic(int*) *p, double **e) { return __c11_atomic_compare_exchange_strong(p, e, 0, 5, 5); }", "incompatible pointee type", false },
    { "struct S { int x; }; struct T { int x; }; void f(_Atomic(struct S) *p, struct T d) { __c11_atomic_store(p, d, 5); }", "incompatible value type", false },
    { "int f(_Atomic(int) *p, int *m) { return __c11_atomic_load(p, m); }", "incompatible memory order type for atomic builtin", false },
    { "int f(void) { return __c11_atomic_is_lock_free((void *)4); }", "incompatible argument type for atomic builtin", false },
    { "int f(void) { return (int)sizeof(__c11_atomic_is_lock_free((void *)4)); }", "incompatible argument type for atomic builtin", false },
    { "enum { E = __c11_atomic_is_lock_free((void *)4) };", "not an integer constant expression", false },
    { "void f(_Atomic(int) *p) { (void)__c11_atomic_load(p); }", "too few arguments", false },
    { "void f(_Atomic(int) *p) { __c11_atomic_store(p, 1, 5, 0); }", "too many arguments", false },
    { "int f(_Atomic(int) *p) { return (int)sizeof(__c11_atomic_load(p, 5, )); }", "unexpected ')' after ','", false },
    { "void f(void) { __c11_atomic_thread_fence(;); }", "expected an expression", false },
    { "void f(void) { __c11_atomic_signal_fence(;); }", "expected an expression", false },
    { "int f(int *p) { return (int)sizeof(__c11_atomic_load(p, 5)); }", "atomic builtin requires a pointer to an _Atomic object", false },
    { "int f(const _Atomic(int) *p) { return (int)sizeof(__c11_atomic_exchange(p, 1, 5)); }", "atomic builtin requires a pointer to a non-const _Atomic object", false },
    { "int f(_Atomic(int) *p, double *e) { return (int)sizeof(__c11_atomic_compare_exchange_strong(p, e, 1, 5, 5)); }", "incompatible pointee type", false },
    { "int f(const _Atomic(int) *p) { return __c11_atomic_load(p, 5); }", NULL, true },
    { "_Bool f(_Atomic(int) *p, void *e) { return __c11_atomic_compare_exchange_strong(p, e, 1, 5, 5) + __c11_atomic_compare_exchange_weak(p, 0, 1, 5, 5); }", NULL, true },
    { "int *f(_Atomic(int*) *p) { return __c11_atomic_fetch_add(p, 1.5, 5); }", NULL, true },
    { "int f(_Atomic(int) *p) { return (int)sizeof(__c11_atomic_load(p, 5)) + (int)sizeof(__c11_atomic_is_lock_free(4)); }", NULL, true },
    { "_Static_assert(__c11_atomic_is_lock_free(16) == 1, \"no\");", "not an integer constant expression", false },
    { "enum { E = __c11_atomic_is_lock_free(16) };", "not an integer constant expression", false },
    { "int g = __c11_atomic_is_lock_free(16);", "not a compile-time constant", false },
    { "enum { E = __c11_atomic_is_lock_free(8) }; int g = __c11_atomic_is_lock_free(4);", NULL, true },
};

static const WfVlRow wf_vl_vector[] = {
    { "typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_bin(V1i a, V1i b) { return a / b; }", "vector division of this element type is not supported", false },
    { "typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_rem(V1i a, V1i b) { return a % b; }", "vector remainder of this element type is not supported", false },
    { "typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_assign(V1i a, V1i b) { a /= b; return a; }", "vector division of this element type is not supported", false },
    { "typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_assign(V1i a, V1i b) { a %= b; return a; }", "vector remainder of this element type is not supported", false },
    { "typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_bin(V1i a, int s) { return a << s; }", "vector shift of this element type is not supported", false },
    { "typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_bin(V1i a, V1i b) { return a >> b; }", "vector shift of this element type is not supported", false },
    { "typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_bin(V1i a, V1i b) { return a < b; }", "vector comparison of this element type is not supported", false },
    { "typedef __int128 V1i __attribute__((vector_size(16)));\nV1i vd_bin(V1i a, V1i b) { return a == b; }", "vector comparison of this element type is not supported", false },
    { "typedef __int128 V1i __attribute__((vector_size(16)));\nint vd_bin(V1i a, V1i b) { return (int)sizeof(a < b); }", "vector comparison of this element type is not supported", false },
    { "typedef long double V1ld __attribute__((vector_size(16)));\nV1ld vd_bin(V1ld a, V1ld b) { return a / b; }", "vector division of this element type is not supported", false },
    { "typedef long double V1ld __attribute__((vector_size(16)));\nV1ld vd_assign(V1ld a, V1ld b) { a /= b; return a; }", "vector division of this element type is not supported", false },
    { "typedef long double V1ld __attribute__((vector_size(16)));\nV1ld vd_bin(V1ld a, V1ld b) { return a < b; }", "vector comparison of this element type is not supported", false },
    { "typedef __float128 V1q __attribute__((vector_size(16)));\nV1q vd_bin(V1q a, V1q b) { return a < b; }", "vector comparison of this element type is not supported", false },
};

#define BUSTER_WF_VL_VECTOR_FLOATING "invalid operands to a binary operator: '%', a shift or a bitwise operator on floating values in a vector"
static const WfVlRow wf_vl_vector_invalid[] = {
    { "typedef long double V1ld __attribute__((vector_size(16)));\nV1ld vd_rem(V1ld a, V1ld b) { return a % b; }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { "typedef long double V1ld __attribute__((vector_size(16)));\nV1ld vd_bin(V1ld a, int s) { return a << s; }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { "typedef __float128 V1q __attribute__((vector_size(16)));\nV1q vd_bin(V1q a, int s) { return a << s; }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { "typedef float V4f __attribute__((vector_size(16)));\nV4f vd_rem(V4f a, V4f b) { return a % b; }", BUSTER_WF_VL_VECTOR_FLOATING, false },
};

// Casts that keep no vector's bits (#6038): another size, a pointer, a floating type, _Bool and a structure.
#define BUSTER_WF_VL_VECTOR_CAST "a vector converts only to and from a vector or an integer of its size"
#define BUSTER_WF_VL_VECTOR_VALUE "a value's type is incompatible with the structure or vector type of the object that it is for"
#define BUSTER_WF_VL_V2I "typedef int V2i __attribute__((vector_size(8)));\n"
static const WfVlRow wf_vl_vector_cast[] = {
    { BUSTER_WF_VL_V2I "int vc_bad(V2i v) { return (int)v; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad(int x) { return (V2i)x; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad(__int128 x) { return (V2i)x; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "double vc_bad(V2i v) { return (double)v; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad(double x) { return (V2i)x; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "void* vc_bad(V2i v) { return (void*)v; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad(void* p) { return (V2i)p; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "_Bool vc_bad(V2i v) { return (_Bool)v; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "struct vc_s { long long a; };\nV2i vc_bad(struct vc_s s) { return (V2i)s; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "typedef int V4i __attribute__((vector_size(16)));\nV2i vc_bad(V4i v) { return (V2i)v; }", BUSTER_WF_VL_VECTOR_CAST, false },
    // In lists: a vector for a scalar, one of another size for a vector, and a struct for a scalar.
    { BUSTER_WF_VL_V2I "int vc_bad(V2i v) { int a[2] = { v, 1 }; return a[0]; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "int vc_bad(V2i v) { struct { int a, b; } s = { 1, { v } }; return s.b; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "int vc_bad(V2i v) { int a = { v }; return a; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad(V2i v) { return (V2i){ 1, v }; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad(V2i v) { V2i a = { { v } }; return a; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "typedef int V4i __attribute__((vector_size(16)));\nV2i vc_bad(V4i v) { return (V2i){ v }; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V2I "typedef int V4i __attribute__((vector_size(16)));\nint vc_bad(V4i v) { struct { V2i a; int b; } s = { v, 1 }; return s.b; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { "struct vc_s { int a, b; };\nint vc_bad(struct vc_s s) { int a[2] = { s, 1 }; return a[0]; }", "a struct or union value cannot be converted to a scalar type", false },
    { "struct vc_s { int a, b; };\nint vc_bad(struct vc_s s) { struct { int x : 3; struct vc_s s; } t = { s, s }; return t.x; }", "a struct or union value cannot be converted to a scalar type", false },
    // Static objects: at file scope, in a function, an element, a member, one nested in others, a range and a literal.
    { BUSTER_WF_VL_V2I "V2i vc_bad = (V2i)5;", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad = (V2i)1.5;", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad = (V2i)(1.0f + 2);", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad = ((V2i)(__int128)5);", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad = (V2i)(_Bool)1;", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad = (V2i)(void*)0;", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "typedef short V2s __attribute__((vector_size(4)));\nV2i vc_bad = (V2i)(V2s)5;", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_f(void) { static V2i vc_bad = (V2i)5; return vc_bad; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_f(void) { static V2i vc_bad = (V2i)1.5; return vc_bad; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad[2] = { (V2i)5LL, (V2i)5 };", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "V2i vc_bad[4] = { [1 ... 2] = (V2i)1.5 };", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "struct vc_s { int a; V2i v; };\nstruct vc_s vc_bad = { 1, (V2i)5 };", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "struct vc_s { int a; V2i v; };\nstruct { struct vc_s s[2]; } vc_bad = { { { 1, { 2, 3 } }, { .v = (V2i)1.5 } } };", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "struct vc_s { int a; V2i v; };\nint vc_f(void) { static struct vc_s vc_bad = { 1, (V2i)5 }; return vc_bad.a; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V2I "struct vc_s { int a; V2i v; };\nstruct vc_s* vc_bad = &(struct vc_s){ 1, (V2i)5 };", BUSTER_WF_VL_VECTOR_CAST, false },
    { "typedef int V8i __attribute__((vector_size(32)));\nV8i vc_bad = (V8i)(__int128)5;", BUSTER_WF_VL_VECTOR_CAST, false },
};

// Where vector_size can't make a type, and what a vector can't be an operand of (#5573). BUSTER_WF_VL_V4 opens a function that has one of each.
#define BUSTER_WF_VL_VECTOR_CONSTANT "the vector_size attribute's argument is not an integer constant"
#define BUSTER_WF_VL_LANE "the vector_size attribute applies only to an integer type other than _Bool and to a real floating type"
#define BUSTER_WF_VL_VECTOR_SCALAR "invalid operands to a binary operator: a scalar that the vector's elements cannot hold without loss"
#define BUSTER_WF_VL_V4                                                                                                                                \
    "typedef int V4i __attribute__((vector_size(16))); typedef float V4f __attribute__((vector_size(16))); typedef int V2i __attribute__((vector_size(8)));\n" \
    "typedef short V8s __attribute__((vector_size(16)));\n"
#define BUSTER_WF_VL_IMPLICIT "a vector and an integer convert to each other only by a cast"
#define BUSTER_WF_VL_ARGUMENT "a structure, a union or a vector as the argument for a parameter that is none"
#define BUSTER_WF_VL_V4_USES                                                                                                                           \
    BUSTER_WF_VL_V4 "int take(int); int take_long(long); int take_char(char); int two(int, double); int seven(int, int, int, int, int, int, int); int any(); int more(int, ...); int half(V2i); " \
    "static inline __attribute__((always_inline)) int now(int x) { return x; } static inline __attribute__((always_inline)) int wide(__int128 x) { return !!x; } struct R { int m; }; int f(V4i v, V2i h, V4f x, struct R r, int* p, long l, int g) { "
static const WfVlRow wf_vl_vector_places[] = {
    // Sizes, and what is no size.
    { "int v __attribute__((vector_size(7)));", "the size of a vector is not a multiple of its elements' size", false },
    { "int v __attribute__((vector_size(2)));", "the size of a vector is not a multiple of its elements' size", false },
    { "int v __attribute__((vector_size(0)));", "the size of a vector is not positive", false },
    { "int v __attribute__((vector_size(-1)));", "the size of a vector is not positive", false },
    { "int v __attribute__((vector_size));", "the vector_size attribute takes one argument, the vector's size in bytes", false },
    { "int v __attribute__((vector_size()));", "the vector_size attribute takes one argument, the vector's size in bytes", false },
    { "int v __attribute__((vector_size(16, 16)));", BUSTER_WF_VL_VECTOR_CONSTANT, false },
    { "int v __attribute__((vector_size((8, 16))));", "not an integer constant expression", false },
    { "int v __attribute__((vector_size((int)(8.5 + 7.5))));", "not an integer constant expression", false },
    { "int v __attribute__((vector_size(__builtin_expect(16, 1)))); _Static_assert(sizeof(v) == 16, \"\");", NULL, true },
    { "int n = 16; int v __attribute__((vector_size(n)));", "not a constant in an integer constant expression: 'n'", false },
    { "int v __attribute__((vector_size(4))); enum { N = 8 }; int w __attribute__((vector_size(N * 2))); int x __attribute__((vector_size((int)8.5)));", NULL, true },
    // Elements.
    { "_Bool v __attribute__((vector_size(16)));", BUSTER_WF_VL_LANE, false },
    { "int* v __attribute__((vector_size(16)));", BUSTER_WF_VL_LANE, false },
    { "int v[2] __attribute__((vector_size(16)));", BUSTER_WF_VL_LANE, false },
    { "struct { int a; } v __attribute__((vector_size(16)));", BUSTER_WF_VL_LANE, false },
    { "void __attribute__((vector_size(16)))* v;", BUSTER_WF_VL_LANE, false },
    { "_Complex float v __attribute__((vector_size(16)));", BUSTER_WF_VL_LANE, false },
    { "int f(int) __attribute__((vector_size(16)));", "the vector_size attribute is not supported here", false },
    { "int (*f)(int) __attribute__((vector_size(16)));", BUSTER_WF_VL_LANE, false },
    { "int __attribute__((vector_size(16))) v __attribute__((vector_size(16)));", BUSTER_WF_VL_LANE, false },
    { "typedef int V __attribute__((vector_size(16))); typedef V W __attribute__((vector_size(16)));", BUSTER_WF_VL_LANE, false },
    { "typedef int* P; P __attribute__((vector_size(16))) v;", BUSTER_WF_VL_LANE, false },
    { "struct S { int a; int* b __attribute__((vector_size(16))); }; int n = sizeof(struct S);", BUSTER_WF_VL_LANE, false },
    { "struct S { __attribute__((vector_size(16))) struct { int a; } b; }; int n = sizeof(struct S);", BUSTER_WF_VL_LANE, false },
    { "struct S { const __attribute__((vector_size(16))) struct { int a; } b; }; int n = sizeof(struct S);", BUSTER_WF_VL_LANE, false },
    { "void f(void) { int* v __attribute__((vector_size(16))); }", BUSTER_WF_VL_LANE, false },
    { "void f(void) { typedef int V[2] __attribute__((vector_size(16))); }", BUSTER_WF_VL_LANE, false },
    { "void f(void) { int v[2] __attribute__((vector_size(16))); }", BUSTER_WF_VL_LANE, false },
    { "int f(int* a __attribute__((vector_size(16)))); int g(int* p) { return f(p); }", BUSTER_WF_VL_LANE, false },
    { "int f(a) int* a __attribute__((vector_size(16))); { return 0; }", BUSTER_WF_VL_LANE, false },
    { "unsigned long n = sizeof(int* __attribute__((vector_size(16))));", BUSTER_WF_VL_LANE, false },
    { "int __attribute__((vector_size(16)))* v; int __attribute__((vector_size(16))) w[2]; int __attribute__((vector_size(16))) (*f)(int); struct S { int a; int __attribute__((vector_size(16)))* b; }; unsigned long n = sizeof(int __attribute__((vector_size(16)))*);", NULL, true },
    // Operators.
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v + s); }", "invalid operands to a binary operator: vectors of two sizes", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v < s); }", "invalid operands to a binary operator: vectors of two sizes", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v & s); }", "invalid operands to a binary operator: vectors of two sizes", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v << (V8s)w); }", "invalid operands to a shift: vectors with two numbers of elements", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)((V8s)v >> w); }", "invalid operands to a shift: vectors with two numbers of elements", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x & x); }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v & x); }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x << 1); }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x | 1); }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v ^ g); }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v % x); }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v % g); }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v << g); }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x %= x); }", BUSTER_WF_VL_VECTOR_FLOATING, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)~x; }", "invalid operand of a unary operator: '~' of a pointer or a floating value", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v + p); }", "invalid operands to a binary operator: a vector and a value that is no number", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v * p); }", "invalid operands to a binary operator: a vector and a value that is no number", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(p + v); }", "invalid operands to a binary operator: a vector and a value that is no number", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v + r); }", "invalid operands to a binary operator: a vector and a value that is no number", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v << p); }", "invalid operands to a binary operator: a vector and a value that is no number", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v + l); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(l * v); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v < l); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v + d); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v + 2.5); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v & 0x1FFFFFFFFL); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v + 5000000000); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x * d); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x * 0.1); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x * (1.0 / 3)); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x + i); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x + 16777217); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x * (i * 2)); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)((l + 1) * v); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x * (2.0 * h)); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)((2.0 * h) * (x * (2.0 * x))); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)((V8s)v + i); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)((V8s)v + 70000); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v += l); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x *= d); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(x *= 0.1); }", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return (V4i)(v + h + 1L + 0xFFFFFFFFL + (short)1 + (l < 2)) + (V4i)(x * 2.0 * -0.5 * (1.0 / 4) + h + 3 + g + 16777216L) + (V4i)((V8s)v * -3 + 40000 + h) + (V4i)(2.0 * (x * (2.0 * x))) + (i << v) + (v << l) + (V4i)(x + (V4f)v); }", NULL, true },
    // The `*` behind `__typeof__(...)` and an attribute is a pointer's and no operator of the statement that a scalar beside a vector is looked for in.
    { BUSTER_WF_VL_V4 "void f(V4f* x, void* out, int i) { V4f a = *x; *(__typeof__(a * 0.5)*)out = a * 0.5 + (float)0.25; __typeof__(2 / a)* q = out; a = i ? a * 0.5 : *(V4f*)(__typeof__(a * 0.5)*)out; "
      "a = ({ __typeof__(a * 0.5) *const *r = (void*)&q; **r - 0.25 * a; }); *(int __attribute__((aligned(4)))*)out = 1; *q = a * 0.5; }",
      NULL, true },
    // A vector where a scalar has to be, and the other way round.
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return !v; }", "invalid operand of a unary operator: '!' of a vector", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return v && w; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { if (v) i = 1; return v; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return v ? v : w; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { while (v) i = 1; return v; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { switch (v) { case 1: return w; } return v; }", "a switch on a value that is no integer", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { v = 1; return v; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { v = i; return v; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { V4i z = 1; return z; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { V4i z = d; return z; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { v = s; return v; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { V4i z = s; return z; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { v = r; return v; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { r = v; return v; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { struct { V4i a; } z = { .a = s }; return z.a; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { int z = { v }; return v; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return s; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { V4i call(V4i); return call(s); }", "a value's type is incompatible with the structure or vector type of the object that it is for", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return i ? v : s; }", "operands of a conditional expression that don't go together", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return i ? v : r; }", "operands of a conditional expression that don't go together", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { return i ? p : v; }", "operands of a conditional expression that don't go together", false },
    { BUSTER_WF_VL_V4 "V4i f(V4i v, V4i w, V4f x, V2i s, short h, int i, unsigned u, long l, float g, double d, int* p, struct S { int a; } r) { V4i call(V4i); v = (V4i)x; w = x; V4i z = x; return call(x) + (i ? v : z); }", NULL, true },
    // A vector becomes an integer only by a cast, and a structure never does. Without a prototype any value is an argument.
    { BUSTER_WF_VL_V4_USES "return take(v); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4_USES "return take(v + v); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4_USES "return take(r); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4_USES "return take_char(v); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4_USES "return take_long(h); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4_USES "return two(v, 1.0); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4_USES "return seven(1, 2, 3, 4, 5, 6, v); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4_USES "return more(v); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4_USES "return now(v); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4_USES "return wide(v); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4_USES "long z = h; return !!z; }", BUSTER_WF_VL_IMPLICIT, false },
    { BUSTER_WF_VL_V4_USES "l = h; return !!l; }", BUSTER_WF_VL_IMPLICIT, false },
    { BUSTER_WF_VL_V4_USES "long z[2] = { 1, h }; return !!z[1]; }", NULL, false },
    { BUSTER_WF_VL_V4_USES "struct { int k; int m; } z = { .m = v }; return z.m; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V4_USES "__int128 z = v; return !!z; }", BUSTER_WF_VL_IMPLICIT, false },
    { BUSTER_WF_VL_V4_USES "long double z = v; return !!z; }", BUSTER_WF_VL_VECTOR_CAST, false },
    { BUSTER_WF_VL_V4_USES "return p[v]; }", "an array subscript that is no integer", false },
    { BUSTER_WF_VL_V4_USES "return p[x[0]]; }", "an array subscript that is no integer", false },
    { BUSTER_WF_VL_V4_USES "return v[h]; }", "an array subscript that is no integer", false },
    { BUSTER_WF_VL_V4_USES "return ((int*)p)[v]; }", "an array subscript that is no integer", false },
    { BUSTER_WF_VL_V4_USES "p[v] += 1; return 0; }", "an array subscript that is no integer", false },
    { BUSTER_WF_VL_V4_USES "return take(v[0]) + take_long((long)h) + any(v) + more(1, v, h) + any(r) + half((V2i)l) + now(v[1]) + wide((__int128)v); }", NULL, true },
    { BUSTER_WF_VL_V4_USES "l = (long)h; __int128 z = (__int128)v; p[v[1]] = v[g]; struct { int k; int m; } s = { .m = v[2] }; (void)v; return !!z + s.m + p[(char)g] + p[g > 1]; }", NULL, true },
    // The same in the initializers of static objects, which the reader of constants evaluates (#5983).
    { BUSTER_WF_VL_V4 "V4i v = 5;", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "void f(void) { static V4i v = 0; (void)v; }", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "struct R { int m; } r = 5;", BUSTER_WF_VL_VECTOR_VALUE, false },
    { BUSTER_WF_VL_V4 "V4i v = { 5 }; V4i w[2] = { 5 }; struct { int a; V4i b; } s = { 1, 2 };", NULL, true },
    { BUSTER_WF_VL_V4 "V4i v = (V4i){ 1 } + 2.5;", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4f v = (V4f){ 1 } * 0.1;", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i v = (V4i){ 1 } + 5000000000;", BUSTER_WF_VL_VECTOR_SCALAR, false },
    { BUSTER_WF_VL_V4 "V4i v = (V4i){ 1 } + (V4i)(V4f){ 1 } + 1L; V4f w = (V4f){ 1 } * 2.0 - 0.5; V4i x = (V4i){ 1 } & 0x80000000;", NULL, true },
    { BUSTER_WF_VL_V4 "V4i v = (V4i)((V4f){ 1 } | 1);", BUSTER_WF_VL_VECTOR_FLOATING, false },
    // `_Atomic` makes no difference to that: the value that is read has the plain type (#5754).
    { BUSTER_WF_VL_V4 "typedef _Atomic V4i A4i; V4i same(V4i); int take(int); int f(V4i v, V4f x, A4i* p, int g) { A4i z; z = v; *p = z; z = (V4i)x; V4i w = *p; w = g ? *p : v; return same(z)[0] + same(*p)[1] + w[2]; }", NULL, true },
    { BUSTER_WF_VL_V4 "typedef _Atomic V4i A4i; V4i same(V4i); int take(int); void f(V2i h, A4i* p) { *p = h; }", NULL, false },
    { BUSTER_WF_VL_V4 "typedef _Atomic V4i A4i; V4i same(V4i); int take(int); int f(V2i h) { A4i z; z = h; return 1; }", NULL, false },
    { BUSTER_WF_VL_V4 "typedef _Atomic V4i A4i; V4i same(V4i); int take(int); V2i f(A4i* p) { return *p; }", NULL, false },
    { BUSTER_WF_VL_V4 "typedef _Atomic V4i A4i; V4i same(V4i); int take(int); int f(A4i* p) { return take(*p); }", BUSTER_WF_VL_ARGUMENT, false },
    { BUSTER_WF_VL_V4 "typedef _Atomic V4i A4i; V4i same(V4i); int take(int); int f(A4i* p, V2i h, int g) { V2i w = g ? *p : h; return w[0]; }", NULL, false },
    // Wherever an expression can stand, a constant that the lanes don't hold is found at its end.
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = (v * 0.1) + ({ F k = v; k; }); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = (v * 0.1) + (F){ (v * 0.5)[0] }; return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = (v * 0.1) + (g ? v * 0.5 : v); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { n = (1L << 32) & (sizeof(int) | n); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { n = (g + 1L) & (sizeof(int) * n); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v += (v < 0.5)[1] != 0 ? 1.0f : 2.0f; v = (0.5 + v) * ((n)[0] > 0 ? 0.5f : 1.0f); v *= g ? 0.5f : 1.0f; v = (v * 0.5) + (F){ g }; n = sizeof(int) | n; return g; }", NULL, true },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = ((double)3 / v) / (v[0] > 0 ? 0.5f : 1.0f) / (g ? 1.0f : 4.0f); g ? (void)(v *= 0.5) : (void)(v = v / 0.25); return g; }", NULL, true },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { return (int)(v * 0.1)[0]; return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { if ((v * 0.1)[0]) { } return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { while ((v * 0.1)[0]) { } return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { for (; (v * 0.1)[0]; ) { } return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { for (int i = 0; i < 1; i += 1, v *= 0.1) { } return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { do { } while ((v * 0.1)[0]); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { switch ((int)(v * 0.1)[0]) { } return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { F x = v * 0.1; v = x; return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { F x[2] = { v, v * 0.1 }; v = x[0]; return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = g ? v * 0.1 : v; return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = (g, v * 0.1); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = ({ F k = v; k * 0.1; }); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = ({ float w = 1; F k = v * 0.1; (void)w; k; }); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { take(1, v * 0.1, 2); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { g = g && (v * 0.1)[0]; return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = v * (v + 0.1); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = (0.25 * v - 0.3) * 2.0; return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = v + (d + 1.0); return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { n = n + 5000000000; return g; }", NULL, false },
    { "typedef float F __attribute__((vector_size(16))); typedef int N __attribute__((vector_size(16))); void take(int, F, int); int f(F v, N n, double d, int g) { v = (0.5 * v + 1.0) * (v - 0.25); n = n + 5L; v *= 0.5; v = v * __builtin_inf(); for (; (v * 2.0)[0]; ) { } return g; }", NULL, true },
};

// What clang takes: it rounds an odd size up, drops the attribute from a struct and an enumerator, and makes every lane of a scalar arm of `?:`.
// gcc refuses all but the size of 8,192 and the last but one.
static const WfVlRow wf_vl_vector_limits[] = {
    { "int v __attribute__((vector_size(12)));", "a vector whose number of elements is not a power of 2 is not supported", false },
    { "int v __attribute__((vector_size(8192)));", "a vector of more than 4096 bytes is not supported", false },
    { "int v __attribute__((vector_size(1ull << 33)));", "a vector of more than 4096 bytes is not supported", false },
    { "int v __attribute__((vector_size(4096)));", NULL, true },
    { "_Atomic int __attribute__((vector_size(16))) v;", BUSTER_WF_VL_LANE, false },
    { "enum { A __attribute__((vector_size(16))) };", "the vector_size attribute is not supported here", false },
    { "struct __attribute__((vector_size(16))) S { int a; };", "the vector_size attribute is not supported here", false },
    { "struct S { int a; } __attribute__((vector_size(16)));", "the vector_size attribute is not supported here", false },
    // In a structure that nothing uses they don't matter.
    { "struct S { int k, v __attribute__((vector_size(8192))); }; int f(void) { return 0; }", NULL, true },
    { "struct S { int k, v __attribute__((vector_size(12))); }; int f(void) { return 0; }", NULL, true },
    { "struct S { int k; _Atomic int __attribute__((vector_size(16))) v; }; int f(void) { return 0; }", NULL, true },
    { "struct S { int k, v __attribute__((vector_size(8192))); }; int f(struct S* s) { return s->k; }", "a vector of more than 4096 bytes is not supported", false },
    { "typedef int V __attribute__((vector_size(16))); V f(V v, int i) { return i ? v : 1; }", "operands of a conditional expression that don't go together", false },
    { "typedef int V __attribute__((vector_size(16))); V f(V v, long double d) { return v + d; }", BUSTER_WF_VL_VECTOR_SCALAR, false },
};

// Arithmetic on vectors in a static initializer, which the constant evaluator can't do lane by lane (#6038).
#define BUSTER_WF_VL_VECTOR_STATIC "initializer element is not a compile-time constant: unsupported vector expression"
// Arithmetic on vectors in a static initializer, lane by lane (#6084). const_values.c has the values.
static const WfVlRow wf_vl_vector_static[] = {
    { BUSTER_WF_VL_V2I "V2i vc_value = -(V2i)5LL;", NULL, true },
    { BUSTER_WF_VL_V2I "V2i vc_value = (V2i)5LL + 3;", NULL, true },
    { BUSTER_WF_VL_V2I "V2i vc_value[1] = { (V2i)5LL - (V2i)6LL };", NULL, true },
    { BUSTER_WF_VL_V2I "V2i vc_value = { 1 }; V2i vc_f(void) { static V2i vc_limit = -((V2i)5LL); return vc_limit; }", NULL, true },
};

static const WfVlRow wf_vl_atomic[] = {
    { "_Atomic int atm_a; void atm_f(void) { atm_a *= (__int128)2; }", NULL, true },
    { "_Atomic long atm_a; void atm_f(void) { atm_a /= (long double)2; }", NULL, true },
    { "_Atomic double atm_a; void atm_f(void) { atm_a += (long double)2; }", NULL, true },
    { "_Atomic float atm_a; void atm_f(void) { atm_a *= (__int128)2; }", NULL, true },
    { "_Atomic double atm_a; void atm_f(void) { atm_a %= 2; }", "'%', a shift or a bitwise operator on a floating value", false },
};

// Updates of _Atomic pointers, structs and types of 16 bytes that C refuses, and _Atomic itself in front of a type that has no size (#5754).
static const WfVlRow wf_vl_atomic_objects[] = {
    { "extern _Atomic struct Open ao_o;", "an _Atomic type of an incomplete type", false },
    { "_Atomic(struct Open)* ao_o;", "an _Atomic type of an incomplete type", false },
    { "void ao_f(int* _Atomic* p) { *p &= 1; }", "invalid operands to a binary operator: a pointer", false },
    { "void ao_f(void (*_Atomic* p)(void)) { *p *= 2; }", "invalid operands to a binary operator: a pointer", false },
    { "void ao_f(int* _Atomic* p) { *p += 1.5; }", "a floating value and a pointer cannot be converted to each other", false },
    { "void ao_f(int* _Atomic* p, int* q) { *p += q; }", "invalid operands to a binary operator: a pointer", false },
    { "void ao_f(struct Open* _Atomic* p) { ++*p; }", "arithmetic on a pointer to an incomplete struct or union", false },
    { "void ao_f(struct Open* _Atomic* p) { *p += 1; }", "arithmetic on a pointer to an incomplete struct or union", false },
    { "void ao_f(_Atomic Pair* p) { ++*p; }", "invalid operands to a binary operator: a struct or union value", false },
    { "void ao_f(_Atomic Pair* p) { (*p)--; }", "invalid operands to a binary operator: a struct or union value", false },
    { "void ao_f(_Atomic Pair* p, Pair q) { *p += q; }", "invalid operands to a binary operator: a struct or union value", false },
    { "long ao_f(_Atomic Pair* p) { return *p; }", "a struct or union value cannot be converted to a scalar type", false },
    { "void ao_f(_Atomic __int128* p, Pair q) { *p = q; }", "a struct or union value cannot be converted to a scalar type", false },
    { "void ao_f(_Atomic __int128* p) { *p %= 1.0; }", "'%', a shift or a bitwise operator on a floating value", false },
    { "void ao_f(_Atomic long double* p) { *p <<= 2; }", "'%', a shift or a bitwise operator on a floating value", false },
    { "void ao_f(_Atomic(double _Complex)* p) { *p |= 2; }", "invalid operands to a binary operator with a complex operand", false },
    { "Pair ao_p; _Atomic Pair ao_a = ao_p;", "initializer element is not a compile-time constant", false },
};

// An atomic pointer whose steps have a size that only the running program knows. gcc takes both rows, and clang the first.
static const WfVlRow wf_vl_atomic_steps[] = {
    { "void ao_f(int n, void* v) { int (*_Atomic* p)[n] = v; ++*p; }", NULL, false },
    { "void ao_f(int n, void* v) { int (*_Atomic* p)[n] = v; *p += 2; }", NULL, false },
    { "void* ao_f(int n, void* v) { int (*_Atomic* p)[n] = v; *p = v; return *p; }", NULL, true },
};

static const char* const wf_vl_splices[] = {
    "#if 0\n#endi\\\nf\nint good;\n",
    "#if 0\n#\\\nendif\nint good;\n",
    "#if 0\nint bad;\n#el\\\nse\nint good;\n#endif\n",
    "#if 0\nint bad;\n#e\\\nlif 1\nint good;\n#endif\n",
    "#if 0\n#if 1\nint bad;\n#endi\\\nf\nint bad2;\n#el\\\nse\nint good;\n#endif\n",
    "#if 0\n#en\\\n\\\ndif\nint good;\n",
    "#if 0\n#\\\n\\\nendif\nint good;\n",
    "#if 0\n  #  endi\\\nf\nint good;\n",
    "#if 0\n#ifd\\\nef X\nint bad;\n#endif\nint good;\n",
    "#if 0\n/*.....................................................*/\n#endi\\\nf\nint good;\n",
    "#if 0\n/*..........................................................*/\n#endi\\\nf\nint good;\n",
    "#if 0\n#define X 1 \\\n#endif\nint bad;\n#endif\nint good;\n",
    "#if 0\n  /* c */ \\\n  #endif\nint good;\n",
    "#if 0\n#\014endif\nint good;\n",
    "#if 0\n#\013endif\nint good;\n",
    "#if 0\n#/* c */endif\nint good;\n",
    "#if 0\n#/* c\nd */endif\nint good;\n",
    "#if 0\nint bad;\n#\014/* c */el\\\nif 1\nint good;\n#endif\n",
    "#if 0\n#/* c */if 1\nint bad;\n#/* c */endi\\\nf\nint bad2;\n#/* c */el\\\nse\nint good;\n#endif\n",
    "#if 0\n#/\\\n*c*/endif\nint good;\n",
    "#if 0\n#// endif\n#endif\nint good;\n",
    "#/* c */if 1\nint good;\n#\014/* c */endif\n",
    "#/* c */define X 1\nint good = X;\n",
    "#/* c */def\\\nine X 1\nint good = X;\n",
    "int good;\n#/* unterminated\n",
    "int good;\n#/* unterminated",
    "int good;\n#\\\n/* unterminated\n",
    "#define S \"a\\\\\nb\"\nint before = 1;\nint main(void) { return 0; }\nint after = 2;\n",
    "#define S \"p\\\\\n\"q\" /* \" */\nint before = 1;\nint after = 2;\n",
    "#define C '\\\\\nn'\nint before = C;\nint after = 2;\n",
    "#line 7 \"a\\\\\nb\"\nint after = 2;\n",
    "#if 0\n\"a\\\\\n#endif\n#define S \"p\\\\\n\"q\"\n#endif\nint after;\n",
    "const char s[] = \"p\\\\\n\\\"q\";\nint after = 2;\n",
    "const char s[] = \"p\\\\\n\\\"q\"; const char t[] = \"x\";\nint after = 2;\n",
    "const int s[] = L\"p\\\\\n\\\"q\";\nint after = 2;\n",
    "const char s[] = \"p\\\\\nq;\nconst char t[] = \"x\";\n",
    "#define \\\nM 5\n#ifdef M\nint good;\n#endif\n",
    "#define\\\n M 5\n#ifdef M\nint good;\n#endif\n",
    "int a; /* x *\\\n/ int b;\n/* y */ int c;",
    "int a; /* x *\\\n/ int b;",
    "int a; /* x *\\\n\\\n/ int b;",
    "#define M 1 /* x *\\\n/ + 2\nint a[M];\nint b;",
    "#define M 1 /\\\n/ x /* y\nint a[M];\nint b;",
    "#define M 1 /\\\n* x\n y */ + 2\nint a[M];\nint b;",
    "#if 0 /* x *\\\n/\nint bad;\n#else /* x *\\\n/\nint good;\n#endif /* x *\\\n/",
    "int f(void) <\\\n% return 1; %\\\n>",
    "%\\\n:define Q 5\nint q<\\\n:Q:\\\n>;",
    "%\\\n:if 0\nint bad;\n%\\\n:else\nint good;\n%\\\n:endif",
    "int ab\\ \nc;",
    "#define M 1 + \\ \n 2\nint a[M];\nint b;",
    "#def\\ \nine M\\ \nN 2\nint a[MN];",
    "#include \"splice.\\ \nh\"\nint b;",
    "// x \\ \nint a;\nint b;",
    "// x \\\t\nint a; \\ \nint c;\nint b;",
    "int a; /\\ \n* int b; */ int c;",
    "int a; /\\ \n/ int b; \\ \n int d;\nint c;",
    "int a; /* x *\\ \n/ int b;",
    "int t = 2; \\ \n#define Q 7\nint a;",
    "const void *p = L\\ \n\"x\";",
    "#if 0\nx \\ \n#endif\nint bad;\n#endif\nint good;",
    "#if 0\nx /\\ \n* y\n#endif\n*/\n#endif\nint good;",
    "int a; /* x\nint b;\n",
    "int a;/*",
    "int a; /*/",
    "int a; /* x */",
    "int a; // /* x",
    "#define M 1 /* x\nint b;\n",
    "#undef M /* x\nint b;\n",
    "#pragma x /* x\nint b;\n",
    "#include \"splice_open.h\"\nint b; /* x */",
};

static const WfVlRow wf_vl_open_string[] = {
    { "const char s[] = \"abc;\nint lost = 1;\nconst char t[] = \"x\";\nint after;\n", NULL, false },
    { "const char s[] = \"abc\ndef\";\nint after;\n", NULL, false },
    { "const char s[] = \"a\\\";\nconst char t[] = \"x\";\n", NULL, false },
    { "const char s[] = \"a\\\\\n\";\nint after;\n", NULL, false },
    { "const char s[] = \"abc\\\ndef;\nconst char t[] = \"x\";\n", NULL, false },
    { "const char s[] = \"abc\\ \ndef;\nconst char t[] = \"x\";\n", NULL, false },
    { "const int s[] = L\"abc;\nconst char t[] = \"x\";\n", NULL, false },
    { "const char s[] = u8\"abc;\nconst char t[] = \"x\";\n", NULL, false },
    { "int a;\nconst char *s = \"", NULL, false },
    { "const char s[] = \"abc\\\"", NULL, false },
    { "int f(const char *);\nint g(void) { return f(\"abc);\n}\nconst char t[] = \"x\";\n", NULL, false },
    { "#define Q \"abc\nconst char s[] = Q;\nconst char t[] = \"x\";\n", NULL, false },
    { "#define Q \"abc\\\"\nconst char s[] = Q;\nconst char t[] = \"x\";\n", NULL, false },
    { "#define Q \"\nconst char s[] = Q;\nconst char t[] = \"x\";\n", NULL, false },
    { "#define Q \"ab\\\nc\nconst char s[] = Q;\nconst char t[] = \"x\";\n", NULL, false },
    { "#define Q L\"abc\nconst int s[] = Q;\nconst char t[] = \"x\";\n", NULL, false },
    { "#define Q(a) a \"abc\nconst char s[] = Q(\"z\");\nconst char t[] = \"x\";\n", NULL, false },
    { "#define I(x) x\nconst char s[] = I(\"abc\n);\nconst char t[] = \"x\";\n", NULL, false },
    { "#define E(x)\nE(\"abc);\nconst char t[] = \"x\";\n", NULL, false },
    { "#define J(a, b) a##b\nconst char s[] = J(\"abc\n, x);\nconst char t[] = \"x\";\n", NULL, false },
    { "#if \"abc\n#endif\nconst char t[] = \"x\";\n", NULL, false },
    { "#if 0 && \"abc\n#endif\nconst char t[] = \"x\";\n", NULL, false },
    { "#if 0\n#elif \"abc\n#endif\nconst char t[] = \"x\";\n", NULL, false },
    { "#define Q \"abc\n#if Q\n#endif\nconst char t[] = \"x\";\n", NULL, false },
    { "#if __has_include(\"abc.h)\n#endif\nconst char t[] = \"x\";\n", NULL, false },
    { "#ident \"abc\nconst char t[] = \"x\";\n", NULL, false },
    { "const char s[] = \"abc\\\ndef\";\nint after;\n", NULL, true },
    { "const char s[] = \"abc\\ \t\ndef\";\nint after;\n", NULL, true },
    { "#define Q \"abc\\ \ndef\"\nconst char s[] = Q;\nint after;\n", NULL, true },
    { "const char s[] = \"a\tb\";\nint after;\n", NULL, true },
    { "#if 0\n\"abc\n#endif\nconst char t[] = \"x\";\nint after;\n", NULL, true },
    { "#if 0\n#error don\"t\n#endif\nconst char t[] = \"x\";\nint after;\n", NULL, true },
    { "#if 1\n#elif \"abc\n#endif\nconst char t[] = \"x\";\nint after;\n", NULL, true },
    { "// \"abc\nconst char t[] = \"x\";\n/* \"abc\n*/ int after;\n", NULL, true },
    { "#warning don\"t\nconst char t[] = \"x\";\nint after;\n", NULL, true },
    { "#pragma x \"abc\nconst char t[] = \"x\";\nint after;\n", NULL, true },
    { "#undef X \"abc\n#ifdef X \"abc\n#else \"abc\n#endif \"abc\nconst char t[] = \"x\";\nint after;\n", NULL, true },
    { "#define Q \"abc\n#define F(a) a \"abc\nconst char t[] = \"x\";\nint after;\n", NULL, true },
    { "#define E(x)\n#define Q \"abc\nE(Q)\nconst char t[] = \"x\";\nint after;\n", NULL, true },
    { "#define E(x)\nE(\"abc\n)\nconst char t[] = \"x\";\nint after;\n", NULL, true },
    { "#define E(x)\nE(L\"abc)\n)\nconst char t[] = \"x\";\nint after;\n", NULL, true },
    { "#define E(x)\n#if 1 E(\"abc\")\nint in;\n#endif\nint after;\n", NULL, true },
};

static const WfVlRow wf_vl_bit_field[] = {
    { "struct A { unsigned a : 33; }; int f(struct A* p) { return p->a; }", NULL, false },
    { "struct __attribute__((packed)) A { unsigned char x : 3; unsigned c : 64; }; void f(struct A* p) { p->c = 1; }", NULL, false },
    { "struct A { char a : 9; }; int f(struct A* p) { return p->a; }", NULL, false },
    { "struct A { short a : 17; }; int f(struct A* p) { return p->a; }", NULL, false },
    { "struct A { long a : 65; }; long f(struct A* p) { return p->a; }", NULL, false },
};

// A bit-field has an integer type (C17 6.7.2.1p5), whether an attribute stands in front of its declarator or not (#5564, #5573).
static const WfVlRow wf_vl_bit_field_type[] = {
    { "struct A { float a : 4; int k; }; int f(struct A* p) { return p->k; }", NULL, false },
    { "struct A { double : 4; int k; }; int f(struct A* p) { return p->k; }", NULL, false },
    { "struct A { int *a : 4; int k; }; int f(struct A* p) { return p->k; }", NULL, false },
    { "struct A { int (*a) : 4; int k; }; int f(struct A* p) { return p->k; }", NULL, false },
    { "struct B { int x; }; struct A { struct B a : 4; int k; }; int f(struct A* p) { return p->k; }", NULL, false },
    { "enum E; struct A { enum E a : 3; int k; }; int f(struct A* p) { return p->k; }", NULL, false },
    { "struct A { int k, *__attribute__((unused)) a : 4; }; int f(struct A* p) { return p->k; }", NULL, false },
    { "struct A { int k, __attribute__((vector_size(16))) a : 4; }; int f(struct A* p) { return p->k; }", NULL, false },
    { "typedef int V __attribute__((vector_size(16))); struct A { V a : 4; int k; }; int f(struct A* p) { return p->k; }", NULL, false },
    { "typedef enum E { X, Y = 3 } T; struct A { const T a : 4, (b) : 3; volatile unsigned g : 2; _Bool h : 1; __int128 : 3; int k; }; int f(struct A* p) { return p->k + p->b; }", NULL, true },
};

// A named one of any width is refused; one without a name only takes room (#6221).
static const WfVlRow wf_vl_i128_bit_field[] = {
    { "struct A { __int128 a : 70; }; long f(struct A* p) { return p->a >> 64; }", NULL, false },
    { "struct A { int k; unsigned __int128 a : 40; }; int f(struct A* p) { return p->k; }", NULL, false },
    { "typedef __int128 T; union U { int k; const T a : 1; } u;", NULL, false },
    { "typedef unsigned __int128 T; struct __attribute__((packed)) A { char c; T a : 128; } a;", NULL, false },
    { "int f(void) { struct { int k : 3; __typeof__((__int128)1) a : 64; } s = { 1, 2 }; return s.k; }", NULL, false },
    { "int f(int a) { struct S { __int128 b : 100; }; struct S s; s.b = a; return (int)s.b; }", NULL, false },
    { "struct A { char c; __int128 : 70; char d; }; _Static_assert(__builtin_offsetof(struct A, d) == 10, \"d\");", NULL, true },
    { "struct A { char c; unsigned __int128 : 0; char d; }; _Static_assert(__builtin_offsetof(struct A, d) == 16, \"d\");", NULL, true },
    { "struct A { __int128 a; long b : 40; }; __int128 f(struct A* p) { return p->a + p->b; }", NULL, true },
};

static const WfVlRow wf_vl_generic_const[] = {
    { "_Static_assert(_Generic(x, int: 0, default: 1), \"m\");", "static assertion failed: m", false },
    { "_Static_assert(_Generic(x, long: 1), \"m\");", "no association of a _Generic has the type of its controlling expression", false },
    { "_Static_assert(_Generic(x, int: y, default: 1), \"m\");", "not a constant in an integer constant expression: 'y'", false },
    { "_Static_assert(_Generic(x, int: 1 5, default: 1), \"m\");", NULL, false },
    { "enum { A = _Generic(x, int: y, default: 1) };", "not a constant in an integer constant expression: 'y'", false },
    { "enum { A = 1 + _Generic(x, int: _Generic(y, long: y, default: 1), default: 1) };", "not a constant in an integer constant expression: 'y'", false },
    { "enum { A = _Generic(x, long: 1) };", "no association of a _Generic has the type of its controlling expression", false },
    { "int a[_Generic(x, int: y, default: 1)];", NULL, false },
    { "int a[_Generic(x, long: 5)];", NULL, false },
    { "int r = _Generic(x, int: y, default: 1);", "not a compile-time constant", false },
    { "int r = _Generic(x, long: 7);", "no association of a _Generic has the type of its controlling expression", false },
    { "double r = _Generic(x, int: y, default: 1);", "not a compile-time constant", false },
    { "double r = _Generic(x, long: 7);", "no association of a _Generic has the type of its controlling expression", false },
    { "int f(int v) { switch (v) { case _Generic(x, int: y, default: 1): return 1; } return 0; }", NULL, false },
};

static const WfVlRow wf_vl_generic_deep[] = {
    { "_Static_assert(G17(1), \"m\");", NULL, false },
    { "enum { A = G17(1) };", NULL, false },
    { "int a[G17(1)];", NULL, false },
    { "int* r = G17(&x);", NULL, false },
    { "int r = G17(1);", NULL, false },
};

static const WfVlRow wf_vl_string[] = {
    { "int x = \"abc\"[4];", NULL, false },
    { "int x = \"abc\"[-1];", NULL, false },
    { "int x[] = { 1, \"7\"[2] };", NULL, false },
    { "int x = L\"ab\"[3];", NULL, false },
    { "int x = \"ab\" \"c\"[4];", NULL, false },
    { "int x = \"ab\"[\"c\"[0]];", NULL, false },
    { "int x = (\"abc\")[4];", NULL, false },
    { "int x = 4[\"abc\"];", NULL, false },
    { "int x = *(\"abc\" + 4);", NULL, false },
    { "double x = (\"abc\")[4];", NULL, false },
    { "double x = 4[\"abc\"] + 0.5;", NULL, false },
    { "enum { E = (\"abc\")[4] };", NULL, false },
    { "enum { E = (2 + 2)[\"abc\"] };", NULL, false },
    { "int x[1.0[\"abc\"]];", NULL, false },
    { "void f(void) { switch (0) { case \"abc\"[9]: break; } }", NULL, false },
    { "unsigned short x[] = u\"\\x10000\";", NULL, false },
    { "unsigned x[] = U\"\\x100000000\";", NULL, false },
    { "const void* x = u\"a\" \"\\x12345\";", NULL, false },
    { "unsigned long x = sizeof(u\"\\x10000\");", NULL, false },
    { "const void* x = u\"a\" U\"b\";", NULL, false },
    { "const void* x = u8\"a\" L\"b\";", NULL, false },
    { "int f(void) { return sizeof(L\"a\" u\"b\"); }", NULL, false },
    { "const char x[] = \"\\x100\";", NULL, false },
    { "const char x[] = \"a\\x4142z\";", NULL, false },
    { "const char x[] = \"\\777\";", NULL, false },
    { "const char x[] = u8\"\\x100\";", NULL, false },
    { "const char x[] = u8\"a\\x4142z\";", NULL, false },
    { "const char x[] = u8\"\\777\";", NULL, false },
    { "const char* x = \"a\" \"\\x1ff\";", NULL, false },
    { "unsigned long x = sizeof(\"\\400\");", NULL, false },
    { "const char x[] = \"\\u00e9\\x100\";", NULL, false },
    { "const char x[] = \"\\u00e9\\400\";", NULL, false },
    { "const char x[] = \"\\x100000000\";", NULL, false },
    { "const char* f(void) { return \"\\x1ff\"; }", NULL, false },
};

static const WfVlRow wf_vl_string_escape[] = {
    { "const char x[] = \"\\x\";", NULL, false },
    { "const int x[] = L\"\\x\";", NULL, false },
    { "const char* f(void) { return \"\\x\"; }", NULL, false },
    { "const void* f(void) { return L\"a\\xg\"; }", NULL, false },
    { "const char* f(void) { return \"a\" \"\\u12\"; }", NULL, false },
    { "const char x[] = \"\\u12\";", NULL, false },
    { "const char x[] = u8\"\\U0010fff\";", NULL, false },
    { "const char x[] = \"\\ud800\";", NULL, false },
    { "const void* f(void) { return U\"\\udfff\"; }", NULL, false },
    { "const char x[] = \"\\U00110000\";", NULL, false },
    { "const char* f(void) { return \"\\u0041\"; }", NULL, false },
    { "const char x[] = \"\\u009f\";", NULL, false },
    { "char x[2] = \"ab\\u12\";", NULL, false },
    { "int f(void) { return sizeof(\"\\x\"); }", NULL, false },
    { "int f(void) { return sizeof(sizeof(\"\\x\")); }", NULL, false },
    { "int g(const char*); int x = sizeof(g(\"\\u12\"));", NULL, false },
    { "int f(void) { return _Generic(0, int: 1, default: \"\\x\"); }", NULL, false },
    { "_Static_assert(1, \"\\u12\");", NULL, false },
    { "struct s { int a; _Static_assert(1, \"\\x\"); };", NULL, false },
    { "int f(void) { return 1 ? 2 : \"\\x\"[0]; }", NULL, false },
    { "#define S(x) #x\nconst char x[] = S(\\u12);", NULL, false },
    { "#define S(x) #x\nconst char* f(void) { return S(\\x); }", NULL, false },
    { "#define A(x) x\nconst char x[] = A(\"\\x\");", NULL, false },
    { "#line 3 \"\\x\"\nint x;", NULL, false },
    { "const int x[] = L\"\xe9\";", "illegal character encoding", false },
    // One that is only spelled or dropped is never decoded.
    { "#define S(x) #x\nconst char x[] = S(\"\\x\");", NULL, true },
    { "#define D(x) 1\nint x = D(\"\\u12\");", NULL, true },
    { "#define B \"\\x\"\nint x;", NULL, true },
    { "#if 0\nconst char* x = \"\\ud800\";\n#endif\nint x;", NULL, true },
    { "#pragma foo \"\\x\"\nint x;", NULL, true },
    { "const char x[] = \"\\u0024\\u0040\\u0060\\u00a0\\ud7ff\\ue000\\U0010ffff\";", NULL, true },
    { "const char x[] = \"\\x\\\n41\\u00\\\ne9\";", NULL, true },
};

static const WfVlRow wf_vl_pragma[] = {
    { "_Pragma(\"once\") int x;", NULL, false },
    { "_Pragma(\"push_macro(\\\"X\\\")\") int x;", NULL, false },
    { "_Pragma(\"pop_macro(\\\"X\\\")\") int x;", NULL, false },
    { "#define CAT(a,b) a##b\n#define RESTORE CAT(_Pra,gma)(\"pop_macro(\\\"X\\\")\")\nRESTORE int x;", NULL, false },
    { "_Pragma(1) int x;", NULL, false },
    { "int x = 1 _Pragma(\"pack(1)\") + 2;", NULL, false },
    { "int x; _Pragma", NULL, false },
};

static const WfVlRow wf_vl_address[] = {
    { "int x = (int)(long)&arr[1];", NULL, false },
    { "unsigned long t = (unsigned long)&arr[1] | 1;", NULL, false },
    { "long d = &arr[1] - &brr[0];", NULL, false },
    { "int c = &arr[1] < &brr[0];", NULL, false },
    { "long m = (long)&arr[1] * 2;", NULL, false },
    { "int* q = &arr[1] + (long)&arr[0];", NULL, false },
    { "short s = (long)arr;", NULL, false },
    { "int* r = -arr;", NULL, false },
    { "int fn(void); int (*fp)(void) = fn; int (*q)(void) = *fp;", NULL, false },
    { "int fn(void); int (*fp)(void) = fn; int (*q)(void) = &*fp;", NULL, false },
    { "int fn(void); int (*fp[1])(void) = {fn}; int (*q)(void) = **fp;", NULL, false },
    { "int fn(void); int f(void) { int (*fp)(void) = fn; static int (*q)(void) = *fp; return q(); }", NULL, false },
    { "int fn(void); int (*q)(void) = *(int (**)(void))fn;", NULL, false },
    { "int fn(void); int (*q)(void) = fn[0];", NULL, false },
    { "int f(void) { static long d = (char*)&arr[1] - (char*)&brr[1]; return (int)d; }", NULL, false },
    { "int x = (int)(long)&\"XY\"[1];", NULL, false },
    { "const char* p = &(\"XY\"[0] + 1);", NULL, false },
    { "const char* p = &+\"XY\"[1];", NULL, false },
    { "const char* p = &\"XY\"[arr[0]];", NULL, false },
    { "double x = arr[1];", NULL, false },
    { "double x = arr[1] + 0.5;", NULL, false },
    { "double x = &arr[1];", NULL, false },
    { "double x = \"ab\";", NULL, false },
    { "double x = (long)\"ab\";", NULL, false },
    { "double x = (\"ab\" + arr[0])[1];", NULL, false },
    { "double x = 1 ? arr[1] : 2.0;", NULL, false },
    { "int x = 1.5 + arr[1];", NULL, false },
    { "double y = 1.5; double x = y;", NULL, false },
    { "double g(void); double x = g();", NULL, false },
    { "double g(int); double x = g(3) * 0.5;", NULL, false },
    { "double x[2] = {1, arr[1]};", NULL, false },
    { "struct { float f; } x = {arr[1]};", NULL, false },
    { "void f(void) { static double x = arr[1]; }", NULL, false },
    { "_Complex double x = arr[1];", NULL, false },
    { "int x = *(unsigned char*)\"ab\";", NULL, false },
    { "double x = ({ 3; });", "statement expression not allowed at file scope", false },
    { "int x = ({ 3; });", "statement expression not allowed at file scope", false },
    { "int g(int); int x = g(3);", NULL, false },
    { "double g(void); double x = 1 ? g() : 1;", NULL, false },
    // A compound literal of a function has automatic storage (C17 6.5.2.5p5).
    { "int* f(void) { static int* p = &(int){ 5 }; return p; }", "it names an automatic object", false },
    { "int* f(void) { static int* p[] = { 0, (int[]){ 7, 8 } }; return p[1]; }", "it names an automatic object", false },
    { "struct S { int* p; }; int* f(void) { static struct S s = { &(int){ 5 } }; return s.p; }", "it names an automatic object", false },
    { "int* f(void) { static _Thread_local int* p = &(int){ 5 }; return p; }", "it names an automatic object", false },
    { "int f(void) { int n = 1; static int* p = &n; return *p; }", "it names an automatic object", false },
    // Objects without a value: not `const`, volatile, weak, another member of a union, outside the array, of another type.
    { "int n = 1; int x = n;", "it reads an object 'n'", false },
    { "const volatile int n = 1; int x = n;", "it reads an object 'n'", false },
    { "const int n __attribute__((weak)) = 1; int x = n;", "it reads an object 'n'", false },
    { "extern const int n; int x = n;", "it reads an object 'n'", false },
    { "const union { int i; float f; } u = { 1 }; float x = u.f;", "it reads an object 'u'", false },
    { "const union { int i; float f; } u = { .f = 1 }; int x = u.i;", "it reads an object 'u'", false },
    { "const int a[2] = { 1, 2 }; int x = a[2];", "it reads an object 'a'", false },
    { "const int a[2][2] = { 1, 2, 3 }; int x = a[0][2];", "it reads an object 'a'", false },
    { "const int n = 1; unsigned x = *(const unsigned*)&n;", "it reads an object 'n'", false },
    { "const struct { volatile int v; } s = { 1 }; int x = s.v;", "it reads an object 's'", false },
    { "const int a[2] = { 1, 2 }; const int* const end = a + 2; int x = *end;", "it reads an object 'end'", false },
    { "int f(void) { const int n = n; static int x = n; return x; }", "it reads an object 'n'", false },
    { "int f(int k) { const int n = k; static int x = n; return x; }", "it reads an object 'n'", false },
    { "int f(void) { const int a = 1; { int a = 2; static int x = a; return x; } }", "it reads an object 'a'", false },
    { "int f(void) { { const int a = 1; } { const int a; static int x = a; return x; } }", "it reads an object 'a'", false },
    { "int x = ((int[]){ 1, 2 })[1];", NULL, false },
    // What an operator doesn't take is an error in an operand that isn't evaluated, too.
    { "double d; int x = 1 ? 3 : (int)(d & 255);", "invalid operands to a binary operator", false },
    { "int x = 1 ? 3 : (1 << 2.5);", "invalid operands to a binary operator", false },
    { "int x = 1 ? 3 : (brr + arr != 0);", "invalid operands to a binary operator", false },
    { "int x = 1 ? 3 : (int)~2.5;", "invalid operand to a unary operator", false },
    { "int x = 1 ? 3 : -arr;", "invalid operand to a unary operator", false },
    { "int x = 1 ? 3 : --1;", "is not an lvalue", false },
    { "int n; int x = 1 ? 3 : ++(n + 1);", "is not an lvalue", false },
    { "int f(void); int x = 1 ? 3 : (f() = 2);", "is not an lvalue", false },
    { "int x = 1 ? 3 : (arr = 0, 1);", "is not an lvalue", false },
    { "int n; int x = 1 ? 3 : &(n + 1) != 0;", "is not an lvalue", false },
    { "const int k = 3; int x = 1 ? 3 : (k = 2);", "a const object cannot be changed", false },
    { "struct S { int n; } s; int x = 0 && s;", "a struct or union value cannot be converted", false },
    { "struct S { int n; } s; int x = 1 || s;", "a struct or union value cannot be converted", false },
    { "struct S { int n; } s; int x = 1 ? 3 : !s;", "a struct or union value cannot be converted", false },
    { "struct S { int n; } s; int x = 1 ? 3 : (s ? 1 : 2);", "a struct or union value cannot be converted", false },
    { "struct S { int n; } s; int x = 1 ? 3 : (int)s;", "a struct or union value cannot be converted", false },
    { "void f(void); int x = 0 && f();", "a void expression cannot be used as a value", false },
    { "typedef int V __attribute__((vector_size(16))); V v; int x = 0 && v;", "a struct or union value cannot be converted", false },
    { "double d; int x = 1 ? 3 : (int)(long)(int*)d;", "a floating value and a pointer cannot be converted", false },
    { "_Complex double x = __builtin_complex(1.0, 2.0f);", "complex", false },
    // A constant that needs an address not to be null, and a declaration that lets it be (#6163).
    { "extern int w; int x = &w != 0; extern int w __attribute__((weak));", "a weak declaration behind a constant", false },
    { "void w(void); int x = w ? 1 : 2; void w(void) __attribute__((weak));", "a weak declaration behind a constant", false },
    { "extern int w __attribute__((weak)); int x = &w ? 1 : 2;", "the address of a weak symbol can be null", false },
    // The same with other attributes on the name, and from a function that is held back until something calls it.
    { "__attribute__((used, visibility(\"hidden\"))) extern int w; int x = &w != 0; extern int w __attribute__((aligned(16), weak));", "a weak declaration behind a constant", false },
    { "_Pragma(\"weak w\") extern int w; int x = &w != 0;", "the address of a weak symbol can be null", false },
    { "_Pragma(\"weak w\") int w(void); int x = w ? 1 : 2;", "the address of a weak symbol can be null", false },
    { "_Pragma(\"weak w\") extern int w; int* const p = &w; int x = p != 0;", "the address of a weak symbol can be null", false },
    { "_Pragma(\"weak w\") const int w = 3; int x = w;", "it reads an object 'w'", false },
    { "extern int w; static inline int f(void) { static int s = &w != 0; return s; } extern int w __attribute__((weak)); int g(void) { return f(); }", "the address of a weak symbol can be null", false },
    { "_Thread_local int t; _Thread_local int* p = &t;", NULL, false },
    { "_Thread_local int t[2]; _Thread_local int* p = t;", NULL, false },
    { "_Thread_local int t[2]; int* p = t + 1;", NULL, false },
};

// What an integer constant expression may be in each place (#6202, slice C3): a value is enough for some, others want a constant expression.
static const WfVlRow wf_vl_contexts[] = {
    { "struct S { int a : 0; } s;", "a bit-field with a name has a width of 0", false },
    { "struct S { int a : 1 - 2; } s;", "a bit-field has a negative width", false },
    { "struct S { int a, : -1; } s;", "a bit-field has a negative width", false },
    { "enum { A = 1 ? n : 2 };", "not a constant in an integer constant expression: 'n'", false },
    { "enum { A = 1.5 };", "not an integer constant expression", false },
    { "enum { A = 1 ? 0 : nope };", "use of undeclared identifier 'nope'", false },
    { "enum { A = 1 ? 2, 3 };", "not an integer constant expression", false }, // the `,` is the operand's, whose `:` is missing
    { "enum { A = 1 ? n = 1, 3 : 2 };", "not an integer constant expression: it changes an object", false },
    { "enum { A = 0 ? nope, 3 : 2 };", "use of undeclared identifier 'nope'", false },
    { "struct S { int a : 0 ? 1, 2 : 0; } s;", "a bit-field with a name has a width of 0", false },
    { "_Alignas(1 ? 8 : n) int a;", "not an integer constant expression", false },
    { "_Alignas((int)(8.5 + 0.1)) int a;", "not an integer constant expression", false },
    { "int a[(!__builtin_constant_p(n) ? 5 : n) + 100];", "not an integer constant expression", false },
    { "int f(int x) { const int a = __builtin_constant_p(x); static int s = a; return s; }", "it reads an object 'a'", false },
    { "__typeof__(int (*)[n]) a;", "a variably modified type at file scope", false },
    { "int a[2], b[n];", "not a constant in an integer constant expression: 'n'", false },
    { "int a, (*b)[n];", "not a constant in an integer constant expression: 'n'", false },
    { "typedef int A[2], B[n];", "not a constant in an integer constant expression: 'n'", false },
    { "int* p = (int[n]){ 1 };", "a compound literal of variable length", false },
    { "int a = __builtin_choose_expr(n, 1, 2);", "the first operand of __builtin_choose_expr is not an integer constant expression", false },
    { "int f(int x) { return __builtin_choose_expr(x, 1, 2); }", "the first operand of __builtin_choose_expr is not an integer constant expression", false },
    { "int a[1 - 2];", "an array has a negative size", false },
    { "int f(void) { char a[-1]; return sizeof a; }", "an array has a negative size", false },
    { "struct S { int a[-1]; } s;", "an array has a negative size", false },
    { "char a[-sizeof(int)];", "array dimension reaches 2^31", false },
    { "int a[] = { [-1] = 1 };", "an array designator is negative", false },
    { "int f(void) { int a[4] = { [1 ... -2] = 1 }; return a[0]; }", "an array designator is negative", false },
    { "_Alignas(-8) int a;", "requested alignment is not a power of 2", false },
    // What is wrong in a body that is only read for the constant stays an error when the constant is read again.
    { "struct B { _Alignas(((n) & 8) + 8) char c; }; enum { A = sizeof(struct B) };", "not a constant in an integer constant expression: 'n'", false },
    { "enum { A = sizeof(struct Q { int a[n]; }) };", "not a constant in an integer constant expression: 'n'", false },
    { "enum { A = _Generic(1 ? (int*)0 : (void*)2.0, default: 1) };", "a floating value and a pointer cannot be converted to each other", false },
    { "struct S { int a : 3, : 0, b : (int){ 4 }; int c[0]; };", NULL, true },
    { "int f(int x) { return __builtin_choose_expr(1, x, 2) + __builtin_constant_p(x) + __builtin_types_compatible_p(int, long); }", NULL, true },
};

static const WfVlRow wf_vl_auto_type[] = {
    { "int f(void) { __auto_type x; return 0; }", NULL, false },
    { "__auto_type g;", NULL, false },
    { "int f(void) { __auto_type x = { 1 }; return 0; }", NULL, false },
    { "void f(void) { __auto_type x = (void)0; }", NULL, false },
    { "struct S { int a; unsigned bf : 3; } s;\nint f(void) { __auto_type x = s.bf; return x; }", NULL, false },
    { "struct S { int a; unsigned bf : 3; };\nint f(struct S* p) { __auto_type x = (p->bf); return x; }", NULL, false },
    { "int f(int* q) { __auto_type *x = q; return *x; }", NULL, false },
};

static const WfVlRow wf_vl_label_diff[] = {
    { "static const int t[] = { &&c - &&a, &&a - &&c }", NULL, true },
    { "static const unsigned t[] = { &&a - &&b, (unsigned long)(&&c - &&a), (int)(unsigned)(&&b - &&c) }", NULL, true },
    { "static const int t[] = { (&&a + 4) - &&b, +(&&b - &&a) }", NULL, true },
    { "static const int t[] = { (&&b + 0x7fffffff) - &&a }", "does not fit its initializer element", false },
    { "static const short t[] = { &&b - &&a }", "needs a 4- or 8-byte integer element", false },
    { "static const unsigned short t[] = { &&a - &&b }", "needs a 4- or 8-byte integer element", false },
    { "static const char t[] = { &&a - &&a }", "needs a 4- or 8-byte integer element", false },
    { "static const int t[] = { (short)(&&b - &&a) }", "unsupported cast", false },
    { "static const long t[] = { (long)(int)(&&b - &&a) }", "unsupported cast", false },
    { "static const long t[] = { (int)(&&b - &&a) }", "narrowed difference", false },
    { "static const unsigned long t[] = { (unsigned)(&&a - &&b) }", "narrowed difference", false },
    { "static const int t[] = { &&b - &&a + 1 }", "unsupported operation", false },
    { "static const int t[] = { 1 + (&&b - &&a) }", "unsupported operation", false },
    { "static const int t[] = { &&b - &&a - 1 }", "unsupported operation", false },
    { "static const int t[] = { &&a }", "a pointer converts to a number only with a cast", false },
    { "static const int t[] = { (int)&&a }", "narrower than a pointer", false },
    { "static const short t[] = { &&a + 1 }", "a pointer converts to a number only with a cast", false },
    { "static const void *const t[] = { &&a 5 }", "unexpected '5' after 'a'", false },
    { "static const int t[] = { &&a - &&b 5 }", "unexpected '5' after 'b'", false },
    { "static const long t[] = { &&a + &&b }", "invalid operands to a binary operator: a pointer", false },
    { "static const long t[] = { &&a - &&b - &&c }", "invalid operands to a binary operator: a pointer", false },
    { "static const long t[] = { 1 - (&&a - &&b) }", "unsupported operation", false },
    { "static const int t[] = { (&&a - &&b) / 4 }", "unsupported operation", false },
    { "static const int t[] = { (&&a - &&b) * 2 }", "unsupported operation", false },
    { "static const int t[] = { &&a - &&b > 0 }", "unsupported operation", false },
    { "static const int t[] = { (int *)&&a - (int *)&&b }", "unsupported operation", false },
    { "static const int t[] = { (&&a - &&b) ? 1 : 2 }", "it tests a difference", false },
    { "static const _Bool t[] = { &&a - &&b }", "needs a 4- or 8-byte integer element", false },
    { "static const struct { int x : 20; } t[] = { &&a - &&b }", "needs a 4- or 8-byte integer element", false },
    { "static void *const t[] = { &&a - &&b }", "a value that is neither a pointer nor the constant 0 converts to a pointer only with a cast", false },
    { "static const double t[] = { &&a - &&b }", "floating object", false },
    { "static const int t[] = { &&a - &&nowhere }", "use of undeclared label 'nowhere'", false },
};

static const WfVlRow wf_vl_complex_binary128[] = {
    { "_Complex double f(_Complex double z, __float128 q) { return z + q; }", NULL, false },
    { "_Complex long double f(__float128 q, _Complex long double z) { return q * z; }", NULL, false },
    { "void f(_Complex double* z, __float128 q) { *z /= q; }", NULL, false },
    { "int f(_Complex float z, __float128 q) { return z == q; }", NULL, false },
    { "_Complex double f(void) { _Complex double z = 1.0i + 0.5q; return z; }", NULL, false },
    { "_Complex double g = 1.0i + (__float128)2;", NULL, false },
    { "static _Complex long double g = 2.5q - 1.0i;", NULL, false },
    { "_Complex double g = 1 ? 1.0i : 2.0q;", NULL, false },
    { "int f(void) { static _Complex double s = 1.0i + 0.5q; return s != 0; }", NULL, false },
    { "_Complex double g = 1.0qi;", NULL, false },
    { "_Complex double f(void) { return 2.0Qi; }", NULL, false },
    { "_Complex __float128 x;", NULL, false },
    { "typedef __float128 Q;\nint f(void) { return sizeof(_Complex Q); }", NULL, false },
};

// Half-precision floating types (_Float16 and __bf16, #6028): clang's x86 intrinsic headers typedef vectors of them and
// declare static inline helpers, so unused typedefs, prototypes and inline bodies compile while every object, parameter,
// result or expression the unit itself uses is refused instead of silently computing as unsigned short.
#define BUSTER_WF_VL_EMM "#include <emmintrin.h>\n"
#define BUSTER_WF_VL_F16 "'_Float16' is not supported"
#define BUSTER_WF_VL_BF16 "'__bf16' is not supported"
static const WfVlRow wf_vl_half_float[] = {
    // Headers and unused declarations keep compiling.
    { "#include <emmintrin.h>\nint hf_ok(void) { return 0; }", NULL, true },
    { "#include <immintrin.h>\nint hf_ok(void) { return 0; }", NULL, true },
    { "#include <x86intrin.h>\nint hf_ok(void) { return 0; }", NULL, true },
    { BUSTER_WF_VL_EMM "int hf_ok(void) { __m128i x = _mm_set1_epi32(3); return _mm_cvtsi128_si32(_mm_add_epi32(x, x)); }", NULL, true },
    { BUSTER_WF_VL_EMM "typedef _Float16 hf_t;\ntypedef __bf16 bf_t;\ntypedef _Float16* hf_p;\n"
                       "static inline _Float16 hf_unused(_Float16 x) { return x + x; }\n"
                       "static inline __bf16 bf_unused(__bf16 x) { return x + x; }\n"
                       "extern _Float16 hf_decl(_Float16);\nextern __bf16 bf_decl(__bf16);\nint hf_ok(void) { return 0; }",
      NULL, true },
    // _Float16 objects, parameters, return values, derived types and expressions are refused.
    { BUSTER_WF_VL_EMM "int hf_bad(void) { volatile _Float16 x = 1.5f; return (int)((double)x * 2); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { _Float16 x = 1.5f; (void)x; return 0; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { static _Float16 x = 1.5f; return (int)x; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { extern _Float16 hf_ext; return (int)hf_ext; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "_Float16 hf_g = 1.5f;", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "static _Float16 hf_g;", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "extern _Float16 hf_g;", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(_Float16 x) { return (int)x; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "_Float16 hf_bad(int x) { return (_Float16)x; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(x) _Float16 x; { return (int)x; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "typedef _Float16 F16;\nint hf_bad(F16 x) { return (int)x; }", BUSTER_WF_VL_F16, false },
    { "typedef _Float16 F16;\nint hf_bad(void) { F16 x = 1.5f; return (int)x; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "_Float16* hf_p;", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(_Float16* p) { return p != 0; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { _Float16 a[4]; return (int)sizeof(a); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(int n) { _Float16 a[n]; return (int)sizeof(a); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(__m128h v) { (void)v; return 0; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { __m128h v = { 0 }; (void)v; return 0; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "__v8hf hf_v;", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "struct S { int a; _Float16 b; };\nint hf_bad(struct S s) { return s.a; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "struct S { int a; _Float16 b; };\nint hf_bad(struct S* p) { return (int)p->b; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "struct S { int a; _Float16 b; };\nint hf_bad(void) { return (int)sizeof(struct S); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "struct S { int a; _Float16 b; };\nint hf_bad(void) { return (int)__builtin_offsetof(struct S, b); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "union U { int a; _Float16 b; };\nunion U hf_u;", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { _Atomic(_Float16) x = 1.0f; return (int)x; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(float x) { return (int)(_Float16)x; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "void hf_bad(float x) { (void)(_Float16)x; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { return (int)(_Float16){ 1.5f }; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(float x) { return 0 && (_Float16)x; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(float x) { return 1 ? 0 : (int)(_Float16)x; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { if (0) { _Float16 x = 1.5f; (void)x; } return 0; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { return (int)sizeof(_Float16); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { return (int)_Alignof(_Float16); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { return (int)sizeof(__m128h); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { return _Generic(1.0, _Float16: 1, default: 2); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(int n, ...) { __builtin_va_list ap; __builtin_va_start(ap, n); int r = (int)__builtin_va_arg(ap, _Float16); __builtin_va_end(ap); return r; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "_Static_assert(sizeof(_Float16) == 2, \"\");", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_g = (int)(_Float16)1.5f;", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "enum { HF_E = sizeof(_Float16) };", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "extern _Float16 hf_ext(void);\nint hf_bad(void) { return (int)hf_ext(); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "extern int hf_ext(_Float16);\nint hf_bad(void) { return hf_ext(1.5f); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "extern _Float16 hf_ext(void);\nvoid* hf_bad(void) { return (void*)&hf_ext; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "static inline _Float16 hf_inl(_Float16 x) { return x; }\nint hf_bad(void) { return (int)hf_inl(1.5f); }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "void (*hf_fp)(_Float16);", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "#define I10 int,int,int,int,int,int,int,int,int,int\n"
                       "void (*hf_fp61)(I10,I10,I10,I10,I10,I10,_Float16);",
      BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "#define I10 int,int,int,int,int,int,int,int,int,int\n"
                       "void (*hf_ok_fp60)(I10,I10,I10,I10,I10,I10);\nint hf_ok(void) { return hf_ok_fp60 != 0; }",
      NULL, true },
    { BUSTER_WF_VL_EMM "#define I10 int,int,int,int,int,int,int,int,int,int\n"
                       "#define I39 I10,I10,I10,int,int,int,int,int,int,int,int,int\n"
                       "typedef int G(I39, _Float16);\ntypedef int F(I39, G*);\nF* hf_p;\nint hf_bad(void) { return hf_p == 0; }",
      BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "#define I10 int,int,int,int,int,int,int,int,int,int\n"
                       "#define I50 I10,I10,I10,I10,I10\n"
                       "typedef int F0(I50, _Float16);\ntypedef int F1(I50, F0*);\ntypedef int F2(I50, F1*);\n"
                       "typedef int F3(I50, F2*);\ntypedef int F4(I50, F3*);\ntypedef int F5(I50, F4*);\n"
                       "F5* hf_deep;\nint hf_bad(void) { return hf_deep == 0; }",
      BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "#define I10 int,int,int,int,int,int,int,int,int,int\n"
                       "#define I50 I10,I10,I10,I10,I10\n"
                       "typedef int F0(I50, int);\ntypedef int F1(I50, F0*);\ntypedef int F2(I50, F1*);\n"
                       "typedef int F3(I50, F2*);\ntypedef int F4(I50, F3*);\ntypedef int F5(I50, F4*);\n"
                       "F5* hf_ok_deep;\nint hf_ok(void) { return hf_ok_deep == 0; }",
      NULL, true },
    { BUSTER_WF_VL_EMM "typedef void (*T0)(int);\n"
                       "#define D1(a,b) typedef void (*a)(b, b);\n"
                       "#define D5(a,b,c,d,e,f) D1(b,a) D1(c,b) D1(d,c) D1(e,d) D1(f,e)\n"
                       "D5(T0,T1,T2,T3,T4,T5) D5(T5,T6,T7,T8,T9,T10)\n"
                       "D5(T10,T11,T12,T13,T14,T15) D5(T15,T16,T17,T18,T19,T20)\n"
                       "D5(T20,T21,T22,T23,T24,T25) D5(T25,T26,T27,T28,T29,T30)\n"
                       "D5(T30,T31,T32,T33,T34,T35) D5(T35,T36,T37,T38,T39,T40)\n"
                       "D5(T40,T41,T42,T43,T44,T45) D5(T45,T46,T47,T48,T49,T50)\n"
                       "D5(T50,T51,T52,T53,T54,T55) D5(T55,T56,T57,T58,T59,T60)\n"
                       "T60 hf_ok_dag;\nint hf_ok(void) { return hf_ok_dag != 0; }",
      NULL, true },
    { BUSTER_WF_VL_EMM "typedef void (*T0)(_Float16);\n"
                       "#define D1(a,b) typedef void (*a)(b, b);\n"
                       "#define D5(a,b,c,d,e,f) D1(b,a) D1(c,b) D1(d,c) D1(e,d) D1(f,e)\n"
                       "D5(T0,T1,T2,T3,T4,T5) D5(T5,T6,T7,T8,T9,T10)\n"
                       "D5(T10,T11,T12,T13,T14,T15) D5(T15,T16,T17,T18,T19,T20)\n"
                       "D5(T20,T21,T22,T23,T24,T25) D5(T25,T26,T27,T28,T29,T30)\n"
                       "D5(T30,T31,T32,T33,T34,T35) D5(T35,T36,T37,T38,T39,T40)\n"
                       "D5(T40,T41,T42,T43,T44,T45) D5(T45,T46,T47,T48,T49,T50)\n"
                       "D5(T50,T51,T52,T53,T54,T55) D5(T55,T56,T57,T58,T59,T60)\n"
                       "T60 hf_dag;\nint hf_bad(void) { return hf_dag != 0; }",
      BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "typedef void (*F)(_Float16);\nextern F hf_ret_fp(void);\nint hf_bad(void) { return hf_ret_fp() != 0; }",
      BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "_Float16**** hf_deep_ptr;", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "int hf_bad(void) { _Atomic(_Float16*) p = 0; return p != 0; }", BUSTER_WF_VL_F16, false },
    { BUSTER_WF_VL_EMM "struct S1 { int a; };\nstruct S2 { struct S1 s[4]; };\n"
                       "void (*hf_ok_s)(struct S2*, struct S2*, struct S2*, struct S2*);\n"
                       "int hf_ok(void) { return hf_ok_s != 0; }",
      NULL, true },
    { BUSTER_WF_VL_EMM "int hf_bad(_Float16 _Complex z) { (void)z; return 0; }", BUSTER_WF_VL_F16, false },
    // __bf16 objects, parameters, return values, derived types and expressions are refused.
    { BUSTER_WF_VL_EMM "int bf_bad(void) { volatile __bf16 x = 1.5f; return (int)((double)x * 2); }", BUSTER_WF_VL_BF16, false },
    { BUSTER_WF_VL_EMM "__bf16 bf_g = 1.5f;", BUSTER_WF_VL_BF16, false },
    { BUSTER_WF_VL_EMM "__bf16 bf_bad(__bf16 x) { return x; }", BUSTER_WF_VL_BF16, false },
    { BUSTER_WF_VL_EMM "int bf_bad(__m128bh v) { (void)v; return 0; }", BUSTER_WF_VL_BF16, false },
    { BUSTER_WF_VL_EMM "int bf_bad(__bf16* p) { return p != 0; }", BUSTER_WF_VL_BF16, false },
    { BUSTER_WF_VL_EMM "struct S { __bf16 b; };\nint bf_bad(struct S s) { (void)s; return 0; }", BUSTER_WF_VL_BF16, false },
    { BUSTER_WF_VL_EMM "int bf_bad(float x) { return (int)(__bf16)x; }", BUSTER_WF_VL_BF16, false },
    { BUSTER_WF_VL_EMM "int bf_bad(void) { return (int)sizeof(__bf16); }", BUSTER_WF_VL_BF16, false },
    { BUSTER_WF_VL_EMM "_Static_assert(sizeof(__bf16) == 2, \"\");", BUSTER_WF_VL_BF16, false },
    { "#include <immintrin.h>\nint bf_bad(__bfloat16 x) { return (int)x; }", BUSTER_WF_VL_BF16, false },
};

static const WfVlRow wf_vl_character[] = {
    { "int x = '\\x100';", NULL, false },
    { "int x = '\\400';", NULL, false },
    { "int x = 'é';", NULL, false },
    { "int x = '\\u00e9';", NULL, false },
    { "int x = '\\u0041';", NULL, false },
    { "int x = '\\x';", NULL, false },
    { "int x = u'ab';", NULL, false },
    { "int x = U'ab';", NULL, false },
    { "int x = L'ab';", NULL, false },
    { "int x = u'\\U0001F600';", NULL, false },
    { "int x = u'😀';", NULL, false },
    { "int x = u'\\x10000';", NULL, false },
    { "int x = L'\\x100000000';", NULL, false },
    { "int x = U'\\U00110000';", NULL, false },
    { "int x = U'\\ud800';", NULL, false },
    { "int x = U'\\u12';", NULL, false },
    { "int x = u8'\\x61';", NULL, false },
    { "int x = u8'a';", NULL, false },
    { "int x = u'\\xffffa';", NULL, false },
    { "int x = '\\x41' + '\\xff\\xffa';", NULL, false },
    { "int x = '';", NULL, false },
    { "int x = ''';", NULL, false },
    { "int x = 'a;", NULL, false },
    { "int x = 'a\\';", NULL, false },
    { "int x = '\n';", NULL, false },
    { "int x = '\\\\\n\n';", NULL, false },
    { "void f(void) { switch (0) { case L'ab': break; } }", NULL, false },
    { "long x[] = { 1, u'\\x12345' };", NULL, false },
    { "#if u'ab'\n#endif", NULL, false },
    { "#if 1 + '\\x100'\n#endif", NULL, false },
    { "#if '''\n#endif", NULL, false },
    { "#if 'a\n#endif", NULL, false },
    { "#define B u'ab'\nint x = B;", NULL, false },
    { "#define B '\\x1\\\n00'\nint x = B;", NULL, false },
    { "#define B '''\nint x = B;", NULL, false },
    { "#define B 'a\nint x = B;", NULL, false },
};

// The number of arguments of a macro call (#6198, C17 6.10.3p4): through every expander, in macros that use their parameters and
// ones that don't, whose calls are skipped 64 tokens at a time.
static const WfVlRow wf_vl_macro_arguments[] = {
    { "int a = ONE(1, 2);", "too many arguments", false },
    { "int a = ZERO(2);", "too many arguments", false },
    { "int a = ZERO(NOTHING);", "too many arguments", false },
    { "int a = ZERO(());", "too many arguments", false },
    { "int a = TWO(1, 2, 3);", "too many arguments", false },
    { "int a = UNUSED(1, 2);", "too many arguments", false },
    { "int a = UNUSED((1, 2), (3, 4));", "too many arguments", false },
    { "int a = UNUSED_TWO(1, 2, 3);", "too many arguments", false },
    { "int a = 1 EMPTY(1, 2);", "too many arguments", false },
    { "int a = 1 EMPTY((1), 2);", "too many arguments", false },
    { "int a = 1 EMPTY_ZERO(2);", "too many arguments", false },
    { "int a = 1 EMPTY_TWO(1, 2, 3);", "too many arguments", false },
    { "int a = PASTE(1, 2, 3);", "too many arguments", false },
    { "char a[] = SPELL(1, 2);", "too many arguments", false },
    { "int a = ONE(ONE(1, 2));", "too many arguments", false },
    { "int a = ONE(\n1,\n2);", "too many arguments", false },
    { "int a[] = { ONE(1), ONE(1, 2) };", "too many arguments", false },
    { "int a = APPLY(ZERO)(2);", "too many arguments", false },
    { "#define USE(x) ONE(x)\nint a = USE(PAIR);", "too many arguments", false },
    { "#define USE ONE(1, 2)\nint a = USE;", "too many arguments", false },
    { "#define USE(x) EMPTY(x, x)\nint a = 1 USE(2);", "too many arguments", false },
    { "#define LIST(m) m(1) m(2, 3)\n#define ITEM(x) int v##x;\nLIST(ITEM)", "too many arguments", false },
    { "#define LIST(m) m(1) m(2, 3)\nLIST(EMPTY)", "too many arguments", false },
    { "#if ONE(1, 2)\n#endif", "too many arguments", false },
    { "#if 0\n#elif UNUSED(1, 2)\n#endif", "too many arguments", false },
    { "int a = UNUSED(1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1, 2);", "too many arguments", false },
    { "int a = TWO(1);", "too few arguments", false },
    { "int a = TWO();", "too few arguments", false },
    { "int a = UNUSED_TWO(1);", "too few arguments", false },
    { "int a = UNUSED_TWO((1, 2));", "too few arguments", false },
    { "int a = LAST(1);", "too few arguments", false },
    { "int a = 1 EMPTY_TWO(2);", "too few arguments", false },
    { "int a = 1 EMPTY_LAST(2);", "too few arguments", false },
    { "int a = 1 EMPTY_LAST((2, 3));", "too few arguments", false },
    { "int a = PASTE(1);", "too few arguments", false },
    { "int a = APPLY(TWO)(1);", "too few arguments", false },
    { "#define USE(x) TWO x\nint a = USE((1));", "too few arguments", false },
    { "#define USE TWO(1)\nint a = USE;", "too few arguments", false },
    { "#if TWO(1)\n#endif", "too few arguments", false },
    { "int a = TWO(\n1\n);", "too few arguments", false },
    { "#define G(a, b, ...) a, b, ##__VA_ARGS__\nint a = G(1);", "too few arguments", false },
    { "#define G(a, b, ...) a, b, ##__VA_ARGS__\nint a = G();", "too few arguments", false },
    { "#define GN(a, b, tail...) a, b, ##tail\nint a = GN(1);", "too few arguments", false },
    { "#define GN(a, b, tail...) a, b, ##tail\nint a = GN();", "too few arguments", false },
    { "int a = ZERO() + ZERO( ) + ZERO(/* */) + ZERO(\n);", NULL, true },
    { "int a = 1 ONE() ONE( );", NULL, true },
    { "int a = 1 TWO(,) TWO(,+ 1);", NULL, true },
    { "int a = ANY(1) + ANY(1, 2) + ANY(1, 2, 3); int b = 1 ANY();", NULL, true },
    { "int a = LAST(1, 2) + LAST(1, 2, 3) + LAST(1, 2, 3, 4);", NULL, true },
    { "int a = FEW() + FEW(1) + FEW(1, 2);", NULL, true },
    { "int a = UNUSED() + UNUSED(1) + UNUSED((1, 2)) + UNUSED({[]}) + UNUSED(((1, 2), 3)(4, 5));", NULL, true },
    { "int a = UNUSED_TWO(,) + UNUSED_TWO(1, (2, 3)) + UNUSED_TWO((1, 2), 3) + UNUSED_TWO(((1, 2), 3), (4)(5, 6));", NULL, true },
    { "int a = 1 EMPTY() EMPTY(1) EMPTY((1, 2)) EMPTY_ZERO() EMPTY_TWO(,) EMPTY_TWO((1, 2), 3) EMPTY_LAST(1, 2) EMPTY_LAST(1, 2, 3, (4, 5));", NULL, true },
    { "#define USE(x) ZERO(x)\nint a = USE() + USE(NOTHING);", NULL, true },
    { "#define USE(x) UNUSED_TWO(x)\nint a = USE(PAIR);", NULL, true },
    { "#define USE(x, ...) ZERO(__VA_ARGS__)\nint a = USE(1);", NULL, true },
    { "#define G(a, b, ...) (a, b, ##__VA_ARGS__)\nint a = G(1, 2) + G(1, 2, 3);", NULL, true },
    { "#define GN(a, b, tail...) (a, b, ##tail)\nint a = GN(1, 2) + GN(1, 2, 3);", NULL, true },
    { "#define S1(...) #__VA_ARGS__\n#define S(...) S1(__VA_ARGS__)\n#define G(a, b, ...) a, b, ##__VA_ARGS__\nconst char a[] = S(G(1, 2)) S(G(1, 2,)) S(G(1, 2, 3));", NULL, true },
    { "#define S1(...) #__VA_ARGS__\n#define S(...) S1(__VA_ARGS__)\n#define GN(a, b, tail...) a, b, ##tail\nconst char a[] = S(GN(1, 2)) S(GN(1, 2,)) S(GN(1, 2, 3));", NULL, true },
    { "int a = UNUSED(ONE(1, 2)); char b[] = SPELL(TWO(1));", NULL, true },
    { "#define USE ONE(1, 2)\nint a;", NULL, true },
    { "#if 0\nONE(1, 2)\n#elif 1\n#elif TWO(1)\n#endif\n#pragma whatever ONE(1, 2)\nint a;", NULL, true },
    { "#warning ONE(1, 2)\nint ONE; int a;", NULL, true },
    { "int a = UNUSED(1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + (1, 2));", NULL, true },
};

// Conditions (#5916, C17 6.10.1p1): ones without the form of an expression, also where they aren't evaluated, and valid ones like them.
// The suite's other checks of #if, wf_pptok and wf_cxx_check have more operands and compare the groups that are taken.
static const WfVlRow wf_vl_condition[] = {
    { "#if \n#endif", NULL, false },
    { "#if +\n#endif", NULL, false },
    { "#if 1 +\n#endif", NULL, false },
    { "#if 1 + defined\n#endif", NULL, false },
    { "#if 0 > defined\n#endif", NULL, false },
    { "#if 1 == defined \\\n\n#endif", NULL, false },
    { "#if 1 == defined X\n#endif", NULL, true },
    { "#if 1 ? (0 ? 1 : 2) : 3\n#endif", NULL, true },
    { "#if (1 ? 2) : (3)\n#endif", NULL, false },
    { "#if 1 ? (2) : 3 ? 4 : 5\n#endif", NULL, true },
    { "#if 1 2\n#endif", NULL, false },
    { "#if 1.0\n#endif", NULL, false },
    { "#if 1.5 == 1\n#endif", NULL, false },
    { "#if a . b\n#endif", NULL, false },
    { "#if ...\n#endif", NULL, false },
    { "#if 1 = 1\n#endif", NULL, false },
    { "#if ()\n#endif", NULL, false },
    { "#if (1\n#endif", NULL, false },
    { "#if 1)\n#endif", NULL, false },
    { "#if ((1)\n#endif", NULL, false },
    { "#if (1))\n#endif", NULL, false },
    { "#if (1)(2)\n#endif", NULL, false },
    { "#if 1 (2)\n#endif", NULL, false },
    { "#if (1) 2\n#endif", NULL, false },
    { "#if , 1\n#endif", NULL, false },
    { "#if 1,\n#endif", NULL, false },
    { "#if (1,)\n#endif", NULL, false },
    { "#if 1 ? 2\n#endif", NULL, false },
    { "#if 1 ? : 3\n#endif", NULL, false },
    { "#if 1 ? 2 :\n#endif", NULL, false },
    { "#if 1 ? 2 : 3 : 4\n#endif", NULL, false },
    { "#if 1 : 2\n#endif", NULL, false },
    { "#if ? 1 : 2\n#endif", NULL, false },
    { "#if (1 ? 2) : 3\n#endif", NULL, false },
    { "#if 1 ? (2 : 3)\n#endif", NULL, false },
    { "#if !\n#endif", NULL, false },
    { "#if 1 ! 1\n#endif", NULL, false },
    { "#if 1 ~ 1\n#endif", NULL, false },
    { "#if && 1\n#endif", NULL, false },
    { "#if 1 && && 1\n#endif", NULL, false },
    { "#if 1 ||\n#endif", NULL, false },
    { "#if 0 && 1.0\n#endif", NULL, false },
    { "#if 0 &&\n#endif", NULL, false },
    { "#if 0 && +\n#endif", NULL, false },
    { "#if 0 && 1 2\n#endif", NULL, false },
    { "#if 0 && (1\n#endif", NULL, false },
    { "#if 0 && 1)\n#endif", NULL, false },
    { "#if 0 && ()\n#endif", NULL, false },
    { "#if 0 && 1 +\n#endif", NULL, false },
    { "#if 0 && 1 = 1\n#endif", NULL, false },
    { "#if 0 && a . b\n#endif", NULL, false },
    { "#if 0 && 1 ? 2\n#endif", NULL, false },
    { "#if 1 || +\n#endif", NULL, false },
    { "#if 1 || 1 2\n#endif", NULL, false },
    { "#if 1 || (1\n#endif", NULL, false },
    { "#if 1 || ()\n#endif", NULL, false },
    { "#if 1 || [1]\n#endif", NULL, false },
    { "#if (0 && 1 2)\n#endif", NULL, false },
    { "#if (1 || 1 2) && 1\n#endif", NULL, false },
    { "#if 0 && 1 2 || 1\n#endif", NULL, false },
    { "#if 0 && 1 + || 1\n#endif", NULL, false },
    { "#if 0 && ((1)\n#endif", NULL, false },
    { "#if 0 ? 1.0 : 1\n#endif", NULL, false },
    { "#if 0 && x y\n#endif", NULL, false },
    { "#if 0 && x(1)\n#endif", NULL, false },
    { "#if STR\n#endif", NULL, false },
    { "#if FLT\n#endif", NULL, false },
    { "#if EMPTY\n#endif", NULL, false },
    { "#if TWO\n#endif", NULL, false },
    { "#if 1 PLUS\n#endif", NULL, false },
    { "#if 0 && STR\n#endif", NULL, false },
    { "#if 0 && FLT\n#endif", NULL, false },
    { "#if 0 && EMPTY\n#endif", NULL, false },
    { "#if 0 && TWO\n#endif", NULL, false },
    { "#if 0 && 1 PLUS\n#endif", NULL, false },
    { "#if 0 && OPEN 1\n#endif", NULL, false },
    { "#if 1 || STR\n#endif", NULL, false },
    { "#if 1 || TWO\n#endif", NULL, false },
    { "#if 1 || EMPTY\n#endif", NULL, false },
    { "#if 0 && f 1\n#endif", NULL, false },
    { "#if 0 && f()\n#endif", NULL, false },
    { "#if 0 && f(1, 2)\n#endif", NULL, false },
    { "#if 0 && f(1 2)\n#endif", NULL, false },
    { "#if 1 || f(1 +)\n#endif", NULL, false },
    { "#if x()\n#endif", NULL, false },
    { "#if sizeof(int)\n#endif", NULL, false },
    { "#if (int)1\n#endif", NULL, false },
    { "#if defined\n#endif", NULL, false },
    { "#if defined()\n#endif", NULL, false },
    { "#if defined(\n#endif", NULL, false },
    { "#if defined(X\n#endif", NULL, false },
    { "#if defined X)\n#endif", NULL, false },
    { "#if defined(1)\n#endif", NULL, false },
    { "#if defined 1\n#endif", NULL, false },
    { "#if defined(X Y)\n#endif", NULL, false },
    { "#if defined X Y\n#endif", NULL, false },
    { "#if defined (X) Y\n#endif", NULL, false },
    { "#if 0 && defined\n#endif", NULL, false },
    { "#if 0 && defined()\n#endif", NULL, false },
    { "#if 0 && defined(1)\n#endif", NULL, false },
    { "#if 0 && defined(X\n#endif", NULL, false },
    { "#if 1 || defined X Y\n#endif", NULL, false },
    { "#if !defined\n#endif", NULL, false },
    { "#if defined + 1\n#endif", NULL, false },
    { "#if defined f(1)\n#endif", NULL, false },
    { "#if 1 ++ 2\n#endif", NULL, false },
    { "#if ++1\n#endif", NULL, false },
    { "#if 1 += 1\n#endif", NULL, false },
    { "#if 1 -> 1\n#endif", NULL, false },
    { "#if 1 == = 1\n#endif", NULL, false },
    { "#if 1 <<\n#endif", NULL, false },
    { "#if 1 & & 1\n#endif", NULL, false },
    { "#if 1 | | 1\n#endif", NULL, false },
    { "#if 1 [1]\n#endif", NULL, false },
    { "#if 1 ;\n#endif", NULL, false },
    { "#if /* c */\n#endif", NULL, false },
    { "#if 1 /* c */ + // d\n#endif", NULL, false },
    { "#if 1 <: 2 :>\n#endif", NULL, false },
    { "#if __has_include\n#endif", NULL, false },
    { "#if __has_include()\n#endif", NULL, false },
    { "#if __has_include(<stdio.h>\n#endif", NULL, false },
    { "#if __has_include(<stdio.h> x)\n#endif", NULL, false },
    { "#if __has_include(1)\n#endif", NULL, false },
    { "#if 0 && __has_include()\n#endif", NULL, false },
    { "#if 0 && __has_attribute\n#endif", NULL, false },
    { "#if __has_attribute()\n#endif", NULL, false },
    { "#if __has_attribute(a b)\n#endif", NULL, false },
    { "#if 0 && __has_builtin(1)\n#endif", NULL, false },
    { "#if defined(__has_foo) && __has_foo(foo)\n#endif", NULL, false },
    { "#if __has_include(<stdio.h>) 1\n#endif", NULL, false },
    { "#if 0\n#elif 1 2\n#endif", NULL, false },
    { "#if 0\n#elif 0 && \"a\"\n#endif", NULL, false },
    { "#if 0\n#elif \n#endif", NULL, false },
    { "#if 0\n#elif 1 || defined\n#endif", NULL, false },
    { "#if 1\n#endif", NULL, true },
    { "#if (1)\n#endif", NULL, true },
    { "#if ((((1))))\n#endif", NULL, true },
    { "#if - - 1\n#endif", NULL, true },
    { "#if -+!~1\n#endif", NULL, true },
    { "#if 1 - -1\n#endif", NULL, true },
    { "#if (1, 2)\n#endif", NULL, true },
    { "#if 1 ? 2, 3 : 4\n#endif", NULL, true },
    { "#if 1 ? (2, 3) : 4\n#endif", NULL, true },
    { "#if 1 ? 2 ? 3 : 4 : 5\n#endif", NULL, true },
    { "#if 1 ? 2 : 3 ? 4 : 5\n#endif", NULL, true },
    { "#if (1 ? 2 : 3) ? 4 : 5\n#endif", NULL, true },
    { "#if 0 && 1 / 0\n#endif", NULL, true },
    { "#if 1 || 1 / 0\n#endif", NULL, true },
    { "#if 0 ? 1 / 0 : 2\n#endif", NULL, true },
    { "#if 0 && x\n#endif", NULL, true },
    { "#if x || y\n#endif", NULL, true },
    { "#if 0 && (1 && 2) || 1\n#endif", NULL, true },
    { "#if 0 && f(1)\n#endif", NULL, true },
    { "#if f((1)) + f(2) * 3\n#endif", NULL, true },
    { "#if PLUS 1\n#endif", NULL, true },
    { "#if 1 PLUS 1\n#endif", NULL, true },
    { "#if OPEN 1)\n#endif", NULL, true },
    { "#if 0 && PLUS 1\n#endif", NULL, true },
    { "#if EMPTY 1 EMPTY\n#endif", NULL, true },
    { "#if f(EMPTY 1)\n#endif", NULL, true },
    { "#if 1 EMPTY + EMPTY 1\n#endif", NULL, true },
    { "#if CAT(1, 2) == 12\n#endif", NULL, true },
    { "#if CAT(, 1)\n#endif", NULL, true },
    { "#if int\n#endif", NULL, true },
    { "#if int + 1\n#endif", NULL, true },
    { "#if f\n#endif", NULL, true },
    { "#if f(1 +) 2\n#endif", NULL, true },
    { "#if defined X\n#endif", NULL, true },
    { "#if defined ( X ) + 1\n#endif", NULL, true },
    { "#if defined(f)\n#endif", NULL, true },
    { "#if !defined defined\n#endif", NULL, true },
    { "#if 1 // c\n#endif", NULL, true },
    { "#if 1 == 1 == 1\n#endif", NULL, true },
    { "#if 'a' == 97\n#endif", NULL, true },
    { "#if 10000000000000000000u > 1\n#endif", NULL, true },
    { "#if __has_include(<stdio.h>)\n#endif", NULL, true },
    { "#if __has_include(\"stdio.h\")\n#endif", NULL, true },
    { "#if 0 && __has_include(<no.h>)\n#endif", NULL, true },
    { "#if defined __has_include && __has_include(<stdio.h>)\n#endif", NULL, true },
    { "#if __has_attribute(noreturn) == 0\n#endif", NULL, true },
    { "#if defined(__has_c_attribute) && __has_c_attribute(nodiscard)\n#endif", NULL, true },
    { "#if defined(__has_c_attribute) && __has_c_attribute(gnu::nodiscard)\n#endif", NULL, true },
    { "#if 1\n#elif 1 2\n#endif", NULL, true },
    { "#if 0\n#if 1 2\n#endif\n#endif", NULL, true },
    { "#if 1\n#elif \"a\"\n#endif", NULL, true },
    { "#if 0\n#if \"a\"\n#endif\n#endif", NULL, true },
    { "#if 1\n#elif \n#endif", NULL, true },
    { "#if 0\n#if \n#endif\n#endif", NULL, true },
    { "#if 1\n#elif defined\n#endif", NULL, true },
    { "#if 0\n#if defined\n#endif\n#endif", NULL, true },
    // Macro-produced `defined` beside __has_include (#6197): valid forms and malformed operands.
    { "#define H defined(X)\n#if H && __has_include(<stdio.h>)\n#endif", NULL, true },
    { "#define D defined\n#if D(X) && __has_include(<stdio.h>)\n#endif", NULL, true },
    { "#define BAD defined(1)\n#if BAD && __has_include(<stdio.h>)\n#endif", NULL, false },
    { "#define BAD defined()\n#if BAD && __has_include(<stdio.h>)\n#endif", NULL, false },
    { "#define BAD defined\n#if __has_include(<stdio.h>) && BAD\n#endif", NULL, false },
    { "#define D defined(X\n#define E )\n#if D E && __has_include(<stdio.h>)\n#endif", NULL, false },
    { "#define M defined(X)\n#if f(M) && __has_include(<stdio.h>)\n#endif", NULL, false },
    { "#define IS(a) defined(a)\n#if IS(X) && __has_include(<stdio.h>)\n#endif", NULL, false },
    { "#define M defined EMPTY (X)\n#if M && __has_include(<stdio.h>)\n#endif", NULL, false },
    // Broken near the 16th, 32nd, 48th and 64th token (wf_pp_if_is_plain).
    { "#define ID(x) x\n#if ID(1) == 1 && ((!((1 < !0)) & !1) ?\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && ((0)) && (() !1)) + (1)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && (((((0) && (!1)))) :\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && ((1 & (1))) ? 0 : !0 == !(1\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && (!0 < 0) + () == (0 == !0)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && 1 + ((0 == !0) || !0 ? 0 : ?)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && ((((!(!1))) + 0) + (0 == 1) && 0) || (0 || 0 || !0\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && 0 ? 0 : 1 ? !0 ? 0 : !0 ? 1 +) 0 && ((!1)) : (0) : !!1\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && (1 == (((0 == 1)) ? !1 :)) && !0 ? !0 : 1 ? 0 < 0 : 1\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && ((1 ? !0 : 0) ? (!1 && 0) || ((1) & !1 == 0) : (!0)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && !(((((((((1 == 1) < 0)) && (!1 < 1) + 1)))))))\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && ((1 || (0) && 1 == !1 == 1 & : 0)) & (0)) & (1 & 1 || !0)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && ((!!((!!0 & 0) == 1)) == ((!0) + (!((0) && (!0) ? !0 : 1 < 1 || !0)))))\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && !(((!1 ? 1 : !0)) == !0) & ((((!1 !1 || (!1)) & 1)) && (0 || 1) ? 1 : 0)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && ((!0 == 0) == 0 && (((((0) ? (0 + 0) + 0 : (1)))))) ? 0 : !(0)) < (!0)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && !((!1 + !1) & (!1)) == (((1 & 0 ? !0 : (0))) || ((!0) & (!!0) || (0))\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && (!(!0) == (0) + !((1) && ((!0))))) && (((((!1) || ((0 < (!1)))))))\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && ((((0 || (((!1)) || !) 1 == 0)) && (!!0) ? 0 : (1) ? 1 : 0) ? 0 ? !0 : !1 : 0))\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && (((!1 == 0 < 0 == ((0 & 1) && ((0))))) < ((((!!0 + 1) ? 1 : 0 + !1) ? 1 ? !0 : (1 && (0)) : !!0))\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && ((1 || 0) + ((0)) + (0)) & ((0 + !1) ? !1 : 1) ?) ((1)) : (!1 == (1 == (!0 && 0 ? !0 : 1))) || 1 < (0)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && (((((1 < 0 || (!0) ? ((1) && (1) : 0 == 1) == ((((1)) + 0) && 0)) ? 0 && ((!1 < 0)) : !0 || 0 & (1))))\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && (((0 + !1 == (!1))) < (((!1)) ? 1 + 0 : 1 == 0)) || ((!((((!0 ? 0 : 1) ? (!1 && 1) : !0) & !0)))))\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && ((!(!((1 & (!1))) + (!1 & !1)))) ? !1 : ((((1) < ((!1 || 0))) < ((!0 & 0 || 1) ? !!0 : (1)))\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1) == 1 && 1 ? !!0 && 0 : !0 + ((((: (((!1) + (1) && !0 & ((!1)))) ? !0 && !0 : !0 || 0))))) == (0 < (1 + !1))\n#endif", NULL, false },
    // A macro called where the value doesn't count (wf_pp_if_call_has_form): its body has the form of an operand, or it hasn't.
    { "#define F(a, b) ((N << 16) + 2 >= ((a) << 16) + (b))\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, true },
    { "#define F(a, b) a + b\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, true },
    { "#define F(a, b) 0\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, true },
    { "#define F(a, b) -a\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, true },
    { "#define F(a, b) (a ? b : 0)\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, true },
    { "#define F(a, b) ((a)\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, false },
    { "#define F(a, b) a +\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, false },
    { "#define F(a, b) a b\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, false },
    { "#define F(a, b) (a) (b)\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, false },
    { "#define F(a, b) \n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, false },
    { "#define F(a, b) (a + T)\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, false },
    { "#define F(a, b) (a + 1.0)\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, false },
    { "#define F(a, b) #a\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, false },
    { "#define F(a, b) (a + b))\n#define N 1\n#define T \"s\"\n#if 0 && F(4, 3)\n#elif 1 || F(N, UNKNOWN)\n#endif", NULL, false },
    { "#define F(a) U_ ## a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F(A)\n#endif", NULL, true },
    { "#define F(a) U_ ## a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F(B)\n#endif", NULL, false },
    { "#define F(a) U_ ## a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F(C)\n#endif", NULL, true },
    { "#define F(a) a ## 1\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F(2)\n#endif", NULL, true },
    { "#define F(a) a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && M(noreturn)\n#endif", NULL, true },
    { "#define F(a) a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && M(U_A)\n#endif", NULL, false },
    { "#define F(a) a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && M()\n#endif", NULL, false },
    { "#define F(a) a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F(1, 2)\n#endif", NULL, false },
    { "#define F(a) a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F(U_B)\n#endif", NULL, false },
    { "#define F(a) a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F\n#endif", NULL, true },
    { "#define F(a) a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F()\n#endif", NULL, false },
    { "#define F(a) a\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F(F(1))\n#endif", NULL, true },
    { "#define F(a) (a)\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F((1))\n#endif", NULL, true },
    { "#define F(a) (a)\n#define U_A 1\n#define U_B \"s\"\n#define M(a) __has_attribute (a)\n#if 0 && F(1\n#endif", NULL, false },
    // Redefined and undefined built-in queries and `defined` behind macros (#6418).
    { "#define __has_feature(x) 1\n#if __has_feature(zzz) && !__has_feature\n#endif", NULL, true },
    { "#define __has_feature 1\n#if __has_feature\n#endif", NULL, true },
    { "#define __has_include(x) 1\n#if __has_include(<no/such.h>) && __has_include()\n#endif", NULL, true },
    { "#define __has_feature(x) 1 +\n#if 0 && __has_feature(a)\n#endif", NULL, false },
    { "#define __has_feature(x) __has_feature(x)\n#if __has_feature(c_static_assert)\n#endif", NULL, false },
    { "#define __has_feature 0\n#if __has_feature(1)\n#endif", NULL, false },
    { "#undef __has_feature\n#if __has_feature\n#endif", NULL, true },
    { "#undef __has_feature\n#if __has_feature(c_static_assert)\n#endif", NULL, false },
    { "#undef __has_feature\n#if 0 && __has_feature(c_static_assert)\n#endif", NULL, false },
    { "#undef __has_include\n#if 0 && __has_include(<stdio.h>)\n#endif", NULL, false },
    { "#define W(x) __has_attribute(x)\n#undef __has_attribute\n#if 0 && W(unused)\n#endif", NULL, false },
    { "#define M(a) __has_attribute(#a)\n#if 0 && M(noreturn)\n#endif", NULL, false },
    { "#define __has_c_attribute(x) __has_c_attribute(x)\n#if __has_c_attribute(nodiscard)\n#endif", NULL, false },
    { "#define D defined\n#if 0 && D\n#endif", NULL, false },
    { "#define F(x) (x)\n#if 0 && F(defined)\n#endif", NULL, false },
    { "#define F(x) (x)\n#if 0 && F(__has_feature)\n#endif", NULL, false },
    { "#define F(x) 1\n#if F(defined) && F(__has_feature)\n#endif", NULL, true },
    { "#define F(x) 1\n#define G 0 + F\n#if G(defined) && G(__has_feature) && G(__has_include)\n#endif", NULL, true },
    { "#define A1 A2\n#define A2 A3\n#define A3 A4\n#define A4 F\n#define F(x) 1\n#if A1(defined)\n#endif", NULL, true },
    { "#define A1 A2\n#define A2 A3\n#define A3 A4\n#define A4 F\n#define F(x) x\n#if A1(defined(X))\n#endif", NULL, false },
    { "#define G __has_feature\n#if !G(defined) && !G(__has_feature)\n#endif", NULL, true },
    { "#define F(x) x\n#if F(defined(X))\n#endif", NULL, false },
    { "#define F(x) def##x\n#if 0 && F(ined)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(__has_include)(\"zz.h\")\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(__has_builtin)(__builtin_memcpy)\n#endif", NULL, false },
    { "#define ID(x) x\n#if 1 || ID(__has_attribute)(packed)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(__has_feature)(c_static_assert)\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(__has_feature(c_static_assert))\n#endif", NULL, true },
    { "#define ID(x) x\n#if ID(__has_include(<stdio.h>))\n#endif", NULL, true },
    { "#define EAT(x) 1\n#if EAT(__has_builtin) && EAT(__has_include) && EAT(defined)\n#endif", NULL, true },
    { "#define EAT(x) 1\n#if 1 || EAT(__has_builtin)\n#endif", NULL, true },
    { "#define P(a,b) a##b\n#define ID(x) x\n#if ID(P(__has_,builtin))(__builtin_expect)\n#endif", NULL, false },
    { "#define G __has_feature\n#define ID(x) x\n#if ID(G)(c_static_assert)\n#endif", NULL, false },
    { "#define EAT(x) 1\n#define ID(x) EAT(x)\n#if ID(__has_builtin)\n#endif", NULL, false },
    { "#define EAT(x) 1\n#define ID(x) x\n#if EAT(ID(__has_builtin))\n#endif", NULL, true },
    { "#define ID(x) x\n#if ID(defined)(X)\n#endif", NULL, true },
    { "#define ID(x) x\n#define __has_builtin(y) 1\n#if ID(__has_builtin)(zzz)\n#endif", NULL, true },
    { "#define V(...) __VA_OPT__(1)\n#if V(__has_builtin)\n#endif", NULL, false },
};

static const WfVlRow wf_vl_number[] = {
    { "int x = 0x;", NULL, false },
    { "int x = 0b;", NULL, false },
    { "int x = 0X;", NULL, false },
    { "int x = 0B;", NULL, false },
    { "#if 0x\n#endif", NULL, false },
    { "#if 0b\n#endif", NULL, false },
    { "#define B 0x\nint x = B;", NULL, false },
    { "#define B 0b\nint x = B;", NULL, false },
};

static const WfVlRow wf_vl_number_error[] = {
    // A sign behind an exponent's letter belongs to the number (#5913): alone, behind a macro, in #if, and in the runs of 0xHH
    // constants that are read 4, 8 and 16 at a time.
    { "int x = 0x1e+1;", NULL, false },
    { "int x = 0XE-1+2;", NULL, false },
    { "int x = 0x1e+0x2;", NULL, false },
    { "int x = 0x1e++1;", NULL, false },
    { "int y; int x = 0x1e+y;", NULL, false },
    { "int x = 1ue+1;", NULL, false },
    { "double x = 1e+5e+5;", NULL, false },
    { "double x = 1.5e+x;", NULL, false },
    { "double x = 1e+__LINE__;", NULL, false },
    { "#define I(x) x\nint x = I(0x1e+1);", NULL, false },
    { "#define B 0x1e+1\nint x = B;", NULL, false },
    { "#if 0x1e+1\n#endif\nint x;", NULL, false },
    { "#if 0x1e+1 == 31\n#endif\nint x;", NULL, false },
    { "int x[] = {0x1e+1,0x1e,0x1e,0x1e};", NULL, false },
    { "int x[] = {0x1e,0x1e,0x1e,0x1e-1};", NULL, false },
    { "int x[] = {0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e+1,0x1e};", NULL, false },
    { "int x[] = {0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e-1,0x1e};", NULL, false },
    { "int x[] = {0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e+1,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e,0x1e};", NULL, false },
    { "int x = 0x1g;", NULL, false },
    { "int x = 0xg1;", NULL, false },
    { "int x = 0x1_;", NULL, false },
    { "int x = 0b12;", NULL, false },
    { "int x = 08;", NULL, false },
    { "int x = 09;", NULL, false },
    { "int x = 0789;", NULL, false },
    { "int x = 12q;", NULL, false },
    { "int x = 123abc;", NULL, false },
    { "int x = 1e;", NULL, false },
    { "int x = 1.5x;", NULL, false },
    { "int x = 0x;", NULL, false },
    { "int x = 0b;", NULL, false },
    { "int x = 0x1p;", NULL, false },
    { "int x = 1e+;", NULL, false },
    { "int x = 1.5e;", NULL, false },
    { "int x = 0x1.;", NULL, false },
    { "int x = 0x.p1;", NULL, false },
    { "int x = 078e;", NULL, false },
    { "int x = 08u;", NULL, false },
    { "int x = 0789L;", NULL, false },
    { "int x = 1lul;", NULL, false },
    { "int x = 1u2;", NULL, false },
    { "int x = 1.2.3;", NULL, false },
    { "int x = 1..2;", NULL, false },
    { "int x = 1e+2.3;", NULL, false },
    { "int x = 0x1p+1.2;", NULL, false },
    { "int x = 1234567890123456789012345;", NULL, false },
    { "#if 0x1g\n#endif", NULL, false },
    { "#if 1e\n#endif", NULL, false },
    { "#define B 0b12\nint x = B;", NULL, false },
    { "#define B 0x1p\n#if B\n#endif", NULL, false },
    { "int x = sizeof(1.5x);", NULL, false },
    { "int x = sizeof(0x1g);", NULL, false },
    { "_Static_assert(0x1g, \"\");", NULL, false },
    { "_Static_assert(1.5x, \"\");", NULL, false },
    { "int f(void) { return 08; }", NULL, false },
    { "int f(void) { switch (0) { case 1.5x: return 1; } return 0; }", NULL, false },
};

static const WfVlRow wf_vl_character_valid[] = {
    { "#define B '\\x100'\nint x;", NULL, true },
    { "#define B u'ab'\nint y = 1;", NULL, true },
    { "#define B '''\nint y = 1;", NULL, true },
    { "#define B 'a\nint y = 1;", NULL, true },
    { "#if 0\nint x = u'ab';\n#endif\nint y;", NULL, true },
    { "#if 0\nint x = '';\n#endif\nint y;", NULL, true },
    { "#if 0\nint x = ''';\n#endif\nint y;", NULL, true },
    { "#if 0\nint x = 'a;\n#endif\nint y;", NULL, true },
};

static const WfVlRow wf_vl_stray[] = {
    { "int g(void) { return 1 @ 2; }", NULL, false },
    { "int g(void) { return 1 ` 2; }", NULL, false },
    { "int g(void) { return 1 \\ 2; }", NULL, false },
    { "int x @;", NULL, false },
    { "int @x;", NULL, false },
    { "struct s { int a; ` };", NULL, false },
    { "int f(int a) { return (a @ 1); }", NULL, false },
    { "#define M(x) (x @ 1)\nint f(int a) { return M(a); }", NULL, false },
    { "#define M(x) (x ` 1)\nint f(int a) { return M(a); }", NULL, false },
    { "#define AT @\nint g(void) { return 1 AT 2; }", NULL, false },
    { "#define BS(x) x \\ 1\nint f(int a) { return BS(a); }", NULL, false },
    { "#define A 1 @ 2\n#if A\n#endif", NULL, false },
    { "#define E(x)\nint x = E(1) @;", NULL, false },
    { "int x = 1;\n\\ int y;", NULL, false },
    { "#define ID(x) x\nint f(void) { return ID(1 @ 2); }", NULL, false },
    { "#define ID(x) x\nint f(void) { return ID(1 ` 2); }", NULL, false },
    { "#define ID(x) x\nint f(void) { return ID(1 \\ 2); }", NULL, false },
    { "#define P(x) x\n#define O P(@)\nint x = O;", NULL, false },
    { "#if 1 @ 2\n#endif", NULL, false },
    { "#define ID(x) x\n#if ID(1 @ 2)\n#endif", NULL, false },
    { "#define C(a,b) a##b\nint x = C(1, @);", NULL, false },
    { "#line 1 @\nint x;", NULL, false },
    { "int g(void) { return 1 # 2\n; }", NULL, false },
    { "int g(void) { return 1 %: 2\n; }", NULL, false },
    { "int x = 1 ## 2;", NULL, false },
    { "int t = 2; #define Q 7\nint q = Q;", NULL, false },
    { "int t = 2; %:define Q 7\nint q = Q;", NULL, false },
    { "int t = 2; #if 0\nint q;", NULL, false },
    { "int t; /* c\n */ #define Q 7\nint q = Q;", NULL, false },
    { "int t; \\\n #define Q 7\nint q = Q;", NULL, false },
    { "int t; \\\n /* c */ \\\n #define Q 7\nint q = Q;", NULL, false },
    { "int t; \\\n#define Q 7\nint q = Q;", NULL, false },
    { "int t; \\\r\n#define Q 7\nint q = Q;", NULL, false },
    { "#define E\nE #define Q 7\nint q = Q;", NULL, false },
    { "#define H #\nint x = H;", NULL, false },
    { "#define H # ## #\nint x = H;", NULL, false },
    { "#define H %:\nint f(void) { return H 1; }", NULL, false },
    { "#define ID(x) x\nint x = ID(#) 1;", NULL, false },
    { "#define H #\n#if H\n#endif", NULL, false },
    // The control bytes (#5914), each at its own offset in the lexer's 64-byte block.
    { " int x = 1 \001;", NULL, false },
    { "                    int x = 1 \002;", NULL, false },
    { "                                       int x = 1 \003;", NULL, false },
    { "                                                          int x = 1 \004;", NULL, false },
    { "             int x = 1 \005;", NULL, false },
    { "                                int x = 1 \006;", NULL, false },
    { "                                                   int x = 1 \007;", NULL, false },
    { "      int x = 1 \010;", NULL, false },
    { "                         int x = 1 \016;", NULL, false },
    { "                                            int x = 1 \017;", NULL, false },
    { "                                                               int x = 1 \020;", NULL, false },
    { "                  int x = 1 \021;", NULL, false },
    { "                                     int x = 1 \022;", NULL, false },
    { "                                                        int x = 1 \023;", NULL, false },
    { "           int x = 1 \024;", NULL, false },
    { "                              int x = 1 \025;", NULL, false },
    { "                                                 int x = 1 \026;", NULL, false },
    { "    int x = 1 \027;", NULL, false },
    { "                       int x = 1 \030;", NULL, false },
    { "                                          int x = 1 \031;", NULL, false },
    { "                                                             int x = 1 \032;", NULL, false },
    { "                int x = 1 \033;", NULL, false },
    { "                                   int x = 1 \034;", NULL, false },
    { "                                                      int x = 1 \035;", NULL, false },
    { "         int x = 1 \036;", NULL, false },
    { "                            int x = 1 \037;", NULL, false },
    { "                                               int x = 1 \177;", NULL, false },
    { "#define AT \001\nint g(void) { return 1 AT 2; }", NULL, false },
    { "#define ID(x) x\nint f(void) { return ID(1 \177 2); }", NULL, false },
    { "#if 1 \032\n#endif", NULL, false },
};

static const WfVlRow wf_vl_directive_name[] = {
    { "#@", NULL, false },
    { "# @", NULL, false },
    { "#/**/`", NULL, false },
    { "#\\\n@", NULL, false },
    { "  #!", NULL, false },
    { "#\001", NULL, false },
    { "#.", NULL, false },
    { "#\"a\"", NULL, false },
    { "#$", NULL, false },
    { "#\303\251", NULL, false },
    { "#\\u00e9", NULL, false },
    { "int a;\n#@ define X 1", NULL, false },
    { "#if 1\n#else\n#endif\n#-", NULL, false },
    { "#define@Z 1", NULL, false },
    { "#define @ 1", NULL, false },
    { "#define\t\001 1", NULL, false },
    { "#define 1X 1", NULL, false },
    { "#define \"a\" 1", NULL, false },
    { "#define (X) 1", NULL, false },
    { "#define \\@ 1", NULL, false },
    { "#define /**/ @ 1", NULL, false },
    { "#define", NULL, false },
    { "#define ", NULL, false },
    { "#define // c", NULL, false },
    { "#define /* c */", NULL, false },
    { "#define @ /* a comment that carries the line past the 64 bytes that the fast path loads */ 1", NULL, false },
    { "#define 1X /* a comment that carries the line past the 64 bytes that the fast path loads */ 1", NULL, false },
    { "#define$Z 1", NULL, false },
    { "#undef@Z", NULL, false },
    { "#undef @", NULL, false },
    { "#undef\t\001", NULL, false },
    { "#undef 1X", NULL, false },
    { "#undef \"a\"", NULL, false },
    { "#undef (X)", NULL, false },
    { "#undef \\@", NULL, false },
    { "#undef /**/ @", NULL, false },
    { "#undef", NULL, false },
    { "#undef ", NULL, false },
    { "#undef // c", NULL, false },
    { "#undef /* c */", NULL, false },
    { "#undef @ /* a comment that carries the line past the 64 bytes that the fast path loads */", NULL, false },
    { "#undef 1X /* a comment that carries the line past the 64 bytes that the fast path loads */", NULL, false },
    { "#undef$Z", NULL, false },
    { "#ifdef@Z\n#endif", NULL, false },
    { "#ifdef @\n#endif", NULL, false },
    { "#ifdef\t\001\n#endif", NULL, false },
    { "#ifdef 1X\n#endif", NULL, false },
    { "#ifdef \"a\"\n#endif", NULL, false },
    { "#ifdef (X)\n#endif", NULL, false },
    { "#ifdef \\@\n#endif", NULL, false },
    { "#ifdef /**/ @\n#endif", NULL, false },
    { "#ifdef\n#endif", NULL, false },
    { "#ifdef \n#endif", NULL, false },
    { "#ifdef // c\n#endif", NULL, false },
    { "#ifdef /* c */\n#endif", NULL, false },
    { "#ifdef @ /* a comment that carries the line past the 64 bytes that the fast path loads */\n#endif", NULL, false },
    { "#ifdef 1X /* a comment that carries the line past the 64 bytes that the fast path loads */\n#endif", NULL, false },
    { "#ifdef$Z\n#endif", NULL, false },
    { "#ifndef@Z\n#endif", NULL, false },
    { "#ifndef @\n#endif", NULL, false },
    { "#ifndef\t\001\n#endif", NULL, false },
    { "#ifndef 1X\n#endif", NULL, false },
    { "#ifndef \"a\"\n#endif", NULL, false },
    { "#ifndef (X)\n#endif", NULL, false },
    { "#ifndef \\@\n#endif", NULL, false },
    { "#ifndef /**/ @\n#endif", NULL, false },
    { "#ifndef\n#endif", NULL, false },
    { "#ifndef \n#endif", NULL, false },
    { "#ifndef // c\n#endif", NULL, false },
    { "#ifndef /* c */\n#endif", NULL, false },
    { "#ifndef @ /* a comment that carries the line past the 64 bytes that the fast path loads */\n#endif", NULL, false },
    { "#ifndef 1X /* a comment that carries the line past the 64 bytes that the fast path loads */\n#endif", NULL, false },
    { "#ifndef$Z\n#endif", NULL, false },
    { "#define A 1\n#define B 2\n#define 1C 3\n#define D 4", NULL, false },
    { "#define A 1\n#define B 2\n#define F(a b) 1\n#define D 4", NULL, false },
    { "#define F(a@) 1", NULL, false },
    { "#define F(@) 1", NULL, false },
    { "#define F(1) 1", NULL, false },
    { "#define F(1a) 1", NULL, false },
    { "#define F(a b) 1", NULL, false },
    { "#define F(a,) 1", NULL, false },
    { "#define F(a,,b) 1", NULL, false },
    { "#define F(,) 1", NULL, false },
    { "#define F(a,@) 1", NULL, false },
    { "#define F(\"a\") 1", NULL, false },
    { "#define F(a(b)) 1", NULL, false },
    { "#define F(a.b) 1", NULL, false },
    { "#define F(..) 1", NULL, false },
    { "#define F(a,..) 1", NULL, false },
    { "#define F(...,a) 1", NULL, false },
    { "#define F(... a) 1", NULL, false },
    { "#define F(a...,b) 1", NULL, false },
    { "#define F(a /* c */ b) 1", NULL, false },
    { "#define F(a\\\n b) 1", NULL, false },
    { "#define F(a,\\@) 1", NULL, false },
    { "#define F(", NULL, false },
    { "#define F(a", NULL, false },
    { "#define F(a,", NULL, false },
    { "#define F(a // )", NULL, false },
    { "#define F(a\n)", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n)", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n)", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n)", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n)", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,@) 1", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,@) 1", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,@) 1", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,@) 1", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,) 1", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,) 1", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,) 1", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,) 1", NULL, false },
    { "#define F(a,b\nint y = (1);", NULL, false },
    { "#define F(\n)", NULL, false },
    { "#define F(...", NULL, false },
    { "#define F(p0,p1,p2,p3,p4,p5,p6,p7,p8,p9,p10,p11,p12,p13,p14,p15,p16,p17,p18,p19,p20,p21,p22,p23,p24,p25,p26,p27,p28,p29,@) 1", NULL, false },
    { "#1x", NULL, false },
    { "#line", NULL, false },
    { "#line 1x", NULL, false },
    { "#line X", NULL, false },
    { "#line -1", NULL, false },
};

// No newline follows any of these: the file ends in the directive.
static const WfVlRow wf_vl_directive_end[] = {
    { "#@", NULL, false },
    { "#define", NULL, false },
    { "#ifdef", NULL, false },
    { "#undef @", NULL, false },
    { "#define F(", NULL, false },
    { "#define F(a", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NULL, false },
    { "#define F(aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NULL, false },
};

// '#' and '##' in a replacement list (#5921, C17 6.10.3.2p1, 6.10.3.3p1), in macros that nothing uses. wf_pp_hashes_check settles
// what the text beside each shows, and wf_pp_hashes_check_cold the rest.
static const WfVlRow wf_vl_replacement[] = {
    { "#define B ## x", NULL, false },
    { "#define B x ##", NULL, false },
    { "#define B ##", NULL, false },
    { "#define B ##\\\n", NULL, false },
    { "#define B /* c */ ## x", NULL, false },
    { "#define B x ## /* c */", NULL, false },
    { "#define B x ## // c", NULL, false },
    { "#define B ###", NULL, false },
    { "#define B x #\\\n#", NULL, false },
    { "#define B %:%: x", NULL, false },
    { "#define B x %:%:", NULL, false },
    { "#define B \"##\" ##", NULL, false },
    { "#define B x \"\\\"\" ##", NULL, false },
    { "#define F(x) x ##", NULL, false },
    { "#define F(x) ## x", NULL, false },
    { "#define F(x) x #", NULL, false },
    { "#define F(x) #", NULL, false },
    { "#define F(x) # y", NULL, false },
    { "#define F(x) #1", NULL, false },
    { "#define F(x) #\"x\"", NULL, false },
    { "#define F(x) # /* x */ y", NULL, false },
    { "#define F(x) %:y", NULL, false },
    { "#define F(x) x %:", NULL, false },
    { "#define F(x) #x #", NULL, false },
    { "#define F(x) ##x", NULL, false },
    { "#define F(xx) #x", NULL, false },
    { "#define F(x) #xx", NULL, false },
    { "#define F(ab, b) #a", NULL, false },
    { "#define F(a, bcd) #bc", NULL, false },
    { "#define F(a /* ) b */, c) #b", NULL, false },
    { "#define F() #a", NULL, false },
    { "#define F(...) #x", NULL, false },
    { "#define F(a...) #__VA_ARGS__", NULL, false },
    { "#define F(x) #__VA_ARGS__", NULL, false },
    { "#define F(x) __LINE__ #y", NULL, false },
    { "#define F(x) x // #y\n#define G(x) #y", NULL, false },
    { "#define F(x) 1 % 2 #y", NULL, false },
    { "#define F(x) aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa #y", NULL, false },
    { "#define F(x) aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa ##", NULL, false },
    { "#define B aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa ##", NULL, false },
    { "#define B aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa \"'\" \\\n ##", NULL, false },
    { "#define F(x) x \\\n #\\\n y", NULL, false },
    { "#define B # x\nint a;", NULL, true },
    { "#define B x #\nint a;", NULL, true },
    { "#define B #\nint a;", NULL, true },
    { "#define B # ## #\nint a;", NULL, true },
    { "#define B x ## y\nint a;", NULL, true },
    { "#define B \"##\"\nint a;", NULL, true },
    { "#define B '#'\nint a;", NULL, true },
    { "#define B x // ##\nint a;", NULL, true },
    { "#define B /* ## */ x\nint a;", NULL, true },
    { "#define B x /* # */\nint a;", NULL, true },
    { "#define F(x) #x\nint a;", NULL, true },
    { "#define F(x) # x\nint a;", NULL, true },
    { "#define F(x) # /* c */ x\nint a;", NULL, true },
    { "#define F(x) #x \"#y\"\nint a;", NULL, true },
    { "#define F(x) '#' #x\nint a;", NULL, true },
    { "#define F(x) x ## x\nint a;", NULL, true },
    { "#define F(x) x###x\nint a;", NULL, true },
    { "#define F(x) %:x\nint a;", NULL, true },
    { "#define F(x) %: x\nint a;", NULL, true },
    { "#define F(x) x %:%: x\nint a;", NULL, true },
    { "#define F(x) x % #x\nint a;", NULL, true },
    { "#define F(x) 1#x\nint a;", NULL, true },
    { "#define F(x) 0x1e+#x\nint a;", NULL, true },
    { "#define F(x) .5e+#x\nint a;", NULL, true },
    { "#define F(x) .#x\nint a;", NULL, true },
    { "#define F(x) #x#x\nint a;", NULL, true },
    { "#define F(ab, b) #b #ab\nint a;", NULL, true },
    { "#define F(a /* ) */, b) #b\nint a;", NULL, true },
    { "#define F(...) #__VA_ARGS__\nint a;", NULL, true },
    { "#define F(x, ...) x, ## __VA_ARGS__\nint a;", NULL, true },
    { "#define F(a...) #a\nint a;", NULL, true },
    { "#define F(...) #__VA_OPT__(a)\nint a;", NULL, true },
    { "#define F($x) #$x\nint a;", NULL, true },
    { "#define F(\303\251) #\303\251\nint a;", NULL, true },
    { "#define F(x) #\\\nx\nint a;", NULL, true },
    { "#define F(x\\\ny) #xy\nint a;", NULL, true },
    { "#define F(x) aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa #x\nint a;", NULL, true },
    { "#define F(x) __LINE__ #x\nint a;", NULL, true },
    { "#define F(x) it's #y\nint a;", NULL, true },
    { "#define B it's ##\nint a;", NULL, true },
};

// The operand of __has_include or __has_include_next once its macros are replaced (#6208). directive_text.c has the answers.
static const WfVlRow wf_vl_header_operand[] = {
    { "#if __has_include(NUMBER)\n#endif", NULL, false },
    { "#if __has_include(EMPTY)\n#endif", NULL, false },
    { "#if __has_include(NAME)\n#endif", NULL, false },
    { "#if __has_include(TWO)\n#endif", NULL, false },
    { "#if __has_include(OPEN)\n#endif", NULL, false },
    { "#if __has_include(MORE)\n#endif", NULL, false },
    { "#if __has_include(ID(NUMBER))\n#endif", NULL, false },
    { "#if __has_include(ID())\n#endif", NULL, false },
    { "#if __has_include(GONE)\n#endif", NULL, false },
    // A name that is still a macro's: a function-like one without its arguments, and ones that are their own replacement.
    { "#if __has_include(ID)\n#endif", NULL, false },
    { "#if __has_include(SELF)\n#endif", NULL, false },
    { "#if __has_include(ID(SELF))\n#endif", NULL, false },
    { "#if __has_include(LOOP)\n#endif", NULL, false },
    { "#if __has_include_next(NUMBER)\n#endif", NULL, false },
    { "#if __has_include_next(EMPTY)\n#endif", NULL, false },
    { "#if __has_include_next(NAME)\n#endif", NULL, false },
    { "#if __has_include_next(TWO)\n#endif", NULL, false },
    { "#if __has_include_next(OPEN)\n#endif", NULL, false },
    { "#if __has_include_next(MORE)\n#endif", NULL, false },
    { "#if __has_include_next(ID(NUMBER))\n#endif", NULL, false },
    { "#if __has_include_next(ID())\n#endif", NULL, false },
    { "#if __has_include_next(GONE)\n#endif", NULL, false },
    { "#if __has_include(PLAIN)\n#error found\n#endif\nint a;", NULL, true },
    { "#if __has_include(ANGLED)\n#error found\n#endif\nint a;", NULL, true },
    { "#if __has_include(ID(PLAIN))\n#error found\n#endif\nint a;", NULL, true },
    { "#if __has_include(ID(<none.h>))\n#error found\n#endif\nint a;", NULL, true },
    { "#if __has_include(SPELL(none.h))\n#error found\n#endif\nint a;", NULL, true },
    { "#if 0\n#elif __has_include(NUMBER)\n#endif", NULL, false },
    { "#if 0\n#if __has_include(NUMBER)\n#endif\n#endif\nint a;", NULL, true },
    { "#if __has_c_attribute(NAME) || __has_c_attribute(nothing)\n#error found\n#endif\nint a;", NULL, true },
};

static const WfVlRow wf_vl_line_open[] = {
    { "#line 7 \"\\\\", NULL, false },
    { "#line 7 \"ab\nint x;\n", NULL, false },
    { "#line 7 \"a\\\\b", NULL, false },
    { "#define F \"f\nint y;\n#line 3 F\nint x;\n", NULL, false },
};

static const WfVlRow wf_vl_va_opt[] = {
    { "#define F(...) __VA_OPT__\nint f(void) { return F(1); }", NULL, false },
    { "#define F(...) __VA_OPT__ +\nint f(void) { return F(1); }", NULL, false },
    { "#define F(...) __VA_OPT__(x\nint f(void) { return F(1); }", NULL, false },
    { "#define F(...) __VA_OPT__((x)\nint f(void) { return F(1); }", NULL, false },
    { "#define F(...) __VA_OPT__(a __VA_OPT__(b))\nint f(void) { return F(1); }", NULL, false },
    { "#define F(...) __VA_OPT__((__VA_OPT__(b)))\nint f(void) { return F(1); }", NULL, false },
    { "#define F(...) __VA_OPT__(## x)\nint f(void) { return F(1); }", NULL, false },
    { "#define F(...) __VA_OPT__(x ##)\nint f(void) { return F(1); }", NULL, false },
    { "#define F(...) __VA_OPT__(#x)\nint f(void) { return F(1); }", NULL, false },
    { "#define F(...) #__VA_OPT__(x)\nint f(void) { return F(1); }", NULL, false },
};

static const WfVlRow wf_vl_closer[] = {
    { "int f(void) { return 1); }", "unmatched closing ')'", false },
    { "int f(void) { return 1) + (2; }", "unmatched closing ')'", false },
    { "int f(void) { return 1; } }", "unmatched closing '}'", false },
    { "int f(void) { } } } { int x; }", "unmatched closing '}'", false },
    { "int f(int a, const unsigned char t[static 16, int b) { return a + b; }", "array parameter has no closing ']'", false },
};

static const WfVlRow wf_vl_asm[] = {
    { "int f(int x) { __asm__ volatile(\"bswap %0\" : \"+r\"(x)); return x; }", "bswap %0", false },
    { "int f(int x, int y) { int a = x; int b = y; __asm__ volatile(\"xchgl %0, %1\" : \"+r\"(a), \"+r\"(b)); return a + b; }", "xchgl %0, %1", false },
    { "unsigned f(void) { unsigned a = 0; __asm__ volatile(\"cpuid\" : \"+a\"(a) : : \"rbx\", \"rcx\", \"rdx\"); return a; }", "cpuid", false },
    { "int f(int a, int b) { int r; __asm__(\"addl %2, %1; movl %1, %0\" : \"=r\"(r) : \"r\"(a), \"r\"(b)); return r; }", "addl %2, %1; movl %1, %0", false },
    { "int f(int x) { asm volatile(\"bswap %0\" : \"+r\"(x)); return x; }", "bswap %0", false },
    { "__asm__(\".globl asm_file_symbol\");", ".globl asm_file_symbol", false },
    { "asm(\".globl asm_file_symbol2\");", ".globl asm_file_symbol2", false },
    { "int f(int x) { __asm__(\"fabs\" : \"+r\"(x)); return x; }", "fabs", false },
    { "long double f(long double x) { __asm__(\"fabs\" : \"+t\"(x) : \"r\"(1)); return x; }", "fabs", false },
    { "long long f(long double x) { long long r; __asm__(\"fistpll %0\" : \"=m\"(r) : \"t\"(x), \"r\"(1)); return r; }", "fistpll %0", false },
    { "long double f(long double x, long double y) { unsigned short fpsr; __asm__(\"fprem1; fnstsw %%ax\" : \"+t\"(x), \"=a\"(fpsr) : \"u\"(y), \"r\"(1)); return x; }", "fprem1; fnstsw %%ax", false },
    { "int f(int *p, int x) { __asm__ volatile(\"lock ; xaddl %0, %1\" : \"=r\"(x), \"=m\"(*p) : \"0\"(x) : \"memory\"); return x; }", "lock ; xaddl %0, %1", false },
    { "int f(int *p, int t, int s) { __asm__ volatile(\"lock ; cmpxchg %2, %1\" : \"=a\"(t), \"+m\"(*p) : \"r\"(s), \"0\"(t) : \"memory\"); return t; }", "lock ; cmpxchg %2, %1", false },
    { "char f(char *p, char t, char s) { __asm__ volatile(\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s) : \"memory\"); return t; }", "lock ; cmpxchg %3, %1", false },
    { "void f(long *p) { __asm__ volatile(\"lock ; incl %0\" : \"=m\"(*p) : \"m\"(*p) : \"memory\"); }", "lock ; incl %0", false },
    { "short f(short x) { short r; __asm__(\"bsf %1,%0\" : \"=r\"(r) : \"r\"(x)); return r; }", "bsf %1,%0", false },
    { "long f(long n, long x) { long r; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(x) : \"rcx\", \"r11\", \"memory\"); return r; }", "syscall", false },
    { "long f(long n, long x, long y) { long r; register long r10 __asm__(\"r10\") = x; register long r8 __asm__(\"r8\") = y; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(r8), \"r\"(r10) : \"rcx\", \"r11\", \"memory\"); return r; }", "syscall", false },
    { "long f(long n, long x) { long r; register long v __asm__(\"r12\") = x; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(v) : \"rcx\", \"r11\", \"memory\"); return r; }", "syscall", false },
    { "long f(long n, long x) { long r; register long r10 __asm__(\"r10\") = x; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(r10 + 1) : \"rcx\", \"r11\", \"memory\"); return r; }", "syscall", false },
    { "long f(long n) { char b[8] = { 0 }; long r; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(b), \"d\"(8L) : \"rcx\", \"r11\", \"memory\"); return r; }", "syscall", false },
    { "long f(long n) { __asm__ volatile(\"syscall\" : \"+a\"(n) : : \"rcx\", \"r11\", \"memory\"); return n; }", "syscall", false },
    { "long f(long n) { __asm__ goto(\"syscall\" : : \"a\"(n) : \"rcx\", \"r11\", \"memory\" : done); n += 1; done: return n; }", "syscall", false },
    { "int f(void) { int r; __asm__(\"mov %%fs:0,%0\" : \"=r\"(r)); return r; }", "mov %%fs:0,%0", false },
    { "long f(long x) { long r; __asm__(\"mov %%fs:0,%0\" : \"=r\"(r) : \"r\"(x)); return r; }", "mov %%fs:0,%0", false },
    { "unsigned f(void) { unsigned a, b, c; __asm__ volatile(\"cpuid\" : \"=a\"(a), \"=b\"(b), \"=c\"(c) : \"a\"(0u) : \"rdx\"); return a ^ b ^ c; }", "cpuid", false },
    { "void f(int x) { __asm__ volatile(\"pause\" : : \"r\"(x)); }", "pause", false },
    { "void f(void) { __asm__ goto(\"pause\" : : : : done); done:; }", "pause", false },
    { "int f(int x) { __asm__ goto(\"\" : : : : done); x += 1; done: return x; }", "''", false },
    { "double f(float x) { double r; __asm__(\"\" : \"=x\"(r) : \"0\"(x)); return r; }", "''", false },
    { "float f(double x) { float r; __asm__(\"\" : \"=r\"(r) : \"0\"(x)); return r; }", "''", false },
    { "__int128 f(long x) { __int128 r; __asm__(\"\" : \"=r\"(r) : \"0\"(x)); return r; }", "''", false },
    { "struct S { int b : 5; }; int f(struct S *s) { int r; __asm__(\"\" : \"=r\"(r) : \"0\"(s->b)); return r; }", "''", false },
    { "int f(int x) { int r = 0; __asm__(\"\" : \"=m\"(r) : \"0\"(x)); return r; }", "''", false },
    { "int f(int x) { int r; __asm__(\"\" : \"=r,m\"(r) : \"0,0\"(x)); return r; }", "''", false },
    { "int f(int x) { int r; __asm__(\"\" : \"=r\"(r) : \"0m\"(x)); return r; }", "''", false },
    { "int f(void) { int r; __asm__(\"\" : \"=a\"(r)); return r; }", "''", false },
    { "long f(void) { register long sp __asm__(\"rsp\"); __asm__(\"\" : \"=r\"(sp)); return sp; }", "''", false },
    { "int f(int x) { register int v __asm__(\"ebx\") = x; int r; __asm__(\"\" : \"=r\"(r) : \"0\"(v)); return r; }", "''", false },
    { "int f(int x, int y) { __asm__(\"\" : \"+a\"(x) : \"a\"(y)); return x; }", "''", false },
    { "int f(int x) { __asm__(\"\" : : \"p\"(&x)); return x; }", "''", false },
    { "int f(int x) { __asm__(\"\" : : \"r\"(x), \"r\"(x), \"r\"(x), \"r\"(x), \"r\"(x), \"r\"(x), \"r\"(x), \"r\"(x), \"m\"(x), \"m\"(x), \"m\"(x), \"m\"(x), \"m\"(x), \"m\"(x), \"m\"(x), \"m\"(x), \"m\"(x)); return x; }", "''", false },
};

// Malformed or unsupported LEA extended asm forms (#6802) that must stay diagnosed.
static const WfVlRow wf_vl_asm_lea_invalid[] = {
    { "unsigned long f(unsigned long b, unsigned long i) { unsigned long r; __asm__(\"leaq (%[b],%[i],3), %[r]\" : [r] \"=r\"(r) : [b] \"r\"(b), [i] \"r\"(i)); return r; }", "leaq (%[b],%[i],3), %[r]", false },
    { "unsigned long f(unsigned long b, unsigned i) { unsigned long r; __asm__(\"leaq 4(%[b],%[i],2), %[r]\" : [r] \"=r\"(r) : [b] \"r\"(b), [i] \"r\"(i)); return r; }", "leaq 4(%[b],%[i],2), %[r]", false },
    { "unsigned long f(unsigned long b) { unsigned long r; __asm__(\"leaq 0x80000000(%[b]), %[r]\" : [r] \"=r\"(r) : [b] \"r\"(b)); return r; }", "leaq 0x80000000(%[b]), %[r]", false },
    { "unsigned long f(unsigned long b) { unsigned long r; __asm__(\"leaq %[b], %[r]\" : [r] \"=r\"(r) : [b] \"r\"(b)); return r; }", "leaq %[b], %[r]", false },
    { "unsigned long f(unsigned long b) { unsigned long r; __asm__(\"leaq (%[b]), %[r]\" : [r] \"=r\"(r) : [b] \"r\"(b) : \"bogus\"); return r; }", "leaq (%[b]), %[r]", false },
    { "unsigned long f(unsigned long b) { unsigned long r; __asm__(\"leaq (%[b]), %[r]\" : [r] \"=&a\"(r) : [b] \"r\"(b) : \"rax\"); return r; }", "leaq (%[b]), %[r]", false },
    { "unsigned long f(unsigned long b) { unsigned long r; __asm__(\"leaq (%[b]), %[b]\" : [b] \"=r\"(r) : [b] \"r\"(b)); return r; }", "leaq (%[b]), %[b]", false },
    { "unsigned long f(unsigned long b) { unsigned long r; __asm__(\"leab (%[b]), %b[r]\" : [r] \"=q\"(r) : [b] \"r\"(b)); return r; }", "leab (%[b]), %b[r]", false },
    { "unsigned long f(const unsigned long b) { __asm__(\"leaq 8(%[b]), %[b]\" : [b] \"+r\"(b)); return b; }", "leaq 8(%[b]), %[b]", false },
    { "unsigned long f(unsigned long b) { unsigned long r; __asm__(\"leaq (%[b]), %[r]\" : [r] \"=m\"(r) : [b] \"r\"(b)); return r; }", "leaq (%[b]), %[r]", false },
};

// Malformed or unsupported multi-instruction extended asm forms (#6803) that must stay diagnosed.
static const WfVlRow wf_vl_asm_multi_invalid[] = {
    { "unsigned f(unsigned a, unsigned b) { unsigned r; __asm__(\"movl %1, %0 subl %2, %0\" : \"=&r\"(r) : \"r\"(a), \"r\"(b) : \"cc\"); return r; }", "movl %1, %0 subl %2, %0", false },
    { "unsigned f(unsigned a, unsigned b) { unsigned r; __asm__(\"movl %1, %0; subl %2, %0\" : \"=&a\"(r) : \"r\"(a), \"r\"(b) : \"rax\", \"cc\"); return r; }", "movl %1, %0; subl %2, %0", false },
    { "unsigned f(unsigned a, unsigned b) { unsigned r; __asm__(\"movl %1, %0; subl %2, %0\" : \"=&r\"(r) : \"r\"(a), \"r\"(b) : \"bogus\"); return r; }", "movl %1, %0; subl %2, %0", false },
    { "void f(unsigned *p, unsigned *q) { __asm__(\"movl %1, %0; addl %1, %0\" : \"+m\"(*p) : \"m\"(*q) : \"cc\"); }", "movl %1, %0; addl %1, %0", false },
    { "unsigned f(unsigned a) { unsigned r; __asm__(\"movl %1, %0; shll $256, %0\" : \"=&r\"(r) : \"r\"(a) : \"cc\"); return r; }", "movl %1, %0; shll $256, %0", false },
    { "unsigned long f(unsigned long a) { unsigned long r; __asm__(\"movq %1, %0; addq $0x80000000, %0\" : \"=&r\"(r) : \"r\"(a) : \"cc\"); return r; }", "movq %1, %0; addq $0x80000000, %0", false },
    { "unsigned f(unsigned a) { unsigned r; int c; __asm__(\"movl %2, %0; subl $1, %0\" : \"=&r\"(r), \"=@ccpe\"(c) : \"r\"(a)); return r + c; }", "movl %2, %0; subl $1, %0", false },
    { "unsigned f(unsigned a) { unsigned r; __asm__(\"movl %1, %0; addl $1, %0\" : \"=&r\"(r) : \"m\"(a + 1) : \"cc\"); return r; }", "movl %1, %0; addl $1, %0", false },
    { "void f(unsigned *p) { __asm__(\"mov $7, %0; add $1, %0\" : \"=m\"(*p) : : \"cc\"); }", "mov $7, %0; add $1, %0", false },
};

// Out-of-scope or gcc-rejected early-clobber/multi-instruction forms that buster must refuse (clang accepts some).
static const WfVlRow wf_vl_asm_multi_refused[] = {
    { "unsigned f(unsigned a, unsigned b) { unsigned r; __asm__(\"movl %1, %0; subl %2, %0\" : \"=&a\"(r) : \"a\"(a), \"r\"(b) : \"cc\"); return r; }", "movl %1, %0; subl %2, %0", false },
    { "unsigned f(unsigned a, unsigned b) { unsigned r; __asm__(\"movl %1, %0; subl %2, %0\" : \"=&r\"(r) : \"r\"(a), \"r\"(b) : \"rsp\", \"cc\"); return r; }", "movl %1, %0; subl %2, %0", false },
    { "unsigned f(unsigned a, unsigned b) { unsigned r; __asm__(\"movl %1, %0; subl %2, %0\" : \"=&r\"(r) : \"r\"(a), \"r\"(b) : \"rbp\", \"cc\"); return r; }", "movl %1, %0; subl %2, %0", false },
    { "unsigned f(unsigned a, unsigned b) { unsigned r; __asm__(\"addl %1, %0; subl %2, %0\" : \"=&r\"(r) : \"r\"(a), \"r\"(b) : \"cc\"); return r; }", "addl %1, %0; subl %2, %0", false },
    { "unsigned f(unsigned a, unsigned b) { unsigned r; int c; __asm__(\"movl %2, %0; leal (%0,%3,2), %0\" : \"=&r\"(r), \"=@ccc\"(c) : \"r\"(a), \"r\"(b)); return r + c; }", "movl %2, %0; leal (%0,%3,2), %0", false },
    { "unsigned f(unsigned a, unsigned b) { unsigned r; __asm__(\"movl %1, %0; subl %%ebx, %0\" : \"=&r\"(r) : \"r\"(a), \"r\"(b) : \"cc\"); return r; }", "movl %1, %0; subl %%ebx, %0", false },
    { "unsigned f(_Atomic unsigned *ap) { unsigned r; __asm__(\"movl %1, %0; addl $1, %0\" : \"=&r\"(r) : \"m\"(*ap) : \"cc\"); return r; }", "movl %1, %0; addl $1, %0", false },
    { "void f(_Atomic unsigned *ap, unsigned a) { __asm__(\"movl %1, %0; addl $1, %0\" : \"=m\"(*ap) : \"r\"(a) : \"cc\"); }", "movl %1, %0; addl $1, %0", false },
};

// A register that the whole unit gives a variable (#5901), and labels of file-scope objects without `register`.
static const WfVlRow wf_vl_file_register[] = {
    { "register unsigned long sp __asm__(\"rsp\"); unsigned long f(void) { return sp; }", "'sp'", false },
    { "int before(register int x) { register int y = x; return y; } register unsigned long sp __asm__(\"rsp\"); unsigned long f(void) { return sp; }", "'sp'", false },
    { "__extension__ register void *const sp asm(\"\" \"rsp\"); void *f(void) { return sp; }", "'sp'", false },
    { "typedef struct { long a; } S; register S *sp __asm__(\"rsp\"); S *f(void) { return sp; }", "'sp'", false },
    { "extern int other; unsigned long register sp __asm__(\"rsp\"); unsigned long f(void) { return sp + other; }", "'sp'", false },
    { "register unsigned long sp __asm__(\"rsp\"), fp __asm__(\"rbp\"); unsigned long f(void) { return sp + fp; }", "'sp'", false },
    { "int a; int before(register int x) { register int y = x; return y; } unsigned long v __asm__(\"named\"); unsigned long f(void) { return v; }", NULL, true },
    { "static unsigned long s __asm__(\"named\") = 3, t[2] __asm__(\"array\") = { 1, 2 }; extern int e __asm__(\"rsp\"); unsigned long f(void) { return s + t[1] + (unsigned long)e; }", NULL, true },
    { "int before(x) register int x; { return x; } int v __asm__(\"named\") = 1; int f(void) { return v; }", NULL, true },
};

// A local register variable's assembler name ends with its scope, and what shadows the variable has none (#5903).
static const WfVlRow wf_vl_register_scope[] = {
    { "long before(long x) { register long r10 __asm__(\"r10\") = x; return r10; } long f(long n, long x) { long r; long r10 = x; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(r10) : \"rcx\", \"r11\", \"memory\"); return r; }", "syscall", false },
    { "long f(long n, long x) { long r; { register long r10 __asm__(\"r10\") = x; x = r10; } long r10 = x; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(r10) : \"rcx\", \"r11\", \"memory\"); return r; }", "syscall", false },
    { "long f(long n, long x) { long r; register long r10 __asm__(\"r10\") = x; { long r10 = x; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(r10) : \"rcx\", \"r11\", \"memory\"); } return r + r10; }", "syscall", false },
    { "long f(long n, long x) { long r; register long r10 __asm__(\"r10\") = x; { register long r10 __asm__(\"r8\") = x; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(r10) : \"rcx\", \"r11\", \"memory\"); } return r + r10; }", "syscall", false },
    { "long f(long n, long x) { long r; register long r10 __asm__(\"r10\") = x; for (long r10 = 0; r10 < 1; r10 += 1) { __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(r10) : \"rcx\", \"r11\", \"memory\"); } return r + r10; }", "syscall", false },
    { "long r10 __asm__(\"r10\"); long f(long n) { long r; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(r10) : \"rcx\", \"r11\", \"memory\"); return r; }", "syscall", false },
    { "int f(int x) { register int v __asm__(\"ebx\") = x; { int v = 1; x += v; } int r; __asm__(\"\" : \"=r\"(r) : \"0\"(v)); return r; }", "''", false },
    { "long f(long n, long x) { long r; register long r10 __asm__(\"r8\") = x; { register long r10 __asm__(\"r10\") = x; __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(r10) : \"rcx\", \"r11\", \"memory\"); } return r + r10; }", NULL, true },
    { "long f(long n, long x) { long r; register long r10 __asm__(\"r10\") = x; { long r10 = x; x = r10; } __asm__ volatile(\"syscall\" : \"=a\"(r) : \"a\"(n), \"D\"(1L), \"S\"(2L), \"d\"(3L), \"r\"(r10) : \"rcx\", \"r11\", \"memory\"); return r + r10; }", NULL, true },
    { "int before(int v) { register int x __asm__(\"ebx\"); __asm__(\"\" : \"=r\"(x) : \"0\"(v)); return x; } int f(int v) { int x = v, r; __asm__(\"\" : \"=r\"(r) : \"0\"(x)); return r; }", NULL, true },
    { "int before(int v) { register int x __asm__(\"ebx\") = v; return x; } int f(int x) { int r; __asm__(\"\" : \"=r\"(r) : \"0\"(x)); return r; }", NULL, true },
};

// Nor does a local's label name a file-scope object x (#5903), before or after it.
static const WfVlRow wf_vl_local_label[] = {
    { "int x = 5; int f(int v) { register int x __asm__(\"ebx\") = v; return x; }", NULL, true },
    { "int f(int v) { register int x __asm__(\"ebx\") = v; return x; } int x = 5;", NULL, true },
    { "int x = 5; int f(void) { static int x __asm__(\"local\") = 1; return x++; }", NULL, true },
};

// The label of a declaration with linkage in a body is its symbol's in the whole unit.
static const WfVlRow wf_vl_linked_label[] = {
    { "int f(void) { extern int z __asm__(\"outside\"); return z; } int g(void) { extern int z; return z; }", NULL, true },
    { "int f(void) { int z(int) __asm__(\"outside\"); return z(1); } int g(void) { int z(int); return z(2); }", NULL, true },
    { "typedef int F(int); int f(void) { F z __asm__(\"outside\"); return z(1); } int g(void) { return 1; }", NULL, true },
};

// A static local has its own label, an array's too, and not that of the file-scope object it shadows (#5903).
static const WfVlRow wf_vl_static_label[] = {
    { "int y __asm__(\"other\") = 5; int f(void) { static int own = 2; static int y = 3; static int a[2] __asm__(\"array\") = { 1, 2 }; return y++ + own++ + a[1]++; }", NULL, true },
};

static const WfVlRow wf_vl_complex[] = {
    { "int _Complex x;", "_Complex", false },
    { "_Complex x;", NULL, true }, // GNU C's _Complex double
    { "__complex__ int x;", "_Complex", false },
    { "__complex int x;", "_Complex", false },
    { "int __complex__ unsigned long long x;", "_Complex", false },
    { "int f(void) { __complex__ int x = 1; return x; }", "_Complex", false },
    { "int f(__complex int x) { return 0; }", "_Complex", false },
    { "struct S { __complex__ int m; };", "_Complex", false },
    { "typedef __complex__ int CI;", "_Complex", false },
    { "double _Complex x = 1i;", "imaginary", false },
    { "double f(void) { double _Complex z = 2j; return z; }", "imaginary", false },
    { "#define X 3i\ndouble _Complex f(void) { return X; }", "imaginary", false },
    { "int x = sizeof(1i);", "integer imaginary", false },
    { "int f(void) { return sizeof(1iL); }", "integer imaginary", false },
    { "int f(void) { return _Alignof(1i); }", "integer imaginary", false },
    { "int f(void) { return _Generic(1i, default: 0); }", "integer imaginary", false },
    { "__typeof__(1i) x;", "integer imaginary", false },
    { "int f(void) { return sizeof(__real__ 1i); }", "integer imaginary", false },
    { "int a[sizeof(1i)];", "integer imaginary", false },
    { "int x = sizeof(1.0qi);", "binary128 imaginary", false },
    { "#if 1.0iF\nint x;\n#endif", "imaginary", false },
    { "#if 1e+5i\nint x;\n#endif", "imaginary", false },
    { "double f(double *p) { return __real__ p; }", "invalid operand", false },
    { "double f(double *p) { return __imag__ p; }", "invalid operand", false },
    { "struct S { int a; }; double f(struct S s) { return __real__ s; }", "invalid operand", false },
};

static const WfVlRow wf_vl_implicit_int[] = {
    { "main() { return 0; }", NULL, false },
    { "main(void) { return 0; }", NULL, false },
    { "f(int x) { return x; }", NULL, false },
    { "static f(void) { return 7; }", NULL, false },
    { "*f(void) { return 0; }", NULL, false },
    { "f(a) int a; { return a; }", NULL, false },
    { "f(a) a; { return a; }", NULL, false },
    { "f(a, b) int a; int b; { return a + b; }", NULL, false },
};

static const WfVlRow wf_vl_old_style[] = {
    { "int (*a)(int), b;", NULL, true },
    { "int a[3]; int b;", NULL, true },
    { "int a b; int b;", "unexpected 'b' after 'a'", false },
    { "int a = 3; int b;", "malformed parameter declaration", false },
    { "int *; int a, b;", "unexpected ';' after '*'", false },
    { "int a, ; int b;", "unexpected ';' after ','", false },
    { "int (*a)[3] b;", "malformed parameter declaration", false },
    { "int a[3; int b;", "array parameter has no closing ']'", false },
};

static const WfVlRow wf_vl_prototype[] = {
    { "int f(int (*g)(int), int k) { return g(k); }", NULL, true },
    { "int f(int g(T), int (k)) { return g(k); }", NULL, true },
    { "int f(a, b) int a, b; { return a + b; }", NULL, true },
    { "int f(int (*(*(*g)(int (*)(int (int))))[2])(int), int k) { return (*g(0))[1](k); }", NULL, true },
    { "int f(int k k2) { return k; }", "unexpected 'k2' after 'k'", false },
    { "int f(int (*g)(int) k) { return 1; }", "malformed parameter declaration", false },
    { "int f(int k = 3) { return k; }", "malformed parameter declaration", false },
    { "int f(int 3) { return 1; }", "unexpected '3' after 'int'", false },
    { "int f(int k; int j) { return k; }", "malformed parameter declaration", false },
    { "int f(int (g[3])(int), int k) { return k; }", "an array of functions", false },
    { "int f(int g(int)(int), int k) { return k; }", "malformed parameter declaration", false },
    { "int f(int g(int)[3], int k) { return k; }", "a function that returns an array or a function", false },
    { "int f(int (g(int))[3], int k) { return k; }", "a function that returns an array or a function", false },
    { "int f(F g[3], int k) { return k; }", "an array of functions", false },
    { "int f(F g(int), int k) { return k; }", "a function that returns an array or a function", false },
    { "int f(A g(int), int k) { return k; }", "a function that returns an array or a function", false },
    { "int f(int g(int (*)(int 3)), int k) { return k; }", "unexpected '3' after 'int'", false },
    { "int f(int g[3, int k) { return k; }", "array parameter has no closing ']'", false },
    { "int f(unknown *p, int k) { return k; }", "parameter has no known type", false },
    { "int f(unknown p, int k) { return k; }", "parameter has no known type", false },
    { "int f(int k, unknown) { return k; }", "parameter has no known type", false },
    { "int f(unknown, int k) { return k; }", "parameter has no known type", false },
    { "int f(, int k) { return k; }", "unexpected ',' after '('", false },
    { "int f(int (*g)(unknown *), int k) { return k; }", "parameter has no known type", false },
    { "int f(int k,) { return k; }", "unexpected ')' after ','", false },
    { "int f(int k, ..., int j) { return k; }", "unexpected ',' after '.'", false },
    { "int f(int k) + { return k; }", "unexpected '{' after '+'", false },
};

// A parameter list of names alone is an old-style definition's (C17 6.7.6.3p3). Anywhere else each is a type that nothing declares, which
// was an `int` (#5976).
#define BUSTER_WF_VL_NAMES "a parameter list without types is only allowed in a function definition"
static const WfVlRow wf_vl_names_alone[] = {
    { "double f(double (*g)(real, other), double a, double b) { return g(b, a); }", BUSTER_WF_VL_NAMES, false },
    { "int (*g)(unknown);", BUSTER_WF_VL_NAMES, false },
    { "typedef int (*G)(unknown);", BUSTER_WF_VL_NAMES, false },
    { "typedef int G(a, b);", BUSTER_WF_VL_NAMES, false },
    { "struct S { int (*m)(unknown); } s;", BUSTER_WF_VL_NAMES, false },
    { "int g(a, b); int f(void) { return g(1, 2); }", BUSTER_WF_VL_NAMES, false },
    { "double g(a); double f(void) { return g(1); }", BUSTER_WF_VL_NAMES, false },
    { "int x, g(a);", BUSTER_WF_VL_NAMES, false },
    { "int g(a) __attribute__((unused)); int f(void) { return g(1); }", BUSTER_WF_VL_NAMES, false },
    { "int g(a) __asm__(\"other\"); int f(void) { return g(1); }", BUSTER_WF_VL_NAMES, false },
    { "int f(int g(unknown), int k) { return k; }", BUSTER_WF_VL_NAMES, false },
    { "int f(a) int (*a)(b); { return 0; }", BUSTER_WF_VL_NAMES, false },
    { "int (*f(int a))(unknown) { return 0; }", BUSTER_WF_VL_NAMES, false },
    { "int f(int k) { int (*h)(unknown) = 0; return k; }", BUSTER_WF_VL_NAMES, false },
    { "int f(int k) { int h(unknown); return h(k); }", BUSTER_WF_VL_NAMES, false },
    { "int f(int k) { typedef int H(unknown); return k; }", BUSTER_WF_VL_NAMES, false },
    { "int f(void *p) { return ((int (*)(unknown))p)(1); }", BUSTER_WF_VL_NAMES, false },
    { "int x = sizeof(int (*)(unknown));", BUSTER_WF_VL_NAMES, false },
    { "__typeof__(int (*)(a)) p;", BUSTER_WF_VL_NAMES, false },
    { "int f(int (*g)(), int k) { return g(k); }", NULL, true },
    { "int f(a) int a; { return a; }", NULL, true },
    { "int f(a, b) long b; int a; { return a + b; }", NULL, true },
    { "int f(a) __attribute__((unused)) int a; { return a; }", NULL, true },
    { "int (*f(a, b))(int) int a, b; { return 0; }", NULL, true },
    { "static inline int f(a) int a; { return a; } int h(void) { return f(1); }", NULL, true },
    { "typedef int T; int f(T, T); int g(void) { return f(1, 2); }", NULL, true },
};

// An attribute behind a declarator's `*` or in front of a later declarator (#6176) names nothing.
static const WfVlRow wf_vl_attribute_alone[] = {
    { "int * __attribute__((unused));", NULL, false },
    { "int f(void) { int * __attribute__((unused)); return 0; }", NULL, false },
    { "int f(void) { int x, __attribute__((unused)); return 0; }", NULL, false },
    { "int f(void) { typedef int * __attribute__((unused)); return 0; }", NULL, false },
    { "int f(void) { typedef int x, __attribute__((unused)); return 0; }", NULL, false },
    { "struct S { int a; } __attribute__((unused));", NULL, true },
    { "int f(void) { struct S { int a; } __attribute__((unused)); return 0; }", NULL, true },
};

static const WfVlRow wf_vl_align[] = {
    { "int g __attribute__((aligned(8192))) = 1;", "requested alignment above 4096 is not supported", false },
    { "static _Alignas(8192) char b[4]; char *f(void) { return b; }", "requested alignment above 4096 is not supported", false },
    { "struct S { char c; _Alignas(8192) char d; }; int f(void) { return (int)sizeof(struct S); }", "requested alignment above 4096 is not supported", false },
    { "int f(int n, ...) { _Alignas(32) char b[4]; b[0] = (char)n; return b[0]; }", NULL, true },
    { "struct __attribute__((aligned(64))) L { int v; }; int f(int n, ...) { struct L l = { n }; return l.v; }", NULL, true },
    { "struct B { long v[13]; }; long f(struct B s) { _Alignas(32) char b[4]; b[0] = 1; return s.v[12] + b[0]; }", NULL, true },
};

static const WfVlRow wf_vl_align_invalid[] = {
    { "static _Alignas(48) char b[4]; char *f(void) { return b; }", "requested alignment is not a power of 2", false },
    { "int g __attribute__((aligned(24))) = 1;", "requested alignment is not a power of 2", false },
};

// A declarator has sixteen array dimensions in a row (#6078), and up to 63 parentheses inside one another (#6202).
static const WfVlRow wf_vl_declarator[] = {
    { "int (*(*p)(void))[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; _Static_assert(sizeof *p() == 24, \"\");", NULL, true },
    { "int (*(*p)(void))[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3];", "more than sixteen array dimensions", false },
    { "int (*f(void))[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3] { return 0; } _Static_assert(sizeof *f() == 24, \"\");", NULL, true },
    { "int (*f(void))[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3] { return 0; }", "more than sixteen array dimensions", false },
    { "_Static_assert(sizeof(int[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]) == 24, \"\");", NULL, true },
    { "int s = sizeof(int[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]);", "more than sixteen array dimensions", false },
    { "struct S { int (*(*m)(void))[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; }; struct S s; int f(void) { return s.m != 0; }", "more than sixteen array dimensions", false },
    { "int f(int (*p)[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]) { return sizeof *p; }", NULL, true },
    { "int f(void) { int (*(*p)(void))[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3] = 0; return p != 0; }", "more than sixteen array dimensions", false },
    { "int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; _Static_assert(sizeof a == 24, \"\");", NULL, true },
    { "int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; _Static_assert(sizeof a == 24, \"\");", "more than sixteen array dimensions", false },
    { "int b, a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; int s = sizeof a;", NULL, true },
    { "int b, a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; int s = sizeof a;", "more than sixteen array dimensions", false },
    { "int a[][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3] = { 0 };", NULL, true },
    { "int a[][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3] = { 0 };", "more than sixteen array dimensions", false },
    { "int (*a)[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; int s = sizeof *a;", NULL, true },
    { "int (*a)[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; int s = sizeof *a;", "more than sixteen array dimensions", false },
    { "struct S { int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; } s; _Static_assert(sizeof s == 24, \"\");", NULL, true },
    { "struct S { int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; } s; _Static_assert(sizeof s == 24, \"\");", "more than sixteen array dimensions", false },
    { "struct S { int (*a)[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; } s; int n = sizeof *s.a;", NULL, true },
    { "struct S { int (*a)[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; } s; int n = sizeof *s.a;", "more than sixteen array dimensions", false },
    { "struct S { struct { int i; } a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; } s; int n = sizeof s;", NULL, true },
    { "struct S { struct { int i; } a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; } s; int n = sizeof s;", "more than sixteen array dimensions", false },
    { "typedef int A[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; int s = sizeof(A);", NULL, true },
    { "typedef int A[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; int s = sizeof(A);", "more than sixteen array dimensions", false },
    { "typedef int (*A)[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; A a; int s = sizeof *a;", NULL, true },
    { "typedef int (*A)[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; A a; int s = sizeof *a;", "more than sixteen array dimensions", false },
    { "int f(void) { int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; return sizeof a; }", NULL, true },
    { "int f(void) { int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; return sizeof a; }", "more than sixteen array dimensions", false },
    { "int f(void) { static int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; return sizeof a; }", NULL, true },
    { "int f(void) { static int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; return sizeof a; }", "more than sixteen array dimensions", false },
    { "int f(void) { extern int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; return sizeof a; }", NULL, true },
    { "int f(void) { extern int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; return sizeof a; }", "more than sixteen array dimensions", false },
    { "int f(void) { int (*a)[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3] = 0; return sizeof *a; }", NULL, true },
    { "int f(void) { int (*a)[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3] = 0; return sizeof *a; }", "more than sixteen array dimensions", false },
    { "int f(void) { typedef int A[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; return sizeof(A); }", NULL, true },
    { "int f(void) { typedef int A[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; return sizeof(A); }", "more than sixteen array dimensions", false },
    { "int f(void) { return sizeof(({ int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; a; })[0]); }", NULL, true },
    { "int f(void) { return sizeof(({ int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]; a; })[0]); }", "more than sixteen array dimensions", false },
    { "int f(int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]) { return sizeof *a; }", NULL, true },
    { "int f(int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]) { return sizeof *a; }", "more than sixteen array dimensions", false },
    { "int f(int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]); int g(void) { return f(0); }", NULL, true },
    { "int f(int a[2][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]); int g(void) { return f(0); }", "more than sixteen array dimensions", false },
    { "int (*(*(*(*(*(*(*(*(*p)(void))(void))(void))(void))(void))(void))(void))(void))(void);", NULL, true },
    // 63 parentheses inside one another (C17 5.2.4.1), and one more.
    { "#define P7(x) (((((((x)))))))\n#define P63(x) P7(P7(P7(P7(P7(P7(P7(P7(P7(x)))))))))\nint P63(x); int f(int P63(y)) { int P63(z) = y; return z + (int)sizeof(int (*P7(P7([2])))[3]); }", NULL, true },
    { "#define P7(x) (((((((x)))))))\n#define P63(x) P7(P7(P7(P7(P7(P7(P7(P7(P7(x)))))))))\nint (P63(x));", "more than 63 parentheses", false },
    // Up to sixteen stars in a row have qualifiers (#6077).
    { "struct S { int (*************** const x)[2]; } s; _Static_assert(_Generic(&s.x, int (*************** const *)[2]: 1, default: 0), \"\");", NULL, true },
    { "struct S { int (**************** const x)[2]; } s; _Static_assert(_Generic(&s.x, int (****************)[2]: 0, int (*****************)[2]: 0, default: 1), \"\");", NULL, true },
    { "struct S { int (***************** const x)[2]; } s;", "a qualifier behind more than sixteen pointers in a row", false },
    { "int f(x) int ***************** volatile x; { return x != 0; }", "a qualifier behind more than sixteen pointers in a row", false },
};

static const char wf_vl_char_raw[] = "int cr_raw(int i)\n{\n    int r = 0;\n    switch (i)\n    {\n    case 0: r = '\351'; break;\n    case 1: r = '\200' + 1; break;\n    case 2: r='\377'; break;\n    case 3: r = ('\351' < 0); break;\n    case 4: r = 'a\351'; break;\n    default: r = -1000; break;\n    }\n    return r;\n}\nint cr_raw_case(int v)\n{\n    int r = 0;\n    switch (v)\n    {\n    case '\351': r = 1; break;\n    case '\200': r = 2; break;\n    default: r = -1; break;\n    }\n    return r;\n}\nconst long cr_raw_long[] = { '\351', '\200', 1 };\nconst int cr_raw_int[] = { '\351', '\377' };\nconst signed char cr_raw_schar = '\351';\nunsigned cr_raw_pp(void)\n{\n    unsigned r = 0;\n#if '\351' == -23\n    r |= 1u;\n#endif\n#if '\200' < 0\n    r |= 2u;\n#endif\n    return r;\n}\n";

#define BUSTER_WF_VL_ROWS(table) .rows = (table), .count = BUSTER_WF_FX_COUNT(table)

// Layout limits (#5311): an array dimension or an object of 2^31 bytes or more, locals that need a larger frame, and more than sixteen
// dimensions in a row. The low 32 bits of 4294967300 are 4, and those of three times 1500000000 a small size.
static const WfVlRow wf_vl_size_limits[] = {
    { "int f(void) { char a[2147483648]; return sizeof a; }", "array dimension reaches 2^31", false },
    { "int f(void) { char a[4294967296]; return sizeof a; }", "array dimension reaches 2^31", false },
    { "int f(void) { char a[4294967300]; a[0] = 1; return a[0]; }", "array dimension reaches 2^31", false },
    { "int f(void) { static char a[4294967300]; return a[0]; }", "array dimension reaches 2^31", false },
    { "int f(void) { typedef char T[4294967300]; return sizeof(T); }", "array dimension reaches 2^31", false },
    { "int f(void) { return sizeof(char[4294967300]); }", "array dimension reaches 2^31", false },
    { "int f(void) { return ((char[4294967300]){ 1 })[0]; }", "array dimension reaches 2^31", false },
    { "int f(char* p) { return (*(char (*)[4294967300])p)[0]; }", "array dimension reaches 2^31", false },
    { "int f(void) { struct { char a[4294967300]; }* p = 0; return sizeof *p; }", "array dimension reaches 2^31", false },
    { "int f(void) { int a[1073741825]; return sizeof a; }", "type or object size reaches 2^31 bytes", false },
    { "int f(void) { return sizeof(char[65536][65536]); }", "type or object size reaches 2^31 bytes", false },
    { "void g(char*); int f(void) { char a[1073741824], b[1073741824]; g(a); g(b); return a[0] + b[0]; }", "local frame reaches 2^31 bytes", false },
    { "void g(char*); int f(void) { char a[1500000000], b[1500000000], c[1500000000]; g(a); g(b); g(c); return a[0]; }", "local frame reaches 2^31 bytes", false },
    { "int f(void) { static char a[2147483000], b[2147483000], c[2147483000]; return a[0] + b[1] + c[2]; }", ".bss or .tbss passes 2^32 - 16 bytes", false },
    { "void g(char*); int f(void) { char a[2147400000]; g(a); return a[0]; }", NULL, true },
    { "int f(void) { return sizeof(char[1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]); }", "more than sixteen array dimensions in a row", false },
    { "int f(void) { return sizeof(char[1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][3]); }", NULL, true },
};

// The engine's own limits, past C17 5.2.4.1's (#5607): 128 parameters, arguments and macro parameters, and 64 struct definitions
// inside one another, the outermost included. A macro's parameters are read when it is first used.
#define BUSTER_WF_VL_8(x) x x x x x x x x
#define BUSTER_WF_VL_64(x) BUSTER_WF_VL_8(BUSTER_WF_VL_8(x))
#define BUSTER_WF_VL_127(x) BUSTER_WF_VL_64(x) BUSTER_WF_VL_8(x x x x x x x) x x x x x x x
#define BUSTER_WF_VL_MACRO_16(d) "a" d ",b" d ",c" d ",d" d ",e" d ",f" d ",g" d ",h" d ",i" d ",j" d ",k" d ",l" d ",m" d ",n" d ",o" d ",p" d ","
#define BUSTER_WF_VL_MACRO_128                                                                                                   \
    BUSTER_WF_VL_MACRO_16("0") BUSTER_WF_VL_MACRO_16("1") BUSTER_WF_VL_MACRO_16("2") BUSTER_WF_VL_MACRO_16("3")                 \
    BUSTER_WF_VL_MACRO_16("4") BUSTER_WF_VL_MACRO_16("5") BUSTER_WF_VL_MACRO_16("6") BUSTER_WF_VL_MACRO_16("7")
#define BUSTER_WF_VL_PARAMS "function parameter count exceeds BUSTER_WF_MAX_PARAMS"
#define BUSTER_WF_VL_ARGUMENTS "call argument count exceeds BUSTER_WF_MAX_PARAMS"
static const WfVlRow wf_vl_limits[] = {
    { "int f(void) { return sizeof(int (*)(" BUSTER_WF_VL_127("int, ") "int)); }", NULL, true },
    { "int f(void) { return sizeof(int (*)(" BUSTER_WF_VL_127("int, ") "int, int)); }", BUSTER_WF_VL_PARAMS, false },
    { "int g(" BUSTER_WF_VL_127("double, ") "int, int); int f(void) { return g(" BUSTER_WF_VL_127("0, ") "0, 0); }", BUSTER_WF_VL_PARAMS, false },
    { "int g(int, ...); int f(void) { return g(" BUSTER_WF_VL_127("0, ") "0); }", NULL, true },
    { "int g(int, ...); int f(void) { return g(" BUSTER_WF_VL_127("0, ") "0, 0); }", BUSTER_WF_VL_ARGUMENTS, false },
    { "int g(int, ...); int f(int i) { return g(" BUSTER_WF_VL_127("(i + 1), ") "i, 0.5); }", BUSTER_WF_VL_ARGUMENTS, false },
    { "int f(int (*g)()) { int a[2] = { 0 }; return g(" BUSTER_WF_VL_127("a[1], ") "0, 0); }", BUSTER_WF_VL_ARGUMENTS, false },
    { "#define M(" BUSTER_WF_VL_MACRO_16("0") "z) z\nint f(void) { return M(" BUSTER_WF_VL_8("0, 0, ") "1); }", NULL, true },
    { "#define M(" BUSTER_WF_VL_MACRO_128 "z) z\nint f(void) { return M(" BUSTER_WF_VL_127("0, ") "0, 0); }", "a macro has more than 128 parameters", false },
    { "#define M(" BUSTER_WF_VL_MACRO_128 "...) 1\nint f(void) { return M(" BUSTER_WF_VL_127("0, ") "0, 0); }", "a macro has more than 128 parameters", false },
    { "#define M(" BUSTER_WF_VL_MACRO_128 "z...) 1\nint f(void) { return M(" BUSTER_WF_VL_127("0, ") "0, 0); }", "a macro has more than 128 parameters", false },
    { "struct s { " BUSTER_WF_VL_64("struct { ") "int a; " BUSTER_WF_VL_64("} m; ") "}; int f(void) { return sizeof(struct s); }", "struct nesting depth exceeded", false },
};

// What clang takes in a function and the engine doesn't.
static const WfVlRow wf_vl_in_function[] = {
    { "int f(int i) { switch (i) { case \"abc\"[\"\\1\"[0]]: return 1; } return 0; }", NULL, true },
    { "int f(void) { enum { A = 0xffffffffffffffffUL, B }; return 1; }", "enumerator value is outside the 64-bit range", false },
    { "int f(void) { enum { A = -1, B = 0xffffffffffffffffUL }; return A; }", "enumeration mixes negative and above-LONG_MAX enumerator values", false },
    { "int f(void) { extern void t(void) __attribute__((constructor(-1))); t(); return 1; }", "a constructor or destructor attribute's priority is negative", false },
};

// GNU C's `field: value`, which clang takes in every mode.
static const WfVlRow wf_vl_old_designator[] = {
    { "int f(void) { struct S s = { a: 1 }; return s.a; }", NULL, false },
    { "int f(void) { static struct S s = { a: 1 }; return s.a; }", NULL, false },
    { "int f(void) { return ((struct S){ a: 1 }).a; }", NULL, false },
    { "struct S s = { a: 1 };", NULL, false },
    { "int f(void) { struct S s = { .a = 1 }; return s.a; } struct S s = { .a = 1 };", NULL, true },
};

// Casts to a union without a member of the operand's type (#6241).
#define BUSTER_WF_VL_UNION "union uc_u { int a; float f; const int* p; long l; };\n"
static const WfVlRow wf_vl_union_cast[] = {
    { BUSTER_WF_VL_UNION "union uc_u uc_bad(double x) { return (union uc_u)x; }", NULL, false },
    { BUSTER_WF_VL_UNION "union uc_u uc_bad(char x) { return (union uc_u)x; }", NULL, false },
    { BUSTER_WF_VL_UNION "union uc_u uc_bad(unsigned x) { return (union uc_u)x; }", NULL, false },
    { BUSTER_WF_VL_UNION "union uc_u uc_bad(long long x) { return (union uc_u)x; }", NULL, false },
    { BUSTER_WF_VL_UNION "union uc_u uc_bad(int* x) { return (union uc_u)x; }", NULL, false },
    { BUSTER_WF_VL_UNION "int uc_bad(void) { return ((union uc_u)'a' , (union uc_u)0u).a; }", NULL, false },
    { BUSTER_WF_VL_UNION "enum uc_e { E0, E1 };\nint uc_bad(enum uc_e x) { return ((union uc_u)x).a; }", NULL, false },
    { BUSTER_WF_VL_UNION "void uc_v(void);\nint uc_bad(void) { return ((union uc_u)uc_v()).a; }", NULL, false },
    { BUSTER_WF_VL_UNION "union uc_t { int a; };\nint uc_bad(union uc_t x) { return ((union uc_u)x).a; }", NULL, false },
    { BUSTER_WF_VL_UNION "struct uc_s { int a; };\nvoid uc_bad(struct uc_s x) { union uc_u u = { 0 }; u = (union uc_u)x; (void)u; }", NULL, false },
    { "union uc_u { int : 4; float g; };\nfloat uc_bad(void) { return ((union uc_u)0).g; }", NULL, false },
    { "union uc_u;\nvoid uc_bad(int x) { (union uc_u)x; }", "a cast to an incomplete type", false },
    // Where nothing evaluates the cast (the review of #6632).
    { BUSTER_WF_VL_UNION "int uc_bad(void) { return sizeof((union uc_u)1.0); }", NULL, false },
    { BUSTER_WF_VL_UNION "int uc_bad(double x) { return _Generic((union uc_u)x, union uc_u: 1, default: 2); }", NULL, false },
    { BUSTER_WF_VL_UNION "int uc_bad(void) { __typeof__((union uc_u)1.0) u = { 3 }; return u.a; }", NULL, false },
    { BUSTER_WF_VL_UNION "int uc_bad(double x) { return sizeof(((union uc_u)x).a); }", NULL, false },
    { BUSTER_WF_VL_UNION "_Static_assert(sizeof((union uc_u)1.0) == 8, \"\");", NULL, false },
    { BUSTER_WF_VL_UNION "union uc_t { int a; };\nint uc_bad(union uc_t x) { return sizeof((union uc_u)x); }", NULL, false },
    { BUSTER_WF_VL_UNION "_Static_assert(sizeof((union uc_u)1) == 8 && _Generic((union uc_u)(union uc_u)1.0f, union uc_u: 1, default: 0), \"\");", NULL, true },
    { BUSTER_WF_VL_UNION "int uc_ok(int x, float f) { return ((union uc_u)x).a + (((union uc_u)f).f > 1.0f); }", NULL, true },
    // Static and constant-expression casts to a union (#6699).
    { BUSTER_WF_VL_UNION "union uc_u uc_s_bad = (union uc_u)1.0;", NULL, false },
    { BUSTER_WF_VL_UNION "union uc_u uc_s_bad = (union uc_u)0u;", NULL, false },
    { BUSTER_WF_VL_UNION "union uc_u uc_s_bad = (union uc_u)1LL;", NULL, false },
    { BUSTER_WF_VL_UNION "int uc_g; union uc_u uc_s_bad = (union uc_u)&uc_g;", NULL, false },
    { BUSTER_WF_VL_UNION "union uc_u uc_s_bad = 1 ? (union uc_u)1 : (union uc_u)1.0;", NULL, false },
    { BUSTER_WF_VL_UNION "union uc_u uc_s_ok[] = { (union uc_u)1, (union uc_u)2.0f, (union uc_u)3L };", NULL, true },
};

// Expressions that have no value for an array (#6192, #6388). The literal's type must be the array's.
static const WfVlRow wf_vl_array_literal[] = {
    { "int al_bad(void) { int x[2] = (int[]){ 1, 2, 3 }; return x[0]; }", NULL, false },
    { "int al_bad(void) { int x[2] = (long[]){ 1, 2 }; return x[0]; }", NULL, false },
    { "int al_bad(void) { int x[2] = (unsigned[]){ 1, 2 }; return x[0]; }", NULL, false },
    { "int al_bad(void) { int x[2] = (int[]){ 1, 2 } + 1; return x[0]; }", NULL, false },
    { "int al_bad(void) { int x[2] = (int){ 1 }; return x[0]; }", NULL, false },
    { "int al_bad(void) { int y[2] = { 1, 2 }; int x[2] = y; return x[0]; }", NULL, false },
    { "int al_bad(void) { int y[2] = { 1, 2 }; int x[] = y; return x[0]; }", NULL, false },
    { "struct al_s { int a[2]; };\nint al_bad(struct al_s s) { int x[2] = s.a; return x[0]; }", NULL, false },
    { "int al_bad(void) { int x[2] = 5; return x[0]; }", NULL, false },
    { "int al_bad(void) { char s[] = __func__; return s[0]; }", NULL, false },
    { "int al_ok(int n) { int x[] = ((int[]){ n, 2 }); return x[0]; }", NULL, true },
    { "int al_bad[2] = 5;", NULL, false },
    { "int al_y[2];\nint al_bad[] = al_y;", NULL, false },
    { "int al_bad(void) { static int x[] = 5; return x[0]; }", NULL, false },
    { "int al_ok[] = (int[]){};\n_Static_assert(sizeof al_ok == 0, \"\");", NULL, true },
};

// Literals of another type than the static object that they are the whole value of (#6664), beside literals of its type.
#define BUSTER_WF_VL_RECORDS "struct A { int a, b; };\nstruct B { int c, d; };\nstruct C { long x[4]; };\nunion U { int a, b; };\n"
#define BUSTER_WF_VL_OWN_TYPE "a struct or union takes only a value of its own type"
#define BUSTER_WF_VL_OWN_ARRAY "a compound literal of its own type"
static const WfVlRow wf_vl_literal_init[] = {
    { BUSTER_WF_VL_RECORDS "struct B li_bad = (struct A){ 1, 2 };", BUSTER_WF_VL_OWN_TYPE, false },
    { BUSTER_WF_VL_RECORDS "static struct C li_bad = (struct A){ 1, 2 };\nlong f(void) { return li_bad.x[3]; }", BUSTER_WF_VL_OWN_TYPE, false },
    { BUSTER_WF_VL_RECORDS "union U li_bad = (struct A){ 1 };", BUSTER_WF_VL_OWN_TYPE, false },
    { BUSTER_WF_VL_RECORDS "struct A li_bad = ((union U){ 1 });", BUSTER_WF_VL_OWN_TYPE, false },
    { BUSTER_WF_VL_RECORDS "struct A li_bad = (int[2]){ 1, 2 };", BUSTER_WF_VL_OWN_TYPE, false },
    { BUSTER_WF_VL_RECORDS "struct A li_bad = (int){ 1 };", BUSTER_WF_VL_OWN_TYPE, false },
    { BUSTER_WF_VL_RECORDS "_Thread_local struct A li_bad = (struct B){ 1 };", BUSTER_WF_VL_OWN_TYPE, false },
    { BUSTER_WF_VL_RECORDS "int f(void) { static struct A li_bad = (struct B){ 1 }; return li_bad.a; }", BUSTER_WF_VL_OWN_TYPE, false },
    { BUSTER_WF_VL_RECORDS "static inline int f(void) { static struct A li_bad = (struct B){ 1 }; return li_bad.a; }\nint g(void) { return f(); }", BUSTER_WF_VL_OWN_TYPE, false },
    { "typedef int I4 __attribute__((vector_size(16)));\ntypedef int I8 __attribute__((vector_size(32)));\nI4 li_bad = (I8){ 1 };", BUSTER_WF_VL_OWN_TYPE, false },
    { BUSTER_WF_VL_RECORDS "typedef int I4 __attribute__((vector_size(16)));\nI4 li_bad = (struct A){ 1 };", BUSTER_WF_VL_OWN_TYPE, false },
    { BUSTER_WF_VL_RECORDS "_Complex double li_bad = (struct A){ 1, 2 };", "a struct or union value cannot be converted to a scalar type", false },
    { "int li_bad[2] = (int[3]){ 1 };", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int li_bad[3] = (int[]){ 1, 2 };", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int li_bad[2] = (long[2]){ 1 };", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int li_bad[] = (unsigned[]){ 1 };", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int li_bad[][2] = (int[][3]){ { 1 } };", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int li_bad[] = (int){ 1 };", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int li_bad[] = 5;", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int li_bad[2] = 5;", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int x[2];\nint li_bad[2] = x;", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int f(void) { static long li_bad[1] = 5; return (int)li_bad[0]; }", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int li_bad[2] = __extension__ (long[2]){ 1 };", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int li_bad[1] = (int[]){};", BUSTER_WF_VL_OWN_ARRAY, false },
    { "extern int li_bad[4];\nint li_bad[] = (int[3]){ 1 };", BUSTER_WF_VL_OWN_ARRAY, false },
    { "extern int li_bad[3];\nint li_bad[] = (int[]){ 1 };", BUSTER_WF_VL_OWN_ARRAY, false },
    { BUSTER_WF_VL_RECORDS "struct A li_bad[] = (struct B[]){ { 1 } };", BUSTER_WF_VL_OWN_ARRAY, false },
    { "int f(void) { static int li_bad[] = (long[]){ 1 }; return li_bad[0]; }", BUSTER_WF_VL_OWN_ARRAY, false },
    { "_Thread_local int li_bad[] = (long[]){ 1 };", BUSTER_WF_VL_OWN_ARRAY, false },
    { BUSTER_WF_VL_RECORDS "typedef struct A T;\nT li_ok = (struct A){ 1, 2 };\nconst struct A li_ok2 = (volatile T){ 3 };\nunion U li_ok3 = (union U){ .b = 4 };", NULL, true },
    { BUSTER_WF_VL_RECORDS "struct { struct A m; int k; } li_ok = { (struct A){ 1, 2 }, 3 };\nstruct { struct { struct A m; } n; int k; } li_ok2 = { (struct A){ 1, 2 }, 3 };", NULL, true },
    { "_Complex double li_ok = (int){ 1 }, li_ok2 = ((float){ 2 }), li_ok3 = (_Complex float){ 3 };", NULL, true },
    { "int li_ok[2] = (int[]){ 1, 2 }, li_ok2[] = ((int[2]){ 1 }), li_ok3 = 4;\n_Static_assert(sizeof(li_ok2) == 8, \"\");", NULL, true },
};

#define BUSTER_WF_VL_BEHIND "an array designator behind the array's end, or an empty range of them"
#define BUSTER_WF_VL_NO_ARRAY "an array designator cannot initialize a type that is not an array"
// Designators that name nothing in the object, and values that are missing (#6202).
static const WfVlRow wf_vl_init_places[] = {
    { "int ip_bad[2] = { [5] = 1 };", BUSTER_WF_VL_BEHIND, false },
    { "int f(void) { int ip_bad[2] = { [1 ... 2] = 1 }; return ip_bad[0]; }", BUSTER_WF_VL_BEHIND, false },
    { "int f(void) { return ((int[2][2]){ [1][2] = 1 })[0][0]; }", BUSTER_WF_VL_BEHIND, false },
    { "int f(void) { static int ip_bad[4] = { [3 ... 1] = 1 }; return ip_bad[0]; }", BUSTER_WF_VL_BEHIND, false },
    { "int ip_bad[][2] = { 1, 2, { [2] = 3 } };", BUSTER_WF_VL_BEHIND, false },
    { BUSTER_WF_VL_RECORDS "int f(void) { struct C ip_bad = { .x[4] = 1 }; return (int)ip_bad.x[0]; }", BUSTER_WF_VL_BEHIND, false },
    { BUSTER_WF_VL_RECORDS "struct A ip_bad = { [0] = 1 };", BUSTER_WF_VL_NO_ARRAY, false },
    { BUSTER_WF_VL_RECORDS "int f(void) { struct A ip_bad[] = { { [1] = 1 } }; return ip_bad[0].a; }", BUSTER_WF_VL_NO_ARRAY, false },
    { "typedef int I4 __attribute__((vector_size(16)));\nI4 ip_bad = { [2] = 7 };", BUSTER_WF_VL_NO_ARRAY, false },
    { "typedef int I4 __attribute__((vector_size(16)));\nint f(void) { I4 ip_bad = { [2] = 7 }; return ip_bad[0]; }", BUSTER_WF_VL_NO_ARRAY, false },
    { "int ip_bad = { [0] = 1 };", BUSTER_WF_VL_NO_ARRAY, false },
    { "int ip_bad = { .a = 1 };", "invalid initializer designator", false },
    { "int ip_bad[2] = { .a = 1 };", "invalid initializer designator", false },
    { "int ip_bad[] = { , 1 };", "unexpected ',' after '{'", false },
    { "int f(void) { int ip_bad[2] = { 1,, 2 }; return ip_bad[0]; }", "unexpected ',' after ','", false },
    { BUSTER_WF_VL_RECORDS "struct A ip_bad = { .a = , 2 };", "unexpected ',' after '='", false },
    { BUSTER_WF_VL_RECORDS "int f(void) { struct A ip_bad = { .a = }; return ip_bad.a; }", "unexpected '}' after '='", false },
    { "int ip_bad[2] = { 1 2 };", "unexpected '2' after '1'", false },
    { "int ip_ok[4] = { [1 ... 1] = 1, [3] = 2 };\nstruct { void* m[2]; int* k; } ip_ok2 = { (void*[2]){ 0 }, (int[2]){ 1 } };\nstruct { _Bool m[2]; } ip_ok3 = { (_Bool[2]){ 0 } };", NULL, true },
    // Each size is tried as a constant, which stops inside a range. 320 of them once left more ranges open than there is room for.
    { "struct R { struct { int p, q; } a[4]; int b; };\n"
      "#define IP_TRY(n) int f##n(int x) { int a[((struct R){ { [0 ... 1] = { x, 2 } }, 3 }).b]; a[0] = 1; return a[0]; }\n"
      "#define IP_TRY4(n) IP_TRY(n##0) IP_TRY(n##1) IP_TRY(n##2) IP_TRY(n##3)\n"
      "#define IP_TRY16(n) IP_TRY4(n##0) IP_TRY4(n##1) IP_TRY4(n##2) IP_TRY4(n##3)\n"
      "#define IP_TRY64(n) IP_TRY16(n##0) IP_TRY16(n##1) IP_TRY16(n##2) IP_TRY16(n##3)\n"
      "IP_TRY64(0) IP_TRY64(1) IP_TRY64(2) IP_TRY64(3) IP_TRY64(4)", NULL, true },
};

// 4,096 structures inside one another, IpD33333 the outermost, and initializers that open all of them, or one more.
#define BUSTER_WF_VL_NEST                                                                                                                           \
    "#define IP_1(p, q) typedef struct { q in; int end; } p; enum { p##z = sizeof(p) };\n"                                                          \
    "#define IP_4(p, q) IP_1(p##0, q) IP_1(p##1, p##0) IP_1(p##2, p##1) IP_1(p##3, p##2)\n"                                                         \
    "#define IP_16(p, q) IP_4(p##0, q) IP_4(p##1, p##03) IP_4(p##2, p##13) IP_4(p##3, p##23)\n"                                                     \
    "#define IP_64(p, q) IP_16(p##0, q) IP_16(p##1, p##033) IP_16(p##2, p##133) IP_16(p##3, p##233)\n"                                              \
    "#define IP_256(p, q) IP_64(p##0, q) IP_64(p##1, p##0333) IP_64(p##2, p##1333) IP_64(p##3, p##2333)\n"                                          \
    "#define IP_1024(p, q) IP_256(p##0, q) IP_256(p##1, p##03333) IP_256(p##2, p##13333) IP_256(p##3, p##23333)\n"                                  \
    "IP_1024(IpA, int) IP_1024(IpB, IpA33333) IP_1024(IpC, IpB33333) IP_1024(IpD, IpC33333)\n"
#define BUSTER_WF_VL_OPEN "initializers have more than 4096 aggregates open at once"
static const WfVlRow wf_vl_init_deep[] = {
    { "IpD33333 ip_ok = { 1, 2, 3 };", NULL, true },
    { "int f(void) { IpD33333 ip_ok = { 1, 2, 3 }; return ip_ok.end; }", NULL, true },
    { "int f(void) { return sizeof((IpD33332[]){ 1, 2 }) / sizeof(IpD33332); }", NULL, true },
    { "IP_1(IpE, IpD33333) IpE ip_bad = { 1, 2, 3 };", BUSTER_WF_VL_OPEN, false },
    { "IP_1(IpE, IpD33333) int f(void) { IpE ip_bad = { 1, 2, 3 }; return ip_bad.end; }", BUSTER_WF_VL_OPEN, false },
    { "int f(void) { return sizeof((IpD33333[]){ 1, 2 }) / sizeof(IpD33333); }", BUSTER_WF_VL_OPEN, false },
};

static const WfVlGroup wf_vl_groups[] = {
    { "init_places", BUSTER_WF_VL_ROWS(wf_vl_init_places), .clang = WF_VL_CLANG_AGREES,
      .pattern = "behind the array's end|a type that is not an array|invalid initializer designator|unexpected" },
    // clang crashes on them.
    { "init_places, too deep", BUSTER_WF_VL_ROWS(wf_vl_init_deep), .clang = WF_VL_CLANG_UNASKED, .prefix = BUSTER_WF_VL_NEST },
    { "literal_init", BUSTER_WF_VL_ROWS(wf_vl_literal_init), .clang = WF_VL_CLANG_AGREES, .pattern = "of its own type|to a scalar type" },
    { "union_cast", BUSTER_WF_VL_ROWS(wf_vl_union_cast), .clang = WF_VL_CLANG_AGREES, .pattern = "a cast to a union that has no member of the operand's type|incomplete" },
    { "array_literal", BUSTER_WF_VL_ROWS(wf_vl_array_literal), .clang = WF_VL_CLANG_AGREES,
      .pattern = "an array needs an initializer list, a string literal or a compound literal of its own type" },
    // A string literal, in parentheses (#5892) or bare (#5977), that doesn't fit the array's element type: outside braces,
    // and in braces where its address doesn't fit the element.
    { "paren_str", BUSTER_WF_VL_ROWS(wf_vl_paren_str), .pattern = "array initialized from a string literal of another element type" },
    { "wrapped_str", BUSTER_WF_VL_ROWS(wf_vl_wrapped_str), .clang = WF_VL_CLANG_AGREES },
    // Unknown ordinary __builtin_* names (#5565) instead of an undefined call. Supported builtins stay accepted (builtins.c,
    // prefetch.c), and so do extra/unknown_builtin_ok.c's.
    { "unknown_builtin", BUSTER_WF_VL_ROWS(wf_vl_builtins), .clang = WF_VL_CLANG_UNASKED, .pattern = "unknown builtin" },
    // So with the names of the atomic families; a program that declares such a function itself may call it.
    { "unknown_atomic", BUSTER_WF_VL_ROWS(wf_vl_atomic_builtins), .clang = WF_VL_CLANG_UNASKED, .pattern = "unknown builtin" },
    { "unknown_atomic, beside the engine's", BUSTER_WF_VL_ROWS(wf_vl_atomic_functions), .clang = WF_VL_CLANG_UNASKED, .pattern = "unknown builtin", .unoptimized = true },
    { "atomic_builtin_operands", BUSTER_WF_VL_ROWS(wf_vl_atomic_operands), .clang = WF_VL_CLANG_UNASKED,
      .pattern = "atomic builtin (operand type is not supported|operand sizes do not match|requires a pointer to an object|pointer operands have incompatible pointee types)|incompatible (argument|value|memory order) type for atomic builtin|incompatible pointee type|const-qualified|constant size|pointer operand|__sync builtin on 16-byte operand requires cmpxchg16b|too (few|many) arguments to function call|cannot be converted to a scalar type|undeclared identifier|unexpected '\\)' after ','|unknown builtin" },
    { "c11_atomic_operands", BUSTER_WF_VL_ROWS(wf_vl_c11_atomic_operands), .clang = WF_VL_CLANG_UNASKED },
    // Unsupported vector element types for `/`, `%`, `/=` and `%=`, and wider-lane (`__int128`, long double, `__float128`)
    // shifts and comparisons (including comparison result type inference in `sizeof`). clang accepts the __int128 cases, long
    // double divisions and long double/__float128 comparisons; it rejects floating-point `%` and long double/__float128
    // shifts as C does.
    { "vector_cast, invalid", BUSTER_WF_VL_ROWS(wf_vl_vector_cast), .clang = WF_VL_CLANG_AGREES },
    { "vector_cast, static arithmetic", BUSTER_WF_VL_ROWS(wf_vl_vector_static), .clang = WF_VL_CLANG_ACCEPTS, .defines = "vc_value:D" },
    { "vector_div", BUSTER_WF_VL_ROWS(wf_vl_vector), .clang = WF_VL_CLANG_ACCEPTS },
    { "vector_div, invalid", BUSTER_WF_VL_ROWS(wf_vl_vector_invalid), .clang = WF_VL_CLANG_AGREES },
    { "vector_places, invalid", BUSTER_WF_VL_ROWS(wf_vl_vector_places), .clang = WF_VL_CLANG_AGREES },
    { "vector_places, limits", BUSTER_WF_VL_ROWS(wf_vl_vector_limits), .clang = WF_VL_CLANG_ACCEPTS },
    // Atomic compound assignment with a wider operand computes before converting back to the narrow object.
    // C has no `%=` for a floating operand.
    { "atomic_rmw", BUSTER_WF_VL_ROWS(wf_vl_atomic), .clang = WF_VL_CLANG_UNASKED,
      .pattern = "on a floating value" },
    { "atomic_objects", BUSTER_WF_VL_ROWS(wf_vl_atomic_objects), .prefix = "typedef struct { long a, b; } Pair;\n", .defines = "ao_f:T" },
    { "atomic_objects, steps", BUSTER_WF_VL_ROWS(wf_vl_atomic_steps), .clang = WF_VL_CLANG_UNASKED, .pattern = "an atomic pointer to an array of variable length is not supported" },
    // A bit-field wider than its type (C17 6.7.2.1p4): the packed split load and store paths of #5558 shifted past 31 bits on
    // such a field (#5790, a libFuzzer finding).
    { "bf_wide", BUSTER_WF_VL_ROWS(wf_vl_bit_field), .pattern = "width of bit-field exceeds the width of its type" },
    { "bf_type", BUSTER_WF_VL_ROWS(wf_vl_bit_field_type), .clang = WF_VL_CLANG_AGREES, .pattern = "a bit-field whose type is no integer" },
    { "bf_int128", BUSTER_WF_VL_ROWS(wf_vl_i128_bit_field), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "a named bit-field of type __int128 is not supported" },
    // Generic selections that are no constant expression (#6052), instead of the value 0 or of the first association.
    { "generic_const", BUSTER_WF_VL_ROWS(wf_vl_generic_const), .prefix = "int x;\nlong y;\n" },
    // Seventeen selections in each other, one more than generic_const.c's, which clang takes.
    { "generic_const, too deep", BUSTER_WF_VL_ROWS(wf_vl_generic_deep), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "generic selections in a constant expression nested too deeply",
      .prefix = "int x;\n#define G(v) _Generic(x, int: v, default: 0)\n#define G4(v) G(G(G(G(v))))\n#define G17(v) G(G4(G4(G4(G4(v)))))\n" },
    { "string literal", BUSTER_WF_VL_ROWS(wf_vl_string), .clang = WF_VL_CLANG_UNASKED, .pattern = "string literal" },
    // Malformed escapes in string literals that survive macro expansion (#5917), read or not, beside ones that don't survive.
    { "string escape", BUSTER_WF_VL_ROWS(wf_vl_string_escape), .pattern = "hex digits|universal character name|invalid universal character|character encoding" },
    // _Pragma operands the engine refuses (#5303).
    { "_Pragma", BUSTER_WF_VL_ROWS(wf_vl_pragma), .clang = WF_VL_CLANG_UNASKED, .pattern = "_Pragma" },
    // Address expressions no relocation can hold (#5577).
    { "address", BUSTER_WF_VL_ROWS(wf_vl_address), .clang = WF_VL_CLANG_UNASKED,
      .pattern = "not a compile-time constant|statement expression not allowed at file scope|a weak declaration behind a constant|invalid operand|is not an lvalue|a const object cannot be changed|cannot be converted|cannot be used as a value|complex",
      .prefix = "static int arr[4];\nstatic int brr[4];\n" },
    { "constant contexts", BUSTER_WF_VL_ROWS(wf_vl_contexts), .prefix = "int n;\n", .defines = "n:B" },
    // GNU __auto_type (#5576): forms it cannot deduce from.
    { "__auto_type", BUSTER_WF_VL_ROWS(wf_vl_auto_type), .clang = WF_VL_CLANG_UNASKED, .pattern = "__auto_type" },
    // GNU label differences (#5857), described at label_diff.c.
    { "label_diff", BUSTER_WF_VL_ROWS(wf_vl_label_diff), .clang = WF_VL_CLANG_UNASKED,
      .prefix = "#define P v = v * 33u + (v >> 7); v ^= v << 5;\n#define P8 P P P P P P P P\n#define P64 P8 P8 P8 P8 P8 P8 P8 P8\n"
                "#define P512 P64 P64 P64 P64 P64 P64 P64 P64\nunsigned f(unsigned v) { ",
      .suffix = "; if (v > 9) goto *(void *)(long)v; a: P8 b: P512 P512 c: return v + sizeof t; }\n" },
    // There is no complex binary128 type (#5600): a mix of __float128 and a complex operand, in a function's expression or
    // folded in a static initializer (separate paths), a binary128 imaginary constant and _Complex __float128.
    { "complex binary128", BUSTER_WF_VL_ROWS(wf_vl_complex_binary128), .clang = WF_VL_CLANG_UNASKED, .pattern = "__float128 operand|binary128 imaginary|_Complex is supported only" },
    { "half_float", BUSTER_WF_VL_ROWS(wf_vl_half_float), .clang = WF_VL_CLANG_ACCEPTS, .defines = "hf_ok:T" },
    { "character constant", BUSTER_WF_VL_ROWS(wf_vl_character), .pattern = "escape sequence|character|hex digits" },
    // Constants that clang refuses, in an unused macro body or a skipped group, where they are never decoded.
    { "dormant character constant", BUSTER_WF_VL_ROWS(wf_vl_character_valid) },
    // An incomplete 0x/0b pp-number is valid only in preprocessing (#5448): stringizing keeps its spelling (str_int.c), but
    // one that survives into code or #if is refused.
    { "incomplete pp-number", BUSTER_WF_VL_ROWS(wf_vl_number), .pattern = "invalid suffix|invalid digit" },
    // '@', '`', '\\', a control byte (#5914), or a '#' or '%:' that starts no directive (#5912), in active code, a used macro's body, a macro argument
    // that survives, or a #if line (#5450). stray.c has the places where clang accepts them.
    { "stray", BUSTER_WF_VL_ROWS(wf_vl_stray), .pattern = "stray ('(.|%:)'|control character) in program" },
    // A directive's name, macro name, parameter or line number that is missing or none (#6340). directive_name.c has the valid neighbours.
    { "directive name", BUSTER_WF_VL_ROWS(wf_vl_directive_name),
      .pattern = "invalid preprocessing directive|macro name (missing|must be an identifier)|macro parameter list|#line directive requires" },
    { "directive name at the file's end", BUSTER_WF_VL_ROWS(wf_vl_directive_end),
      .pattern = "invalid preprocessing directive|macro name (missing|must be an identifier)|macro parameter list", .suffix = "" },
    { "replacement list", BUSTER_WF_VL_ROWS(wf_vl_replacement),
      .pattern = "'##' cannot appear at (start|end) of macro expansion|not followed by a macro parameter" },
    { "header operand", BUSTER_WF_VL_ROWS(wf_vl_header_operand), .pattern = "expected \"FILENAME\" or <FILENAME>",
      .prefix = "#define NUMBER 3\n#define EMPTY\n#define NAME x\n#define TWO \"a\" \"b\"\n#define OPEN <a.h\n#define MORE <a.h> x\n#define PLAIN \"none.h\"\n#define ANGLED <none.h>\n#define ID(x) x\n#define SPELL(x) #x\n#define GONE \"a\"\n#undef GONE\n#define SELF SELF\n#define LOOP BACK\n#define BACK LOOP\n" },
    // A #line filename that does not close on its line (at the end of the file, before a newline, after an escaped backslash):
    // it was scanned to the source arena's capacity, and a batch or the fuzzer's reused engine then decoded it over its own
    // source (#5761's merge-queue fuzz campaign).
    { "line_open", BUSTER_WF_VL_ROWS(wf_vl_line_open), .pattern = "invalid filename for #line directive", .suffix = "", .limit = 10u },
    { "condition", BUSTER_WF_VL_ROWS(wf_vl_condition),
      .pattern = "in (a )?preprocessor (sub)?expression|expected value in expression|function-like macro|missing '\\)' after 'defined'|expected \"FILENAME\"",
      .prefix = "#define STR \"a\"\n#define FLT 1.0\n#define EMPTY\n#define TWO 1 2\n#define PLUS +\n#define OPEN (\n#define f(x) x\n#define X 1\n#define CAT(a, b) a##b\n" },
    { "macro arguments", BUSTER_WF_VL_ROWS(wf_vl_macro_arguments), .pattern = "arguments provided to function-like macro invocation",
      .prefix = "#define ZERO() 1\n#define ONE(x) x\n#define TWO(x, y) x y\n#define ANY(x, ...) x\n#define LAST(x, y, ...) x\n#define FEW(...) 1\n#define UNUSED(x) 1\n#define UNUSED_TWO(x, y) 1\n#define EMPTY(x)\n#define EMPTY_ZERO()\n#define EMPTY_TWO(x, y)\n#define EMPTY_LAST(x, y, ...)\n#define PASTE(x, y) x##y\n#define SPELL(x) #x\n#define APPLY(m) m\n#define NOTHING\n#define PAIR 1, 2\n" },
    // Malformed `__VA_OPT__` replacement lists (#5599).
    { "va_opt", BUSTER_WF_VL_ROWS(wf_vl_va_opt),
      .pattern = "missing '\\(' following __VA_OPT__|missing '\\)' after|nested within|cannot appear at (start|end) of __VA_OPT__|not followed by a macro parameter" },
    // An unmatched ')' or '}' (#5468): where a later opener brings the depth byte back to 0 (or 255 for braces), setting the
    // depth-limit flag too, the first fault in token order must still be the unmatched closer. An unclosed array-parameter
    // bracket is diagnosed instead of swallowing the next parameter (#5531).
    { "unmatched closer", BUSTER_WF_VL_ROWS(wf_vl_closer), .not = "parentheses nested|braces nested" },
    // Inline asm templates outside the supported set, and file-scope asm, are rejected with a diagnostic naming the template
    // instead of being silently dropped (#5574). Templates are matched whole, with their operand constraints and types: near
    // misses of musl's forms used to be compiled by a prefix or substring match as if they were musl's. An empty template is
    // held to the same rule (#5856): these forms used to compile to nothing. gcc refuses some of them or gives another
    // value for the rest.
    { "asm", BUSTER_WF_VL_ROWS(wf_vl_asm), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "unsupported inline assembly" },
    { "asm lea invalid", BUSTER_WF_VL_ROWS(wf_vl_asm_lea_invalid), .clang = WF_VL_CLANG_AGREES, .pattern = "unsupported inline assembly" },
    { "asm multi invalid", BUSTER_WF_VL_ROWS(wf_vl_asm_multi_invalid), .clang = WF_VL_CLANG_AGREES, .pattern = "unsupported inline assembly" },
    { "asm multi refused", BUSTER_WF_VL_ROWS(wf_vl_asm_multi_refused), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "unsupported inline assembly" },
    { "file-scope register", BUSTER_WF_VL_ROWS(wf_vl_file_register), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "is a register variable at file scope", .defines = "f:T" },
    { "register variable scope", BUSTER_WF_VL_ROWS(wf_vl_register_scope), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "unsupported inline assembly", .defines = "f:T" },
    { "local label", BUSTER_WF_VL_ROWS(wf_vl_local_label), .clang = WF_VL_CLANG_ACCEPTS, .defines = "f:T x:D" },
    { "linked label", BUSTER_WF_VL_ROWS(wf_vl_linked_label), .clang = WF_VL_CLANG_ACCEPTS, .defines = "f:T g:T outside:U z:-" },
    { "static label", BUSTER_WF_VL_ROWS(wf_vl_static_label), .clang = WF_VL_CLANG_ACCEPTS, .defines = "f:T other:D y:d array:d" },
    // Integer imaginary constants (also in unevaluated operands), _Complex or GNU __complex__/__complex with an integer type,
    // imaginary constants in #if and __real__/__imag__ of pointers or aggregates (#5562).
    { "complex", BUSTER_WF_VL_ROWS(wf_vl_complex), .clang = WF_VL_CLANG_UNASKED },
    // A name that is not a constant where C asks for one (#6109), which was read as 0.
    { "not constant", BUSTER_WF_VL_ROWS(wf_vl_not_constant), .prefix = "int n = 3;\n", .defines = "n:D" },
    { "const object", BUSTER_WF_VL_ROWS(wf_vl_const_object), .clang = WF_VL_CLANG_ACCEPTS, .prefix = "const int k = 3;\n", .defines = "k:D" },
    { "no parameters", BUSTER_WF_VL_ROWS(wf_vl_no_parameters), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "'f' is declared again with another type" },
    { "hidden scopes", BUSTER_WF_VL_ROWS(wf_vl_hidden_scopes), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "too many names are hidden by declarations that need each other", .prefix = "#define P4(x) struct a##x##0 *, struct a##x##1 *, struct a##x##2 *, struct a##x##3 *\n#define P16(x) P4(x##0), P4(x##1), P4(x##2), P4(x##3)\n"
                 "#define Z(n, m) struct Z##n { int (*f)(P16(a), P16(b), P16(c), P16(d), P16(e), P16(g), P16(h), __typeof__(((struct Z##m *)0)->k) *); int k[n]; };\n#define Y(n, m) int Y##n(P16(a), P16(b), P16(c), P16(d), P16(e), P16(g), P16(h), __typeof__(Y##m) *);\n#define T4(x) struct t##x##0 { char c; }; struct t##x##1 { char c; }; struct t##x##2 { char c; }; struct t##x##3 { char c; };\n"
                 "#define T16(x) T4(x##0) T4(x##1) T4(x##2) T4(x##3)\n#define T64(x) T16(x##0) T16(x##1) T16(x##2) T16(x##3)\n#define T256(x) T64(x##0) T64(x##1) T64(x##2) T64(x##3)\n#define TAGS T256(a) T256(b) T256(c) T256(d) T256(e) T256(f) T256(g)\nstruct Z0 { int k; };\nint Y0(int);\n" },
    { "offsetof indexes", BUSTER_WF_VL_ROWS(wf_vl_offsetof_indexes), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "more than eight subscripts", .prefix = "typedef struct { struct { char c; int m[3][3]; } s[2][2][2][2][2][2][2]; } T;\n", .defines = "f:T" },
    // An integer constant with more waiting operands or operators than the evaluator keeps (#6079): the last that fits, and one more.
    { "deep constant", BUSTER_WF_VL_ROWS(wf_vl_deep_constant), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "constant expression nested too deeply", .prefix = "#define OR_4(x) 0 ?: 0 ?: 0 ?: 0 ?: x\n#define OR_16(x) OR_4(OR_4(OR_4(OR_4(x))))\n#define OR_64(x) OR_16(OR_16(OR_16(OR_16(x))))\n#define NOT_4(x) !!!!x\n#define NOT_16(x) NOT_4(NOT_4(NOT_4(NOT_4(x))))\n#define NOT_64(x) NOT_16(NOT_16(NOT_16(NOT_16(x))))\n"
                "#define OR_256(x) OR_64(OR_64(OR_64(OR_64(x))))\n#define NOT_256(x) NOT_64(NOT_64(NOT_64(NOT_64(x))))\nint f(int);\n" },
    { "deep types", BUSTER_WF_VL_ROWS(wf_vl_deep_types), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "constant expressions nested too deeply", .prefix = "#define SAME(x) __builtin_types_compatible_p(char[(x) + 1], char[2])\n#define SAME_4(x) SAME(SAME(SAME(SAME(x))))\n#define SAME_16(x) SAME_4(SAME_4(SAME_4(SAME_4(x))))\n" },
    // An initializer with more waiting operands than the reader keeps (#6101): the last that fits, and more. The address was a null
    // pointer.
    { "deep initializer", BUSTER_WF_VL_ROWS(wf_vl_deep_initializer), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "initializer element nested too deeply", .prefix = "#define OR_4(x) 0 ?: 0 ?: 0 ?: 0 ?: x\n#define OR_16(x) OR_4(OR_4(OR_4(OR_4(x))))\n#define OR_64(x) OR_16(OR_16(OR_16(OR_16(x))))\n#define OR_256(x) OR_64(OR_64(OR_64(OR_64(x))))\nint a[2] = {1, 2};\n", .defines = "a:D p:D" },
    // A computed goto pops what is pushed around its statement expression (#6051), so all the labels that it can reach must be
    // under the same bytes; the rows that compile have one depth for them, or nothing pushed.
    { "computed goto", BUSTER_WF_VL_ROWS(wf_vl_computed_goto), .clang = WF_VL_CLANG_ACCEPTS, .pattern = "computed goto in a statement expression", .prefix = "int id(int);\n", .defines = "f:T" },
    { "variable array", BUSTER_WF_VL_ROWS(wf_vl_variable_array), .prefix = "int n = 3;\n" },
    { "variable array limit", BUSTER_WF_VL_ROWS(wf_vl_variable_limit), .clang = WF_VL_CLANG_ACCEPTS },
    // Malformed declarations in an old-style definition's list (#5859).
    { "kr_declarator", BUSTER_WF_VL_ROWS(wf_vl_old_style), .prefix = "int f(a, b) ", .suffix = " { return b; }\n", .standard = "-std=c17" },
    // Prototype parameter lists that can't be read (#5880, #5881).
    { "proto_declarator", BUSTER_WF_VL_ROWS(wf_vl_prototype), .prefix = "typedef int T; typedef int F(int); typedef int A[3];\n", .standard = "-std=c17", .defines = "f:T" },
    // Requested alignment's support boundary (#5571): a valid request above 4096, and a local aligned above 16 in a variadic
    // function or in one with over 96 bytes of stack arguments, compile under clang; a request that is not a power of two
    // fails under both. wf_vl_align_edge runs the largest supported cases.
    { "align", BUSTER_WF_VL_ROWS(wf_vl_align), .clang = WF_VL_CLANG_ACCEPTS },
    { "names alone", BUSTER_WF_VL_ROWS(wf_vl_names_alone), .standard = "-std=gnu17" },
    { "attribute alone", BUSTER_WF_VL_ROWS(wf_vl_attribute_alone) },
    { "declarator", BUSTER_WF_VL_ROWS(wf_vl_declarator), .clang = WF_VL_CLANG_ACCEPTS },
    { "align, invalid", BUSTER_WF_VL_ROWS(wf_vl_align_invalid) },
    { "in a function", BUSTER_WF_VL_ROWS(wf_vl_in_function), .clang = WF_VL_CLANG_ACCEPTS },
    { "old designator", BUSTER_WF_VL_ROWS(wf_vl_old_designator), .clang = WF_VL_CLANG_ACCEPTS,
      .pattern = "use of GNU old-style field designator extension is not allowed in strict mode", .prefix = "struct S { int a; };\n", .standard = "-std=c17", .defines = "f:T" },
    { "size limits", BUSTER_WF_VL_ROWS(wf_vl_size_limits), .clang = WF_VL_CLANG_ACCEPTS, .defines = "f:T" },
    { "limits", BUSTER_WF_VL_ROWS(wf_vl_limits), .clang = WF_VL_CLANG_ACCEPTS, .standard = "-std=gnu11", .defines = "f:T" },
#define BUSTER_WF_VL_IMPLICIT_INT(mode) { "implicit int, " mode, BUSTER_WF_VL_ROWS(wf_vl_implicit_int), .pattern = "no return type", .standard = mode }
    // Function definitions without a return type are implicit int, removed in C99: clang 23 refuses them in every language
    // mode these drivers accept, and the engine must refuse them instead of silently dropping the function (#5584). K&R
    // identifier-list definitions are included; wf_vl_modes compiles explicit `int` ones.
    BUSTER_WF_VL_IMPLICIT_INT("-std=c99"),
    BUSTER_WF_VL_IMPLICIT_INT("-std=gnu99"),
    BUSTER_WF_VL_IMPLICIT_INT("-std=c11"),
    BUSTER_WF_VL_IMPLICIT_INT("-std=gnu11"),
    BUSTER_WF_VL_IMPLICIT_INT("-std=c17"),
    BUSTER_WF_VL_IMPLICIT_INT("-std=gnu17"),
#undef BUSTER_WF_VL_IMPLICIT_INT
};

// buster-cc must refuse SRC within LIMIT seconds with a message that matches PATTERN, holds MESSAGE and doesn't match NOT (each
// may be NULL), and leave no object. LABEL names the case.
static void wf_vl_refuse(WfFx* fx, const char* label, const char* src, const char* option, const char* pattern, const char* message, const char* not, uint32_t limit)
{
    const char* const object = wf_dr_at(fx, "refused.o");
    (void)unlink(object);
    const char* const argv[] = { fx->cc, "-c", "-w", src, "-o", object, option, NULL };
    const int rc = wf_run_proc((char* const*)argv, NULL, NULL, fx->log, fx->log, NULL, 0u, limit != 0u ? limit : BUSTER_WF_FX_TIMEOUT);
    if (!wf_fx_exited_refusing(rc) || wf_path_exists(object) || (pattern != NULL && !wf_vl_log_matches(fx, pattern)) ||
        (message != NULL && !wf_file_has(fx->log, message)) || (not != NULL && wf_vl_log_matches(fx, not)))
    {
        wf_fx_fail(fx, "%s: not refused with [%s%s%s]%s%s and no object (exit %d):", label, pattern != NULL ? pattern : "", pattern != NULL && message != NULL ? "] and [" : "",
                   message != NULL ? message : "", not != NULL ? " and without " : "", not != NULL ? not : "", rc);
        wf_fx_print_file(fx->log);
    }
}

// clang must compile SRC, or refuse it.
static void wf_vl_clang(WfFx* fx, const char* label, const char* src, const char* option, bool compiles)
{
    const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-w", "-c", src, "-o", wf_dr_at(fx, "clang.o"), option);
    if (compiles ? rc != 0 : !wf_fx_exited_refusing(rc))
    {
        wf_fx_fail(fx, "%s: clang doesn't %s it (exit %d)", label, compiles ? "compile" : "refuse", rc);
    }
}

static void wf_vl_group(WfFx* fx, uint32_t index)
{
    const WfVlGroup* const group = &wf_vl_groups[index];
    char src[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH], label[1024], text[8192];
    wf_fx_out(fx, src, "refuse.c");
    wf_fx_out(fx, object, "compiled.o");
    for (uint32_t i = 0u; i < group->count; i += 1u)
    {
        const WfVlRow* const row = &group->rows[i];
        const int n = snprintf(text, sizeof(text), "%s%s%s", group->prefix != NULL ? group->prefix : "", row->text, group->suffix != NULL ? group->suffix : "\n");
        snprintf(label, sizeof(label), "%s %u [%s]", group->name, i + 1u, row->text);
        wf_fx_need(fx, n < (int)sizeof(text) && wf_write_text(src, text) ? 0 : 1, label);
        if (group->clang != WF_VL_CLANG_UNASKED)
        {
            wf_vl_clang(fx, label, src, group->standard, row->compiles || group->clang == WF_VL_CLANG_ACCEPTS);
        }
        if (!row->compiles)
        {
            wf_vl_refuse(fx, label, src, group->standard, group->pattern, row->message, group->not, group->limit);
        }
        else
        {
            (void)unlink(object);
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", src, "-o", object, group->standard), label))
            {
                wf_vl_need_symbols(fx, label, object, group->defines != NULL ? group->defines : "");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 5. The units' two builds, and their tile targets
// ---------------------------------------------------------------------------

static void wf_vl_unit(WfFx* fx, uint32_t index)
{
    const char* const name = wf_vl_units[index].name;
    const int stem = (int)wf_vl_stem(name);
    const char* const src = wf_vl_unit_source(fx, name);
    const char* const main_c = BUSTER_WF_VL_SOURCE(fx, "%.*s_main.c", stem, name);
    const char* const main_o = BUSTER_WF_VL_SHARED("%s-main.o", name);
    const char* const clang_o = BUSTER_WF_VL_SHARED("%s-clang.o", name);
    const char* const wf_o = BUSTER_WF_VL_SHARED("%s-wf.o", name);
    const char* const clang_exe = wf_dr_at(fx, "clang");
    const char* const wf_exe = wf_dr_at(fx, "wf");
    const char* const contract = strcmp(name, "float_init") == 0 ? "-ffp-contract=off" : NULL;
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-O0", "-w", "-c", src, "-o", clang_o, contract), name) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-w", "-c", main_c, "-o", main_o), name) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-pthread", main_o, clang_o, "-lm", BUSTER_WF_LIBATOMIC, "-o", clang_exe), name) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", src, "-o", wf_o), name) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-pthread", main_o, wf_o, "-lm", BUSTER_WF_LIBATOMIC, "-o", wf_exe), name))
    {
        wf_vl_same_programs(fx, name, clang_exe, wf_exe, NULL, BUSTER_WF_VL_SHARED("%s-clang.txt", name));
    }
}

// The default target's object must come from the tile target too. OPTION may be NULL.
static void wf_vl_tile(WfFx* fx, const char* name, const char* src, const char* option, uint32_t target, const char* want)
{
    char number[16], what[256];
    const char* const object = wf_dr_at(fx, "tile.o");
    snprintf(number, sizeof(number), "%u", target);
    snprintf(what, sizeof(what), "%s: tile target %u", name, target);
    (void)unlink(object);
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "--tile-target", number, "-c", "-w", src, "-o", object, option), what))
    {
        wf_vl_same_object(fx, what, want, object);
    }
}

// The units' objects at the tile target are those of the default one. One process compiles them all: each target in a process of its
// own for each unit was 12,000 processes. A batch ends at the first unit that it refuses, whose name is in its message.
static void wf_vl_unit_tiles(WfFx* fx, uint32_t target)
{
    char number[16], what[256], manifest[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, manifest, "tiles.txt");
    snprintf(number, sizeof(number), "%u", target);
    snprintf(what, sizeof(what), "the units at tile target %u, in one batch", target);
    FILE* const file = fopen(manifest, "wb");
    bool written = file != NULL && fputs("#buster-wf-manifest-v1\n", file) >= 0;
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_vl_units) && written; i += 1u)
    {
        const char* const name = wf_vl_units[i].name;
        if (wf_vl_units[i].tiled)
        {
            written = fprintf(file, "job %s\nsrc %s\nobj %s\ndep \ntarget \n", name, wf_vl_unit_source(fx, name), wf_dr_at(fx, "tile-%s.o", name)) > 0;
        }
    }
    written = file != NULL && fclose(file) == 0 && written;
    if (wf_fx_need(fx, written ? 0 : 1, manifest) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "--tile-target", number, "-c", "-w", "--manifest", manifest), what))
    {
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_vl_units); i += 1u)
        {
            const char* const name = wf_vl_units[i].name;
            if (wf_vl_units[i].tiled)
            {
                const char* const object = wf_dr_at(fx, "tile-%s.o", name);
                snprintf(what, sizeof(what), "%s: tile target %u", name, target);
                wf_vl_same_object(fx, what, BUSTER_WF_VL_SHARED("%s-wf.o", name), object);
                (void)unlink(object);
            }
        }
    }
}

// Writes FROM's text to TO with CR LF line ends.
static bool wf_vl_write_crlf(const char* from, const char* to)
{
    char* const text = wf_vl_read(from);
    FILE* const fp = text != NULL ? fopen(to, "wb") : NULL;
    bool ok = fp != NULL;
    for (const char* c = text; ok && *c != '\0'; c += 1)
    {
        if (*c == '\n')
        {
            fputc('\r', fp);
        }
        fputc(*c, fp);
    }
    // A last line without an end gets one, as awk's print gives it.
    if (ok && text[0] != '\0' && text[strlen(text) - 1u] != '\n')
    {
        fputs("\r\n", fp);
    }
    if (fp != NULL)
    {
        ok = fclose(fp) == 0;
    }
    free(text);
    return ok;
}

// Writes FROM's text to TO with blanks between each splice's backslash and its newline (#5980).
static bool wf_vl_write_blanks(const char* from, const char* to)
{
    char* const text = wf_vl_read(from);
    FILE* const fp = text != NULL ? fopen(to, "wb") : NULL;
    bool ok = fp != NULL;
    for (const char* c = text; ok && *c != '\0'; c += 1)
    {
        fputc(*c, fp);
        if (*c == '\\' && c[1] == '\n')
        {
            fputs(" \t", fp);
        }
    }
    if (fp != NULL)
    {
        ok = fclose(fp) == 0;
    }
    free(text);
    return ok;
}

// The sources of the units with CR LF line ends: NAME.c as NAME_crlf.c, and its headers, NAME*.h, by their names. Those of the
// units with blanks behind their backslashes: NAME.c as NAME_blank.c, which takes the headers with CR LF.
static void wf_vl_write_units(WfFx* fx)
{
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_vl_units); i += 1u)
    {
        const char* const name = wf_vl_units[i].name;
        const size_t n = strlen(name);
        if (n > 6u && strcmp(name + n - 6u, "_blank") == 0)
        {
            const bool ok = wf_vl_write_blanks(BUSTER_WF_VL_SOURCE(fx, "%.*s.c", (int)wf_vl_stem(name), name), BUSTER_WF_VL_SHARED("%s.c", name));
            wf_fx_need(fx, ok ? 0 : 1, name);
        }
        else if (wf_vl_stem(name) != n)
        {
            const int stem = (int)wf_vl_stem(name);
            bool ok = wf_vl_write_crlf(BUSTER_WF_VL_SOURCE(fx, "%.*s.c", stem, name), BUSTER_WF_VL_SHARED("%s.c", name));
            DIR* const dir = opendir(BUSTER_WF_VL_SOURCE(fx, "."));
            ok = ok && dir != NULL;
            for (const struct dirent* entry = ok ? readdir(dir) : NULL; entry != NULL; entry = readdir(dir))
            {
                const size_t length = strlen(entry->d_name);
                if (length > 2u && strncmp(entry->d_name, name, (size_t)stem) == 0 && strcmp(entry->d_name + length - 2u, ".h") == 0)
                {
                    ok = wf_vl_write_crlf(BUSTER_WF_VL_SOURCE(fx, "%s", entry->d_name), BUSTER_WF_VL_SHARED("%s", entry->d_name)) && ok;
                }
            }
            if (dir != NULL)
            {
                closedir(dir);
            }
            wf_fx_need(fx, ok ? 0 : 1, name);
        }
    }
}

// ---------------------------------------------------------------------------
// 6. Units that must compile, and values that clang isn't the reference of
// ---------------------------------------------------------------------------

// A file of extra/ compiles, alone.
static bool wf_vl_compiles(WfFx* fx, const char* name, const char* option, const char* object)
{
    return wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", BUSTER_WF_VL_SOURCE(fx, "extra/%s", name), "-o", wf_dr_at(fx, "%s", object), option), name);
}

static void wf_vl_accepted(WfFx* fx)
{
    // Compiler-capability macros for features Wavefront does not implement must stay undefined (#5611): the redefine_extname
    // pragma is refused (the pragma suite), and asm flag outputs/DWARF CFI, #embed and segment-asm helpers are not
    // supported. clang defines these macros, so check through the wavefront driver alone.
    wf_vl_compiles(fx, "predefines_absent.c", NULL, "predefines.o");
    // An unused macro body, skipped group, stringized name or explicitly declared user function named __builtin_* (#5565).
    wf_vl_compiles(fx, "unknown_builtin_ok.c", NULL, "unknown.o");
    // A string literal in parentheses (#5892) or behind `__extension__`, `_Generic`, or `__builtin_choose_expr` (#6722)
    // initializes a character array as the bare literal does: the same object, so the same section bytes, offsets and symbol sizes.
    if (wf_vl_compiles(fx, "paren_str_same.c", "-DP(s)=s", "bare.o"))
    {
        static const struct
        {
            const char* flag;
            const char* obj;
            const char* label;
        } same_wraps[4] = {
            { "-DP(s)=(s)", "paren.o", "paren_str: parentheses around a string literal initializer" },
            { "-DP(s)=__extension__ s", "ext.o", "paren_str: __extension__ before a string literal initializer" },
            { "-DP(s)=_Generic(0, int: s)", "gen.o", "paren_str: _Generic around a string literal initializer" },
            { "-DP(s)=__builtin_choose_expr(1, s, 0)", "choose.o", "paren_str: __builtin_choose_expr around a string literal initializer" },
        };
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            if (wf_vl_compiles(fx, "paren_str_same.c", same_wraps[i].flag, same_wraps[i].obj))
            {
                wf_vl_same_object(fx, same_wraps[i].label, wf_dr_at(fx, "bare.o"), wf_dr_at(fx, "%s", same_wraps[i].obj));
            }
        }
    }
    // __STDC_NO_COMPLEX__ stays undefined and <complex.h> compiles; dormant macro bodies, skipped groups, stringized and
    // unused macro arguments stay accepted (#5562); complex.c checks the values.
    wf_vl_compiles(fx, "complex_macro.c", NULL, "complex.o");
    wf_vl_compiles(fx, "complex_dormant.c", NULL, "complex.o");
    wf_vl_compiles(fx, "complex_boundary.c", NULL, "complex.o");
    wf_vl_clang(fx, "complex_boundary.c", BUSTER_WF_VL_SOURCE(fx, "extra/complex_boundary.c"), "-std=gnu17", true);
}

// A NAME.c with a NAME_main.c is a unit, and without its line in wf_vl_units nothing would run it. asm_ident.c is `objcheck`'s.
static void wf_vl_listed(WfFx* fx)
{
    uint32_t units = 0u;
    DIR* const dir = opendir(BUSTER_WF_VL_SOURCE(fx, "."));
    for (const struct dirent* entry = dir != NULL ? readdir(dir) : NULL; entry != NULL; entry = readdir(dir))
    {
        const size_t length = strlen(entry->d_name);
        const bool harness = length > 7u && strcmp(entry->d_name + length - 7u, "_main.c") == 0;
        const int stem = harness ? (int)length - 7 : 0;
        if (harness && access(BUSTER_WF_VL_SOURCE(fx, "%.*s.c", stem, entry->d_name), R_OK) == 0 && strncmp(entry->d_name, "asm_ident_", 10u) != 0)
        {
            bool listed = false;
            for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_vl_units) && !listed; i += 1u)
            {
                listed = strlen(wf_vl_units[i].name) == (size_t)stem && memcmp(wf_vl_units[i].name, entry->d_name, (size_t)stem) == 0;
            }
            units += 1u;
            if (!listed)
            {
                wf_fx_fail(fx, "%.*s.c has no line in wf_vl_units, so nothing runs it", stem, entry->d_name);
            }
        }
    }
    if (dir != NULL)
    {
        closedir(dir);
    }
    if (units == 0u)
    {
        wf_fx_fail(fx, "no unit with a NAME_main.c in the fixtures' directory");
    }
}

// By language mode: explicit `int` prototype and K&R definitions are valid controls of the implicit ones (#5584). GNU old-style
// field designators (#5591) are accepted in GNU modes and refused in strict C; C17 designators are accepted in every mode.
static void wf_vl_modes(WfFx* fx)
{
    static const char* const modes[6] = { "-std=c99", "-std=c11", "-std=c17", "-std=gnu99", "-std=gnu11", "-std=gnu17" };
    static const char* const old[2] = { "old_designator.c", "old_designator_local.c" };
    for (uint32_t m = 0u; m < 6u; m += 1u)
    {
        char label[128];
        wf_vl_clang(fx, modes[m], BUSTER_WF_VL_SOURCE(fx, "extra/explicit_int.c"), modes[m], true);
        if (wf_vl_compiles(fx, "explicit_int.c", modes[m], "explicit.o") &&
            wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-pthread", wf_dr_at(fx, "explicit.o"), "-o", wf_dr_at(fx, "explicit")), modes[m]))
        {
            wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, wf_dr_at(fx, "explicit")), "explicit_int.c's program");
            wf_vl_need_symbols(fx, "explicit_int.c", wf_dr_at(fx, "explicit.o"), "main:T explicit_kr:T");
        }
        wf_vl_compiles(fx, "c17_designator.c", modes[m], "designator.o");
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            snprintf(label, sizeof(label), "%s %s", old[i], modes[m]);
            if (m < 3u)
            {
                wf_vl_refuse(fx, label, BUSTER_WF_VL_SOURCE(fx, "extra/%s", old[i]), modes[m], "GNU old-style field designator", NULL, NULL, 0u);
            }
            else
            {
                wf_vl_compiles(fx, old[i], modes[m], "designator.o");
            }
        }
    }
}

// Links OBJECT, of the units' jobs or this one's, with a harness of extra/, and checks what the program prints.
static void wf_vl_harness(WfFx* fx, const char* harness, const char* object, const char* expected)
{
    const char* const main_o = wf_dr_at(fx, "harness.o");
    const char* const exe = wf_dr_at(fx, "harness");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-w", "-c", BUSTER_WF_VL_SOURCE(fx, "extra/%s", harness), "-o", main_o), harness) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-pthread", main_o, object, "-o", exe), harness))
    {
        wf_vl_prints(fx, harness, exe, expected);
    }
}

static void wf_vl_harnesses(WfFx* fx)
{
    // 8-byte float and double vector divides load MOVQ and must not evaluate the absent upper lanes as 0/0: check MXCSR
    // exception flags with FE_INVALID unmasked around each actual divide.
    wf_vl_harness(fx, "vector_div_fenv.c", BUSTER_WF_VL_SHARED("vector_div-wf.o"), "f2_flags=0 d1_flags=0\n");
    // atomic_rmw.c's ar_mixed_exact holds the two forms clang 23 lowers against C17 6.5.16.2p3 (#5570), so the clang
    // differential cannot check them: an explicit harness asserts the expression results and stored values.
    wf_vl_harness(fx, "atomic_mixed_exact.c", BUSTER_WF_VL_SHARED("atomic_rmw-wf.o"), "139 139 10 10 0\n");
    // #line line-number arithmetic saturates at INT32_MAX instead of signed overflow (#5527). clang extends past INT32_MAX,
    // so this unit checks the engine's documented saturation rather than a clang differential.
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", BUSTER_WF_VL_SOURCE(fx, "line_sat.c"), "-o", wf_dr_at(fx, "line_sat.o")), "line_sat.c"))
    {
        wf_vl_harness(fx, "line_sat_main.c", wf_dr_at(fx, "line_sat.o"), "2147483647 2147483647 2147483647 2147483647\n");
    }
}

// Compiles UNIT by both compilers, links each with HARNESS and compares the programs. OPTION, for UNIT, may be NULL.
static void wf_vl_differential(WfFx* fx, const char* what, const char* unit, const char* harness, const char* option, const char* link, const char* expected)
{
    const char* const main_o = wf_dr_at(fx, "d_main.o");
    const char* const clang_o = wf_dr_at(fx, "d_clang.o");
    const char* const wf_o = wf_dr_at(fx, "d_wf.o");
    const char* const clang_exe = wf_dr_at(fx, "d_clang");
    const char* const wf_exe = wf_dr_at(fx, "d_wf");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-w", "-c", harness, "-o", main_o), what) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-w", "-c", unit, "-o", clang_o, option), what) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", unit, "-o", wf_o, option), what) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, link, main_o, clang_o, "-o", clang_exe), what) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, link, main_o, wf_o, "-o", wf_exe), what))
    {
        wf_vl_same_programs(fx, what, clang_exe, wf_exe, expected, NULL);
    }
}

// A whole program of GNU C that clang refuses: wavefront's must print what gcc's prints.
static void wf_vl_against_gcc(WfFx* fx, const char* name, const char* src)
{
    if (wf_dr_run(fx, "gcc", "", "--version") == 127)
    {
        printf("gcc is not installed: %s.c is skipped\n", name);
    }
    else if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, "gcc", "-std=gnu17", "-w", src, "-lm", "-o", wf_dr_at(fx, "g_gcc")), name) &&
             wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", src, "-o", wf_dr_at(fx, "g.o")), name) &&
             wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, "gcc", wf_dr_at(fx, "g.o"), "-lm", "-o", wf_dr_at(fx, "g_wf")), name))
    {
        wf_vl_same_programs(fx, name, wf_dr_at(fx, "g_gcc"), wf_dr_at(fx, "g_wf"), NULL, NULL);
    }
}

static void wf_vl_differentials(WfFx* fx)
{
    // The largest supported alignments: 4096, and 96 bytes of stack arguments beside a 64-byte-aligned local (#5571).
    wf_vl_differential(fx, "align_edge", BUSTER_WF_VL_SOURCE(fx, "extra/align_edge.c"), BUSTER_WF_VL_SOURCE(fx, "extra/align_edge_main.c"), NULL, "-no-pie", "38\n");
    // Above 4 GB a function's address that was cut to 32 bits shows (#6169).
    wf_vl_differential(fx, "function_step", BUSTER_WF_VL_SOURCE(fx, "function_step.c"), BUSTER_WF_VL_SOURCE(fx, "function_step_main.c"), NULL, "-pie", NULL);
    // Loaded above 4 GB, a function's address that was computed in 32 bits is wrong (#6169).
    wf_vl_differential(fx, "function_name_sum, -pie", BUSTER_WF_VL_SOURCE(fx, "function_name_sum.c"), BUSTER_WF_VL_SOURCE(fx, "function_name_sum_main.c"), NULL, "-pie", "1 1 1\n");
    // The GNU alternate keyword is mode-sensitive (#5588): strict C17 keeps `asm` an identifier while __asm__ stays available, and
    // GNU modes still accept `asm` barriers and renames.
    wf_vl_differential(fx, "asm_ident", BUSTER_WF_VL_SOURCE(fx, "asm_ident.c"), BUSTER_WF_VL_SOURCE(fx, "asm_ident_main.c"), "-std=c17", "-pthread", NULL);
    wf_vl_differential(fx, "gnu_asm, GNU mode", BUSTER_WF_VL_SOURCE(fx, "gnu_asm.c"), BUSTER_WF_VL_SOURCE(fx, "gnu_asm_main.c"), "-std=gnu17", "-pthread", NULL);
    // Strict C17 vs GNU comma elision and raw `, ## __VA_ARGS__` substitution (#6980).
    wf_vl_differential(fx, "va_comma_raw, -std=c17", BUSTER_WF_VL_SOURCE(fx, "va_comma_raw.c"), BUSTER_WF_VL_SOURCE(fx, "va_comma_raw_main.c"), "-std=c17", "-pthread", NULL);
    wf_vl_differential(fx, "gnu_va_comma, -std=c17", BUSTER_WF_VL_SOURCE(fx, "gnu_va_comma.c"), BUSTER_WF_VL_SOURCE(fx, "gnu_va_comma_main.c"), "-std=c17", "-pthread", NULL);
    // A plain constant holding one byte that is not UTF-8 is that byte as a signed char (#5451), on the lexer's 3-byte path and
    // off it, in case labels, static initializers and #if. The unit is written here, since the byte is not UTF-8.
    wf_dr_write(fx, "char_raw.c", wf_vl_char_raw);
    wf_vl_differential(fx, "char_raw", wf_dr_at(fx, "char_raw.c"), BUSTER_WF_VL_SOURCE(fx, "extra/char_raw_main.c"), NULL, "-pthread", NULL);
    // IEEE binary128 spellings clang does not accept (#5600), and `++` and `--` on vectors, which it refuses in C (#6038).
    wf_vl_against_gcc(fx, "float128_gnu", BUSTER_WF_VL_SOURCE(fx, "float128_gnu.c"));
    wf_vl_against_gcc(fx, "for_extension_gnu", BUSTER_WF_VL_SOURCE(fx, "for_extension_gnu.c"));
    wf_vl_against_gcc(fx, "init_range_gnu", BUSTER_WF_VL_SOURCE(fx, "init_range_gnu.c"));
    wf_vl_against_gcc(fx, "open_array_gnu", BUSTER_WF_VL_SOURCE(fx, "open_array_gnu.c"));
    wf_vl_against_gcc(fx, "vector_incdec", BUSTER_WF_VL_SOURCE(fx, "extra/vector_incdec.c"));
}

// ---------------------------------------------------------------------------
// 7. Splices and open strings
// ---------------------------------------------------------------------------

// Directive names after phase-2 splices and after phase-3 whitespace or comments between '#' and the name, in skipped and active
// groups, LF and CRLF (#5308); and a splice right after an escape's backslash, where the macro body lost the rest of its file
// with exit 0 (#5775). Compiling with the wavefront driver must match clang and gcc in both acceptance and global symbols.
static void wf_vl_spliced(WfFx* fx)
{
    const bool gcc = wf_dr_run(fx, "gcc", "", "--version") != 127;
    const char* const compilers[3] = { fx->cc, fx->clang, "gcc" };
    if (!gcc)
    {
        printf("gcc is not installed: the splices are compared with clang's alone\n");
    }
    wf_dr_write(fx, "splice.h", "int in_header;\n");
    wf_dr_write(fx, "splice_open.h", "int in_header; /* x\n");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_vl_splices) * 2u; i += 1u)
    {
        const char* const src = wf_dr_at(fx, i % 2u == 0u ? "splice.c" : "splice_crlf.c");
        WfFxLines symbols[3] = { 0 };
        int rc[3];
        if (i % 2u == 0u)
        {
            wf_dr_write(fx, "splice.c", wf_vl_splices[i / 2u]);
        }
        else
        {
            wf_fx_need(fx, wf_vl_write_crlf(wf_dr_at(fx, "splice.c"), src) ? 0 : 1, "a unit with CR LF line ends");
        }
        for (uint32_t c = 0u; c < (gcc ? 3u : 2u); c += 1u)
        {
            const char* const object = wf_dr_at(fx, "splice%u.o", c);
            (void)unlink(object);
            rc[c] = BUSTER_WF_FX_RUN(NULL, fx->log, compilers[c], "-std=c17", "-w", "-c", src, "-o", object);
            symbols[c].ok = true;
            if (rc[c] == 0)
            {
                symbols[c] = wf_fx_view(object, WF_FX_SYMBOLS);
            }
        }
        for (uint32_t c = 1u; c < (gcc ? 3u : 2u); c += 1u)
        {
            const bool alike = (rc[0] == 0) == (rc[c] == 0) && (rc[0] == 0 || wf_fx_exited_refusing(rc[0])) && (rc[c] == 0 || wf_fx_exited_refusing(rc[c]));
            if (!alike || !wf_fx_same_lines(&symbols[c], &symbols[0], false))
            {
                wf_fx_fail(fx, "splice %u%s: exit %d, %s's %d, or other symbols (%s <, wavefront >):\n%s", i / 2u + 1u, i % 2u == 0u ? "" : " (CR LF)", rc[0], wf_dr_name(compilers[c]), rc[c],
                           wf_dr_name(compilers[c]), wf_vl_splices[i / 2u]);
                (void)wf_fx_same_lines(&symbols[c], &symbols[0], true);
            }
        }
        for (uint32_t c = 0u; c < 3u; c += 1u)
        {
            wf_fx_free(&symbols[c]);
        }
    }
}

// Splices in a comment's end, before a #define's name and in pragmas (#5968, #5969, #5970) behind 0 to 139 bytes, so that
// each stands in every place of a 64-byte block and of the two blocks after the one that opens the comment, LF and CR LF:
// clang's symbols, with their sizes. One unit holds every place of a form, since a lost comment end hides what follows it.
static void wf_vl_splice_edges(WfFx* fx)
{
    // Each has the width of its blanks once, then the record's number.
    static const char* const forms[] = {
        "int a%2$u; /*%1$*3$s*\\\n/ char b%2$u;\n/* y */ short c%2$u;\n",
        "int a%2$u; /*%1$*3$s*\\\n\\\n/ char b%2$u; /* y */ short c%2$u;\n",
        "#define M%2$u 1 /*%1$*3$s*\\\n/ + 2\nchar a%2$u[M%2$u];\n",
        "#define %1$*3$s\\\nM%2$u 3\n#ifdef M%2$u\nchar a%2$u[M%2$u];\n#endif\n",
        "#define\\\n %1$*3$sM%2$u 3\n#ifdef M%2$u\nchar a%2$u[M%2$u];\n#endif\n",
        "#if 0\n/*%1$*3$s*\\\n/\n#else\nint a%2$u;\n#endif /* y */\n",
        "#pragma %1$*3$spa\\\nck(1)\nstruct s%2$u { char a; int b; };\nchar a%2$u[sizeof(struct s%2$u)];\n#pragma pack()\n",
        "#pragma pack(%1$*3$s\\\n1)\nstruct s%2$u { char a; int b; };\nchar a%2$u[sizeof(struct s%2$u)];\n#pragma pack()\n",
        "int a%2$u; //%1$*3$s\\ \n int x;\nchar b%2$u;\n",
        "int a%2$u; %1$*3$s\\ \n char b\\\t\n%2$u;\n",
        "#define M%2$u 1 %1$*3$s\\  \n + 2\nchar a%2$u[M%2$u];\n",
        "#if 0\nx %1$*3$s\\ \n#else\n /\\ \n* %1$*3$s*\\ \n/\n#else\nint a%2$u;\n#endif\n",
        "_Pragma(\"%1$*3$spa\\\nck(1)\")\nstruct s%2$u { char a; int b; };\nchar a%2$u[sizeof(struct s%2$u)];\n#pragma pack()\n",
    };
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(forms) * 2u; i += 1u)
    {
        const char* const src = wf_dr_at(fx, i % 2u == 0u ? "edge.c" : "edge_crlf.c");
        char label[64];
        snprintf(label, sizeof(label), "splice edges, form %u%s", i / 2u + 1u, i % 2u == 0u ? "" : " (CR LF)");
        if (i % 2u == 0u)
        {
            FILE* const fp = fopen(src, "wb");
            if (wf_fx_need(fx, fp != NULL ? 0 : 1, label))
            {
                for (uint32_t pad = 0u; pad < 140u; pad += 1u)
                {
                    fprintf(fp, forms[i / 2u], "", pad, (int)pad);
                }
                wf_fx_need(fx, fclose(fp), label);
            }
        }
        else
        {
            wf_fx_need(fx, wf_vl_write_crlf(wf_dr_at(fx, "edge.c"), src) ? 0 : 1, label);
        }
        wf_vl_clang(fx, label, src, "-std=c17", true);
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-w", "-c", src, "-o", wf_dr_at(fx, "edge.o")), label))
        {
            wf_fx_same_view(fx, label, wf_dr_at(fx, "clang.o"), wf_dr_at(fx, "edge.o"), WF_FX_SIZES, "symbols and sizes");
        }
    }
}

// A block comment that its file leaves open (#6185) is refused for that, LF and CR LF, also inside a skipped group, whose missing
// #endif would refuse the unit by itself: clang names only the #endif there, and gcc both. One that closes, and a group that
// lacks only its #endif, keep their own answers.
static void wf_vl_unclosed_comments(WfFx* fx)
{
    static const char open[] = "unterminated comment";
    static const WfVlRow rows[] = {
        { "int a; /* x\nint b;\n", open, false },
        { "int a; /* *\\\n", open, false },
        { "#if 0\n/* x\n#endif\nint a;\n", open, false },
        { "#if 0\nint b; /* x\n", open, false },
        { "#if 0\n#if 1\nx /\\ \n* y\n#endif\n#endif\nint a;\n", open, false },
        { "#if 0 /* x\nint b;\n#endif\n", open, false },
        { "#if 1\nint a;\n#else\n/* x\n#endif\nint c;\n", open, false },
        { "#if 1\nint a;\n#else /* x\n#endif\nint c;\n", open, false },
        { "#if 0\n#elif 1 /* x\nint c;\n#endif\n", open, false },
        { "#if 0\n/* x */ // /* y\n\"/*\"\n", "unterminated conditional directive", false },
    };
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(rows) * 2u; i += 1u)
    {
        const WfVlRow* const row = &rows[i / 2u];
        const char* const src = wf_dr_at(fx, i % 2u == 0u ? "unclosed.c" : "unclosed_crlf.c");
        if (i % 2u == 0u)
        {
            wf_dr_write(fx, "unclosed.c", row->text);
        }
        else
        {
            wf_fx_need(fx, wf_vl_write_crlf(wf_dr_at(fx, "unclosed.c"), src) ? 0 : 1, row->text);
        }
        wf_vl_clang(fx, row->text, src, "-std=c17", false);
        wf_vl_refuse(fx, row->text, src, "-std=c17", NULL, row->message, NULL, 0u);
    }
}

// A string literal its logical line leaves open (#5894), as LF and as CR LF: refused as clang refuses it, or clang's symbols, with
// their sizes. Without the check the string ran to the next quote and the declarations between them were lost.
static void wf_vl_open_strings(WfFx* fx)
{
    static const char open[] = "missing terminating '\"' character";
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_vl_open_string) * 2u; i += 1u)
    {
        const WfVlRow* const row = &wf_vl_open_string[i / 2u];
        const char* const src = wf_dr_at(fx, i % 2u == 0u ? "open.c" : "open_crlf.c");
        char label[1024];
        snprintf(label, sizeof(label), "open_string %u%s [%s]", i / 2u + 1u, i % 2u == 0u ? "" : " (CR LF)", row->text);
        if (i % 2u == 0u)
        {
            wf_dr_write(fx, "open.c", row->text);
        }
        else
        {
            wf_fx_need(fx, wf_vl_write_crlf(wf_dr_at(fx, "open.c"), src) ? 0 : 1, label);
        }
        wf_vl_clang(fx, label, src, "-std=c17", row->compiles);
        if (!row->compiles)
        {
            wf_vl_refuse(fx, label, src, "-std=c17", NULL, open, NULL, 0u);
        }
        else if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-w", "-c", src, "-o", wf_dr_at(fx, "open.o")), label))
        {
            wf_fx_same_view(fx, label, wf_dr_at(fx, "clang.o"), wf_dr_at(fx, "open.o"), WF_FX_SIZES, "symbols and sizes");
        }
    }
    // The open quote and its newline on both sides of a 64-byte block edge, plain and with an escape, which take different
    // paths, and the same positions closed or in a discarded argument, which compile.
    for (uint32_t pad = 0u; pad < 72u; pad += 1u)
    {
        char label[64];
        snprintf(label, sizeof(label), "an open string behind %u blanks", pad);
        for (uint32_t escape = 0u; escape < 2u; escape += 1u)
        {
            wf_dr_writef(fx, "edge.c", "%*sconst char s[] = \"abc%sefgh;\nint lost = 1;\nconst char t[] = \"x\";\nint after;\n", (int)pad, "", escape == 0u ? "d" : "\\t");
            wf_vl_refuse(fx, label, wf_dr_at(fx, "edge.c"), NULL, NULL, open, NULL, 0u);
        }
        wf_dr_writef(fx, "edge.c", "#define E(x)\n%*sE(\"abcdefgh)\n) const char s[] = \"abcdefgh\"\n; const char t[] = \"x\"\n; int after;\n", (int)pad, "");
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-w", "-c", wf_dr_at(fx, "edge.c"), "-o", wf_dr_at(fx, "edge.o")), label))
        {
            WfFxLines sizes = wf_fx_view(wf_dr_at(fx, "edge.o"), WF_FX_SIZES);
            if (!sizes.ok || sizes.count != 3u || strncmp(sizes.line[0], "after ", 6u) != 0 || strcmp(sizes.line[1], "s 9") != 0 || strcmp(sizes.line[2], "t 2") != 0)
            {
                wf_fx_fail(fx, "%s, closed and discarded: the object defines %u symbols, not after, s and t of 9 and 2 bytes", label, sizes.count);
            }
            wf_fx_free(&sizes);
        }
    }
    // The same in an included header, whose text lies above the unit's: an open string and a stray byte keep their message.
    wf_dr_write(fx, "in_header.c", "#include \"open_string.h\"\n");
    wf_dr_write(fx, "open_string.h", "const char *s = \"abc;\n");
    wf_vl_refuse(fx, "an open string in a header", wf_dr_at(fx, "in_header.c"), NULL, NULL, open, NULL, 0u);
    wf_dr_write(fx, "open_string.h", "const char *s = 1 @ 2;\n");
    wf_vl_refuse(fx, "a stray byte in a header", wf_dr_at(fx, "in_header.c"), NULL, NULL, "stray '@' in program", NULL, 0u);
}

// ---------------------------------------------------------------------------
// 8. Numbers, bytes and directives
// ---------------------------------------------------------------------------

// VALUE = the rest of the log's first line that holds MARK, after it and AFTER, or empty.
static void wf_vl_first_error(const WfFx* fx, const char* mark, const char* after, char value[256])
{
    value[0] = '\0';
    FILE* const fp = fopen(fx->log, "r");
    char line[4096];
    while (fp != NULL && value[0] == '\0' && fgets(line, sizeof(line), fp) != NULL)
    {
        const char* at = strstr(line, mark);
        at = at != NULL ? strstr(at + strlen(mark), after) : NULL;
        if (at != NULL)
        {
            line[strcspn(line, "\n")] = '\0';
            snprintf(value, 256u, "%s", at + strlen(after));
        }
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
}

// Malformed numeric constants (#5719) are refused when they become tokens, with clang's ordinary numeric-literal diagnostic: the same
// first error under -std=c17, and no object. The valid neighbours are covered by numeric_literals.c.
static void wf_vl_number_errors(WfFx* fx)
{
    const char* const src = wf_dr_at(fx, "number.c");
    const char* const object = wf_dr_at(fx, "number.o");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_vl_number_error); i += 1u)
    {
        char want[256], got[256];
        wf_dr_writef(fx, "number.c", "%s\n", wf_vl_number_error[i].text);
        const int clang_rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", "-w", src, "-o", wf_dr_at(fx, "clang.o"));
        wf_vl_first_error(fx, ":", ": error: ", want);
        (void)unlink(object);
        const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-c", "-w", src, "-o", object);
        wf_vl_first_error(fx, ":", ": error: ", got);
        if (got[0] == '\0')
        {
            wf_vl_first_error(fx, "wavefront compile failed (", "): ", got);
        }
        if (!wf_fx_exited_refusing(clang_rc) || want[0] == '\0' || !wf_fx_exited_refusing(rc) || wf_path_exists(object) || strcmp(want, got) != 0)
        {
            wf_fx_fail(fx, "numeric literal %u [%s]: clang '%s' (exit %d), wavefront '%s' (exit %d)", i + 1u, wf_vl_number_error[i].text, want, clang_rc, got, rc);
        }
    }
}

// Bytes outside ASCII: prefixed constants holding ones that are not UTF-8, and names and used macro arguments with any (#5450).
static void wf_vl_raw_bytes(WfFx* fx)
{
    static const WfVlRow rows[] = {
        { "int x = L'\351\351';\n", NULL, false },
        { "int x = u'\351';\n", NULL, false },
        { "int x = U'\351';\n", NULL, false },
        { "int x = L'\351';\n", NULL, false },
        { "int caf\303\251 = 1;\n", "non-ASCII character", false },
        { "#define ID(x) x\nint x = ID(\303\251);\n", "non-ASCII character", false },
    };
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(rows); i += 1u)
    {
        wf_dr_write(fx, "raw.c", rows[i].text);
        wf_vl_refuse(fx, rows[i].text, wf_dr_at(fx, "raw.c"), NULL, NULL, rows[i].message, NULL, 0u);
    }
}

// A '#' behind white space and comments starts a directive (#5912).
static void wf_vl_hashes(WfFx* fx)
{
    // 60,000 directives behind comments after one token: each check goes on from the last one, not from the token.
    FILE* const fp = fopen(wf_dr_at(fx, "many.c"), "wb");
    if (wf_fx_need(fx, fp != NULL ? 0 : 1, "writing many.c"))
    {
        fputs("int hash_first = 1;\n", fp);
        for (uint32_t i = 0u; i < 60000u; i += 1u)
        {
            fprintf(fp, "/* c */ #define HASH_MANY %u\n", i % 7u);
        }
        fputs("int hash_last = HASH_MANY;\n", fp);
        fclose(fp);
        const char* const argv[] = { fx->cc, "-c", "-w", wf_dr_at(fx, "many.c"), "-o", wf_dr_at(fx, "many.o"), NULL };
        wf_fx_need(fx, wf_run_proc((char* const*)argv, NULL, NULL, fx->log, fx->log, NULL, 0u, 10u), "60,000 directives behind comments, in 10 seconds");
    }
    // Units of one process: the place that one unit's last check recorded lies in a comment of the next one. Two units share
    // hash_line.h, whose text the second may take from the first. In each order every object must be the one that the unit
    // gives alone.
    static const char* const orders[3] = { "abcd", "dcba", "cdcadb" };
    char include[BUSTER_WF_FX_PATH + 2];
    snprintf(include, sizeof(include), "-I%s", BUSTER_WF_VL_SOURCE(fx, "."));
    for (char unit = 'a'; unit <= 'd'; unit += 1)
    {
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", include, BUSTER_WF_VL_SOURCE(fx, "extra/hash_%c.c", unit), "-o", wf_dr_at(fx, "%c-alone.o", unit)), "a hash unit alone");
    }
    for (uint32_t o = 0u; o < 3u; o += 1u)
    {
        char manifest[BUSTER_WF_FX_PATH + 1], what[128];
        snprintf(manifest, sizeof(manifest), "@%s", wf_dr_at(fx, "hash.man"));
        FILE* const list = fopen(manifest + 1, "wb");
        if (wf_fx_need(fx, list != NULL ? 0 : 1, "writing a manifest"))
        {
            fputs("#buster-wf-manifest-v1\n", list);
            for (uint32_t n = 0u; orders[o][n] != '\0'; n += 1u)
            {
                (void)unlink(wf_dr_at(fx, "man%u.o", n));
                fprintf(list, "job %u\nsrc %s\nobj %s\ndep \ntarget \n", n + 1u, BUSTER_WF_VL_SOURCE(fx, "extra/hash_%c.c", orders[o][n]), wf_dr_at(fx, "man%u.o", n));
            }
            fclose(list);
            wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", include, manifest), "a batch of hash units");
            for (uint32_t n = 0u; orders[o][n] != '\0'; n += 1u)
            {
                snprintf(what, sizeof(what), "hash unit %c, number %u of the batch %s,", orders[o][n], n + 1u, orders[o]);
                wf_vl_same_object(fx, what, wf_dr_at(fx, "%c-alone.o", orders[o][n]), wf_dr_at(fx, "man%u.o", n));
            }
        }
    }
    // After an #include, a '#' behind a number, whose token doesn't name its place, is still no directive.
    wf_vl_clang(fx, "hash_int.c", BUSTER_WF_VL_SOURCE(fx, "extra/hash_int.c"), NULL, false);
    wf_vl_refuse(fx, "hash_int.c", BUSTER_WF_VL_SOURCE(fx, "extra/hash_int.c"), NULL, NULL, "stray '#' in program", NULL, 0u);
    // A lone CR ends a line to clang, so a '#' behind it starts a directive.
    wf_dr_write(fx, "cr.c", "int cr_first = 1;\r#define CR_VALUE 2\nint cr_last = CR_VALUE;\n");
    wf_vl_clang(fx, "a directive behind a lone CR", wf_dr_at(fx, "cr.c"), NULL, true);
    wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", wf_dr_at(fx, "cr.c"), "-o", wf_dr_at(fx, "cr.o")), "a directive behind a lone CR");
}

// ---------------------------------------------------------------------------
// 9. Depths and capacities
// ---------------------------------------------------------------------------

static void wf_vl_repeat(FILE* fp, const char* text, uint32_t count)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        fputs(text, fp);
    }
}

// Opens the depth checks' unit, deep.c.
static FILE* wf_vl_open_deep(WfFx* fx)
{
    FILE* const fp = fopen(wf_dr_at(fx, "deep.c"), "wb");
    wf_fx_need(fx, fp != NULL ? 0 : 1, "writing deep.c");
    return fp;
}

// clang compiles deep.c, and the engine refuses it with its limit's diagnostic.
static void wf_vl_too_deep(WfFx* fx, FILE* fp, const char* label, const char* message, uint32_t limit)
{
    if (fp != NULL)
    {
        fclose(fp);
        wf_vl_clang(fx, label, wf_dr_at(fx, "deep.c"), NULL, true);
        wf_vl_refuse(fx, label, wf_dr_at(fx, "deep.c"), NULL, NULL, message, NULL, limit);
    }
}

// Old-style definitions with 64 parameters each. 1,000 of them leave room in the table of the longer lists, and 1,024 fill it: one whose types
// can't be kept fails the unit, since a prototype behind it couldn't be compared.
static void wf_vl_old_style_room(WfFx* fx)
{
    static const struct
    {
        const char* last;
        const char* message;
        uint32_t count;
    } cases[3] = { { "int", NULL, 1000u }, { "double", "'f' is declared again with another type", 1000u }, { "double", "function signature overflow allocation failed", 1024u } };
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        char label[128];
        FILE* const fp = wf_vl_open_deep(fx);
        snprintf(label, sizeof(label), "%u old-style definitions, then one with 8 parameters and a prototype with a last %s", cases[i].count, cases[i].last);
        for (uint32_t k = 0u; fp != NULL && k < cases[i].count; k += 1u)
        {
            fprintf(fp, "int k%u(", k);
            for (uint32_t a = 0u; a < 64u; a += 1u)
            {
                fprintf(fp, "%sa%u", a != 0u ? ", " : "", a);
            }
            fputs(") int a0", fp);
            for (uint32_t a = 1u; a < 64u; a += 1u)
            {
                fprintf(fp, ", a%u", a);
            }
            fputs("; { return a0; }\n", fp);
        }
        if (fp != NULL)
        {
            fprintf(fp, "int f(a, b, c, d, e, g, h, i) int a, b, c, d, e, g, h, i; { return i; }\nint f(int, int, int, int, int, int, int, %s);\n", cases[i].last);
            fclose(fp);
            wf_vl_clang(fx, label, wf_dr_at(fx, "deep.c"), NULL, cases[i].message == NULL);
            if (cases[i].message != NULL)
            {
                wf_vl_refuse(fx, label, wf_dr_at(fx, "deep.c"), NULL, NULL, cases[i].message, NULL, 0u);
            }
            else if (BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-w", "-c", wf_dr_at(fx, "deep.c"), "-o", wf_dr_at(fx, "deep.o")) != 0)
            {
                wf_fx_fail(fx, "%s: refused:", label);
                wf_fx_print_file(fx->log);
            }
        }
    }
}

static void wf_vl_depths(WfFx* fx)
{
    static const uint32_t parens[7] = { 256u, 257u, 300u, 511u, 512u, 513u, 1000u };
    static const struct
    {
        const char* what;
        uint32_t depth;
    } expressions[8] = { { "tern", 64u }, { "tern", 968u }, { "tern", 2000u }, { "gnu", 64u }, { "andor", 64u }, { "assign", 64u }, { "unary", 64u }, { "cast", 16u } };
    char label[128];
    for (uint32_t i = 0u; i < 7u; i += 1u)
    {
        FILE* const fp = wf_vl_open_deep(fx);
        if (fp != NULL)
        {
            fputs("int f(void) { return ", fp);
            wf_vl_repeat(fp, "(", parens[i]);
            fputs("0", fp);
            wf_vl_repeat(fp, " + 1)", parens[i]);
            fputs("; }\n", fp);
        }
        snprintf(label, sizeof(label), "parentheses %u deep", parens[i]);
        wf_vl_too_deep(fx, fp, label, "parentheses nested 256 or more levels deep", 0u);
    }
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        const uint32_t depth = expressions[i].depth;
        const char* const what = expressions[i].what;
        FILE* const fp = wf_vl_open_deep(fx);
        if (fp != NULL)
        {
            fprintf(fp, "int g[%u];\nint f(int x) { return ", depth);
            if (strcmp(what, "tern") == 0 || strcmp(what, "gnu") == 0)
            {
                wf_vl_repeat(fp, what[0] == 't' ? "x ? 1 : " : "x ?: ", depth);
                fputs("0", fp);
            }
            else if (strcmp(what, "andor") == 0)
            {
                wf_vl_repeat(fp, "x && (x || (", depth / 2u);
                fputs("1", fp);
                wf_vl_repeat(fp, ")", depth);
            }
            else if (strcmp(what, "assign") == 0)
            {
                for (uint32_t k = 0u; k < depth; k += 1u)
                {
                    fprintf(fp, "g[%u] = ", k);
                }
                fputs("x", fp);
            }
            else
            {
                wf_vl_repeat(fp, what[0] == 'u' ? "~" : "(int)", what[0] == 'u' ? depth : depth - 1u);
                fputs(what[0] == 'u' ? "x" : "(signed char)x", fp);
            }
            fputs("; }\n", fp);
        }
        snprintf(label, sizeof(label), "expression depth %s:%u", what, depth);
        wf_vl_too_deep(fx, fp, label, "expression stack capacity exceeded", 10u);
    }
    // A macro nest 600 deep needs more scratch than the expander has (#5378).
    FILE* fp = wf_vl_open_deep(fx);
    if (fp != NULL)
    {
        fputs("#define F(x) x + 1\nint f(void) { return ", fp);
        wf_vl_repeat(fp, "F(", 600u);
        fputs("0", fp);
        wf_vl_repeat(fp, ")", 600u);
        fputs("; }\n", fp);
    }
    wf_vl_too_deep(fx, fp, "a macro nest 600 deep", "macro expansion capacity exceeded", 0u);
    // A macro that doubles its argument must fail the expansion capacity instead of compiling truncated tokens or spending seconds
    // on exponential work (#5468).
    fp = wf_vl_open_deep(fx);
    if (fp != NULL)
    {
        fputs("#define P(x) ((x) + (x))\nint f(void) { return ", fp);
        wf_vl_repeat(fp, "P(", 30u);
        fputs("0", fp);
        wf_vl_repeat(fp, ")", 30u);
        fputs("; }\n", fp);
        fclose(fp);
        wf_vl_refuse(fx, "a macro that doubles its argument 30 times", wf_dr_at(fx, "deep.c"), NULL, NULL, "macro expansion capacity exceeded", NULL, 10u);
    }
    // An #if line holding more tokens than the macro expander (524,288) must fail and say so, not evaluate a truncated condition
    // (#5364). clang has no answer to compare with: it overflows its stack on this line.
    fp = wf_vl_open_deep(fx);
    if (fp != NULL)
    {
        fputs("#define IFD_ONE 1\n#if ", fp);
        wf_vl_repeat(fp, "(", 270000u);
        fputs("IFD_ONE", fp);
        wf_vl_repeat(fp, ")", 270000u);
        fputs("\nint x;\n#endif\n", fp);
        fclose(fp);
        wf_vl_refuse(fx, "an #if line past the expander's tokens", wf_dr_at(fx, "deep.c"), NULL, NULL, "token capacity", NULL, 0u);
    }
    // 60 structs, whose bodies are parsed when their sizes are needed, each inside the one before it from a dimension nested
    // 60 deep: 23 MB of stack, three times the usual limit (#5443). With no more to be had, the engine says so.
    // They stand in a header: those of the unit's own file are read one after another (#6490), in any stack.
    fp = fopen(wf_dr_at(fx, "deep.h"), "wb");
    wf_fx_need(fx, fp != NULL ? 0 : 1, "writing deep.h");
    if (fp != NULL)
    {
        fputs("struct S0 { char x[4]; };\n", fp);
        for (uint32_t i = 1u; i < 60u; i += 1u)
        {
            fprintf(fp, "struct S%u { char a[", i);
            wf_vl_repeat(fp, "sizeof(struct { char x[", 60u);
            fprintf(fp, "sizeof(struct S%u)", i - 1u);
            wf_vl_repeat(fp, "]; })", 60u);
            fputs("]; };\n", fp);
        }
        fclose(fp);
        wf_dr_write(fx, "deep.c", "#include \"deep.h\"\n_Static_assert(sizeof(struct S59) == 4, \"\");\n");
        wf_vl_clang(fx, "a chain of 60 structs", wf_dr_at(fx, "deep.c"), NULL, true);
        // Each limit, in KB, soft alone and hard too.
        static const char* const limits[3] = { "2048", "4096", "8192" };
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            snprintf(label, sizeof(label), "a chain of 60 structs, where a stack of %s KB can grow", limits[i]);
            wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, "/bin/sh", "-c", "ulimit -S -s \"$0\" && exec \"$@\"", limits[i], fx->cc, "-c", "-w", wf_dr_at(fx, "deep.c"), "-o", wf_dr_at(fx, "deep.o")), label);
            const int refused = BUSTER_WF_FX_RUN(NULL, wf_dr_at(fx, "deep.log"), "/bin/sh", "-c", "ulimit -s \"$0\" && exec \"$@\"", limits[i], fx->cc, "-c", "-w", wf_dr_at(fx, "deep.c"), "-o", wf_dr_at(fx, "deep.o"));
            const int said = BUSTER_WF_FX_RUN(NULL, fx->log, "grep", "-q", "struct definitions that need each other nested too deeply", wf_dr_at(fx, "deep.log"));
            snprintf(label, sizeof(label), "a chain of 60 structs in %s KB of stack is refused with its diagnostic", limits[i]);
            wf_fx_need(fx, wf_fx_exited_refusing(refused) ? said : 1, label);
        }
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, "/bin/sh", "-c", "ulimit -s \"$0\" && exec \"$@\"", "2048", fx->cc, "-c", "-w", "-xc", wf_dr_at(fx, "deep.h"), "-o", wf_dr_at(fx, "deep.o")), "a chain of 60 structs of the unit's own in 2048 KB of stack");
    }
    // A function-like macro's '#' must name a parameter (C17 6.10.3.2).
    wf_dr_write(fx, "hash.c", "#define BAD(x) x # 1\nint f(void) { return BAD(1); }\n");
    wf_vl_clang(fx, "a macro's '#' without a parameter", wf_dr_at(fx, "hash.c"), NULL, false);
    wf_vl_refuse(fx, "a macro's '#' without a parameter", wf_dr_at(fx, "hash.c"), NULL, NULL, "not followed by a macro parameter", NULL, 0u);
    // Each case of elide_refuse.c, within 10 seconds and with clang's diagnostic (#5375). The ninth names a type that no header
    // declares.
    for (uint32_t i = 1u; i <= 13u; i += 1u)
    {
        char option[32];
        snprintf(option, sizeof(option), "-DCASE=%u", i);
        snprintf(label, sizeof(label), "elide_refuse.c case %u", i);
        wf_vl_clang(fx, label, BUSTER_WF_VL_SOURCE(fx, "elide_refuse.c"), option, false);
        wf_vl_refuse(fx, label, BUSTER_WF_VL_SOURCE(fx, "elide_refuse.c"), option, NULL,
                     i == 9u ? "unknown type name 'uint8_t'" : "initializer for aggregate with no elements requires explicit braces", NULL, 10u);
    }
}

// Compound statements nested 254 deep and beyond, with a local per level and without: clang's program runs.
static void wf_vl_braces(WfFx* fx)
{
    static const uint32_t depths[8] = { 254u, 255u, 256u, 257u, 300u, 511u, 512u, 1000u };
    static const char deep[] = "braces nested 255 or more levels deep";
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        const uint32_t depth = depths[i / 2u];
        const bool locals = i % 2u != 0u;
        char label[64];
        FILE* const fp = wf_vl_open_deep(fx);
        snprintf(label, sizeof(label), "braces %u deep%s", depth, locals ? " with locals" : "");
        if (fp != NULL)
        {
            fputs("int main(void) { int r = 0;\n", fp);
            for (uint32_t k = 1u; k <= depth; k += 1u)
            {
                if (locals)
                {
                    fprintf(fp, "{ int v = %u; ", k);
                }
                else
                {
                    fputs("{ ", fp);
                }
            }
            fputs(locals ? "" : "r = 1; ", fp);
            wf_vl_repeat(fp, locals ? "r += v; } " : "} ", depth);
            fprintf(fp, "\nreturn r == %u ? 0 : 1; }\n", locals ? depth * (depth + 1u) / 2u : 1u);
            fclose(fp);
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-w", wf_dr_at(fx, "deep.c"), "-o", wf_dr_at(fx, "braces")), label))
            {
                wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, wf_dr_at(fx, "braces")), label);
            }
            wf_vl_refuse(fx, label, wf_dr_at(fx, "deep.c"), NULL, NULL, deep, NULL, 0u);
        }
    }
    // Real opening overflow first, then a later unmatched close: the nesting limit stays the error.
    FILE* const fp = wf_vl_open_deep(fx);
    if (fp != NULL)
    {
        fputs("int main(void) { int r = 0; ", fp);
        wf_vl_repeat(fp, "{ ", 254u);
        fputs("r = 1; ", fp);
        wf_vl_repeat(fp, "} ", 254u);
        fputs("} }\n", fp);
        fclose(fp);
        wf_vl_clang(fx, "braces too deep, then an unmatched '}'", wf_dr_at(fx, "deep.c"), NULL, false);
        wf_vl_refuse(fx, "braces too deep, then an unmatched '}'", wf_dr_at(fx, "deep.c"), NULL, NULL, deep, "unmatched closing", 0u);
    }
}

// count tokens of an argument: a group in parentheses with commas in it over all of them, groups side by side, or a group at the end.
static void wf_vl_call_argument(FILE* fp, uint32_t count, uint32_t shape)
{
    const char* const groups = "((,))";
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        char c = '1';
        if (shape == 0u && count >= 2u)
        {
            c = i == 0u ? '(' : (i == count - 1u ? ')' : ',');
        }
        else if (shape == 1u && i < count / 5u * 5u)
        {
            c = groups[i % 5u];
        }
        else if (shape == 2u && count >= 3u && i >= count - 3u)
        {
            c = "(,)"[i - (count - 3u)];
        }
        fprintf(fp, " %c", c);
    }
}

// Macro calls whose `)`, last comma and inner parentheses are beside the edge-th token behind the `(` (#6198): the search for a call's
// end reads 64 tokens at once in lanes of 16, and longer calls in a loop. Each has none, one or two commas outside inner parentheses,
// also with nothing before or behind the last, and another call behind it, whose comma doesn't count. Each macro that takes as many
// arguments must be replaced and leave the tokens behind the call, in both drivers. One that doesn't, in turn, must be refused by
// both, as by clang.
static void wf_vl_call_edge(WfFx* fx, uint32_t edge)
{
    // The commas that each macro's calls have: at least low and at most high. None of them uses its arguments.
    static const struct
    {
        const char* parameters;
        uint32_t low;
        uint32_t high;
    } macros[] = { { "a", 0u, 0u }, { "a, b", 1u, 1u }, { "a, b, c", 2u, 2u }, { "...", 0u, 9u }, { "a, ...", 0u, 9u }, { "a, b, ...", 1u, 9u }, { "", 9u, 0u } };
    const uint32_t count = BUSTER_WF_FX_COUNT(macros);
    char label[256], message[128], src[BUSTER_WF_FX_PATH], all[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH], opt_driver[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "call.c");
    wf_fx_out(fx, all, "calls.c");
    wf_fx_out(fx, object, "calls.o");
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    WfFx opt = *fx;
    opt.bad = 0u;
    snprintf(opt.cc, sizeof(opt.cc), "%s", opt_driver);
    WfFx* const drivers[2] = { fx, &opt };
    FILE* const good = fopen(all, "w");
    bool ok = wf_fx_need(fx, good != NULL ? 0 : 1, all);
    if (ok)
    {
        fputs("#define NEXT(a, b) 0\n", good);
    }
    for (uint32_t m = 0u; m < count && ok; m += 1u)
    {
        fprintf(good, "#define M%u(%s) %u\n", m, macros[m].parameters, m + 1u);
    }
    uint32_t refused = 0u;
    uint32_t turn = 0u;
    // The call's `)` is token `close`; comma is its last comma, or close for none; lead puts one more behind the first token.
    for (uint32_t close = edge - 1u; close <= edge + 3u && ok; close += 1u)
    {
        for (uint32_t kind = 0u; kind < 6u * 5u && ok; kind += 1u)
        {
            const uint32_t comma = kind / 6u == 4u ? close : edge - 2u + kind / 6u;
            const uint32_t shape = kind % 3u;
            const uint32_t lead = kind / 3u % 2u;
            if (comma <= close)
            {
                const uint32_t commas = lead + (comma < close ? 1u : 0u);
                char call[1024];
                FILE* const fp = fmemopen(call, sizeof(call), "w");
                ok = wf_fx_need(fx, fp != NULL ? 0 : 1, "a call's text");
                if (ok)
                {
                    fputs(lead != 0u ? "( 1 ," : "(", fp);
                    wf_vl_call_argument(fp, comma - lead * 2u, shape);
                    if (comma < close)
                    {
                        fputs(" ,", fp);
                        wf_vl_call_argument(fp, close - comma - 1u, shape);
                    }
                    fputs(" )", fp);
                    fclose(fp);
                    for (uint32_t m = 0u; m < count; m += 1u)
                    {
                        if (commas >= macros[m].low && commas <= macros[m].high)
                        {
                            fprintf(good, "_Static_assert(M%u%s == %u + NEXT(1, 2), \"\");\n", m, call, m + 1u);
                        }
                    }
                    uint32_t wrong = turn;
                    while (commas >= macros[wrong % count].low && commas <= macros[wrong % count].high)
                    {
                        wrong += 1u;
                    }
                    wrong %= count;
                    turn = wrong + 1u;
                    refused += 1u;
                    snprintf(label, sizeof(label), "a call of M(%s) with %u commas, the last at %u, and its ) at %u, shape %u", macros[wrong].parameters, commas, comma, close, shape);
                    // Clang calls it too many for the macro without parameters, whatever its high is.
                    const bool few = macros[wrong].parameters[0] != '\0' && commas < macros[wrong].low;
                    snprintf(message, sizeof(message), "too %s arguments provided", few ? "few" : "many");
                    wf_dr_writef(fx, "call.c", "#define NEXT(a, b) 0\n#define M(%s) 1\nint a = M%s + NEXT(1, 2);\n", macros[wrong].parameters, call);
                    const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-w", "-fsyntax-only", src);
                    if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, message))
                    {
                        wf_fx_fail(fx, "%s: clang doesn't refuse it with \"%s\"", label, message);
                    }
                    for (uint32_t d = 0u; d < 2u; d += 1u)
                    {
                        wf_vl_refuse(drivers[d], label, src, NULL, NULL, message, NULL, 0u);
                    }
                }
            }
        }
    }
    if (good != NULL)
    {
        fputs("int defined_last;\n", good);
        ok = wf_fx_need(fx, fclose(good) == 0 && refused >= 100u ? 0 : 1, "the calls' unit") && ok;
    }
    snprintf(label, sizeof(label), "calls beside token %u", edge);
    if (ok)
    {
        wf_vl_clang(fx, label, all, NULL, true);
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            (void)unlink(object);
            if (wf_fx_need(drivers[d], BUSTER_WF_FX_RUN(NULL, fx->log, drivers[d]->cc, "-c", "-w", all, "-o", object), label))
            {
                wf_vl_need_symbols(drivers[d], label, object, "defined_last:B");
            }
        }
    }
    fx->bad += opt.bad;
}

static void wf_vl_call_edge_16(WfFx* fx)
{
    wf_vl_call_edge(fx, 16u);
}

static void wf_vl_call_edge_32(WfFx* fx)
{
    wf_vl_call_edge(fx, 32u);
}

static void wf_vl_call_edge_48(WfFx* fx)
{
    wf_vl_call_edge(fx, 48u);
}

static void wf_vl_call_edge_64(WfFx* fx)
{
    wf_vl_call_edge(fx, 64u);
}

// Tables that must grow, or must not be charged.
static void wf_vl_growth(WfFx* fx)
{
    // A leading-zero or character literal in a macro body must keep its spelling without charging the fixed i64 pool when no `#`
    // ever stringizes it (#5448 review): 1,080 function-like macros x 128 `0x1` tokens = 138,240 > the pool.
    FILE* fp = fopen(wf_dr_at(fx, "pool.c"), "wb");
    if (wf_fx_need(fx, fp != NULL ? 0 : 1, "writing pool.c"))
    {
        for (uint32_t i = 0u; i < 1080u; i += 1u)
        {
            fprintf(fp, "#define H%u() (0x1", i);
            wf_vl_repeat(fp, " + 0x1", 127u);
            fprintf(fp, ")\n#if H%u() != 128\n#error bad\n#endif\n", i);
        }
        fputs("int str_pool_main(void) { return 0; }\n", fp);
        fclose(fp);
        wf_vl_clang(fx, "138,240 hexadecimal literals", wf_dr_at(fx, "pool.c"), "-nostdinc", true);
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-nostdinc", "-w", "-c", wf_dr_at(fx, "pool.c"), "-o", wf_dr_at(fx, "pool.o")), "138,240 hexadecimal literals");
    }
    // A unity unit with >50K distinct 9..24 B identifiers must grow 2 MiB T1M (shift=15 -> 16) cleanly (#5371).
    static const uint32_t bounds[4] = { 0u, 18000u, 36000u, 52500u };
    for (uint32_t part = 0u; part < 3u; part += 1u)
    {
        fp = fopen(wf_dr_at(fx, "u_%c.c", (char)('a' + part)), "wb");
        if (wf_fx_need(fx, fp != NULL ? 0 : 1, "writing a unity part"))
        {
            for (uint32_t i = bounds[part]; i < bounds[part + 1u]; i += 1u)
            {
                fprintf(fp, "static int med_ident_%05u = %u;\n", i, i);
            }
            fprintf(fp, "int t1m_sum_%c(void) { return med_ident_%05u + med_ident_%05u; }\n", (char)('a' + part), bounds[part], bounds[part + 1u] - 1u);
            fclose(fp);
        }
    }
    wf_dr_write(fx, "unity_grow.c", "#include \"u_a.c\"\n#include \"u_b.c\"\n#include \"u_c.c\"\n"
                                    "int t1m_grow_check(void) { return t1m_sum_a() + t1m_sum_b() + t1m_sum_c() + med_ident_00001 + med_ident_52498; }\n");
    wf_dr_write(fx, "grow_main.c", "#include <stdio.h>\nint t1m_grow_check(void);\nint main(void) { printf(\"%d\\n\", t1m_grow_check()); return 0; }\n");
    wf_vl_differential(fx, "52,500 identifiers", wf_dr_at(fx, "unity_grow.c"), wf_dr_at(fx, "grow_main.c"), NULL, "-no-pie", "212996\n");
    // A batch compile of unity_grow.c starts at batch inl_tok_cap=4096 / inl_def_cap=256 and must grow the packed deferred store via
    // wf_grow_inl_cold to produce a byte-identical object to the single-TU compile (#5487).
    wf_dr_mkdir(fx, "grow");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(wf_dr_at(fx, "grow"), fx->log, fx->cc, "-c", "-w", BUSTER_WF_VL_SOURCE(fx, "literals.c"), BUSTER_WF_VL_SOURCE(fx, "unity_grow.c")), "unity_grow.c in a batch"))
    {
        wf_vl_same_object(fx, "unity_grow.c in a batch", BUSTER_WF_VL_SHARED("unity_grow-wf.o"), wf_dr_at(fx, "grow/unity_grow.o"));
    }
}

// Verifies that defined STT_FUNC symbols FIRST, SECOND and THIRD all appear in OBJECT's .text in strict offset order.
static void wf_vl_need_text_order(WfFx* fx, const char* what, const char* object, const char* first, const char* second, const char* third)
{
    WfFxLines addrs = wf_fx_view(object, WF_FX_TEXT_ADDR);
    int32_t pos[3] = { -1, -1, -1 };
    const char* const want[3] = { first, second, third };
    if (!addrs.ok)
    {
        wf_fx_fail(fx, "%s: no object to read for text order", what);
    }
    for (uint32_t i = 0u; addrs.ok && i < addrs.count; i += 1u)
    {
        const char* const line = addrs.line[i];
        const char* const space = strchr(line, ' ');
        if (space != NULL)
        {
            const char* const name = space + 1;
            for (uint32_t k = 0u; k < 3u; k += 1u)
            {
                if (strcmp(name, want[k]) == 0 && pos[k] < 0)
                {
                    pos[k] = (int32_t)i;
                }
            }
        }
    }
    if (addrs.ok && (pos[0] < 0 || pos[1] < 0 || pos[2] < 0))
    {
        wf_fx_fail(fx, "%s: missing defined text symbol among %s (%d), %s (%d), %s (%d)", what, first, pos[0], second, pos[1], third, pos[2]);
    }
    else if (addrs.ok && !(pos[0] < pos[1] && pos[1] < pos[2]))
    {
        wf_fx_fail(fx, "%s: wrong emission order for %s (%d), %s (%d), %s (%d)", what, first, pos[0], second, pos[1], third, pos[2]);
    }
    wf_fx_free(&addrs);
}

// Deferred-inline worklist boundary, pass-direction, asm-rename, hidden-visibility and tile-invariance check (#6506).
static void wf_vl_deferred_worklist(WfFx* fx)
{
    static const uint32_t counts[3] = { 63u, 64u, 65u };
    wf_vl_need_symbols(fx, "deferred_asm_asc.c", BUSTER_WF_VL_SHARED("deferred_asm_asc-wf.o"), "da_b_lbl:t da_f_hid_lbl:t da_g_hid_lbl:t");
    wf_vl_need_text_order(fx, "deferred_asm_asc.c", BUSTER_WF_VL_SHARED("deferred_asm_asc-wf.o"), "da_a", "da_b_lbl", "da_c");
    wf_vl_need_symbols(fx, "deferred_asm_desc.c", BUSTER_WF_VL_SHARED("deferred_asm_desc-wf.o"), "dd_b_lbl:t dd_f_hid_lbl:t dd_g_hid_lbl:t");
    wf_vl_need_text_order(fx, "deferred_asm_desc.c", BUSTER_WF_VL_SHARED("deferred_asm_desc-wf.o"), "dd_c", "dd_b_lbl", "dd_a");
    wf_dr_mkdir(fx, "dw_tiled");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(wf_dr_at(fx, "dw_tiled"), fx->log, fx->cc, "-c", "-w", "--tile-target", "256", BUSTER_WF_VL_SOURCE(fx, "deferred_asm_desc.c"), "-o", wf_dr_at(fx, "dw_tiled/desc.o")),
                   "deferred_asm_desc.c multi-tile"))
    {
        wf_vl_same_object(fx, "deferred_asm_desc.c multi-tile", BUSTER_WF_VL_SHARED("deferred_asm_desc-wf.o"), wf_dr_at(fx, "dw_tiled/desc.o"));
    }
    wf_dr_write(fx, "du_a.c", "/* unity part a */\n");
    wf_dr_write(fx, "du_b.c", "/* unity part b */\n");
    wf_dr_write(fx, "du_c.c", "/* unity part c */\n");
    wf_dr_write(fx, "dw_main.c", "#include <stdio.h>\nint dw_run(int seed);\nint main(void) { printf(\"%d %d\\n\", dw_run(1), dw_run(-4)); return 0; }\n");
    for (uint32_t ci = 0u; ci < 3u; ci += 1u)
    {
        const uint32_t n = counts[ci];
        for (uint32_t desc = 0u; desc < 2u; desc += 1u)
        {
            for (uint32_t with_asm = 0u; with_asm < 2u; with_asm += 1u)
            {
                char src_name[64];
                char label[128];
                snprintf(src_name, sizeof(src_name), "dw_%u_%s_%s.c", n, desc != 0u ? "desc" : "asc", with_asm != 0u ? "asm" : "plain");
                snprintf(label, sizeof(label), "deferred worklist %u %s %s", n, desc != 0u ? "desc" : "asc", with_asm != 0u ? "asm+hidden" : "plain");
                FILE* const fp = fopen(wf_dr_at(fx, "%s", src_name), "wb");
                if (fp == NULL)
                {
                    wf_fx_fail(fx, "%s: can't write %s", label, src_name);
                    continue;
                }
                if (desc != 0u)
                {
                    fprintf(fp, "#include \"du_a.c\"\n#include \"du_b.c\"\n#include \"du_c.c\"\n");
                }
                if (with_asm != 0u)
                {
                    fprintf(fp, "static int dw_b(int x) __asm__(\"dw_b_lbl\");\n"
                                "#pragma GCC visibility push(hidden)\n"
                                "static int dw_f(int x) __asm__(\"dw_f_hid_lbl\");\n"
                                "static int dw_g(int x) __asm__(\"dw_g_hid_lbl\");\n"
                                "#pragma GCC visibility pop\n");
                }
                else
                {
                    fprintf(fp, "static inline int dw_b(int x);\nstatic inline int dw_f(int x);\nstatic inline int dw_g(int x);\n");
                }
                fprintf(fp, "static inline int dw_end(int x);\nstatic inline int dw_p31(int x);\n");
                if (desc == 0u)
                {
                    fprintf(fp, "static inline int dw_a(int x) { return dw_b(x + 1) + dw_g(x + 2); }\n"
                                "static inline int dw_b(int x) { return x * 3 + 23; }\n"
                                "static inline int dw_c(int x) { return dw_end(x + 5) + 17; }\n");
                    if (with_asm != 0u)
                    {
                        fprintf(fp, "#pragma GCC visibility push(hidden)\n");
                    }
                    fprintf(fp, "static inline int dw_f(int x) { return x * 5 + 7; }\n"
                                "static inline int dw_g(int x) { return x * 7 + 11; }\n");
                    if (with_asm != 0u)
                    {
                        fprintf(fp, "#pragma GCC visibility pop\n");
                    }
                    for (uint32_t k = 5u; k + 1u < n; k += 1u)
                    {
                        fprintf(fp, "static inline int dw_p%u(int x) { return x + %u; }\n", k, k * 13u + 1u);
                    }
                    fprintf(fp, "static inline int dw_end(int x) { return dw_p31(x) + 19; }\n");
                }
                else
                {
                    fprintf(fp, "static inline int dw_end(int x) { return dw_p31(x) + 19; }\n");
                    for (uint32_t k = 1u; k + 5u < n; k += 1u)
                    {
                        fprintf(fp, "static inline int dw_p%u(int x) { return x + %u; }\n", k, k * 11u + 3u);
                    }
                    if (with_asm != 0u)
                    {
                        fprintf(fp, "#pragma GCC visibility push(hidden)\n");
                    }
                    fprintf(fp, "static inline int dw_f(int x) { return x * 5 + 7; }\n"
                                "static inline int dw_g(int x) { return x * 7 + 11; }\n");
                    if (with_asm != 0u)
                    {
                        fprintf(fp, "#pragma GCC visibility pop\n");
                    }
                    fprintf(fp, "static inline int dw_a(int x) { return dw_end(x + 5) + 17; }\n"
                                "static inline int dw_b(int x) { return x * 3 + 23; }\n"
                                "static inline int dw_c(int x) { return dw_b(x + 1) + dw_g(x + 2); }\n");
                }
                fprintf(fp, "int dw_run(int seed) { return dw_a(seed) + dw_c(seed) + dw_f(seed); }\n");
                fclose(fp);
                wf_vl_differential(fx, label, wf_dr_at(fx, "%s", src_name), wf_dr_at(fx, "dw_main.c"), NULL, "-no-pie", NULL);
                const char* const o_single = wf_dr_at(fx, "dw_s_%u_%u_%u.o", n, desc, with_asm);
                const char* const o_tiled = wf_dr_at(fx, "dw_t_%u_%u_%u.o", n, desc, with_asm);
                if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-c", "-w", wf_dr_at(fx, "%s", src_name), "-o", o_single), label) &&
                    wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-c", "-w", "--tile-target", "256", wf_dr_at(fx, "%s", src_name), "-o", o_tiled), label))
                {
                    wf_vl_same_object(fx, label, o_single, o_tiled);
                    const char* const b_sym = with_asm != 0u ? "dw_b_lbl" : "dw_b";
                    if (with_asm != 0u)
                    {
                        wf_vl_need_symbols(fx, label, o_single, "dw_b_lbl:t dw_f_hid_lbl:t dw_g_hid_lbl:t");
                    }
                    if (desc == 0u)
                    {
                        wf_vl_need_text_order(fx, label, o_single, "dw_a", b_sym, "dw_c");
                    }
                    else
                    {
                        wf_vl_need_text_order(fx, label, o_single, "dw_c", b_sym, "dw_a");
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 10. Linkage across units
// ---------------------------------------------------------------------------

// Compiles the units NAME of a list, with .c added, in one batch in the directory DIR. OPTIONS and names are split at spaces.
static bool wf_vl_batch(WfFx* fx, const char* what, const char* dir, const char* options, const char* where, const char* const* names, uint32_t count, bool reverse)
{
    char text[8192];
    size_t n = (size_t)snprintf(text, sizeof(text), "-c -w '-I%s' %s", BUSTER_WF_VL_SOURCE(fx, "."), options);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, " '%s/%s.c'", where, names[reverse ? count - 1u - i : i]);
    }
    wf_dr_fresh(fx, dir);
    return wf_fx_need(fx, wf_dr_exec(fx, fx->cc, dir, NULL, NULL, text), what);
}

// The units' objects in DIR must be those in cold/.
static void wf_vl_same_as_cold(WfFx* fx, const char* dir, const char* cold, const char* const* names, uint32_t count)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        char what[256];
        snprintf(what, sizeof(what), "%s.c in %s", names[i], dir);
        wf_vl_same_object(fx, what, wf_dr_at(fx, "%s/%s.o", cold, names[i]), wf_dr_at(fx, "%s/%s.o", dir, names[i]));
    }
}

// always_inline.c's expanded functions leave no copy behind, those that stay calls do, and `always_inline` alone takes no
// external definition away (#5830).
static void wf_vl_always_inline(WfFx* fx)
{
    wf_vl_need_symbols(fx, "always_inline.c", BUSTER_WF_VL_SHARED("always_inline-wf.o"),
                       "r_sc:- u48:- vadd:- vsame:- vtwice:- between:- k_ptr:- k_level:- changes:t conditional:t vloadu:t "
                       "statics:t labels:t loops:t fact:t late:t by_address:t "
                       "ai_external:T ai_extern_inline:T");
}

// __VERSION__ makes its string where it expands, so a header that spells it is compiled alone and in a batch that restores the
// header (#5611): as defined, undefined and redefined by options, and redefined by a unit before and after the header. Both
// drivers' objects must be the cold ones, and the programs print the strings.
// A header that emits data isn't restored, so this one's string is in an inline function.
static void wf_vl_version(WfFx* fx)
{
#define BUSTER_WF_VL_VERSION_TEXT "4.2.1 Compatible Buster"
#define BUSTER_WF_VL_VERSION_MINE "#undef __VERSION__\n#define __VERSION__ \"mine\"\n"
    static const char header[] = "#pragma once\n#ifndef __VERSION__\n#define __VERSION__ \"absent\"\n#endif\n#define S1(x) #x\n#define S(x) S1(x)\n"
                                 "#define JOINED \"[\" __VERSION__ \"]\"\nint puts(const char *);\nstatic inline const char *in_header(void) { return \"h:\" __VERSION__; }\n";
    static const struct
    {
        const char* before;
        const char* after;
    } units[6] = { { "", "" }, { "", "" }, { "", "" }, { BUSTER_WF_VL_VERSION_MINE, "" }, { "", BUSTER_WF_VL_VERSION_MINE }, { "", "" } };
    static const struct
    {
        const char* option;
        const char* text;
    } modes[3] = { { "", BUSTER_WF_VL_VERSION_TEXT }, { "-U__VERSION__", "absent" }, { "-D__VERSION__=\"option\"", "option" } };
    static const char* const drivers[2] = { "", "--wf-opt -O2" };
    char text[2048], expected[2048];
    size_t n = 0u;
    wf_fx_need(fx, wf_write_text(wf_dr_at(fx, "version.h"), header) ? 0 : 1, "version.h");
    for (uint32_t u = 0u; u < 6u; u += 1u)
    {
        snprintf(text, sizeof(text), "%s#include \"version.h\"\n%svoid unit%u(void) { puts(in_header()); puts(JOINED); puts(S(__VERSION__)); }\n", units[u].before, units[u].after, u);
        wf_fx_need(fx, wf_write_text(wf_dr_at(fx, "v%u.c", u), text) ? 0 : 1, "v.c");
    }
    wf_fx_need(fx, wf_write_text(wf_dr_at(fx, "vmain.c"), "void unit0(void), unit1(void), unit2(void), unit3(void), unit4(void), unit5(void);\n"
                                                          "int main(void) { unit0(); unit1(); unit2(); unit3(); unit4(); unit5(); return 0; }\n") ? 0 : 1, "vmain.c");
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        for (uint32_t m = 0u; m < 3u; m += 1u)
        {
            char what[128];
            snprintf(what, sizeof(what), "__VERSION__ [%s %s]", drivers[d], modes[m].option);
            wf_dr_fresh(fx, "vbatch");
            bool ok = wf_dr_need(fx, what, fx->cc, "vbatch", "%s %s -c -w --demand-stats ../v0.c ../v1.c ../v2.c ../v3.c ../v4.c ../v5.c", drivers[d], modes[m].option);
            if (ok && d == 0u)
            {
                // --wf-opt reads its headers in full.
                wf_dr_need_waited(fx, fx->cc, what);
            }
            n = 0u;
            for (uint32_t u = 0u; u < 6u && ok; u += 1u)
            {
                const char* const in_header = u == 3u ? "mine" : modes[m].text;
                const char* const in_unit = u == 3u || u == 4u ? "mine" : modes[m].text;
                n += (size_t)snprintf(expected + n, sizeof(expected) - n, "h:%s\n[%s]\n\"%s\"\n", in_header, in_unit, in_unit);
                ok = wf_dr_need(fx, what, fx->cc, "", "%s %s -c -w v%u.c -o vcold.o", drivers[d], modes[m].option, u);
                wf_vl_same_object(fx, what, wf_dr_at(fx, "vcold.o"), wf_dr_at(fx, "vbatch/v%u.o", u));
            }
            if (ok && wf_dr_need(fx, what, fx->clang, "vbatch", "-w ../vmain.c v0.o v1.o v2.o v3.o v4.o v5.o -o program"))
            {
                wf_vl_prints(fx, what, wf_dr_at(fx, "vbatch/program"), expected);
            }
        }
    }
#undef BUSTER_WF_VL_VERSION_MINE
#undef BUSTER_WF_VL_VERSION_TEXT
}

// Reading an initializer twice leaves what reading it once does, and nothing for the next unit of a batch (#5851).
static void wf_vl_open_array(WfFx* fx)
{
    static const char* const names[] = { "open_array", "open_array_types", "static_lit" };
    const char* const sized = wf_dr_at(fx, "sized.o");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", "-DOA_SIZED", BUSTER_WF_VL_SOURCE(fx, "open_array_types.c"), "-o", sized), "open_array_types.c with sizes"))
    {
        wf_vl_same_object(fx, "open_array_types.c with sizes", BUSTER_WF_VL_SHARED("open_array_types-wf.o"), sized);
    }
    for (uint32_t reverse = 0u; reverse < 2u; reverse += 1u)
    {
        if (wf_vl_batch(fx, "open arrays in a batch", "batch", "", BUSTER_WF_VL_SOURCE(fx, "."), names, 3u, reverse != 0u))
        {
            for (uint32_t i = 0u; i < 3u; i += 1u)
            {
                wf_vl_same_object(fx, names[i], BUSTER_WF_VL_SHARED("%s-wf.o", names[i]), wf_dr_at(fx, "batch/%s.o", names[i]));
            }
        }
    }
}

// In a batch the second pp_runs_replay.h can replay the parent around the nested include (#5717).
static void wf_vl_pp_boundaries(WfFx* fx)
{
    static const char* const names[] = { "pp_runs", "pp_spill" };
    if (wf_vl_batch(fx, "macro names at header ends", "batch", "--no-demand", BUSTER_WF_VL_SOURCE(fx, "."), names, 2u, false))
    {
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            wf_vl_same_object(fx, names[i], BUSTER_WF_VL_SHARED("%s-wf.o", names[i]), wf_dr_at(fx, "batch/%s.o", names[i]));
        }
    }
    wf_vl_tile(fx, "pp_spill", wf_vl_unit_source(fx, "pp_spill"), NULL, 16u, BUSTER_WF_VL_SHARED("pp_spill-wf.o"));
}

static void wf_vl_static_linkage(WfFx* fx)
{
    static const char locals[] = "sl_plain:t sl_void:t sl_ext_def:t sl_ext_proto:t sl_called_early:t sl_fp_sig:t sl_kr:t sl_empty_proto:t sl_block_ext:t sl_block_shadow:t "
                                 "sl_sinl_live:t sl_plain_to_inl_live:t sl_used_on_proto:t sl_used_on_def:t sl_used_inl:t sl_ret_fp:t";
    wf_vl_need_symbols(fx, "unity.c", BUSTER_WF_VL_SHARED("unity-wf.o"), "un_b_kept:t un_b_kept_decl:t un_b_inh_live:t un_b_inh_ext_live:t un_b_inh_dead:- un_b_inh_ext_dead:-");
    wf_vl_need_symbols(fx, "static_linkage.c, clang's", BUSTER_WF_VL_SHARED("static_linkage-clang.o"), locals);
    wf_vl_need_symbols(fx, "static_linkage.c", BUSTER_WF_VL_SHARED("static_linkage-wf.o"), locals);
    wf_vl_need_symbols(fx, "static_linkage.c", BUSTER_WF_VL_SHARED("static_linkage-wf.o"),
                       "sl_obj_ext:d sl_gnu_inl:T sl_plain_global:T sl_check_int:T sl_check_fp:T sl_sinl_dead:- sl_plain_to_inl_dead:-");
    // Multi-TU link, and units of a batch that leave each other alone, with headers on demand and in full (#5394).
    static const char* const names[4] = { "sl_iso_1", "sl_iso_2", "sl_iso_3", "sl_iso_4" };
    char where[BUSTER_WF_FX_PATH], include[BUSTER_WF_FX_PATH + 2];
    snprintf(where, sizeof(where), "%s", BUSTER_WF_VL_SOURCE(fx, "extra"));
    snprintf(include, sizeof(include), "-I%s", BUSTER_WF_VL_SOURCE(fx, "."));
    wf_dr_mkdir(fx, "cold");
    wf_dr_mkdir(fx, "clang");
    bool ok = wf_vl_batch(fx, "sl_iso, a batch", "demand", "", where, names, 4u, false) && wf_vl_batch(fx, "sl_iso, a batch with headers in full", "full", "--no-demand", where, names, 4u, false);
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        ok = wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", include, BUSTER_WF_VL_SOURCE(fx, "extra/%s.c", names[i]), "-o", wf_dr_at(fx, "cold/%s.o", names[i])), names[i]) && ok;
        ok = wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-w", "-c", include, BUSTER_WF_VL_SOURCE(fx, "extra/%s.c", names[i]), "-o", wf_dr_at(fx, "clang/%s.o", names[i])), names[i]) && ok;
    }
    if (ok)
    {
        wf_vl_same_as_cold(fx, "demand", "cold", names, 4u);
        wf_vl_same_as_cold(fx, "full", "cold", names, 4u);
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            wf_vl_need_symbols(fx, names[i], wf_dr_at(fx, "demand/%s.o", names[i]), "slh_plain:t slh_extern:t slh_inl_live:t slh_kept:t slh_inl_dead:-");
        }
        wf_vl_need_symbols(fx, names[0], wf_dr_at(fx, "demand/sl_iso_1.o"), "sl_warm_iso:t");
        wf_vl_need_symbols(fx, names[3], wf_dr_at(fx, "demand/sl_iso_4.o"), "sl_warm_iso:T slh_plain:T");
        if (wf_dr_need(fx, "sl_iso_main.c", fx->clang, "", "-w -c '%s/sl_iso_main.c' -o main.o", where) &&
            wf_dr_need(fx, "linking clang's sl_iso", fx->clang, "", "main.o clang/sl_iso_1.o clang/sl_iso_2.o clang/sl_iso_3.o clang/sl_iso_4.o -o want") &&
            wf_dr_need(fx, "linking sl_iso", fx->clang, "", "main.o demand/sl_iso_1.o demand/sl_iso_2.o demand/sl_iso_3.o demand/sl_iso_4.o -o got"))
        {
            wf_vl_same_programs(fx, "sl_iso", wf_dr_at(fx, "want"), wf_dr_at(fx, "got"), NULL, NULL);
        }
    }
}

// A name of LENGTH characters that starts with PREFIX, which may be a `#define`, and ends in LAST.
static void wf_vl_long_name(FILE* fp, const char* prefix, uint32_t length, char last)
{
    const size_t name = strlen(prefix) - (strrchr(prefix, ' ') != NULL ? (size_t)(strrchr(prefix, ' ') + 1 - prefix) : 0u);
    fputs(prefix, fp);
    wf_vl_repeat(fp, "n", length - (uint32_t)name - 1u);
    fputc(last, fp);
}

// Names of 65,535 characters, the most that an identifier may have (#5971): two each of objects, static objects and macros that
// differ in the last one only, written in the source and in a header that every unit includes twice, with a guard as long. A
// unit alone, in a batch, in one with headers in full and in reverse gives one object. clang compiles the harness, so
// the program links and prints the right values only if the symbols' names are whole.
static void wf_vl_long_names(WfFx* fx)
{
    enum
    {
        BUSTER_WF_VL_LONGEST = 65535,
    };
    static const char* const names[3] = { "long_a", "long_b", "long_c" };
    static const char* const files[5] = { "long_a.c", "long_b.c", "long_c.c", "long.h", "long_main.c" };
    char where[BUSTER_WF_FX_PATH];
    snprintf(where, sizeof(where), "%s", wf_dr_at(fx, "long"));
    wf_dr_mkdir(fx, "long");
    wf_dr_mkdir(fx, "cold");
    wf_dr_mkdir(fx, "clang");
    bool ok = true;
    for (uint32_t file = 0u; file < 5u && ok; file += 1u)
    {
        FILE* const fp = fopen(wf_dr_at(fx, "long/%s", files[file]), "wb");
        ok = wf_fx_need(fx, fp != NULL ? 0 : 1, "writing a unit of long names");
        for (uint32_t pair = 0u; pair < 2u && ok; pair += 1u)
        {
            const char last = pair == 0u ? 'x' : 'y';
            if (file == 3u)
            {
                wf_vl_long_name(fp, pair == 0u ? "#ifndef G" : "#define G", BUSTER_WF_VL_LONGEST, 'x');
                wf_vl_long_name(fp, "\n#define M", BUSTER_WF_VL_LONGEST, last);
                fprintf(fp, " %u\nstatic int ", 5u + pair);
                wf_vl_long_name(fp, "s", BUSTER_WF_VL_LONGEST, last);
                fprintf(fp, " = %u;\n", 7u + pair);
            }
            else
            {
                fputs(file == 0u ? "int " : "extern int ", fp);
                wf_vl_long_name(fp, "e", BUSTER_WF_VL_LONGEST, last);
                fprintf(fp, file == 0u ? " = %u;\n" : ";\n", 1u + pair);
            }
        }
        if (ok && file == 3u)
        {
            // `#` of 6,000 characters, too.
            fputs("#define TEXT(...) #__VA_ARGS__\nstatic const char text[] = TEXT(", fp);
            for (uint32_t i = 0u; i < 4u; i += 1u)
            {
                fputs(" \"", fp);
                wf_vl_repeat(fp, "q", 1500u);
                fputs("\"", fp);
            }
            fputs(");\n#endif\n", fp);
        }
        else if (ok)
        {
            // Each name twice, so that the second is looked up.
            static const char* const starts[3] = { "e", "s", "M" };
            fprintf(fp, file < 3u ? "#include \"long.h\"\n#include \"long.h\"\nint f%u(int i)\n{\n    return i == 99 ? %u" : "int printf(const char*, ...);\nint f0(int), f1(int), f2(int);\nint main(void)\n{\n    printf(\"%%d %%d", file, file);
            for (uint32_t use = 0u; use < 12u && file < 3u; use += 1u)
            {
                fprintf(fp, " : i == %u ? ", use);
                wf_vl_long_name(fp, starts[use % 6u / 2u], BUSTER_WF_VL_LONGEST, use % 2u == 0u ? 'x' : 'y');
            }
            if (file < 3u)
            {
                fputs(" : (int)sizeof(text) + text[5000];\n}\n", fp);
            }
            else
            {
                fputs("\\n\", ", fp);
                wf_vl_long_name(fp, "e", BUSTER_WF_VL_LONGEST, 'x');
                fputs(", ", fp);
                wf_vl_long_name(fp, "e", BUSTER_WF_VL_LONGEST, 'y');
                fputs(");\n    for (int i = 0; i < 13; i++) printf(\"%d%d%d \", f0(i), f1(i), f2(i));\n    return 0;\n}\n", fp);
            }
        }
        if (fp != NULL)
        {
            fclose(fp);
        }
    }
    ok = ok && wf_vl_batch(fx, "long names, a batch", "demand", "", where, names, 3u, false) &&
         wf_vl_batch(fx, "long names, a batch in reverse", "rev", "", where, names, 3u, true) &&
         wf_vl_batch(fx, "long names, a batch with headers in full", "full", "--no-demand", where, names, 3u, false);
    for (uint32_t i = 0u; i < 3u && ok; i += 1u)
    {
        ok = wf_dr_need(fx, names[i], fx->cc, "", "-w -c long/%s.c -o cold/%s.o", names[i], names[i]) &&
             wf_dr_need(fx, names[i], fx->clang, "", "-w -c long/%s.c -o clang/%s.o", names[i], names[i]);
    }
    if (ok)
    {
        wf_vl_same_as_cold(fx, "demand", "cold", names, 3u);
        wf_vl_same_as_cold(fx, "rev", "cold", names, 3u);
        wf_vl_same_as_cold(fx, "full", "cold", names, 3u);
        if (wf_dr_need(fx, "long_main.c", fx->clang, "", "-w -c long/long_main.c -o main.o") &&
            wf_dr_need(fx, "linking clang's long names", fx->clang, "", "main.o clang/long_a.o clang/long_b.o clang/long_c.o -o want") &&
            wf_dr_need(fx, "linking long names", fx->clang, "", "main.o demand/long_a.o demand/long_b.o demand/long_c.o -o got"))
        {
            wf_vl_same_programs(fx, "long names", wf_dr_at(fx, "want"), wf_dr_at(fx, "got"),
                                "1 2\n111 222 777 888 555 666 111 222 777 888 555 666 612561256125 ", NULL);
        }
    }
    // One character more, from the source and from `##`, which doubles 16 characters twelve times.
    FILE* const fp = fopen(wf_dr_at(fx, "too_long.c"), "wb");
    if (wf_fx_need(fx, fp != NULL ? 0 : 1, "writing too_long.c"))
    {
        fputs("#define P_(a, b) a##b\n#define P(a, b) P_(a, b)\n#define A4 a123456789abcdef\n", fp);
        for (uint32_t i = 5u; i < 17u; i += 1u)
        {
            fprintf(fp, "#define A%u P(A%u, A%u)\n", i, i - 1u, i - 1u);
        }
        fputs("#ifdef PASTED\nint A16 = 1;\n#else\n", fp);
        wf_vl_long_name(fp, "int a", BUSTER_WF_VL_LONGEST + 1u, 'x');
        fputs(" = 1;\n#endif\n", fp);
        fclose(fp);
        static const char* const options[2] = { "-UPASTED", "-DPASTED" };
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            wf_vl_clang(fx, "a name of 65,536 characters", wf_dr_at(fx, "too_long.c"), options[i], true);
            wf_vl_refuse(fx, "a name of 65,536 characters", wf_dr_at(fx, "too_long.c"), options[i], NULL, "more than 65535 characters", NULL, 0u);
        }
    }
}

// C99 6.7.4p7 inline definitions in ordinary multi-TU fixtures (#5605).
static void wf_vl_inline_linkage(WfFx* fx)
{
    static const char* const names[4] = { "inline_linkage_a", "inline_linkage_b", "inline_linkage_c", "inline_linkage_d" };
    static const char* const kinds[3] = { "cold", "clang", "opt" };
    static const char* const symbols[4] = {
        "il_provider:T il_twice:T il_plus_seven:T il_zero:T il_plain_extern:T il_unused_ext:- il_extern_here:-",
        "il_extern_here_caller:T il_extern_here:T il_twice:U il_plus_seven:U il_zero:U il_plain_extern:U il_unused_ext:-",
        "il_caller:T il_twice:U il_plus_seven:U il_zero:U il_extern_here:U il_plain_extern:U il_unused_ext:-",
        "il_direct:T il_predecl:T il_direct_caller:T",
    };
    // The programs: which build each of the four units comes from.
    static const struct
    {
        const char* name;
        const char* units[4];
    } links[5] = {
        { "want", { "clang", "clang", "clang", "clang" } },
        { "wf", { "cold", "cold", "cold", "cold" } },
        { "all_opt", { "opt", "opt", "opt", "opt" } },
        { "wf_caller", { "clang", "clang", "cold", "clang" } },
        { "clang_caller", { "cold", "cold", "clang", "cold" } },
    };
    char where[BUSTER_WF_FX_PATH], include[BUSTER_WF_FX_PATH + 2];
    snprintf(where, sizeof(where), "%s", BUSTER_WF_VL_SOURCE(fx, "."));
    snprintf(include, sizeof(include), "-I%s", where);
    bool ok = wf_dr_need(fx, "inline_linkage_main.c", fx->clang, "", "-std=c99 -w -c '%s/inline_linkage_main.c' -o main.o", where);
    // inline_linkage_only.c calls a pure inline definition, which no program links without an external one.
    for (uint32_t k = 0u; k < 3u; k += 1u)
    {
        const char* const options[3] = { "-std=c99", "-std=c99 -O0", "--wf-opt -O2 -std=c99" };
        wf_dr_mkdir(fx, kinds[k]);
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            ok = wf_dr_need(fx, names[i], k == 1u ? fx->clang : fx->cc, "", "%s -c -w '%s' '%s/%s.c' -o %s/%s.o", options[k], include, where, names[i], kinds[k], names[i]) && ok;
            wf_vl_need_symbols(fx, names[i], wf_dr_at(fx, "%s/%s.o", kinds[k], names[i]), symbols[i]);
            // The optimizer takes a small static function's body (#6090). An inline definition alone stays a call of the external function.
            wf_vl_need_symbols(fx, names[i], wf_dr_at(fx, "%s/%s.o", kinds[k], names[i]), k == 2u || i == 3u ? "il_static_local:-" : "il_static_local:t");
        }
        if (wf_dr_need(fx, "inline_linkage_only.c", k == 1u ? fx->clang : fx->cc, "", "%s -c -w '%s' '%s/extra/inline_linkage_only.c' -o only.o", options[k], include, where))
        {
            wf_vl_need_symbols(fx, "inline_linkage_only.c", wf_dr_at(fx, "only.o"), "il_twice:U");
            if (!wf_fx_exited_refusing(wf_dr_run(fx, fx->clang, "", "only.o -o only")))
            {
                wf_fx_fail(fx, "inline_linkage: a pure inline definition (%s) links without an external one", kinds[k]);
            }
        }
    }
    for (uint32_t l = 0u; l < 5u && ok; l += 1u)
    {
        const char* const* const from = links[l].units;
        if (wf_dr_need(fx, links[l].name, fx->clang, "", "main.o %s/inline_linkage_a.o %s/inline_linkage_b.o %s/inline_linkage_c.o %s/inline_linkage_d.o -o %s", from[0], from[1], from[2], from[3], links[l].name) &&
            l > 0u)
        {
            wf_vl_same_programs(fx, links[l].name, wf_dr_at(fx, "want"), wf_dr_at(fx, "%s", links[l].name), NULL, NULL);
        }
    }
    if (ok)
    {
        if (wf_vl_batch(fx, "inline_linkage, a batch", "batch", "-std=c99", where, names, 4u, false))
        {
            wf_vl_same_as_cold(fx, "batch", "cold", names, 4u);
        }
        if (wf_vl_batch(fx, "inline_linkage, a batch in reverse", "rev", "-std=c99", where, names, 4u, true))
        {
            wf_vl_same_as_cold(fx, "rev", "cold", names, 4u);
        }
        if (wf_vl_batch(fx, "inline_linkage, a batch with headers in full", "full", "-std=c99 --no-demand", where, names, 4u, false))
        {
            wf_vl_same_as_cold(fx, "full", "cold", names, 4u);
        }
        if (wf_vl_batch(fx, "inline_linkage, a batch with --wf-opt", "optbatch", "--wf-opt -O2 -std=c99", where, names, 4u, false))
        {
            wf_vl_same_as_cold(fx, "optbatch", "opt", names, 4u);
        }
        for (uint32_t t = 0u; t < BUSTER_WF_VL_TILES; t += 1u)
        {
            for (uint32_t i = 0u; i < 4u; i += 1u)
            {
                wf_vl_tile(fx, names[i], BUSTER_WF_VL_SOURCE(fx, "%s.c", names[i]), "-std=c99", BUSTER_WF_VL_FIRST_TILE + t, wf_dr_at(fx, "cold/%s.o", names[i]));
            }
        }
    }
}

// The same with always_inline, where a direct call never needs an external definition (#6080).
static void wf_vl_always_linkage(WfFx* fx)
{
    static const char* const units[2] = { "always_linkage_a", "always_linkage_b" };
    static const char* const kinds[3] = { "clang", "cold", "opt" };
    static const char* const options[3] = { "-std=gnu17", "-std=gnu17", "--wf-opt -O2 -std=gnu17" };
    static const char* const symbols[2] = {
        "al_calls_a:T al_pointer_a:T al_before:T al_after:T al_later:T al_address:U al_only:- al_declared:- al_unused:-",
        "al_calls_b:T al_pointer_b:T al_address:T al_later:U al_only:- al_declared:- al_unused:-",
    };
    char where[BUSTER_WF_FX_PATH];
    snprintf(where, sizeof(where), "%s", BUSTER_WF_VL_SOURCE(fx, "."));
    bool ok = wf_dr_need(fx, "always_linkage_main.c", fx->clang, "", "-w -c '%s/always_linkage_main.c' -o main.o", where);
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        const uint32_t k = i / 2u;
        const char* const unit = units[i % 2u];
        wf_dr_mkdir(fx, kinds[k]);
        ok = wf_dr_need(fx, unit, k == 0u ? fx->clang : fx->cc, "", "%s -w -c '%s/%s.c' -o %s/%s.o", options[k], where, unit, kinds[k], unit) && ok;
        wf_vl_need_symbols(fx, unit, wf_dr_at(fx, "%s/%s.o", kinds[k], unit), symbols[i % 2u]);
    }
    for (uint32_t pairing = 0u; pairing < 9u && ok; pairing += 1u)
    {
        char name[64];
        snprintf(name, sizeof(name), "always_linkage_%s_%s", kinds[pairing / 3u], kinds[pairing % 3u]);
        if (wf_dr_need(fx, name, fx->clang, "", "main.o %s/always_linkage_a.o %s/always_linkage_b.o -o %s", kinds[pairing / 3u], kinds[pairing % 3u], name) && pairing > 0u)
        {
            wf_vl_same_programs(fx, name, wf_dr_at(fx, "always_linkage_clang_clang"), wf_dr_at(fx, "%s", name), NULL, NULL);
        }
    }
    for (uint32_t t = 0u; t < BUSTER_WF_VL_TILES && ok; t += 1u)
    {
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            wf_vl_tile(fx, units[i], BUSTER_WF_VL_SOURCE(fx, "%s.c", units[i]), "-std=gnu17", BUSTER_WF_VL_FIRST_TILE + t, wf_dr_at(fx, "cold/%s.o", units[i]));
        }
    }
}

// Long double literals in a shared header survive header recording/replay in one batch and match cold compiles (#5559).
static void wf_vl_long_double_header(WfFx* fx)
{
    static const char* const names[2] = { "ld_hdr_a", "ld_hdr_b" };
    char where[BUSTER_WF_FX_PATH];
    snprintf(where, sizeof(where), "%s", BUSTER_WF_VL_SOURCE(fx, "extra"));
    wf_dr_mkdir(fx, "cold");
    wf_dr_mkdir(fx, "clang");
    bool ok = wf_vl_batch(fx, "ld_hdr, a batch", "batch", "", where, names, 2u, false) && wf_dr_need(fx, "ld_hdr_main.c", fx->clang, "", "-w -c '%s/ld_hdr_main.c' -o main.o", where);
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        ok = wf_dr_need(fx, names[i], fx->cc, "", "-c -w '%s/%s.c' -o cold/%s.o", where, names[i], names[i]) && ok;
        ok = wf_dr_need(fx, names[i], fx->clang, "", "-O0 -c -w '%s/%s.c' -o clang/%s.o", where, names[i], names[i]) && ok;
    }
    if (ok)
    {
        wf_vl_same_as_cold(fx, "batch", "cold", names, 2u);
        if (wf_dr_need(fx, "linking clang's ld_hdr", fx->clang, "", "-pthread main.o clang/ld_hdr_a.o clang/ld_hdr_b.o -o want") &&
            wf_dr_need(fx, "linking ld_hdr", fx->clang, "", "-pthread main.o batch/ld_hdr_a.o batch/ld_hdr_b.o -o got"))
        {
            wf_vl_same_programs(fx, "ld_hdr", wf_dr_at(fx, "want"), wf_dr_at(fx, "got"), NULL, NULL);
        }
    }
}

// ---------------------------------------------------------------------------
// 11. Both sides of a call
// ---------------------------------------------------------------------------

// The caller and callee sides of calls, NAME_callee.c and NAME_caller.c. Each side is built by wavefront, clang at -O0 and -O2 and,
// where installed, gcc at -O0 and -O2; every pairing of a callee build with a caller build must print what clang -O0 with
// clang -O0 prints. Both files are checked at every tile target too. -std=c17 keeps their unprototyped declarations (gcc 15's
// default is C23, where () declares no parameters). -march=x86-64 is wavefront's target: Ubuntu 26.04's amd64v3 gcc has AVX2 by
// default and passes a 32-byte vector in a register. FLAGS, at most one, goes to every compilation, and
// takes -std=c17's place at the tile targets; WITH_GCC is false for calls that gcc makes in another way than clang.
static void wf_vl_pairs_with(WfFx* fx, const char* name, const char* flags, bool with_gcc)
{
    static const char* const sides[2] = { "callee", "caller" };
    static const char* const builds[5] = { "clang-O0", "wf", "clang-O2", "gcc-O0", "gcc-O2" };
    const uint32_t count = !with_gcc || wf_dr_run(fx, "gcc", "", "--version") == 127 ? 3u : 5u;
    char where[BUSTER_WF_FX_PATH];
    snprintf(where, sizeof(where), "%s", BUSTER_WF_VL_SOURCE(fx, "%s", name));
    if (with_gcc && count == 3u)
    {
        printf("gcc is not installed: %s is paired without it\n", name);
    }
    bool ok = wf_dr_need(fx, name, fx->clang, "", "-std=c17 -w %s -c '%s_main.c' -o main.o", flags, where);
    for (uint32_t b = 0u; b < count * 2u; b += 1u)
    {
        const char* const build = builds[b / 2u];
        const char* const program = b / 2u == 1u ? fx->cc : b / 2u >= 3u ? "gcc" : fx->clang;
        ok = wf_dr_need(fx, name, program, "", "-std=c17 -w %s %s -c '%s_%s.c' -o %s-%s.o", flags, b / 2u == 1u ? "" : wf_vl_path("-march=x86-64 %s", strchr(build, '-')), where, sides[b % 2u], sides[b % 2u], build) && ok;
    }
    for (uint32_t p = 0u; p < count * count && ok; p += 1u)
    {
        const char* const callee = builds[p / count];
        const char* const caller = builds[p % count];
        char what[256];
        snprintf(what, sizeof(what), "%s: callee %s with caller %s", name, callee, caller);
        // The first pairing is the reference.
        if (wf_dr_need(fx, what, fx->clang, "", "main.o callee-%s.o caller-%s.o -o %s", callee, caller, p == 0u ? "want" : "got") && p > 0u)
        {
            wf_vl_same_programs(fx, what, wf_dr_at(fx, "want"), wf_dr_at(fx, "got"), NULL, NULL);
        }
    }
    for (uint32_t t = 0u; t < BUSTER_WF_VL_TILES * 2u && ok; t += 1u)
    {
        char what[256];
        snprintf(what, sizeof(what), "%s_%s.c", name, sides[t % 2u]);
        wf_vl_tile(fx, what, BUSTER_WF_VL_SOURCE(fx, "%s", what), flags[0] != '\0' ? flags : "-std=c17", BUSTER_WF_VL_FIRST_TILE + t / 2u, wf_dr_at(fx, "%s-wf.o", sides[t % 2u]));
    }
}

static void wf_vl_pairs(WfFx* fx, const char* name)
{
    wf_vl_pairs_with(fx, name, "", true);
}

static void wf_vl_variadic_long_double(WfFx* fx)
{
    wf_vl_pairs(fx, "variadic_long_double");
}

static void wf_vl_aligned_arguments(WfFx* fx)
{
    wf_vl_pairs(fx, "aligned_args");
}

static void wf_vl_double_vectors(WfFx* fx)
{
    wf_vl_pairs(fx, "double_vector");
    wf_vl_pairs_with(fx, "double_vector", "-DDV_BARE_RETURN", false);
}

static void wf_vl_aligned_results(WfFx* fx)
{
    wf_vl_pairs(fx, "aligned_results");
}

static void wf_vl_target_vec_abi(WfFx* fx)
{
    wf_vl_pairs(fx, "target_vec_abi");
    wf_vl_pairs_with(fx, "target_vec_abi", "-DTVA_WIDE_ARGS", false);
}

static void wf_vl_prototype_declarators(WfFx* fx)
{
    wf_vl_pairs(fx, "proto_declarator");
}

static void wf_vl_old_declarators(WfFx* fx)
{
    wf_vl_pairs(fx, "kr_declarator");
    wf_vl_tile(fx, "krd_pick", BUSTER_WF_VL_SOURCE(fx, "kr_declarator_callee.c"), "-std=c17", 135u, wf_dr_at(fx, "callee-wf.o"));

    // The small reproducer at 26 and the same cut at the default target (#6486).
    wf_dr_write(fx, "call_factory.c", "int use(void); int main(void) { return use() != 42; }\n");
    const uint32_t callers = wf_dr_run(fx, "gcc", "", "--version") == 127 ? 1u : 2u;
    for (uint32_t pad = 0u; pad < 2u; pad += 1u)
    {
        FILE* const file = fopen(wf_dr_at(fx, "factory.c"), "wb");
        if (wf_fx_need(fx, file != NULL ? 0 : 1, "writing factory.c"))
        {
            for (uint32_t i = 0u; i < pad * 16376u; i += 1u)
            {
                fputs("int tentative;\n", file);
            }
            fputs("static int g(int n) { return n; }\n", file);
            fprintf(file, "int (*factory(k))(int) char k;%*s{ return k ? g : 0; }\n", pad != 0u ? 128 : 1, "");
            fputs("int use(void) { return factory(1)(42); }\n", file);
            fclose(file);
            if (wf_dr_need(fx, "factory", fx->cc, "", "-std=c17 -w -c factory.c -o factory.o"))
            {
                wf_vl_tile(fx, "factory", wf_dr_at(fx, "factory.c"), "-std=c17", pad != 0u ? 131072u : 26u, wf_dr_at(fx, "factory.o"));
                const char* const cut = pad != 0u ? "factory.o" : "tile.o";
                for (uint32_t c = 0u; c < callers; c += 1u)
                {
                    const char* const cc = c == 0u ? fx->clang : "gcc";
                    if (wf_dr_need(fx, "factory caller", cc, "", "-std=c17 call_factory.c %s -o call_factory", cut))
                    {
                        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, wf_dr_at(fx, "call_factory")), "factory must return 42");
                    }
                }
            }
        }
    }

    // Nested function pointer parameters put the last declarations more than
    // 1,024 tokens from the head. Every cut must give the uncut object (#5859, #6486).
    FILE* const fp = fopen(wf_dr_at(fx, "long.c"), "wb");
    if (wf_fx_need(fx, fp != NULL ? 0 : 1, "writing long.c"))
    {
        fputs("int before;\nint krd_long(", fp);
        for (uint32_t i = 0u; i < 60u; i += 1u)
        {
            fprintf(fp, "%sf%u", i != 0u ? ", " : "", i);
        }
        fputs(")\n", fp);
        for (uint32_t i = 0u; i < 60u; i += 1u)
        {
            fprintf(fp, "int (*f%u)(int, int*, int (*)(int, int*));\n", i);
        }
        fputs("{ return f59(1, 0, 0) * 10 + (*f0)(2, 0, 0); }\n", fp);
        fclose(fp);
        wf_vl_clang(fx, "a long declaration list", wf_dr_at(fx, "long.c"), "-std=c17", true);
        if (wf_dr_need(fx, "a long declaration list", fx->cc, "", "-std=c17 -w -c long.c -o long.o"))
        {
            for (uint32_t t = 100u; t <= 1500u; t += 10u)
            {
                wf_vl_tile(fx, "a long declaration list", wf_dr_at(fx, "long.c"), "-std=c17", t, wf_dr_at(fx, "long.o"));
            }
        }
    }
}

// `register` far before the label of a file-scope object (#5901). A tile ends behind a whole declaration alone, so at every tile
// target the specifiers are still there when the label is read; also where an initializer goes over many tiles.
static void wf_vl_far_register(WfFx* fx)
{
    static const char* const heads[2] = { "register struct __attribute__((packed)) T { ", "register unsigned long sp[] __asm__(\"rsp\") = { " };
    static const char* const tails[2] = { "} *sp __asm__(\"rsp\");\n", "};\n" };
    static const char* const targets[8] = { "16", "17", "64", "100", "256", "1000", "4096", "49152" };
    for (uint32_t form = 0u; form < 2u; form += 1u)
    {
        FILE* const fp = fopen(wf_dr_at(fx, "far.c"), "wb");
        if (wf_fx_need(fx, fp != NULL ? 0 : 1, "writing far.c"))
        {
            fprintf(fp, "int before(register int x) { return x; }\n%s", heads[form]);
            for (uint32_t i = 0u; i < (form == 0u ? 400u : 60000u); i += 1u)
            {
                fprintf(fp, form == 0u ? "int m%u; " : "%u, ", i);
            }
            fputs(tails[form], fp);
            fclose(fp);
            for (uint32_t t = 0u; t < BUSTER_WF_FX_COUNT(targets); t += 1u)
            {
                const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "--tile-target", targets[t], "-c", "-w", wf_dr_at(fx, "far.c"), "-o", wf_dr_at(fx, "far.o"));
                if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, "'sp' is a register variable at file scope"))
                {
                    wf_fx_fail(fx, "a register variable far before its label, form %u: not refused at tile target %s (exit %d)", form, targets[t], rc);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 12. Relocations
// ---------------------------------------------------------------------------

// Whether the object has a relocation of the type in SECTION against SYMBOL.
static bool wf_vl_relocated(const WfFxLines* relocations, const char* section, uint32_t type, const char* symbol)
{
    char line[512];
    snprintf(line, sizeof(line), "%s %u %s", section, type, symbol);
    return wf_vl_holds_line(relocations, line);
}

static void wf_vl_relocations(WfFx* fx)
{
    static const char* const folded[9] = { "st_bwd", "st_bwd_2", "st_bwd_8", "st_fwd", "st_inl", "st_addr_target", "st_aliased", "st_even", "st_odd" };
    static const struct
    {
        const char* section;
        uint32_t type;
        const char* symbol;
    } kept[9] = {
        { ".rela.text", R_X86_64_PLT32, "glob_same_tu" }, { ".rela.text", R_X86_64_PLT32, "weak_same_tu" }, { ".rela.text", R_X86_64_PLT32, "weak_alias_fn" },
        { ".rela.text", R_X86_64_PLT32, "ext_fn" },       { ".rela.text", R_X86_64_PC32, "glob_same_tu" },  { ".rela.text", R_X86_64_PC32, "st_data" },
        { ".rela.text", R_X86_64_PC32, "st_bss" },        { ".rela.data", R_X86_64_64, "st_bwd" },          { ".rela.data", R_X86_64_64, "st_fwd" },
    };
    WfFxLines lines = wf_fx_view(BUSTER_WF_VL_SHARED("fold_reloc-wf.o"), WF_FX_RELOCATIONS);
    wf_fx_need(fx, lines.ok ? 0 : 1, "reading fold_reloc.c's relocations");
    for (uint32_t i = 0u; i < 9u; i += 1u)
    {
        if (!wf_vl_relocated(&lines, kept[i].section, kept[i].type, kept[i].symbol))
        {
            wf_fx_fail(fx, "fold_reloc: %s has no relocation of type %u against %s", kept[i].section, kept[i].type, kept[i].symbol);
        }
        for (uint32_t type = 0u; type < 64u; type += 1u)
        {
            if (wf_vl_relocated(&lines, ".rela.text", type, folded[i]))
            {
                wf_fx_fail(fx, "fold_reloc: .rela.text still holds a relocation of type %u against the local %s", type, folded[i]);
            }
        }
    }
    wf_fx_free(&lines);
    if (wf_vl_compiles(fx, "fold_zero.c", NULL, "zero.o"))
    {
        lines = wf_fx_view(wf_dr_at(fx, "zero.o"), WF_FX_RELOCATIONS);
        for (uint32_t i = 0u; i < lines.count; i += 1u)
        {
            if (wf_vl_matches(lines.line[i], "^\\.rela\\.text (2|4) "))
            {
                wf_fx_fail(fx, "fold_zero.c, whose calls are all to static functions, has a relocation: %s", lines.line[i]);
            }
        }
        wf_fx_need(fx, lines.ok ? 0 : 1, "reading fold_zero.c's relocations");
        wf_fx_free(&lines);
    }
    // A thread-local object's address constants are relocations against .tdata, and none against .data (#5850), also in a
    // batch whose earlier unit had some.
    if (wf_dr_need(fx, "tls_rela.c and tls_none.c", fx->cc, "", "-c -w '%s/tls_rela.c' '%s/tls_none.c'", BUSTER_WF_VL_SOURCE(fx, "extra"), BUSTER_WF_VL_SOURCE(fx, "extra")))
    {
        lines = wf_fx_view(wf_dr_at(fx, "tls_rela.o"), WF_FX_RELOCATIONS);
        WfFxLines none = wf_fx_view(wf_dr_at(fx, "tls_none.o"), WF_FX_RELOCATIONS);
        uint32_t tdata = 0u;
        for (uint32_t i = 0u; i < lines.count; i += 1u)
        {
            tdata += strncmp(lines.line[i], ".rela.tdata ", 12u) == 0 ? 1u : 0u;
        }
        // Its one relocation, besides the line of the section itself.
        if (!lines.ok || !none.ok || tdata != 1u || wf_vl_holds_line(&lines, ".rela.data") || wf_vl_holds_line(&none, ".rela.data") || wf_vl_holds_line(&none, ".rela.tdata"))
        {
            wf_fx_fail(fx, "tls_addr: a thread-local object's relocation is not in .rela.tdata alone");
        }
        wf_fx_free(&lines);
        wf_fx_free(&none);
    }
    static const char* const tls[2] = { "tls_addr", "tls_label" };
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        if (wf_dr_need(fx, tls[i], fx->cc, "", "--wf-opt -O2 -c -w '%s' -o opt.o", BUSTER_WF_VL_SOURCE(fx, "%s.c", tls[i])) &&
            wf_dr_need(fx, tls[i], fx->clang, "", "-pthread '%s' opt.o -o got", BUSTER_WF_VL_SHARED("%s-main.o", tls[i])) &&
            wf_dr_need(fx, tls[i], fx->clang, "", "-pthread '%s' '%s' -o want", BUSTER_WF_VL_SHARED("%s-main.o", tls[i]), BUSTER_WF_VL_SHARED("%s-clang.o", tls[i])))
        {
            wf_vl_same_programs(fx, "tls_addr and tls_label with --wf-opt", wf_dr_at(fx, "want"), wf_dr_at(fx, "got"), NULL, NULL);
        }
    }
}

// GNU label differences (#5857), described at label_diff.c: no relocation for a difference, and a batch's objects are the cold ones.
static void wf_vl_label_differences(WfFx* fx)
{
    static const char* const names[3] = { "ld_norel", "label_diff", "ld_mix" };
    wf_dr_mkdir(fx, "cold");
    wf_dr_mkdir(fx, "src");
    bool ok = true;
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        const char* const src = i == 1u ? BUSTER_WF_VL_SOURCE(fx, "label_diff.c") : BUSTER_WF_VL_SOURCE(fx, "extra/%s.c", names[i]);
        ok = wf_fx_need(fx, wf_copy_file(src, wf_dr_at(fx, "src/%s.c", names[i])) ? 0 : 1, "copying a unit") && ok;
        ok = wf_dr_need(fx, names[i], fx->cc, "", "-c -w src/%s.c -o cold/%s.o", names[i], names[i]) && ok;
    }
    if (ok && wf_vl_batch(fx, "label_diff, a batch", "batch", "", wf_dr_at(fx, "src"), names, 3u, false))
    {
        wf_vl_same_as_cold(fx, "batch", "cold", names, 3u);
        WfFxLines none = wf_fx_view(wf_dr_at(fx, "cold/ld_norel.o"), WF_FX_RELOCATIONS);
        WfFxLines mix = wf_fx_view(wf_dr_at(fx, "cold/ld_mix.o"), WF_FX_RELOCATIONS);
        uint32_t absolute = 0u;
        bool data = false;
        for (uint32_t i = 0u; i < mix.count; i += 1u)
        {
            absolute += wf_vl_matches(mix.line[i], "^[^ ]+ 1 ") ? 1u : 0u;
        }
        for (uint32_t i = 0u; i < none.count; i += 1u)
        {
            data = data || strncmp(none.line[i], ".rela.data", 10u) == 0;
        }
        if (!none.ok || !mix.ok || data || absolute != 2u)
        {
            wf_fx_fail(fx, "label_diff: a label difference has a relocation, or an address lacks one (%u of 2)", absolute);
        }
        wf_fx_free(&none);
        wf_fx_free(&mix);
    }
    wf_dr_write(fx, "file.c", "int f(void) { a: return 0; }\nint t[] = { &&a - &&a };\n");
    wf_vl_refuse(fx, "a file-scope label address", wf_dr_at(fx, "file.c"), NULL, NULL, "outside of a function body", NULL, 0u);
}

// ---------------------------------------------------------------------------
// 13. Instructions
// ---------------------------------------------------------------------------

// The functions of an object as objdump prints them, a line an item, unsorted; RAW keeps the instructions' bytes.
static WfFxLines wf_vl_disassemble(WfFx* fx, const char* object, bool raw)
{
    WfFxLines lines = { 0 };
    const char* const out = wf_dr_at(fx, "dis.txt");
    const int rc = BUSTER_WF_FX_RUN(NULL, out, "objdump", "-d", object, raw ? NULL : "--no-show-raw-insn");
    FILE* const fp = rc == 0 ? fopen(out, "r") : NULL;
    lines.ok = wf_fx_need(fx, fp != NULL ? 0 : 1, "objdump");
    if (fp != NULL)
    {
        char line[1024];
        while (fgets(line, sizeof(line), fp) != NULL)
        {
            line[strcspn(line, "\n")] = '\0';
            wf_fx_add(&lines, "%s", line);
        }
        fclose(fp);
    }
    return lines;
}

// The lines of FUNCTION are [*from, *to); a function that isn't there is reported.
static bool wf_vl_function(WfFx* fx, const WfFxLines* dis, const char* function, uint32_t* from, uint32_t* to)
{
    char mark[256];
    snprintf(mark, sizeof(mark), "<%s>:", function);
    uint32_t i = 0u;
    while (i < dis->count && strstr(dis->line[i], mark) == NULL)
    {
        i += 1u;
    }
    *from = i + 1u;
    *to = *from;
    while (*to < dis->count && dis->line[*to][0] != '\0')
    {
        *to += 1u;
    }
    if (*from >= *to)
    {
        wf_fx_fail(fx, "no function %s", function);
    }
    return *from < *to;
}

// FUNCTION must have an instruction that matches the pattern, or none.
static void wf_vl_need_code(WfFx* fx, const WfFxLines* dis, const char* function, const char* pattern, bool wanted)
{
    uint32_t from;
    uint32_t to;
    if (wf_vl_function(fx, dis, function, &from, &to))
    {
        const char* found = NULL;
        for (uint32_t i = from; i < to && found == NULL; i += 1u)
        {
            found = wf_vl_matches(dis->line[i], pattern) ? dis->line[i] : NULL;
        }
        if ((found != NULL) != wanted)
        {
            wf_fx_fail(fx, "%s %s [%s]: %s", function, wanted ? "has no" : "still has", pattern, found != NULL ? found : "");
        }
    }
}

// The function must save WANT callee-saved registers in its prologue, after rbp, and reload as many right before its last leave.
static void wf_vl_need_saves(WfFx* fx, const WfFxLines* dis, const char* function, uint32_t want)
{
    static const char reload[] = "mov[[:space:]]+-0x[0-9a-f]+\\(%rbp\\),%(rbx|r12|r13|r14|r15)$";
    uint32_t from;
    uint32_t to;
    if (wf_vl_function(fx, dis, function, &from, &to))
    {
        uint32_t pushes = 0u;
        uint32_t reloads = 0u;
        uint32_t run = 0u;
        bool prologue = true;
        for (uint32_t i = from; i < to; i += 1u)
        {
            const char* const line = dis->line[i];
            const bool frame = prologue && wf_vl_matches(line, "push.*%rbp|mov.*%rsp,%rbp");
            const bool push = prologue && !frame && wf_vl_matches(line, "push.*%(rbx|r12|r13|r14|r15)");
            pushes += push ? 1u : 0u;
            prologue = frame || push;
            if (!prologue)
            {
                if (wf_vl_matches(line, reload))
                {
                    run += 1u;
                }
                else
                {
                    reloads = wf_vl_matches(line, "[[:space:]]leaveq?$") ? run : reloads;
                    run = 0u;
                }
            }
        }
        if (pushes != want || reloads != want)
        {
            wf_fx_fail(fx, "%s saves %u registers and reloads %u, not %u", function, pushes, reloads, want);
        }
    }
}

// The bytes that a function's prologue makes room for on the stack, besides its saved registers. UINT32_MAX if it doesn't say.
static uint32_t wf_vl_frame(WfFx* fx, const WfFxLines* dis, const char* function)
{
    uint32_t frame = UINT32_MAX;
    uint32_t from;
    uint32_t to;
    if (wf_vl_function(fx, dis, function, &from, &to))
    {
        for (uint32_t i = from; i < to && frame == UINT32_MAX; i += 1u)
        {
            if (wf_vl_matches(dis->line[i], "sub[[:space:]]+\\$0x[0-9a-f]+,%rsp"))
            {
                frame = (uint32_t)strtoul(strstr(dis->line[i], "$0x") + 1, NULL, 16);
            }
        }
    }
    return frame;
}

static void wf_vl_saved_registers(WfFx* fx)
{
    static const struct
    {
        const char* function;
        uint32_t saves;
    } saves[] = {
        { "cs_use0_big", 0u },       { "cs_use0_med", 0u },    { "cs_use1_big", 1u },          { "cs_use1_med", 1u },           { "cs_use2_big", 2u },           { "cs_use2_med", 2u },
        { "cs_use3_big", 3u },       { "cs_use3_med", 3u },    { "cs_use4_big", 4u },          { "cs_use5_big", 5u },           { "cs_multi_ret_zero", 0u },     { "cs_variadic_odd", 0u },
        { "cs_cmpxchg16b_zero", 0u }, { "cs_cpuid_zero", 0u }, { "cs_borderline_mops", 5u },   { "cs_flushed_large_frame", 5u }, { "cs_flushed_small_frame", 5u },
    }, nested[] = {
        { "nr_for_inside", 3u }, { "nr_nested_warm", 5u }, { "nr_sibling_fors_reuse", 3u }, { "nr_peak_after_pop", 4u }, { "nr_volatile_nested_zero", 0u }, { "nr_addr_taken_nested", 3u },
        { "nr_no_frame", 0u },
    };
    static const struct
    {
        const char* function;
        uint32_t bytes;
    } frames[] = {
        { "nr_for_inside", 8u }, { "nr_nested_warm", 8u }, { "nr_sibling_fors_reuse", 24u }, { "nr_no_frame", 0u },
    };
    WfFxLines dis = wf_vl_disassemble(fx, BUSTER_WF_VL_SHARED("callee_save-wf.o"), false);
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(saves); i += 1u)
    {
        wf_vl_need_saves(fx, &dis, saves[i].function, saves[i].saves);
    }
    wf_fx_free(&dis);
    dis = wf_vl_disassemble(fx, BUSTER_WF_VL_SHARED("nested_regs-wf.o"), false);
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(nested); i += 1u)
    {
        wf_vl_need_saves(fx, &dis, nested[i].function, nested[i].saves);
    }
    // These keep every local in a register: nothing but the reloads of the saved ones touches the frame.
    for (uint32_t f = 0u; f < 3u; f += 1u)
    {
        uint32_t from;
        uint32_t to;
        if (wf_vl_function(fx, &dis, nested[f].function, &from, &to))
        {
            for (uint32_t i = from; i < to; i += 1u)
            {
                if (strstr(dis.line[i], "(%rbp)") != NULL && !wf_vl_matches(dis.line[i], "mov[[:space:]]+-0x[0-9a-f]+\\(%rbp\\),%(rbx|r12|r13|r14|r15)$"))
                {
                    wf_fx_fail(fx, "%s touches its frame: %s", nested[f].function, dis.line[i]);
                }
            }
        }
    }
    // A frame is as large as what the function uses. That counts the places of the registers which a function of its length may
    // save: 32 bytes for four, 48 for five.
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(frames); i += 1u)
    {
        const uint32_t frame = wf_vl_frame(fx, &dis, frames[i].function);
        if (frame != frames[i].bytes)
        {
            wf_fx_fail(fx, "%s makes room for %d bytes on the stack, not %u", frames[i].function, (int)frame, frames[i].bytes);
        }
    }
    wf_fx_free(&dis);
}

static void wf_vl_instructions(WfFx* fx)
{
    static const char* const in_register[8] = {
        "pa_reg_arrow", "pa_reg_index", "pa_reg_paren_arrow", "pa_reg_paren_index", "pa_reg_dbl_paren_arrow", "pa_reg_dbl_paren_index", "pa_reg_deref", "pa_overflow_exact64",
    };
    static const char* const on_stack[10] = {
        "pa_stack_bare", "pa_stack_paren", "pa_stack_dbl_paren", "pa_stack_outer_sub1", "pa_stack_outer_sub2", "pa_stack_inner_amp", "pa_stack_later_amp", "pa_stack_typeof_cast",
        "pa_overflow_63_plus_p", "pa_overflow_65_plus_q",
    };
    WfFxLines dis = wf_vl_disassemble(fx, BUSTER_WF_VL_SHARED("fold64-wf.o"), true);
    wf_vl_need_code(fx, &dis, "f_sizeof_div", "[[:space:]]i?div", false);
    wf_vl_need_code(fx, &dis, "f_long_mod", "[[:space:]](i?div|movabs)", false);
    wf_vl_need_code(fx, &dis, "f_idx_enum", "[[:space:]]imul", false);
    wf_vl_need_code(fx, &dis, "f_idx_neg", "[[:space:]]imul", false);
    wf_vl_need_code(fx, &dis, "f_bf_const", "[[:space:]](pushq?[[:space:]]+%(rax|rcx|rdx|r11)|shl)", false);
    wf_fx_free(&dis);
    // A pointer parameter stays in rbx, and one whose address is taken goes to the frame.
    dis = wf_vl_disassemble(fx, BUSTER_WF_VL_SHARED("pointee_addr-wf.o"), true);
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        wf_vl_need_code(fx, &dis, in_register[i], "mov[[:space:]]+%rdi,%rbx", true);
    }
    for (uint32_t i = 0u; i < 10u; i += 1u)
    {
        wf_vl_need_code(fx, &dis, on_stack[i], "mov[[:space:]]+%rdi,-0x[0-9a-f]+\\(%rbp\\)", true);
    }
    wf_fx_free(&dis);
    dis = wf_vl_disassemble(fx, BUSTER_WF_VL_SHARED("compact_encode-wf.o"), true);
    for (uint32_t i = 0u; i < dis.count; i += 1u)
    {
        if (strstr(dis.line[i], "(bad)") != NULL)
        {
            wf_fx_fail(fx, "compact_encode: a bad instruction: %s", dis.line[i]);
        }
    }
    wf_vl_need_code(fx, &dis, "ce_mov_imm_forms", "[[:space:]]xor[[:space:]]+%[a-z0-9]+,%[a-z0-9]+", true);
    wf_vl_need_code(fx, &dis, "ce_cmp_zero_ccs", "[[:space:]]83[[:space:]]f[8-9a-f][[:space:]]00", true);
    wf_vl_need_code(fx, &dis, "ce_r13_r12_bases", "0x0\\(%r13\\)", true);
    wf_vl_need_code(fx, &dis, "ce_r13_r12_bases", "[[:space:]]24[[:space:]].*\\(%rsp\\)", true);
    wf_vl_need_code(fx, &dis, "ce_imm8_alu", "[[:space:]]83[[:space:]]", true);
    wf_vl_need_code(fx, &dis, "ce_imm8_alu", "[[:space:]]6b[[:space:]]", true);
    wf_vl_need_code(fx, &dis, "ce_byte_regs_rex40", "%[abcd]h([,[:space:]]|$)", false);
    wf_fx_free(&dis);
}

// The bytes that a load moves into REGISTER, by the instruction's name or the register's.
static uint32_t wf_vl_load_size(const char* instruction, const char* reg)
{
    static const struct
    {
        const char* name;
        uint32_t size;
    } known[] = { { "movzb", 1u }, { "movzw", 2u }, { "movss", 4u }, { "movsd", 8u }, { "movups", 16u }, { "movdqu", 16u }, { "movaps", 16u }, { "movdqa", 16u } };
    uint32_t size = 0u;
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(known) && size == 0u; i += 1u)
    {
        size = strncmp(instruction, known[i].name, strlen(known[i].name)) == 0 ? known[i].size : 0u;
    }
    const bool half = strncmp(reg, "%e", 2u) == 0 || reg[strlen(reg) - 1u] == 'd';
    return size != 0u ? size : (half ? 4u : 8u);
}

// The operand of an instruction that starts at the last tab of LINE, "mov 0x8(%rdi),%rax" as an example, up to its first '('.
static const char* wf_vl_code(const char* line)
{
    const char* const tab = strrchr(line, '\t');
    return tab != NULL ? tab + 1 : line;
}

// FUNCTION must copy an _Atomic object of SIZE bytes to the frame with one load of all of them into rax or rcx, at AT, and read it
// nowhere else: from there on it has the copy (#5754). Nothing else in these functions loads one of the two registers and stores its
// 8 bytes at once. AT is negative for an object in the frame, whose value comes from the argument's memory.
static void wf_vl_need_one_load(WfFx* fx, const WfFxLines* dis, const char* function, int32_t at, uint32_t size)
{
    uint32_t from;
    uint32_t to;
    if (wf_vl_function(fx, dis, function, &from, &to))
    {
        uint32_t copies = 0u;
        uint32_t others = 0u;
        for (uint32_t i = from; i + 1u < to; i += 1u)
        {
            const char* const code = wf_vl_code(dis->line[i]);
            const char* const open = strchr(code, '(');
            const char* const close = open != NULL && strncmp(code, "lea", 3u) != 0 ? strstr(open, "),%") : NULL;
            const bool copy = close != NULL && wf_vl_matches(close, "^\\),%[re][ac]x$") && wf_vl_matches(wf_vl_code(dis->line[i + 1u]), "^mov +%r[ac]x,-0x[0-9a-f]+\\(%rbp\\)$");
            const long disp = copy ? strtol(code + strcspn(code, " ") + strspn(code + strcspn(code, " "), " "), NULL, 16) : 0;
            copies += copy && wf_vl_load_size(code, close + 2) == size && (at < 0 || disp == at) ? 1u : 0u;
            others += at >= 0 && !copy && close != NULL && strncmp(open, "(%rbp)", 6u) != 0 ? 1u : 0u;
        }
        if (copies != 1u || others != 0u)
        {
            wf_fx_fail(fx, "%s copies its _Atomic object of %u bytes with one load %u times, not once, and loads %u times from an address besides", function, size, copies, others);
        }
    }
}

// What FUNCTION loads after its last store, but for the registers that it gives back, must be SIZE bytes in a row, each once and
// the first at AT unless that is negative (#6257).
static void wf_vl_need_bytes(WfFx* fx, const WfFxLines* dis, const char* function, int32_t at, uint32_t size)
{
    uint32_t from;
    uint32_t to;
    if (wf_vl_function(fx, dis, function, &from, &to))
    {
        char place[64] = "";
        long low = 0;
        long high = 0;
        uint32_t bytes = 0u;
        uint32_t loads = 0u;
        bool same = true;
        for (uint32_t i = from; i < to; i += 1u)
        {
            const char* const code = wf_vl_code(dis->line[i]);
            const char* const open = strchr(code, '(');
            const char* const close = open != NULL ? strstr(open, "),%") : NULL;
            if (open != NULL && (close == NULL || code[strlen(code) - 1u] == ')'))
            {
                bytes = 0u; // a store: what came before it was read for it
                loads = 0u;
            }
            else if (open != NULL && strncmp(code, "lea", 3u) != 0 && !wf_vl_matches(close, "^\\),%(rbx|r1[2-5])$"))
            {
                const long disp = strtol(code + strcspn(code, " ") + strspn(code + strcspn(code, " "), " "), NULL, 16);
                const uint32_t n = wf_vl_load_size(code, close + 2);
                char base[64];
                snprintf(base, sizeof(base), "%.*s", (int)(close - open), open);
                same = loads == 0u || (same && strcmp(base, place) == 0);
                snprintf(place, sizeof(place), "%s", base);
                low = loads == 0u || disp < low ? disp : low;
                high = loads == 0u || disp + (long)n > high ? disp + (long)n : high;
                bytes += n;
                loads += 1u;
            }
        }
        // As many bytes as from the first to the last: none twice, if none is missing. A missing one would show in the value.
        if (!same || bytes != size || high - low != (long)size || (at >= 0 && low != at))
        {
            wf_fx_fail(fx, "%s loads %u bytes from %ld to %ld of an object in %u loads, not each of its %u once", function, bytes, low, high, loads, size);
        }
    }
}

// return_bounds.c's returned values, by where they are.
static void wf_vl_returned_bytes(WfFx* fx)
{
    static const struct
    {
        const char* type;
        uint32_t size;
        bool atomic;
    } others[] = { { "Ints", 12u, false }, { "Shorts", 10u, false }, { "Mixed", 9u, false }, { "Tail", 12u, false }, { "Union", 7u, true }, { "Bits", 3u, true }, { "Vector2", 2u, false }, { "Vector4", 4u, false } };
    static const char* const locals[4] = { "local", "constant_local", "volatile_local", "volatile_parameter" };
    WfFxLines dis = wf_vl_disassemble(fx, BUSTER_WF_VL_SHARED("return_bounds-wf.o"), false);
    for (uint32_t i = 0u; i < 30u + BUSTER_WF_FX_COUNT(others); i += 1u)
    {
        // RbChars1 to 16, RbDouble1 to 7, RbHole1 to 7 and the others.
        const bool other = i >= 30u;
        const uint32_t n = i < 16u ? i + 1u : (i - 16u) % 7u + 1u;
        const uint32_t hole = i >= 23u && !other ? 8u : 0u;
        const uint32_t size = other ? others[i - 30u].size : (i >= 16u && i < 23u ? 8u + n : n);
        char type[32];
        if (other)
        {
            snprintf(type, sizeof(type), "%s", others[i - 30u].type);
        }
        else
        {
            snprintf(type, sizeof(type), "%s%u", i < 16u ? "Chars" : (i < 23u ? "Double" : "Hole"), n);
        }
        wf_vl_need_bytes(fx, &dis, wf_vl_path("rb_pointer_Rb%s", type), (int32_t)hole, size);
        wf_vl_need_bytes(fx, &dis, wf_vl_path("rb_volatile_Rb%s", type), (int32_t)hole, size);
        for (uint32_t k = 0u; k < 4u; k += 1u)
        {
            wf_vl_need_bytes(fx, &dis, wf_vl_path("rb_%s_Rb%s", locals[k], type), -1, size);
        }
        if (i < 8u || (other && others[i - 30u].atomic))
        {
            const uint32_t whole = size > 4u ? 8u : (size > 2u ? 4u : size);
            wf_vl_need_one_load(fx, &dis, wf_vl_path("rb_atomic_Rb%s", type), 0, whole);
            wf_vl_need_one_load(fx, &dis, wf_vl_path("rb_atomic_local_Rb%s", type), -1, whole);
        }
    }
    wf_fx_free(&dis);
}

// Wide _Atomic operands of C17 FP comparison builtins (#6742): verifies exact __atomic_load / __atomic_store counts per
// function and that arg 0's __atomic_load precedes arg 1's call in large_load_ald_seq.
static void wf_vl_math_rel_atomic(WfFx* fx)
{
    static const struct
    {
        const char* name;
        uint32_t loads;
        uint32_t stores;
        const char* before_callee;
    } want[] = {
        { "large_load_ald_lhs", 1u, 0u, NULL },
        { "large_load_ald_rhs", 1u, 0u, NULL },
        { "large_load_ald_both", 2u, 0u, NULL },
        { "large_load_ald_all", 12u, 0u, NULL },
        { "large_load_ald_local", 1u, 0u, NULL },
        { "large_load_ald_global", 1u, 0u, NULL },
        { "large_load_ald_member", 1u, 0u, NULL },
        { "large_load_ald_discard", 1u, 0u, NULL },
        { "large_load_ald_seq", 1u, 0u, "mra_after_lhs" },
        { "large_load_ald_once", 2u, 0u, NULL },
        { "large_load_af128_lhs", 1u, 0u, NULL },
        { "large_load_af128_rhs", 1u, 0u, NULL },
        { "large_load_af128_both", 2u, 0u, NULL },
        { "large_load_af128_global", 1u, 0u, NULL },
        { "large_load_af128_once", 2u, 0u, NULL },
        { "large_load_ai128_lhs", 1u, 0u, NULL },
        { "large_load_au128_rhs", 1u, 0u, NULL },
        { "large_store_ald_assign", 0u, 1u, NULL },
        { "plain_ld_lval", 0u, 0u, NULL },
        { "plain_f128_lval", 0u, 0u, NULL },
        { "plain_i128_lval", 0u, 0u, NULL },
        { "plain_imm", 0u, 0u, NULL },
        { "plain_narrow_atomic", 0u, 0u, NULL },
    };
    const char* const out = wf_dr_at(fx, "mra_dis.txt");
    const int rc = BUSTER_WF_FX_RUN(NULL, out, "objdump", "-dr", "--no-show-raw-insn", BUSTER_WF_VL_SHARED("math_rel_atomic-wf.o"));
    FILE* const fp = rc == 0 ? fopen(out, "r") : NULL;
    if (wf_fx_need(fx, fp != NULL ? 0 : 1, "objdump math_rel_atomic"))
    {
        uint32_t seen[BUSTER_WF_FX_COUNT(want)] = { 0 };
        uint32_t loads[BUSTER_WF_FX_COUNT(want)] = { 0 };
        uint32_t stores[BUSTER_WF_FX_COUNT(want)] = { 0 };
        uint32_t first_load[BUSTER_WF_FX_COUNT(want)] = { 0 };
        uint32_t first_callee[BUSTER_WF_FX_COUNT(want)] = { 0 };
        uint32_t cur = BUSTER_WF_FX_COUNT(want);
        uint32_t seq = 0u;
        char line[1024];
        while (fgets(line, sizeof(line), fp) != NULL)
        {
            seq += 1u;
            const char* const open = line[0] != ' ' ? strchr(line, '<') : NULL;
            if (open != NULL)
            {
                const size_t n = strcspn(open + 1, ">");
                cur = BUSTER_WF_FX_COUNT(want);
                for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(want); i += 1u)
                {
                    if (strlen(want[i].name) == n && memcmp(open + 1, want[i].name, n) == 0)
                    {
                        cur = i;
                        seen[i] += 1u;
                    }
                }
            }
            else if (cur < BUSTER_WF_FX_COUNT(want) && strstr(line, "R_X86_64_") != NULL)
            {
                if (strstr(line, "__atomic_load-") != NULL)
                {
                    loads[cur] += 1u;
                    first_load[cur] = first_load[cur] == 0u ? seq : first_load[cur];
                }
                else if (strstr(line, "__atomic_store-") != NULL)
                {
                    stores[cur] += 1u;
                }
                else if (want[cur].before_callee != NULL && strstr(line, want[cur].before_callee) != NULL)
                {
                    first_callee[cur] = first_callee[cur] == 0u ? seq : first_callee[cur];
                }
            }
        }
        fclose(fp);
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(want); i += 1u)
        {
            const bool order_ok = want[i].before_callee == NULL ||
                                  (first_load[i] != 0u && first_callee[i] != 0u && first_load[i] < first_callee[i]);
            if (seen[i] != 1u || loads[i] != want[i].loads || stores[i] != want[i].stores || !order_ok)
            {
                wf_fx_fail(fx, "math_rel_atomic: %s seen=%u loads=%u/%u stores=%u/%u order=%u", want[i].name, seen[i],
                           loads[i], want[i].loads, stores[i], want[i].stores, order_ok ? 1u : 0u);
            }
        }
    }
}

// narrow_call (#5557, #5669), and access widths (#5747): narrow_width.c's char and short arguments read volatile and _Atomic objects
// whole, so its nw_ functions have no byte or word load from memory.
static void wf_vl_narrow_calls(WfFx* fx)
{
    wf_vl_pairs(fx, "narrow_call");
    if (wf_dr_need(fx, "narrow_width.c", fx->cc, "", "-std=c17 -c -w '%s' -o width.o", BUSTER_WF_VL_SOURCE(fx, "narrow_width.c")))
    {
        WfFxLines dis = wf_vl_disassemble(fx, wf_dr_at(fx, "width.o"), false);
        uint32_t functions = 0u;
        bool inside = false;
        for (uint32_t i = 0u; i < dis.count; i += 1u)
        {
            const char* const line = dis.line[i];
            if (wf_vl_matches(line, "^[0-9a-f]+ <"))
            {
                inside = strstr(line, "<nw_") != NULL;
                functions += inside ? 1u : 0u;
            }
            else if (inside && wf_vl_matches(line, "mov[sz][bw][lqw]?[[:space:]]+[^,]*\\("))
            {
                wf_fx_fail(fx, "narrow_width.c reads a volatile or _Atomic object narrower than it is: %s", line);
            }
        }
        if (functions != 7u)
        {
            wf_fx_fail(fx, "narrow_width.c has %u nw_ functions, not 7", functions);
        }
        wf_fx_free(&dis);
    }
}

// ---------------------------------------------------------------------------
// 14. Unwinding, and the suite
// ---------------------------------------------------------------------------

// Ordinary and every-instruction C/C++ unwind interoperability (#5615, #6568): both -O0 and -O2 emit CIE/FDE rows
// accurate at every instruction, verified by C++ throws, backtrace(), readelf, and SIGTRAP single-stepping with libgcc.
static void wf_vl_unwinding(WfFx* fx)
{
    char cxx[PATH_MAX + 8];
    snprintf(cxx, sizeof(cxx), "%s++", fx->clang);
    if (strchr(cxx, '/') != NULL && access(cxx, X_OK) != 0)
    {
        snprintf(cxx, sizeof(cxx), "clang++");
    }
    const char* const src = BUSTER_WF_VL_SOURCE(fx, "unwind.c");
    if (wf_dr_need(fx, "unwind.c", fx->clang, "", "-mcx16 -w -c '%s' -o clang.o", src) && wf_dr_need(fx, "unwind.c", fx->cc, "", "-c -w '%s' -o wf.o", src) &&
        wf_dr_need(fx, "unwind_main.cpp", cxx, "", "-O1 -w -c '%s' -o main.o", BUSTER_WF_VL_SOURCE(fx, "unwind_main.cpp")) &&
        wf_dr_need(fx, "linking clang's unwind.c", cxx, "", "-no-pie main.o clang.o -o want") && wf_dr_need(fx, "linking unwind.c", cxx, "", "-no-pie main.o wf.o -o got"))
    {
        wf_vl_same_programs(fx, "unwind", wf_dr_at(fx, "want"), wf_dr_at(fx, "got"), NULL, NULL);
        if (!wf_dr_has_line(fx, "got.txt", "unwind ok"))
        {
            wf_fx_fail(fx, "unwind: the program doesn't print \"unwind ok\"");
        }
        const char* const step_out = wf_dr_at(fx, "step_o0.txt");
        const char* const step_argv[] = { wf_dr_at(fx, "got"), "--step", NULL };
        const int step_rc = wf_run_proc((char* const*)step_argv, NULL, NULL, step_out, step_out, NULL, 0u, BUSTER_WF_FX_TIMEOUT);
        if (step_rc != 0 || !wf_dr_has_line(fx, "step_o0.txt", "unwind step ok"))
        {
            wf_fx_fail(fx, "unwind: -O0 every-instruction SIGTRAP step failed (exit %d):", step_rc);
            wf_fx_print_file(step_out);
        }
        char opt_driver[BUSTER_WF_FX_PATH];
        snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
        // Without it the -O2 half would go untested and nobody would hear of it. Only a buster-cc has one beside it.
        const bool sibling = access(opt_driver, X_OK) == 0;
        if (!sibling && strcmp(wf_dr_name(fx->cc), "buster-cc") == 0)
        {
            wf_fx_fail(fx, "unwind: no buster-opt beside %s, so -O2 can't be tested", fx->cc);
        }
        if (sibling && wf_dr_need(fx, "unwind.c (-O2)", fx->cc, "", "--wf-opt -O2 -c -w '%s' -o wf_opt.o", src) &&
            wf_dr_need(fx, "linking -O2 unwind.c", cxx, "", "-no-pie main.o wf_opt.o -o got_opt"))
        {
            const char* const opt_out = wf_dr_at(fx, "step_o2.txt");
            const char* const opt_argv[] = { wf_dr_at(fx, "got_opt"), "--step", NULL };
            const int opt_rc = wf_run_proc((char* const*)opt_argv, NULL, NULL, opt_out, opt_out, NULL, 0u, BUSTER_WF_FX_TIMEOUT);
            if (opt_rc != 0 || !wf_dr_has_line(fx, "step_o2.txt", "unwind step ok"))
            {
                wf_fx_fail(fx, "unwind: -O2 every-instruction SIGTRAP step failed (exit %d):", opt_rc);
                wf_fx_print_file(opt_out);
            }
        }
        const char* const frames = wf_dr_at(fx, "frames.txt");
        const char* const errors = wf_dr_at(fx, "frames.err");
        const char* const argv[] = { "readelf", "--debug-dump=frames", wf_dr_at(fx, "wf.o"), NULL };
        const int rc = wf_run_proc((char* const*)argv, NULL, NULL, frames, errors, NULL, 0u, BUSTER_WF_FX_TIMEOUT);
        if (rc != 0 || wf_dr_filled(fx, "frames.err"))
        {
            wf_fx_fail(fx, "unwind: readelf rejects the frame records (exit %d):", rc);
            wf_fx_print_file(errors);
        }
        uint32_t records = 0u;
        char line[1024];
        FILE* const fp = fopen(frames, "r");
        while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
        {
            records += strstr(line, " FDE cie=") != NULL ? 1u : 0u;
        }
        if (fp != NULL)
        {
            fclose(fp);
        }
        if (records < 16u)
        {
            wf_fx_fail(fx, "unwind: %u frame records, not one for each of the 16 functions", records);
        }
        WfFxLines relocations = wf_fx_view(wf_dr_at(fx, "wf.o"), WF_FX_RELOCATIONS);
        if (!wf_vl_holds_line(&relocations, ".rela.eh_frame"))
        {
            wf_fx_fail(fx, "unwind: the object has no .rela.eh_frame");
        }
        wf_fx_free(&relocations);
    }
}

// Macros that promise a feature, or its absence, each with a program that uses the feature (#5611).
typedef struct WfVlFeature WfVlFeature;
struct WfVlFeature
{
    const char* macro;
    const char* program;
    // clang's own option for the program, or NULL.
    const char* option;
    // The macro says that the feature is missing.
    bool absence;
    // What the refusal says, for a feature that the engine lacks.
    const char* refusal;
};

#define BUSTER_WF_VL_SYNC(type) "int main(void) { " type " x = 5; int r = __sync_bool_compare_and_swap(&x, 5, 7); return printf(\"%d %d\\n\", r, (int)x) < 0; }"
#define BUSTER_WF_VL_LOCK_FREE(type) \
    "int main(void) { " type " x = 0; " type " y = (" type ")1; " type " z = __atomic_exchange_n(&x, y, 5); return printf(\"%d %d\\n\", z == 0, __atomic_load_n(&x, 5) == y) < 0; }"
#define BUSTER_WF_VL_FLOAT16 "int main(void) { _Float16 x = 1.5f; x = x + x; return printf(\"%g\\n\", (double)x) < 0; }"

static const WfVlFeature wf_vl_features[] = {
    { "__GCC_HAVE_SYNC_COMPARE_AND_SWAP_1", BUSTER_WF_VL_SYNC("char"), NULL, false, NULL },
    { "__GCC_HAVE_SYNC_COMPARE_AND_SWAP_2", BUSTER_WF_VL_SYNC("short"), NULL, false, NULL },
    { "__GCC_HAVE_SYNC_COMPARE_AND_SWAP_4", BUSTER_WF_VL_SYNC("int"), NULL, false, NULL },
    { "__GCC_HAVE_SYNC_COMPARE_AND_SWAP_8", BUSTER_WF_VL_SYNC("long"), NULL, false, NULL },
    { "__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16", BUSTER_WF_VL_SYNC("__int128"), "-mcx16", false, "__sync builtin on 16-byte operand requires cmpxchg16b" },
    { "__GCC_ATOMIC_TEST_AND_SET_TRUEVAL", "int main(void) { unsigned char x = 0; int r = __atomic_test_and_set(&x, 5); return printf(\"%d %d\\n\", r, x) < 0; }", NULL, false, NULL },
    { "__GCC_ATOMIC_BOOL_LOCK_FREE", BUSTER_WF_VL_LOCK_FREE("_Bool"), NULL, false, NULL },
    { "__GCC_ATOMIC_CHAR_LOCK_FREE", BUSTER_WF_VL_LOCK_FREE("char"), NULL, false, NULL },
    { "__GCC_ATOMIC_CHAR16_T_LOCK_FREE", BUSTER_WF_VL_LOCK_FREE("unsigned short"), NULL, false, NULL },
    { "__GCC_ATOMIC_CHAR32_T_LOCK_FREE", BUSTER_WF_VL_LOCK_FREE("unsigned"), NULL, false, NULL },
    { "__GCC_ATOMIC_WCHAR_T_LOCK_FREE", BUSTER_WF_VL_LOCK_FREE("int"), NULL, false, NULL },
    { "__GCC_ATOMIC_SHORT_LOCK_FREE", BUSTER_WF_VL_LOCK_FREE("short"), NULL, false, NULL },
    { "__GCC_ATOMIC_INT_LOCK_FREE", BUSTER_WF_VL_LOCK_FREE("int"), NULL, false, NULL },
    { "__GCC_ATOMIC_LONG_LOCK_FREE", BUSTER_WF_VL_LOCK_FREE("long"), NULL, false, NULL },
    { "__GCC_ATOMIC_LLONG_LOCK_FREE", BUSTER_WF_VL_LOCK_FREE("long long"), NULL, false, NULL },
    { "__GCC_ATOMIC_POINTER_LOCK_FREE", BUSTER_WF_VL_LOCK_FREE("char *"), NULL, false, NULL },
    { "__FLT16_MANT_DIG__", BUSTER_WF_VL_FLOAT16, NULL, false, "undeclared identifier '_Float16'" },
    { "__FLT16_DIG__", BUSTER_WF_VL_FLOAT16, NULL, false, "undeclared identifier '_Float16'" },
    { "__FLT16_MIN_EXP__", BUSTER_WF_VL_FLOAT16, NULL, false, "undeclared identifier '_Float16'" },
    { "__FLT16_MIN_10_EXP__", BUSTER_WF_VL_FLOAT16, NULL, false, "undeclared identifier '_Float16'" },
    { "__FLT16_MAX_EXP__", BUSTER_WF_VL_FLOAT16, NULL, false, "undeclared identifier '_Float16'" },
    { "__FLT16_MAX_10_EXP__", BUSTER_WF_VL_FLOAT16, NULL, false, "undeclared identifier '_Float16'" },
    { "__FLT16_DECIMAL_DIG__", BUSTER_WF_VL_FLOAT16, NULL, false, "undeclared identifier '_Float16'" },
    { "__FLT16_HAS_DENORM__", BUSTER_WF_VL_FLOAT16, NULL, false, "undeclared identifier '_Float16'" },
    { "__FLT16_HAS_INFINITY__", BUSTER_WF_VL_FLOAT16, NULL, false, "undeclared identifier '_Float16'" },
    { "__FLT16_HAS_QUIET_NAN__", BUSTER_WF_VL_FLOAT16, NULL, false, "undeclared identifier '_Float16'" },
    { "__SIZEOF_INT128__", "int main(void) { __int128 x = 1; x <<= 100; return printf(\"%d\\n\", (int)(x >> 99)) < 0; }", NULL, false, NULL },
    { "__SIZEOF_FLOAT128__", "int main(void) { __float128 x = 1.5; x = x * x; return printf(\"%g\\n\", (double)x) < 0; }", NULL, false, NULL },
    { "__SSE2__", "#include <emmintrin.h>\nint main(void) { __m128i x = _mm_set1_epi32(3); return printf(\"%d\\n\", _mm_cvtsi128_si32(_mm_add_epi32(x, x))) < 0; }", NULL, false, NULL },
    { "__STDC_NO_ATOMICS__", "#include <stdatomic.h>\nint main(void) { atomic_int x = 5; atomic_fetch_add(&x, 2); return printf(\"%d\\n\", atomic_load(&x)) < 0; }", NULL, true, NULL },
    { "__STDC_NO_COMPLEX__", "#include <complex.h>\nint main(void) { double complex z = 1 + 2 * I; z = z * z; return printf(\"%g %g\\n\", creal(z), cimag(z)) < 0; }", NULL, true, NULL },
    { "__STDC_NO_THREADS__", "#include <threads.h>\nstatic int get(void *p) { return *(int *)p; }\nint main(void) { thrd_t t; int a = 7, r = 0; thrd_create(&t, get, &a); thrd_join(t, &r); return printf(\"%d\\n\", r) < 0; }", NULL, true, NULL },
    { "__STDC_NO_VLA__", "int main(int c, char **v) { int a[c + 3]; a[c] = 4; return printf(\"%d %d\\n\", (int)sizeof(a), a[c]) < 0; }", NULL, true, NULL },
    { "__PRAGMA_REDEFINE_EXTNAME", "#pragma redefine_extname other puts\nint other(const char *);\nint main(void) { return other(\"renamed\") < 0; }", NULL, false, "#pragma redefine_extname is not supported" },
    { "__GCC_ASM_FLAG_OUTPUTS__", "int main(int c, char **v) { int z; __asm__(\"testl %1, %1\" : \"=@ccz\"(z) : \"r\"(c)); return printf(\"%d\\n\", z) < 0; }", NULL, false, "'testl %1, %1' unsupported inline assembly" },
    { "__GCC_HAVE_DWARF2_CFI_ASM", "int main(void) { __asm__(\".cfi_remember_state\\n.cfi_restore_state\"); return printf(\"cfi\\n\") < 0; }", NULL, false, ".cfi_restore_state' unsupported inline assembly" },
    { "__SEG_FS", "int main(void) { return printf(\"%d\\n\", *(void *__seg_fs *)0 != 0) < 0; }", NULL, false, "unexpected '__seg_fs' after '*'" },
    { "__SEG_GS", "static int get(int __seg_gs *p) { return *p; }\nint main(int c, char **v) { return printf(\"%d\\n\", c > 9 ? get(0) : 1) < 0; }", NULL, false, "malformed parameter declaration" },
    { "__STDC_EMBED_FOUND__", "static const unsigned char a[] = {\n#embed \"macro.c\" limit(1)\n};\nint main(void) { return printf(\"%d\\n\", a[0]) < 0; }", NULL, false, "invalid preprocessing directive '#embed'" },
};

// Runs PROGRAM as wf_dr_run does; it must succeed and write OUTPUT anew: a file of an earlier run doesn't count.
static bool wf_vl_produce(WfFx* fx, const char* what, const char* program, const char* arguments, const char* output)
{
    wf_dr_remove(fx, output);
    bool ok = wf_dr_need(fx, what, program, "", "%s", arguments);
    if (ok && !wf_dr_filled(fx, output))
    {
        wf_fx_fail(fx, "%s, %s: exit 0 without %s", wf_dr_name(program), what, output);
        ok = false;
    }
    return ok;
}

// wf_vl_produce's control: a program that succeeds and writes nothing, beside the file of an earlier run.
static void wf_vl_produce_control(WfFx* fx)
{
    WfFx control = *fx;
    control.quiet = true;
    control.bad = 0u;
    wf_fx_need(fx, wf_write_text(wf_dr_at(fx, "stale.o"), "stale") ? 0 : 1, "stale.o");
    if (wf_vl_produce(&control, "control", "true", "", "stale.o") || control.bad != 1u)
    {
        wf_fx_fail(fx, "the features' control: a success without an output is %u failures, not 1", control.bad);
    }
}

// For each driver and target: where a macro of wf_vl_features promises the feature, its program must compile, link and print what
// clang's does; where it doesn't, the program must be refused with the feature's message and leave no object.
static void wf_vl_feature(WfFx* fx, uint32_t index)
{
    static const char* const targets[] = {
        "",
        "-std=c17",
        "--wf-opt -O2",
        "--wf-opt -O2 -march=x86-64-v2",
        "--wf-opt -O2 -march=x86-64-v3",
        "--wf-opt -O2 -march=x86-64-v4",
        "--wf-opt -O2 -march=znver5",
    };
    const WfVlFeature* const feature = &wf_vl_features[index];
    char text[2048], label[256], arguments[256];
    snprintf(text, sizeof(text), "#ifdef %s\n_Static_assert(0, \"the macro is defined\");\n#endif\nint feature;\n", feature->macro);
    wf_fx_need(fx, wf_write_text(wf_dr_at(fx, "macro.c"), text) ? 0 : 1, "macro.c");
    snprintf(text, sizeof(text), "int printf(const char *, ...);\n%s\n", feature->program);
    wf_fx_need(fx, wf_write_text(wf_dr_at(fx, "use.c"), text) ? 0 : 1, "use.c");
    snprintf(arguments, sizeof(arguments), "-w %s use.c -o want -lm", feature->option != NULL ? feature->option : "");
    const bool v4_runs = __builtin_cpu_supports("x86-64-v4") != 0;
    if (wf_vl_produce(fx, feature->macro, fx->clang, arguments, "want"))
    {
        for (uint32_t t = 0u; t < BUSTER_WF_FX_COUNT(targets); t += 1u)
        {
            snprintf(label, sizeof(label), "%s [%s]", feature->macro, targets[t]);
            wf_dr_remove(fx, "macro.o");
            const int probe = wf_dr_run(fx, fx->cc, "", "%s -c -w macro.c -o macro.o", targets[t]);
            const bool defined = wf_fx_exited_refusing(probe) && wf_file_has(fx->log, "the macro is defined");
            if (!defined && (probe != 0 || !wf_dr_filled(fx, "macro.o")))
            {
                wf_fx_fail(fx, "%s: the macro's probe exits %d, or wrote no object:", label, probe);
                wf_fx_print_file(fx->log);
            }
            else if (defined != feature->absence)
            {
                snprintf(arguments, sizeof(arguments), "%s -c -w use.c -o use.o", targets[t]);
                if (wf_vl_produce(fx, label, fx->cc, arguments, "use.o") && wf_vl_produce(fx, label, fx->clang, "use.o -o got -lm", "got") &&
                    (v4_runs || t < 5u))
                {
                    wf_vl_same_programs(fx, label, wf_dr_at(fx, "want"), wf_dr_at(fx, "got"), NULL, NULL);
                }
            }
            else if (feature->refusal == NULL)
            {
                wf_fx_fail(fx, "%s: the macro says that the engine lacks a feature that it has", label);
            }
            else
            {
                wf_dr_remove(fx, "use.o");
                wf_dr_refuse(fx, feature->refusal, fx->cc, "", "%s -c -w use.c -o use.o", targets[t]);
                wf_dr_need_absent(fx, label, "use.o");
            }
        }
    }
}

typedef void WfVlCheck(WfFx* fx);

// The longest first, so that no process ends with one of them.
static WfVlCheck* const wf_vl_checks[] = {
    wf_vl_inline_linkage,
    wf_vl_always_linkage,
    wf_vl_old_declarators,
    wf_vl_far_register,
    wf_vl_narrow_calls,
    wf_vl_variadic_long_double,
    wf_vl_aligned_arguments,
    wf_vl_double_vectors,
    wf_vl_aligned_results,
    wf_vl_target_vec_abi,
    wf_vl_prototype_declarators,
    wf_vl_open_strings,
    wf_vl_spliced,
    wf_vl_splice_edges,
    wf_vl_unclosed_comments,
    wf_vl_growth,
    wf_vl_deferred_worklist,
    wf_vl_call_edge_16,
    wf_vl_call_edge_32,
    wf_vl_call_edge_48,
    wf_vl_call_edge_64,
    wf_vl_depths,
    wf_vl_old_style_room,
    wf_vl_braces,
    wf_vl_number_errors,
    wf_vl_modes,
    wf_vl_unwinding,
    wf_vl_differentials,
    wf_vl_static_linkage,
    wf_vl_long_names,
    wf_vl_open_array,
    wf_vl_pp_boundaries,
    wf_vl_version,
    wf_vl_always_inline,
    wf_vl_long_double_header,
    wf_vl_hashes,
    wf_vl_accepted,
    wf_vl_listed,
    wf_vl_harnesses,
    wf_vl_raw_bytes,
    wf_vl_relocations,
    wf_vl_label_differences,
    wf_vl_saved_registers,
    wf_vl_instructions,
    wf_vl_returned_bytes,
    wf_vl_math_rel_atomic,
};

// Every job that comes after the units' own: the checks, the refusals and the tile targets.
static void wf_vl_rest(WfFx* fx, uint32_t index)
{
    const uint32_t checks = BUSTER_WF_FX_COUNT(wf_vl_checks);
    const uint32_t groups = BUSTER_WF_FX_COUNT(wf_vl_groups);
    if (index < checks)
    {
        wf_vl_checks[index](fx);
    }
    else if (index < checks + groups)
    {
        wf_vl_group(fx, index - checks);
    }
    else
    {
        wf_vl_unit_tiles(fx, BUSTER_WF_VL_FIRST_TILE + index - checks - groups);
    }
}

// The pool's control: of two jobs one fails and one dies, which must count as two failures.
static void wf_vl_failing_job(WfFx* fx, uint32_t index)
{
    if (index == 1u)
    {
        _exit(0);
    }
    fx->bad += 1u;
}

static void wf_vl_values(WfFx* fx)
{
    const uint32_t units = BUSTER_WF_FX_COUNT(wf_vl_units);
    uint32_t rows = 0u;
    snprintf(wf_vl_shared_dir, sizeof(wf_vl_shared_dir), "%s", fx->out);
    WfFx control = *fx;
    control.quiet = true;
    wf_vl_run(&control, "control", 2u, wf_vl_failing_job);
    if (control.bad != 2u)
    {
        wf_fx_fail(fx, "the jobs' control: a job that fails and one that dies are %u failures, not 2", control.bad);
    }
    wf_fx_program_control(fx);
    wf_vl_write_units(fx);
    wf_vl_run(fx, "unit", units, wf_vl_unit);
    const uint32_t bad_units = fx->bad;
    wf_vl_run(fx, "check", BUSTER_WF_FX_COUNT(wf_vl_checks) + BUSTER_WF_FX_COUNT(wf_vl_groups) + BUSTER_WF_VL_TILES, wf_vl_rest);
    wf_vl_produce_control(fx);
    wf_vl_run(fx, "feature", BUSTER_WF_FX_COUNT(wf_vl_features), wf_vl_feature);
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_vl_groups); i += 1u)
    {
        rows += wf_vl_groups[i].count;
    }
    printf("value fixtures: %u failures over %u units and %u in the other checks (%u rows of refusals, %u tile targets, %u feature macros)\n", bad_units, units, fx->bad - bad_units, rows, BUSTER_WF_VL_TILES,
           (uint32_t)BUSTER_WF_FX_COUNT(wf_vl_features));
}
