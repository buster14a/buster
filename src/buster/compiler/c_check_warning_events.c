// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Sparse semantic warning facts, shared by readers, checked streams and initializer plans. IDs name policy, not
// bits in a token/node column. A published view is immutable: later appends never change its prefix. Deferred
// readers borrow a frozen prefix and own separate suffix buffers; the unit merge copies/remaps only those suffixes.
// Include after the arena and TypeId definitions. No function here chooses severity or renders text.
#ifndef BUSTER_C_CHECK_WARNING_EVENTS_INCLUDED
#define BUSTER_C_CHECK_WARNING_EVENTS_INCLUDED

#include "c_check_warning_ids.c"

_Static_assert(CHECK_WARNING_BASE_ID_COUNT == 25, "sparse warning IDs follow the stable shared prefix");

enum
{
    CHECK_WARNING_ID_NON_LITERAL_NULL = 25,
    CHECK_WARNING_ID_LITERAL_RANGE = 26,
    CHECK_WARNING_ID_ORDERED_POINTER_INTEGER = 27,
    CHECK_WARNING_ID_MISSING_DECLARATIONS = 28,
    CHECK_WARNING_ID_PLAIN_COMPLEX = 29,
    CHECK_WARNING_ID_VARIABLE_SIZED_MEMBER = 30,
    CHECK_WARNING_ID_STATIC_LOCAL_INLINE = 31,
    CHECK_WARNING_ID_MANY_SCALAR_BRACES = 32,
    CHECK_WARNING_ID_INITIALIZER_OVERRIDES = 33,
    CHECK_WARNING_ID_UNDEFINED_INTERNAL = 34,
    CHECK_WARNING_ID_C23_PARAMETER = 35,
    CHECK_WARNING_ID_UNRECOGNIZED_PRAGMA = 36,
    CHECK_WARNING_ID_IGNORED_PRAGMA = 37,
    CHECK_WARNING_ID_SOURCE_OPENMP = 38,
    CHECK_WARNING_ID_LIBRARY_REDECLARATION = 39,
    CHECK_WARNING_ID_BUILTIN_HEADER = 40,
    CHECK_WARNING_ID_UNKNOWN_ATTRIBUTE = 41,
    CHECK_WARNING_ID_DIVISION_BY_ZERO = 42,
    CHECK_WARNING_ID_CONSTANT_CONVERSION = 43,
    CHECK_WARNING_ID_ARRAY_BOUNDS = 44,
    CHECK_WARNING_ID_SIGN_COMPARE = 45,
    CHECK_WARNING_ID_UNUSED_COMPARISON = 46,
    CHECK_WARNING_ID_UNUSED_VALUE = 47,
    CHECK_WARNING_ID_LOGICAL_NOT_PARENTHESES = 48,
    CHECK_WARNING_ID_PARENTHESES = 49,
    CHECK_WARNING_ID_EMPTY_BODY = 50,
    CHECK_WARNING_ID_SELF_ASSIGN = 51,
    CHECK_WARNING_ID_RETURN_STACK_ADDRESS = 52,
    CHECK_WARNING_ID_FORMAT = 53,
    CHECK_WARNING_ID_FORMAT_SECURITY = 54,
    CHECK_WARNING_ID_UNUSED_VARIABLE = 55,
    CHECK_WARNING_ID_UNUSED_FUNCTION = 56,
    CHECK_WARNING_ID_UNUSED_PARAMETER = 57,
    CHECK_WARNING_ID_UNINITIALIZED = 58,
    CHECK_WARNING_ID_SWITCH = 59,
    CHECK_WARNING_ID_DANGLING_ELSE = 60,
    CHECK_WARNING_ID_UNUSED_BUT_SET_PARAMETER = 61,
    CHECK_WARNING_ID_UNUSED_CONST_VARIABLE = 62,
    CHECK_WARNING_ID_FORMAT_EXTRA_ARGS = 63,
    CHECK_WARNING_ID_FORMAT_INSUFFICIENT_ARGS = 64,
    CHECK_WARNING_ID_FORMAT_INVALID_SPECIFIER = 65,
    CHECK_WARNING_ID_EMPTY_CASE_RANGE = 66,
    CHECK_WARNING_ID_GCC_COMPAT = 67,
    CHECK_WARNING_ID_GNU_ALIGNOF_EXPRESSION = 68,
    CHECK_WARNING_ID_DEPRECATED_DECLARATIONS = 69,
    CHECK_WARNING_ID_CFSTRING_LITERAL = 70,
    CHECK_WARNING_ID_UNSUPPORTED_AVAILABILITY_GUARD = 71,
    CHECK_WARNING_ID_AVAILABILITY = 72,
    CHECK_WARNING_ID_COUNTED_BY_ELEMENT = 73,
    CHECK_WARNING_ID_EXTERN_INITIALIZER = 74,
    CHECK_WARNING_ID_DEPRECATED_ATTRIBUTES = 75,
    CHECK_WARNING_ID_UNKNOWN_SANITIZERS = 76,
    CHECK_WARNING_ID_OVERFLOW_BEHAVIOR = 77,
    CHECK_WARNING_ID_NSOBJECT_ATTRIBUTE = 78,
    CHECK_WARNING_ID_INDEPENDENT_CLASS = 79,
    CHECK_WARNING_ID_ASSUME = 80,
    CHECK_WARNING_ID_DUPLICATE_DECLSPEC = 81,
    CHECK_WARNING_ID_INVALID_NORETURN = 82,
    CHECK_WARNING_ID_PRIVATE_EXTERN = 83,
    CHECK_WARNING_ID_LITERAL_CONVERSION = 84,
    CHECK_WARNING_ID_WEAK_UNDECLARED = 85,
    CHECK_WARNING_ID_REDEFINE_EXTNAME = 86,
    CHECK_WARNING_ID_THREAD_SAFETY_ATTRIBUTES = 87,
    CHECK_WARNING_ID_NODEREF = 88,
    CHECK_WARNING_ID_EXCESSIVE_REGSAVE = 89,
    CHECK_WARNING_ID_TCB_ENFORCEMENT = 90,
    CHECK_WARNING_ID_INVALID_VERSION_AVAILABILITY = 91,
    // An unknown escape sequence in an unevaluated string literal, before its error (#147): the driver's alone, no event's.
    CHECK_WARNING_ID_UNKNOWN_ESCAPE_SEQUENCE = 92,
    CHECK_WARNING_ID_VOID_PTR_DEREFERENCE = 93,
    // An ordinary character constant of more than one character (#1447): two or three, or past four, -Wmultichar's; four,
    // -Wfour-char-constants' (ignored by default); past four, clang's warning of no option too.
    CHECK_WARNING_ID_MULTICHAR = 94,
    CHECK_WARNING_ID_FOUR_CHAR_CONSTANTS = 95,
    CHECK_WARNING_ID_CHARACTER_TOO_LONG = 96,
    CHECK_WARNING_ID_NULL_DEREFERENCE = 97,
    // A warning diagnose_if's condition gives (#1447, c_check_condition.c): -Wuser-defined-warnings.
    CHECK_WARNING_ID_USER_DEFINED_WARNINGS = 98,
    // clang's -Wfunction-multiversion (#1447, c_check_cpu_dispatch.c): a cpu_specific or cpu_dispatch CPU list with two
    // names of one mangling, and a cpu_dispatch function's body.
    CHECK_WARNING_ID_FUNCTION_MULTIVERSION = 99,
    CHECK_WARNING_ID_UNUSED_RESULT = 100,
    // A signed `<<` converted to _Bool (#1447, clang's DiagnoseIntInBoolContext): -Wint-in-bool-context, in -Wmost and so
    // -Wall. Its constant forms, and a conditional of integer constants, are -Wtautological-constant-compare's, on by default.
    CHECK_WARNING_ID_INT_IN_BOOL_CONTEXT = 101,
    CHECK_WARNING_ID_TAUTOLOGICAL_CONSTANT_COMPARE = 102,
    // A constant a bit-field's assignment or initialization truncates (#1447, clang's AnalyzeBitFieldAssignment):
    // -Wbitfield-constant-conversion, and its 1 to a signed one-bit bit-field, -Wsingle-bit-bitfield-constant-conversion
    // under it, both under -Wconstant-conversion and on by default.
    CHECK_WARNING_ID_BITFIELD_CONSTANT_CONVERSION = 103,
    CHECK_WARNING_ID_SINGLE_BIT_BITFIELD_CONSTANT_CONVERSION = 104,
    // The usual arithmetic conversions of an enumeration and another enumeration or a floating type (#1447, clang's
    // checkEnumArithmeticConversions): -Wenum-compare's comparisons, on by default; -Wenum-enum-conversion's arithmetic and
    // bitwise operations, -Wenum-compare-conditional's conditionals and -Wenum-float-conversion's mixes with a floating
    // type, under -Wenum-conversion and so -Wconversion; and -Wanon-enum-enum-conversion's, an unnamed enumeration's.
    CHECK_WARNING_ID_ENUM_COMPARE = 105,
    CHECK_WARNING_ID_ENUM_ENUM_CONVERSION = 106,
    CHECK_WARNING_ID_ENUM_COMPARE_CONDITIONAL = 107,
    CHECK_WARNING_ID_ENUM_FLOAT_CONVERSION = 108,
    CHECK_WARNING_ID_ANON_ENUM_ENUM_CONVERSION = 109,
    // A for loop's condition variables its loop never changes, and its variable both its header and its body's last
    // statement increment or decrement (#1447, clang's CheckForLoopConditionalStatement and CheckForRedundantIteration):
    // -Wfor-loop-analysis, off by default, under -Wloop-analysis and -Wmost and so -Wall.
    CHECK_WARNING_ID_FOR_LOOP_ANALYSIS = 110,
    // An implicit conversion from one named enumeration to another (#1447, the end of clang's CheckImplicitConversion), an
    // enumerator taken as its enumeration: -Wimplicit-enum-enum-cast, on by default, under -Wenum-conversion.
    CHECK_WARNING_ID_IMPLICIT_ENUM_ENUM_CAST = 111,
    // A tag a prototype's parameter list declares first (#1447, clang's ActOnTag): -Wvisibility, on by default.
    CHECK_WARNING_ID_VISIBILITY = 112,
    // A C23 record's redefinition whose attributes differ (#1447, c_check_tag_compatible.c): clang's -Wodr, an error by
    // default (check_input_odr_severity).
    CHECK_WARNING_ID_ODR = 113,
    // An encoding prefix on an unevaluated string literal (#1447): -Winvalid-unevaluated-string, on by default.
    CHECK_WARNING_ID_INVALID_UNEVALUATED_STRING = 114,
    // -pedantic's warnings of an unevaluated string literal's escapes (#1447): a GNU one's (-Wpedantic) and a delimited or
    // named one's (-Wdelimited-escape-sequence-extension), off by default, extensions -pedantic gives.
    CHECK_WARNING_ID_NONSTANDARD_ESCAPE = 115,
    CHECK_WARNING_ID_DELIMITED_ESCAPE = 116,
    // A target_clones attribute that mixes a string of several versions with other strings (#1838, clang's
    // SemaX86::checkTargetClonesAttr): -Wtarget-clones-mixed-specifiers, on by default, under -Wfunction-multiversion.
    CHECK_WARNING_ID_TARGET_CLONES_MIXED_SPECIFIERS = 117,
    // __builtin_cpu_supports of a feature clang doesn't know (#1843, clang's SemaX86 validateCpuSupports): its warning of no
    // option, whose call is false.
    CHECK_WARNING_ID_INVALID_CPU_SUPPORTS = 118,
    // An alias whose function type isn't its aliasee's (#1849, clang's code generation at -c): -Wattribute-alias. (Its ID
    // past the ones other pull requests take.)
    CHECK_WARNING_ID_ATTRIBUTE_ALIAS = 119,
    // A call's argument whose type its type tag doesn't match (#1447, clang's CheckArgumentWithTypeTag, the attributes
    // argument_with_type_tag, pointer_with_type_tag and type_tag_for_datatype): -Wtype-safety, on by default.
    CHECK_WARNING_ID_TYPE_SAFETY = 120,
    // An unevaluated operand with a side effect (#1447, clang's CheckUnaryExprOrTypeTraitOperand and
    // CreateGenericSelectionExpr): -Wunevaluated-expression, on by default, under -Wunused-value and so -Wunused and -Wall.
    CHECK_WARNING_ID_UNEVALUATED_EXPRESSION = 121,
    // An enum's fixed underlying type with const or volatile, which it drops (#1952, clang's ActOnTag):
    // -Wunderlying-cv-qualifier-ignored, on by default.
    CHECK_WARNING_ID_UNDERLYING_CV_QUALIFIER = 122,
    // A `#pragma pack (push, ...)` left open at the unit's end, or a pack value an included file changes (#1849, clang's
    // DiagnoseUnterminatedPragmaAlignPack): -Wpragma-pack, on by default, under -Wpragmas.
    CHECK_WARNING_ID_PRAGMA_PACK = 123,
    // `#pragma pack(show)`'s value, and a pop with both a name and an alignment (#1849, clang's ActOnPragmaPack): warnings
    // of no option.
    CHECK_WARNING_ID_PRAGMA_PACK_NOTICE = 124,
    // A C-style cast from a pointer to a narrower integer type (#1943, clang's CheckCStyleCast), on by default:
    // -Wpointer-to-int-cast's, with -Wvoid-pointer-to-int-cast's from a pointer to void under it, and to an enumeration
    // -Wpointer-to-enum-cast's, with -Wvoid-pointer-to-enum-cast's under it.
    CHECK_WARNING_ID_POINTER_TO_INT_CAST = 125,
    CHECK_WARNING_ID_VOID_POINTER_TO_INT_CAST = 126,
    CHECK_WARNING_ID_POINTER_TO_ENUM_CAST = 127,
    CHECK_WARNING_ID_VOID_POINTER_TO_ENUM_CAST = 128,
    // An object whose tentative definitions leave it an array of unknown bound at the unit's end (#2238, clang's
    // ActOnEndOfTranslationUnit): -Wtentative-definition-array, on by default.
    CHECK_WARNING_ID_TENTATIVE_ARRAY = 129,
    // swift_name's and swift_async_name's Swift name that doesn't fit its declaration (#1447, clang's SemaSwift::DiagnoseName):
    // -Wswift-name-attribute, on by default. (Its ID past the ones other pull requests take.)
    CHECK_WARNING_ID_SWIFT_NAME_ATTRIBUTE = 130,
    // A generic selection's association of array type or of a qualified type, which its controlling expression's lvalue
    // conversion never selects (#1447, clang's CreateGenericSelectionExpr): -Wunreachable-code-generic-assoc, on by
    // default, under -Wunreachable-code.
    CHECK_WARNING_ID_UNREACHABLE_GENERIC_ASSOC = 131,
    // Two unsequenced modifications of a variable, or one and a read of it (#1953, clang's SequenceChecker,
    // c_check_unsequenced.c): -Wunsequenced, on by default, under -Wsequence-point and so -Wmost and -Wall. (Its ID past
    // -Wunreachable-code-generic-assoc's, 131.)
    CHECK_WARNING_ID_UNSEQUENCED = 132,
    // A const object, or a struct with a const member, without an initializer (#2168, clang's -Wdefault-const-init-*): its
    // automatic storage's, default on, and its static storage's, off by default.
    CHECK_WARNING_ID_DEFAULT_CONST_INIT_VAR_UNSAFE = 133,
    CHECK_WARNING_ID_DEFAULT_CONST_INIT_FIELD_UNSAFE = 134,
    CHECK_WARNING_ID_DEFAULT_CONST_INIT_VAR = 135,
    // -Wc++-compat's own policy, which no event gives: clang's fake diagnostic in that group
    // (warn_cxx_compat_hack_fake_diagnostic_do_not_emit), whose policy makes the unsafe default-const-init words say "and
    // is incompatible with C++" (#2168).
    CHECK_WARNING_ID_CXX_COMPAT = 136,
    // GCC's cast to a union from a member's type (#2301, clang's CheckCStyleCast): -Wgnu-union-cast, an extension off by
    // default, under -Wgnu and -Wpedantic. (Its ID past -Wc++-compat's, 136.)
    CHECK_WARNING_ID_GNU_UNION_CAST = 137,
    // GNU's designators (#2202, clang's parser's ParseInitializerWithPotentialDesignator): an array designation without its
    // `=` and an old-style `name:` field designator, on by default, and an array range designator, -pedantic's, all
    // -Wgnu-designator's.
    CHECK_WARNING_ID_GNU_DESIGNATOR = 138,
    CHECK_WARNING_ID_GNU_ARRAY_RANGE = 139,
    // An integer added to a string literal (#2190, clang's diagnoseStringPlusInt): -Wstring-plus-int, on by default.
    CHECK_WARNING_ID_STRING_PLUS_INT = 140,
    // An unparenthesized `+` or `-` as a shift's operand (#2264, clang's DiagnoseAdditionInShift): -Wshift-op-parentheses,
    // on by default, under -Wparentheses.
    CHECK_WARNING_ID_SHIFT_OP_PARENTHESES = 141,
    // sizeof of a binary operator whose operand is an array decayed to the operator's own pointer type (#2264, clang's
    // warnOnSizeofOnArrayDecay): -Wsizeof-array-decay, on by default.
    CHECK_WARNING_ID_SIZEOF_ARRAY_DECAY = 142,
    // A relational comparison whose left operand is one, unparenthesized (#2264, clang's diagnoseChainedComparison):
    // -Wparentheses', an error by default.
    CHECK_WARNING_ID_CHAINED_COMPARISON = 143,
    // An asm label on an automatic variable (#2370, clang's warn_asm_label_on_auto_decl): in no group, on by default.
    CHECK_WARNING_ID_ASM_LABEL_ON_AUTO = 144,
    // An alignment builtin's alignment of 1 (#2221, clang's SemaBuiltinAlignment): align_up's and align_down's "aligning a
    // value to 1 byte is a no-op", is_aligned's "the result of checking whether a value is aligned to 1 byte is always
    // true", -Wtautological-compare's, on by default.
    CHECK_WARNING_ID_ALIGNMENT_NO_OP = 145,
    CHECK_WARNING_ID_ALIGNMENT_ALWAYS_TRUE = 146,
    // A cast of a struct or a union to its own type (#2375, clang's CheckCStyleCast, ext_typecheck_cast_nonscalar):
    // -Wpedantic's own, off by default.
    CHECK_WARNING_ID_NONSCALAR_SAME_CAST = 147,
    // A C23 attribute list before C23 (#2409): -Wc23-extensions' clang extension, off by default, -pedantic's.
    CHECK_WARNING_ID_C23_ATTRIBUTES = 148,
    // An enum's fixed underlying type in a declaration that isn't its own alone (#2213, clang's ParseEnumSpecifier,
    // ext_enum_base_in_type_specifier): -Welaborated-enum-base, an error by default (BUSTER_CHECK_WARNING_DEFAULT_ERROR).
    CHECK_WARNING_ID_ELABORATED_ENUM_BASE = 149,
    // A direct call's vector argument or result wider than 128 bits where neither the caller nor the callee has the AVX
    // feature that passes it (#2367, clang's warn_avx_calling_convention): -Wpsabi, on by default, at -c alone.
    CHECK_WARNING_ID_PSABI = 150,
    // A struct or union without named members (#2409, clang's ext_empty_struct_union and ext_no_named_members_in_struct_union):
    // -Wgnu-empty-struct, off by default, -pedantic's.
    CHECK_WARNING_ID_GNU_EMPTY_STRUCT = 151,
    // A local variable only set (#2409, clang's DiagnoseUnusedButSetDecl): -Wunused-but-set-variable, -Wunused's, -Wall's.
    // Its event is an UNUSED_VARIABLE one whose payload.data is 1.
    CHECK_WARNING_ID_UNUSED_BUT_SET_VARIABLE = 152,
    // A folded signed `<<` whose result sets its type's sign bit (#2264, clang's DiagnoseBadShiftValues):
    // -Wshift-sign-overflow, off by default.
    CHECK_WARNING_ID_SHIFT_SIGN_OVERFLOW = 153,
    // An integer constant converted to an enumeration that none of its enumerators equals (#2264, clang's
    // DiagnoseAssignmentEnum): -Wassign-enum, off by default.
    CHECK_WARNING_ID_ASSIGN_ENUM = 154,
    // A function's label that no goto and no address names (#2264, clang's DiagnoseUnusedDecl of a LabelDecl):
    // -Wunused-label, under -Wunused and so -Wmost and -Wall.
    CHECK_WARNING_ID_UNUSED_LABEL = 155,
    // clang's -Wtautological-constant-out-of-range-compare (#2218), on by default, in -Wtautological-constant-compare.
    CHECK_WARNING_ID_TAUTOLOGICAL_OUT_OF_RANGE_COMPARE = 156,
    // A block-scope typedef that is never used (#2264, clang's emitAndClearUnusedLocalTypedefWarnings): -Wunused-local-typedef,
    // off by default, under -Wunused and so -Wmost and -Wall.
    CHECK_WARNING_ID_UNUSED_LOCAL_TYPEDEF = 157,
    // clang's warnings that default to errors, of a conversion it still makes (#1963): an integer and a pointer either way
    // (-Wint-conversion, -Wconversion's and so -Wnon-gcc's), pointers to incompatible types (-Wincompatible-pointer-types)
    // and to incompatible function types (-Wincompatible-function-pointer-types, under it), and a void function's value or a
    // non-void function's missing one (-Wreturn-mismatch, -Wreturn-type's and so -Wmost's and -Wall's). Each is an error
    // unless an option or a pragma demotes or ignores it (BUSTER_CHECK_RELAXED_TOKEN).
    CHECK_WARNING_ID_INT_CONVERSION = 158,
    CHECK_WARNING_ID_INCOMPATIBLE_POINTER_TYPES = 159,
    CHECK_WARNING_ID_INCOMPATIBLE_FUNCTION_POINTER_TYPES = 160,
    CHECK_WARNING_ID_RETURN_MISMATCH = 161,
    // Clang strips an atomic enum base before checking its integer type (#2492), an error by default.
    CHECK_WARNING_ID_UNDERLYING_ATOMIC_QUALIFIER = 162,
    // Member access on an atomic struct/union (#2444): a deferred runtime warning that defaults to an error.
    CHECK_WARNING_ID_ATOMIC_ACCESS = 163,
    // Zero-size records and constant arrays (#2409), both ignored by default. Only the array warning is pedantic's.
    CHECK_WARNING_ID_CXX_ZERO_SIZE_RECORD = 164,
    CHECK_WARNING_ID_ZERO_LENGTH_ARRAY = 165,
    // clang's CFG builder's observer (#2990, AnalysisBasedWarnings' LogicalErrorHandler, c_check_program_cfg.c): an
    // equality of a bitwise operator with a literal it can't give and a `|` of a nonzero literal
    // (-Wtautological-bitwise-compare), a logical operator of two comparisons of one operand that is always one value
    // (-Wtautological-overlap-compare) and of a value and its negation (-Wtautological-negation-compare). All three are
    // -Wtautological-compare's, so -Wmost's and -Wall's, off by default.
    CHECK_WARNING_ID_TAUTOLOGICAL_BITWISE_COMPARE = 166,
    CHECK_WARNING_ID_TAUTOLOGICAL_OVERLAP_COMPARE = 167,
    CHECK_WARNING_ID_TAUTOLOGICAL_NEGATION_COMPARE = 168,
    // An integer logical operator with a non-boolean constant right operand (#2900), on by default, no parent group.
    CHECK_WARNING_ID_CONSTANT_LOGICAL_OPERAND = 169,
    // A floating value converted implicitly to a floating type of lower rank (#1875, clang's CheckImplicitConversion and
    // AnalyzeCompoundAssignment): "implicit conversion loses floating-point precision", and a compound assignment's
    // computation stored back, -Wimplicit-float-conversion's, off by default, under -Wconversion. (-Wliteral-range's
    // floating comparison with a literal its other operand's type can't hold is CHECK_WARNING_ID_LITERAL_RANGE's.)
    CHECK_WARNING_ID_IMPLICIT_FLOAT_CONVERSION = 170,
    // A character literal added to a character pointer (#2406, clang's diagnoseStringPlusChar): on by default,
    // independently of -Wstring-plus-int, which can also diagnose the same addition.
    CHECK_WARNING_ID_STRING_PLUS_CHAR = 171,
    // A cleanup function's pointer parameter more aligned than its variable's type (#1844, clang's CheckArgAlignment in
    // handleCleanupAttr): -Walign-mismatch, on by default.
    CHECK_WARNING_ID_ALIGN_MISMATCH = 172,
    // An integer converted implicitly to a real floating type whose significand its likely range is wider than (#3339,
    // clang's CheckImplicitConversion with TryGetExprRange's approximate range): "implicit conversion from 'int' to 'float'
    // may lose precision", -Wimplicit-int-float-conversion's, off by default, under -Wimplicit-float-conversion; and an
    // integer constant expression that changes value there, "implicit conversion from 'int' to 'float' changes value from
    // 16777217 to 16777216", -Wimplicit-const-int-float-conversion's, on by default, under it in turn.
    CHECK_WARNING_ID_IMPLICIT_INT_FLOAT_CONVERSION = 173,
    CHECK_WARNING_ID_IMPLICIT_CONST_INT_FLOAT_CONVERSION = 174,
    // A floating value converted implicitly to a floating type of a higher rank (#3339, CheckImplicitConversion's
    // warn_impcast_double_promotion): "implicit conversion increases floating-point precision", every implicit conversion
    // (the usual arithmetic conversions' operands and the default argument promotions too), off by default, in no group but
    // -Weverything.
    CHECK_WARNING_ID_DOUBLE_PROMOTION = 175,
    // A call of an absolute value function (abs to llabs, fabsf to fabsl, cabsf to cabsl, a library builtin's or its
    // __builtin_ spelling) whose argument it doesn't suit (#2914, clang's CheckAbsoluteValueFunction): -Wabsolute-value,
    // on by default.
    CHECK_WARNING_ID_ABSOLUTE_VALUE = 176,
    // A C-style cast to a pointer from an integer type narrower than it, that is no integer constant expression (#2914,
    // clang's checkIntToPointerCast), on by default: -Wint-to-pointer-cast's, with -Wint-to-void-pointer-cast's to a
    // pointer to void under it.
    CHECK_WARNING_ID_INT_TO_POINTER_CAST = 177,
    CHECK_WARNING_ID_INT_TO_VOID_POINTER_CAST = 178,
    // Common expression and library-call warnings (#1394).
    CHECK_WARNING_ID_TAUTOLOGICAL_SELF_COMPARE,
    CHECK_WARNING_ID_POINTER_BOOL_CONVERSION,
    CHECK_WARNING_ID_TAUTOLOGICAL_POINTER_COMPARE,
    CHECK_WARNING_ID_STRING_COMPARE,
    CHECK_WARNING_ID_NONNULL,
    CHECK_WARNING_ID_FORTIFY_SOURCE,
    CHECK_WARNING_ID_SIZEOF_POINTER_MEMACCESS,
    CHECK_WARNING_ID_PARENTHESES_EQUALITY,
    CHECK_WARNING_ID_SWITCH_BOOL,
    CHECK_WARNING_ID_CHAR_SUBSCRIPTS,
    CHECK_WARNING_ID_SIZEOF_ARRAY_ARGUMENT,
    CHECK_WARNING_ID_FORMAT_SIGNEDNESS,
    CHECK_WARNING_ID_FORMAT_NONLITERAL,
    CHECK_WARNING_ID_FORMAT_ZERO_LENGTH,
    CHECK_WARNING_ID_MISSING_FORMAT_ATTRIBUTE,
    // A file-scope definition with external linkage and no preceding non-defining declaration (#2222).
    CHECK_WARNING_ID_MISSING_VARIABLE_DECLARATIONS,
    CHECK_WARNING_ID_LOGICAL_OP_PARENTHESES,
    CHECK_WARNING_ID_ENUM_FORWARD_REFERENCE,
    CHECK_WARNING_ID_ASSUME_ALIGNED_LIMIT,
    CHECK_WARNING_ID_COMPLEX_COMPONENT_INIT,
    CHECK_WARNING_ID_SIZEOF_ARRAY_DIV,
    CHECK_WARNING_ID_SIZEOF_POINTER_DIV,
    CHECK_WARNING_ID_MAIN_RETURN_TYPE,
    CHECK_WARNING_ID_MEMSET_TRANSPOSED_ARGS,
    CHECK_WARNING_ID_POINTER_COMPARE,
    CHECK_WARNING_ID_XOR_USED_AS_POW,
    CHECK_WARNING_ID_MAIN_STATIC,
    CHECK_WARNING_ID_MAIN_VARIADIC,
    CHECK_WARNING_ID_MAIN_ONE_PARAMETER,
    CHECK_WARNING_ID_MAIN_VARIABLE,
    // A conditional whose condition is an unparenthesized `&` or `|` with a right operand that looks like a truth (#4422).
    CHECK_WARNING_ID_BITWISE_CONDITIONAL_PARENTHESES,
    // A K&R definition's parameter whose promoted type a library builtin's prototype doesn't accept, but its declared
    // type does up to qualifiers: clang's GNU merge of the definition with the builtin (#4535).
    CHECK_WARNING_ID_KNR_PROMOTED_PARAMETER,
    // A scalar member or element of an aggregate initialized by one value in braces of its own (#4531).
    CHECK_WARNING_ID_BRACED_SCALAR_INIT,
    // A switch on a constant integer condition that no case matches and that has no default (#4744): on by
    // default, in no group (clang's -Wno-switch does not turn it off, -w and -Wno-everything do).
    CHECK_WARNING_ID_NO_CASE_MATCHING_SWITCH,
    // `_ExtInt`, deprecated for `_BitInt` (#4882, clang's ParseDeclarationSpecifiers): -Wdeprecated-type, on by
    // default, at the keyword. (Its ID past the ones other pull requests take.)
    CHECK_WARNING_ID_DEPRECATED_TYPE,
    // A call of a function declared with the warning attribute (#4744, clang's DiagnoseAttribute): -Wattribute-warning,
    // on by default, given only where an object is emitted.
    CHECK_WARNING_ID_ATTRIBUTE_WARNING,
    // A const or volatile qualifier on a function type, which clang drops (#4744): each qualifier, at its token, with
    // payload.first_type the function type, payload.name the qualifier's canonical name and payload.data the typedef
    // declaration that spells it.
    CHECK_WARNING_ID_IGNORED_QUALIFIERS,
    // A hosted main declared _Noreturn (#4744): -Wmain, on by default.
    CHECK_WARNING_ID_MAIN_NORETURN,
    // A va_arg whose type an argument is promoted from, or that is an array type (#4858):
    // -Wvarargs, on by default.
    CHECK_WARNING_ID_VARARGS,
    // A function redeclaration whose array parameter's bound differs from the earlier declaration's (#4899,
    // clang's -Warray-parameter, in -Wall).
    CHECK_WARNING_ID_ARRAY_PARAMETER,
    CHECK_WARNING_ID_COUNT,
};

typedef enum CheckWarningEventKind
{
    CHECK_WARNING_EVENT_MESSAGE,
    CHECK_WARNING_EVENT_LATE_ATTRIBUTE,
    CHECK_WARNING_EVENT_GNU_INLINE_WITHOUT_INLINE,
    CHECK_WARNING_EVENT_GNU_ARRAY_FOLD,
    CHECK_WARNING_EVENT_GNU_ICE_FOLD,
    CHECK_WARNING_EVENT_NON_LITERAL_NULL,
    CHECK_WARNING_EVENT_LITERAL_OVERFLOW,
    CHECK_WARNING_EVENT_LITERAL_UNDERFLOW,
    CHECK_WARNING_EVENT_ORDERED_POINTER_INTEGER,
    CHECK_WARNING_EVENT_EMPTY_DECLARATION,
    CHECK_WARNING_EVENT_TYPEDEF_NAMELESS,
    CHECK_WARNING_EVENT_STANDALONE_SPECIFIER,
    CHECK_WARNING_EVENT_PLAIN_COMPLEX,
    CHECK_WARNING_EVENT_VARIABLE_SIZED_MEMBER,
    CHECK_WARNING_EVENT_STATIC_LOCAL_INLINE,
    CHECK_WARNING_EVENT_MANY_SCALAR_BRACES,
    CHECK_WARNING_EVENT_INITIALIZER_OVERRIDES,
    CHECK_WARNING_EVENT_UNDEFINED_INTERNAL,
    CHECK_WARNING_EVENT_C23_PARAMETER,
    // A retained directive, including at parser EOF; source and payload.token are PP coordinates. With
    // BUSTER_CHECK_WARNING_SYMBOL_PRAGMA, payload.data names its symbol-pragma history record plus one.
    CHECK_WARNING_EVENT_PRAGMA,
    CHECK_WARNING_EVENT_LIBRARY_REDECLARATION,
    CHECK_WARNING_EVENT_BUILTIN_HEADER,
    // An attribute clang doesn't know, which it ignores (#147): payload.name its name's identifier, payload.data its scope's
    // (0 for none) with BUSTER_CHECK_WARNING_STANDARD_ATTRIBUTE where it is a C23 attribute ([[...]]) rather than GNU's.
    CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE,
    // `__clang__`'s expansion where a C23 attribute's scope or name goes, which clang reads as `_Clang` (#147, c_parser.c's
    // parse_clang_scope_numbers): -Wignored-attributes' warning at it. payload.data enables the declaration's replacement.
    CHECK_WARNING_EVENT_CLANG_MACRO_SCOPE,
    CHECK_WARNING_EVENT_UNUSED_VARIABLE,
    CHECK_WARNING_EVENT_UNUSED_FUNCTION,
    CHECK_WARNING_EVENT_UNUSED_PARAMETER,
    // A label no goto or address names (#2264): "unused label 'l'" at its name, or a local label's at its `__label__`
    // list's, published as the function's body ends.
    CHECK_WARNING_EVENT_UNUSED_LABEL,
    // A block-scope typedef no use names (#2264, -Wunused-local-typedef), at its name, completed at the unit's end: payload.name
    // its name. Published after the unused file-scope declarations, under their gate (check_driver_unit_end_split).
    CHECK_WARNING_EVENT_UNUSED_LOCAL_TYPEDEF,
    // An attribute on a declaration of none of its subjects (#147, check_input_attribute_subjects): its payload as
    // CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE's, -Wignored-attributes' warning.
    CHECK_WARNING_EVENT_ATTRIBUTE_SUBJECT,
    // A function type's attribute on a declarator of no function type (#147, check_input_attribute_type_warnings):
    // payload.name the attribute's name, payload.first_type the type there, payload.data its typedef spelling;
    // payload.token its declarator name (an abstract declarator's position) and second_type its full type retain
    // occurrence-specific parentheses.
    CHECK_WARNING_EVENT_FUNCTION_TYPE_ATTRIBUTE,
    CHECK_WARNING_EVENT_NONSTRING_TYPE,
    CHECK_WARNING_EVENT_TRANSPARENT_UNION,
    // A GNU attribute GCC knows after a function definition's declarator (clang's parser's warning, #147): payload.name
    // its name as written.
    CHECK_WARNING_EVENT_GCC_ATTRIBUTE_POSITION,
    // nonnull's warnings (clang's handleNonNullAttr, #147): an index of a parameter that is no pointer, a function of no
    // pointer parameter, and arguments on a parameter's. payload.name the attribute's name, payload.data its scope's
    // (0 for none) with BUSTER_CHECK_WARNING_STANDARD_ATTRIBUTE.
    CHECK_WARNING_EVENT_NONNULL_POINTERS,
    CHECK_WARNING_EVENT_NONNULL_NO_POINTERS,
    CHECK_WARNING_EVENT_NONNULL_PARAMETER_ARGUMENTS,
    // A C23 declaration attribute after a declarator chunk (#147, check_input_standard_place); a gnu:: type attribute
    // there (-Wgcc-compat); a calling convention x86-64 hasn't on a function; an attribute clang ignores in that syntax
    // or place (noderef, vector_size). Payload as CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE's.
    CHECK_WARNING_EVENT_TYPE_POSITION,
    CHECK_WARNING_EVENT_GCC_TYPE_ATTRIBUTE,
    CHECK_WARNING_EVENT_CONVENTION_UNSUPPORTED,
    CHECK_WARNING_EVENT_ATTRIBUTE_IGNORED,
    // A tag declaration's attribute (#147, check_input_tag_attribute_warning): after a bare declaration's name (its tag's
    // keyword in data: 0 struct, 1 union, 2 enum), or after the tag's definition (data as above, a note at it).
    CHECK_WARNING_EVENT_TAG_ATTRIBUTE_PLACE,
    CHECK_WARNING_EVENT_TAG_ATTRIBUTE_DEFINED,
    // A GNU declaration attribute in a type name (#147, check_input_attribute_in_type_name), named as written.
    CHECK_WARNING_EVENT_TYPE_NAME_ATTRIBUTE,
    // _Alignof or alignof of an expression (#147, check_input_alignof_expression): its keyword in the payload's name.
    CHECK_WARNING_EVENT_ALIGNOF_EXPRESSION,
    // A use of what a deprecated attribute marks (#147, check_input_deprecated_uses): the used name, and the attribute's
    // message's string token in the payload's token (or none).
    CHECK_WARNING_EVENT_DEPRECATED_USE,
    // A CFString builtin's literal that isn't UTF-8 (#148, check_input_cfstring_literal), at the literal.
    CHECK_WARNING_EVENT_CFSTRING_TRUNCATED,
    // A __builtin_available that guards nothing (#148, check_input_availability_prepare), at its keyword, and a version
    // whose separators differ (`1.2_3`), at its number.
    CHECK_WARNING_EVENT_UNGUARDED_AVAILABILITY,
    CHECK_WARNING_EVENT_VERSION_SEPARATORS,
    // A counted_by family attribute on a flexible array member of structs with flexible array members (#148,
    // check_input_counted_by_member), which clang drops: payload.first_type the element's type, payload.name the
    // attribute's kind less one.
    CHECK_WARNING_EVENT_COUNTED_BY_ELEMENT,
    // -Wignored-attributes' warnings of attributes clang's handlers ignore (#147, check_input_attribute_subjects): weak_import
    // on a definition, and internal_linkage on a parameter (named as CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE's are), at the
    // attribute; internal_linkage on a variable of local storage, at the variable's name; nocf_check without -fcf-protection,
    // at the attribute (check_input_attribute_read_item).
    CHECK_WARNING_EVENT_ATTRIBUTE_DEFINITION,
    CHECK_WARNING_EVENT_ATTRIBUTE_VARIABLES_FUNCTIONS,
    CHECK_WARNING_EVENT_INTERNAL_LINKAGE_LOCAL,
    CHECK_WARNING_EVENT_NOCF_CHECK_IGNORED,
    // A file-scope extern variable's initializer (clang's warn_extern_init), at the variable's name.
    CHECK_WARNING_EVENT_EXTERN_INITIALIZER,
    // mode's vector mode (#147, check_input_attribute_mode: -Wdeprecated-attributes), at the attribute.
    CHECK_WARNING_EVENT_VECTOR_MODE,
    // alloc_size's and alloc_align's function that returns no pointer (#147, -Wignored-attributes), at the attribute, named
    // as CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE's are.
    CHECK_WARNING_EVENT_RETURN_POINTERS,
    CHECK_WARNING_EVENT_ATTRIBUTE_SIGNATURE_IGNORED,
    CHECK_WARNING_EVENT_RETURN_POINTERS_REFERENCES,
    // An argument clang's handler doesn't know (#147, -Wignored-attributes): visibility's string, at it, and format's kind,
    // at the attribute; named as CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE's are, the argument's token in the payload's token
    // (a string literal's, with those after it, or an identifier, without a keyword's underscores).
    CHECK_WARNING_EVENT_ARGUMENT_UNSUPPORTED,
    // format's first argument to check on a function that isn't variadic (#147, -Wgcc-compat), at the declaration's name,
    // named as CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE's are.
    CHECK_WARNING_EVENT_GCC_VARIADIC,
    // A declaration in a for statement's first clause before C99 (#4644, -Wgcc-compat), at its first token: "GCC does
    // not allow variable declarations in for loop initializers before C99".
    CHECK_WARNING_EVENT_GCC_FOR_DECLARATION,
    // target's string clang's checkTargetAttr doesn't take (#147, check_input_target_warning), at the string: the string's
    // first token in the payload's token, the warning's case and its piece of the string in its data.
    CHECK_WARNING_EVENT_TARGET_UNSUPPORTED,
    // no_sanitize's sanitizer clang doesn't know (-Wunknown-sanitizers), at its string, and one a variable of static
    // storage can't take, at the variable's name (-Wignored-attributes): the string's first token in the payload's token,
    // named as CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE's are.
    CHECK_WARNING_EVENT_UNKNOWN_SANITIZER,
    CHECK_WARNING_EVENT_SANITIZER_GLOBAL,
    // A function type's attribute on a tag's declaration (#147, check_input_attribute_subjects): "'X' attribute only applies
    // to functions and methods", named as CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE's are.
    CHECK_WARNING_EVENT_FUNCTIONS_METHODS,
    // The retain-ownership attributes' warnings (#147, check_input_attribute_ownership), at the declaration's first token
    // (ns_returns_retained's of a function type at the attribute), named as CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE's are, the
    // consumed ones' as their names alone.
    CHECK_WARNING_EVENT_OWNERSHIP_RETURN_OBJECT,
    CHECK_WARNING_EVENT_OWNERSHIP_RETURN_POINTER,
    CHECK_WARNING_EVENT_OWNERSHIP_PARAMETER_CF,
    CHECK_WARNING_EVENT_OWNERSHIP_PARAMETER_OS,
    CHECK_WARNING_EVENT_OWNERSHIP_FUNCTIONS,
    CHECK_WARNING_EVENT_OWNERSHIP_FUNCTIONS_PARAMETERS,
    CHECK_WARNING_EVENT_OWNERSHIP_RETAINED,
    CHECK_WARNING_EVENT_CONSUMED_OBJECT,
    CHECK_WARNING_EVENT_CONSUMED_POINTER,
    // nomerge's variable of no function pointer type (#147, check_input_attribute_handled), at the attribute: the variable's
    // name in the payload's token. overflow_behavior's without its experimental option, at the attribute.
    CHECK_WARNING_EVENT_NOMERGE_POINTER,
    CHECK_WARNING_EVENT_OVERFLOW_BEHAVIOR,
    // A C23 type attribute that slides from a declaration to its specifiers (#147, -Wdeprecated-attributes), at it.
    CHECK_WARNING_EVENT_TYPE_ON_DECLARATION,
    // AMDGPU's num_sgpr and num_vgpr (#147, -Wdeprecated-declarations), at the attribute.
    CHECK_WARNING_EVENT_REGISTER_COUNT_DEPRECATED,
    // Static analyses' and Objective-C's attributes' warnings (#147, check_input_attribute_annotations): iboutlet's,
    // mig_server_routine's, malloc_span's (with its CHECK_WARNING_NOTE_SPAN_REASON), NSObject's, objc_independent_class's
    // two, lifetime_capture_by's deprecated arguments, and return_typestate's quoted unsupported argument.
    CHECK_WARNING_EVENT_IBOUTLET,
    CHECK_WARNING_EVENT_MIG_ROUTINE,
    CHECK_WARNING_EVENT_SPAN_ONLY,
    CHECK_WARNING_EVENT_NSOBJECT_TYPEDEF,
    CHECK_WARNING_EVENT_INDEPENDENT_TYPEDEF,
    CHECK_WARNING_EVENT_INDEPENDENT_POINTER,
    CHECK_WARNING_EVENT_CAPTURE_DEPRECATED,
    CHECK_WARNING_EVENT_ARGUMENT_UNSUPPORTED_QUOTED,
    // An assume statement's expression of (potential) side effects (#147, check_input_statement_attribute_kinds).
    CHECK_WARNING_EVENT_ASSUME_SIDE_EFFECTS,
    // vec_type_hint's second one of another type (#147, -Wignored-attributes), at it.
    CHECK_WARNING_EVENT_DIFFERENT_ARGUMENTS,
    // nomerge on a statement that evaluates no call (#147, -Wignored-attributes), at the statement; GNU's noinline and
    // always_inline there; and a statement's noinline or always_inline over a callee's always_inline, flatten or noinline.
    CHECK_WARNING_EVENT_NO_CALLS,
    CHECK_WARNING_EVENT_NOINLINE_STATEMENT,
    CHECK_WARNING_EVENT_ALWAYS_INLINE_STATEMENT,
    CHECK_WARNING_EVENT_PRECEDENCE_ALWAYS_INLINE,
    CHECK_WARNING_EVENT_PRECEDENCE_FLATTEN,
    CHECK_WARNING_EVENT_PRECEDENCE_NOINLINE,
    // An if's branches both clang::likely or both clang::unlikely (#2291, -Wignored-attributes), at the then branch's, with
    // CHECK_WARNING_NOTE_CONFLICTING_ATTRIBUTE at the else branch's.
    CHECK_WARNING_EVENT_LIKELIHOOD_CONFLICT,
    // An initializer's use of a member an unavailable attribute marks (#147, check_init_member_use): clang's error, which
    // no warning option maps, staged with the walk's warnings (check_driver_initializer_warning_events gives it). The
    // member's name in the payload's name, the attribute's message's string token in its token (or none); its note,
    // CHECK_WARNING_NOTE_UNAVAILABLE_HERE, at the member's name.
    CHECK_WARNING_EVENT_UNAVAILABLE_USE,
    // Repeated declaration specifiers: payload.name is Clang's canonical keyword spelling.
    CHECK_WARNING_EVENT_DUPLICATE_DECLSPEC,
    // A return written in a noreturn function, including unreachable returns; payload.name names the function.
    CHECK_WARNING_EVENT_NORETURN_RETURN,
    CHECK_WARNING_EVENT_NORETURN_FALLS,
    CHECK_WARNING_EVENT_PRIVATE_EXTERN,
    CHECK_WARNING_EVENT_THREAD_CAPABILITY,
    CHECK_WARNING_EVENT_THREAD_ARGUMENT,
    CHECK_WARNING_EVENT_THREAD_METHOD,
    CHECK_WARNING_EVENT_THREAD_POINTER,
    CHECK_WARNING_EVENT_THREAD_CONTEXT,
    CHECK_WARNING_EVENT_THREAD_FUNCTION_POINTER,
    CHECK_WARNING_EVENT_THREAD_PARAMETER,
    CHECK_WARNING_EVENT_NODEREF_PLACEMENT,
    CHECK_WARNING_EVENT_NODEREF_DEREFERENCE,
    CHECK_WARNING_EVENT_NODEREF_CONVERSION,
    // A call in a TCB's function of a function in none of its TCBs (#1447, check_input_tcb_calls), at the call's first token:
    // payload.name the callee's name, payload.token the caller's TCB attribute's string token.
    CHECK_WARNING_EVENT_TCB_VIOLATION,
    // The availability attribute's warnings (#1447, c_check_attribute_checks_input.c), -Wavailability's but the invalid
    // version's (-Winvalid-version-availability): a platform clang doesn't know, at it (payload.token); unavailable that
    // overrides the stages, at its keyword; an invalid version of a platform's OS, at the platform, and its note
    // (CHECK_WARNING_NOTE_IMPLICIT_VERSION), payload.data indexing CheckInput.availability_texts; Swift's stages and
    // Fuchsia's minor version, at the attribute; a stage's version before an earlier stage's, at the attribute
    // (payload.data as the invalid version's); and a redeclaration's availability that doesn't match, at it, with its note
    // at the other (CHECK_WARNING_NOTE_PREVIOUS_ATTRIBUTE).
    CHECK_WARNING_EVENT_AVAILABILITY_PLATFORM,
    CHECK_WARNING_EVENT_AVAILABILITY_UNAVAILABLE,
    CHECK_WARNING_EVENT_AVAILABILITY_VERSION,
    CHECK_WARNING_EVENT_AVAILABILITY_SWIFT,
    CHECK_WARNING_EVENT_AVAILABILITY_FUCHSIA,
    CHECK_WARNING_EVENT_AVAILABILITY_ORDERING,
    CHECK_WARNING_EVENT_AVAILABILITY_MISMATCH,
    // Objective-C's pointer type attributes where their type takes them not (#1447, check_input_attribute_objc), at the
    // attribute: objc_gc's "only applies to pointer types", objc_ownership's "... Objective-C object or block pointer types"
    // (weak's named '__weak'); payload.first_type the type there, payload.second_type the declarator's, payload.token
    // its name (or where it would be), payload.data the type's typedef's spelling.
    CHECK_WARNING_EVENT_OBJC_POINTER_TYPE,
    CHECK_WARNING_EVENT_OBJC_OBJECT_TYPE,
    CHECK_WARNING_EVENT_OBJC_WEAK_TYPE,
    // Their handlers' warning of an identifier argument they don't know, "'X' attribute argument not supported: 'Y'", as
    // CHECK_WARNING_EVENT_ARGUMENT_UNSUPPORTED_QUOTED's but in the declarator's type's phase.
    CHECK_WARNING_EVENT_OBJC_UNSUPPORTED,
    // A call in an interrupt service routine (payload.data 0) or a no_caller_saved_registers function (1) of a callee
    // without no_caller_saved_registers (#147, check_input_interrupt_calls: -Wexcessive-regsave), at the callee, with a
    // CHECK_WARNING_NOTE_DECLARED_HERE at a named callee's declaration.
    CHECK_WARNING_EVENT_EXCESSIVE_REGSAVE,
    // An indirection through a pointer to void (#147, clang's CheckIndirectionOperand: -Wvoid-ptr-dereference), at its `*`:
    // payload.first_type the operand's type, payload.data its typedef's spelling.
    CHECK_WARNING_EVENT_VOID_PTR_DEREFERENCE,
    // An unknown escape sequence of an evaluated literal (#1447, -Wunknown-escape-sequence): payload.data is its
    // backslash's offset in the literal's token, payload.name its character.
    CHECK_WARNING_EVENT_UNKNOWN_ESCAPE,
    // A multi-character character constant's warnings (#1447): -Wmultichar's or -Wfour-char-constants', and past four
    // characters "character constant too long for its type", each the description's message.
    CHECK_WARNING_EVENT_MULTICHAR,
    CHECK_WARNING_EVENT_CHARACTER_TOO_LONG,
    // A warning diagnose_if's condition gives (#1447, c_check_condition.c), at the call's `)` or at the function's use:
    // payload.token the message's first string token, with a CHECK_WARNING_NOTE_DIAGNOSE_IF at the attribute; or, of a
    // warning group (payload.data, BUSTER_CHECK_WARNING_GROUP_ERROR), clang's custom diagnostic of that group, without it.
    CHECK_WARNING_EVENT_DIAGNOSE_IF,
    // -Wfunction-multiversion's (#1447): a CPU list's repeated mangling, at the attribute's name, and a cpu_dispatch
    // function's body, at its `{`.
    CHECK_WARNING_EVENT_CPU_LIST_DUPLICATE,
    CHECK_WARNING_EVENT_CPU_DISPATCH_BODY,
    // The address-space attributes' warnings (#1447, check_input_address_space): opencl_global_device's and
    // opencl_global_host's -Wdeprecated-attributes, at the attribute as clang's parser gives it; and a second attribute of
    // a type's own space, -Wduplicate-decl-specifier's, at it.
    CHECK_WARNING_EVENT_ADDRESS_SPACE_DEPRECATED,
    CHECK_WARNING_EVENT_ADDRESS_SPACE_IDENTICAL,
    // objc_gc's weak qualifier on an automatic variable's or a member's type (#1447): -Wignored-attributes', at its name.
    CHECK_WARNING_EVENT_GC_WEAK_LOCAL,
    CHECK_WARNING_EVENT_GC_WEAK_FIELD,
    // No message: an enumeration mix the constant reader's binary or conditional operator may make (#1447), an array
    // bound's or an enumerator value's, which no graph node holds. token the operator's (a conditional's `:`),
    // payload.first_type and second_type its operands' types as clang's getEnumCoercedType gives them, payload.name and
    // data their typedef spellings (0 for none). check_common_enum_arithmetic reports it as the graph's operators.
    CHECK_WARNING_EVENT_ENUM_MIX,
    // No message: a `<<` the constant reader folds into its type's sign bit (#2264, -Wshift-sign-overflow), an array
    // bound's or an enumerator value's, which no graph node holds. token the `<<`, payload.first_type the shift's type,
    // payload.data and token its left operand's low and high 32 bits, payload.name that operand's typedef spelling (0 for
    // none). check_common_shift_sign_overflow reports it as the graph's shifts.
    CHECK_WARNING_EVENT_SHIFT_SIGN,
    // No message: a floating comparison the constant reader's `==` or `!=` makes with a literal its other operand's type
    // can't hold exactly (#1875, -Wliteral-range), an array bound's, an enumerator value's or a bit-field width's, which no
    // graph node holds. token the operator, payload.first_type that type. check_common_float_comparisons reports it as the
    // graph's comparisons.
    CHECK_WARNING_EVENT_FLOAT_COMPARE,
    // No message: a full conditional's boolean conversion from the constant/type reader (#2899). token is the
    // conditional's `:`, for ownership and graph deduplication; completion is its construction's end. payload.token
    // is the warning's location and payload.data its BUSTER_CHECK_BOOL_* fact. A floating fact also keeps its source
    // type in first_type and its positive literal's token in name; no evaluator scratch or private type escapes.
    CHECK_WARNING_EVENT_BOOL_CONVERSION,
    // target_clones' versions (#1838, c_check_target_versions.c), each at its string literal's quote plus its offset in
    // the trimmed string (BUSTER_CHECK_TARGET_CLONES_CPU's payload): -Wignored-attributes' unsupported one,
    // -Wfunction-multiversion's duplicate one, and -Wtarget-clones-mixed-specifiers' at the first string.
    CHECK_WARNING_EVENT_TARGET_CLONES_UNSUPPORTED,
    CHECK_WARNING_EVENT_TARGET_CLONES_DUPLICATE,
    CHECK_WARNING_EVENT_TARGET_CLONES_MIXED,
    // A tag a prototype's parameter list (or an old-style definition's declarations) declares first, which no declaration
    // outside it names (#1447, -Wvisibility): at its name, an unnamed enum's keyword; payload.first_type the tag's type.
    CHECK_WARNING_EVENT_PROTOTYPE_TAG,
    // A tag a prototype's list defines again (#1447, -Wvisibility): at its name, payload.name the name, with a
    // CHECK_WARNING_NOTE_PREVIOUS_DEFINITION at the earlier definition.
    CHECK_WARNING_EVENT_PROTOTYPE_REDEFINITION,
    // A C23 record's redefinition whose attributes (payload.data 0) or a member's (1) differ from the earlier's, as a
    // warning (#1447, -Wno-error=odr or a pragma's): at its name, with a CHECK_WARNING_NOTE_ATTRIBUTE_HERE at each list's
    // differing attribute, the earlier's first.
    CHECK_WARNING_EVENT_ODR_ATTRIBUTE,
    // An unevaluated string literal's encoding prefix (#1447): "encoding prefix 'P' on an unevaluated string literal has no
    // effect", at the token, payload.data the prefix's length (1 or 2: u8). A literal with an escape clang refuses there
    // has its warnings from the driver instead, before the escapes' (check_driver_escapes).
    CHECK_WARNING_EVENT_UNEVALUATED_PREFIX,
    // A delimited or named escape sequence of an unevaluated string literal clang takes (#1447, -pedantic's
    // -Wdelimited-escape-sequence-extension): at the token, payload.data 1 for a named one's "named escape sequences are a
    // Clang extension", 0 for "delimited escape sequences are a C2y extension".
    CHECK_WARNING_EVENT_DELIMITED_ESCAPE,
    // A sizeof's, an alignof's or a _Generic's unevaluated operand with a side effect (#1447,
    // check_warning_graph_unevaluated), at its expression's location: the description's message.
    CHECK_WARNING_EVENT_UNEVALUATED_EXPRESSION,
    // A bit-precise constant's suffix (wb or uwb) before C23 (#1447): -Wc23-extensions' "'_BitInt' suffix for literals is a
    // C23 extension" (CHECK_WARNING_ID_C23_PARAMETER's option), at the constant.
    CHECK_WARNING_EVENT_BIT_INT_SUFFIX,
    // A C23 attribute list before C23 (#2409, CHECK_WARNING_ID_C23_ATTRIBUTES): -Wc23-extensions' "[[]] attributes are a
    // C23 extension", at its first `[`, as clang's parser gives it (ext_c_attributes).
    CHECK_WARNING_EVENT_C23_ATTRIBUTES,
    // A _Static_assert with no message before C23 (#4744, CHECK_WARNING_ID_C23_PARAMETER's option): -Wc23-extensions'
    // "'_Static_assert' with no message is a C23 extension", at its `)`, with a fix-it inserting `, ""`.
    CHECK_WARNING_EVENT_STATIC_ASSERT_NO_MESSAGE,
    // A declaration after a label, a case or a default before C23 (#4744): -Wc23-extensions' "label followed by a
    // declaration is a C23 extension", at the declaration's first token.
    CHECK_WARNING_EVENT_LABEL_DECLARATION,
    // A label, case or default at a compound statement's end before C23 (#4744): -Wc23-extensions' "label at end of
    // compound statement is a C23 extension", at its `}`.
    CHECK_WARNING_EVENT_LABEL_AT_END,
    // A const or volatile qualifier beside a typedef name of function type (#4744): "'const' qualifier on function
    // type 'F' (aka 'int (void)') has no effect and is a Clang extension", at the qualifier; payload.first_type the
    // function type, payload.data the typedef's declaration token, payload.token the name's use token.
    CHECK_WARNING_EVENT_QUALIFIED_FUNCTION_TYPE,
    // A struct's or union's definition without named members (#2409), at its keyword: payload.data's bit 0 a union's, bit 1
    // one with members (unnamed bit-fields), "struct without named members is a GNU extension", else "empty struct is a GNU
    // extension".
    CHECK_WARNING_EVENT_GNU_EMPTY_STRUCT,
    // A zero-size record's C++ compatibility warning: data bit 0 selects union, bit 1 nonempty, bit 2 multiple named members.
    CHECK_WARNING_EVENT_CXX_ZERO_SIZE_RECORD,
    // A written or inferred zero array bound: at the bound or empty initializer. data marks a multi-token diagnostic range.
    CHECK_WARNING_EVENT_ZERO_LENGTH_ARRAY,
    // __builtin_cpu_supports's literal of a feature clang doesn't know (#1843, check_input_cpu_supports_literal), at the
    // builtin's name: the description's message.
    CHECK_WARNING_EVENT_INVALID_CPU_SUPPORTS,
    // An enum's fixed underlying type's const and volatile, dropped (#1952): "'const' qualifier in enumeration underlying
    // type ignored", or "'const' and 'volatile' qualifiers ...", at the base's first token that isn't a qualifier;
    // payload.data the qualifiers (BUSTER_TYPE_CONST, BUSTER_TYPE_VOLATILE).
    CHECK_WARNING_EVENT_UNDERLYING_CV_QUALIFIER,
    // An object's acting tentative definition, an array of unknown bound at the unit's end (#2238): "tentative array
    // definition assumed to have one element", at its name.
    CHECK_WARNING_EVENT_TENTATIVE_ARRAY,
    // A file-scope variable definition without an earlier extern declaration (#2222); payload.name is its identifier.
    CHECK_WARNING_EVENT_MISSING_VARIABLE_DECLARATIONS,
    // swift_newtype's and swift_wrapper's argument other than `struct` or `enum` (#1447, check_input_swift_newtype_parse),
    // at it: "'X' attribute argument not supported: 'Y'", Y the token's identifier or keyword as written (payload.token),
    // or "(null)" for another token, as clang streams the token's IdentifierInfo.
    CHECK_WARNING_EVENT_ARGUMENT_UNSUPPORTED_TOKEN,
    // A cast from a pointer to a narrower integer type (#1943, check_warning_graph_pointer_cast), at the cast's `(`: "cast
    // to smaller integer type T from P", payload.first_type the operand's type after decay and payload.name its typedef's
    // spelling, payload.second_type the cast's type and payload.data its.
    CHECK_WARNING_EVENT_POINTER_TO_INT_CAST,
    // A plain char subscript, except a nonnegative integer constant expression (#1394).
    CHECK_WARNING_EVENT_CHAR_SUBSCRIPT,
    // sizeof of an adjusted array parameter (#1394): first_type the adjusted pointer, second_type its original array,
    // payload.token the parameter declaration and payload.data its original type spelling.
    CHECK_WARNING_EVENT_SIZEOF_ARRAY_ARGUMENT,
    // A default-initialized const object (#2168): payload.first_type its type, payload.data its typedef or typeof
    // specifier's spelling (check_input_specifier_spelling); its ID chooses the words.
    CHECK_WARNING_EVENT_DEFAULT_CONST_INIT,
    // A comma operator's left operand in an attribute's expression argument whose value clang's isUnusedResultAWarning
    // says is unused (#1447, check_input_attribute_unused): payload.data a BUSTER_CHECK_UNUSED_* message,
    // -Wunused-value's "left operand of comma operator has no effect" or its `void *` cast's question, or
    // -Wunused-comparison's, with a CHECK_WARNING_NOTE_COMPARISON_ASSIGNMENT at an equality's.
    CHECK_WARNING_EVENT_UNUSED_RESULT,
    // GNU's escape sequence (\e, \E, \(, \{, \[ or \%) in an evaluated literal (#1447, -pedantic's -Wpedantic): "use of
    // non-standard escape character '\c'" at its backslash, payload.name the character and payload.data the backslash's
    // offset in the token.
    CHECK_WARNING_EVENT_NONSTANDARD_ESCAPE,
    // swift_name's and swift_async_name's warnings (#1447, check_input_attribute_swift_name), at the name's string literal:
    // payload.data's low five bits the message (BUSTER_CHECK_SWIFT_NAME_*), then the expected and the given parameter
    // counts in 13 bits each. Its K&R function's is -Wignored-attributes', the others -Wswift-name-attribute's.
    CHECK_WARNING_EVENT_SWIFT_NAME,
    // A generic association that is never selected (#1447, check_generic_unreachable): at its type name's first token
    // that isn't a qualifier, payload.first_type its type, payload.name its typedef's spelling (or 0), payload.data 0 for an
    // array's, 1 for a qualified one's.
    CHECK_WARNING_EVENT_UNREACHABLE_ASSOCIATION,
    // GCC's cast to a union (#2301, check_warning_graph_union_cast), at the cast's `(`: its description's words.
    CHECK_WARNING_EVENT_GNU_UNION_CAST,
    // A GNU designator's -Wgnu-designator warning (#2202, check_input_gnu_designator) at its token: payload.data one of the
    // BUSTER_CHECK_GNU_DESIGNATOR_* forms.
    CHECK_WARNING_EVENT_GNU_DESIGNATOR,
    // An asm label on a block-scope object of automatic storage, not `register` (#2370, check_input_asm_labels): at the
    // label's first string token, payload.token that token.
    CHECK_WARNING_EVENT_ASM_LABEL_ON_AUTO,
    // A division or remainder by a constant zero in a counted_by family's argument (#1842, check_input_counted_division),
    // at its operator: payload.data 0 for "division by zero is undefined", 1 for "remainder by zero is undefined".
    CHECK_WARNING_EVENT_DIVISION_BY_ZERO,
    // An alignment builtin's alignment of 1 (#2221, check_input_alignment_one), at the alignment: its description's words.
    CHECK_WARNING_EVENT_ALIGNMENT_ONE,
    // A record's cast to its own type (#2375, check_warning_graph_nonscalar_cast), at the cast's `(`: payload.first_type the
    // cast's type, payload.name its spelling.
    CHECK_WARNING_EVENT_NONSCALAR_SAME_CAST,
    // An enum's fixed underlying type in a declaration with a declarator (#2213), at its `:`: its description's words.
    CHECK_WARNING_EVENT_ELABORATED_ENUM_BASE,
    CHECK_WARNING_EVENT_UNDERLYING_ATOMIC_QUALIFIER,
    CHECK_WARNING_EVENT_NON_PROTOTYPE_REDECLARATION,
    // payload.data is 0 for &&, 1 for ||. The source adapter retains the operator's construction boundary.
    CHECK_WARNING_EVENT_CONSTANT_LOGICAL_OPERAND,
    // payload.data the argument's alignment's log2 in its low byte and the parameter's above it; payload.name the cleanup
    // function's name.
    CHECK_WARNING_EVENT_ALIGN_MISMATCH,
    // An absolute value function's call its argument doesn't suit (#2914, check_warning_graph_absolute), at the call's
    // first token: payload.data its form and functions (BUSTER_CHECK_ABSOLUTE_*), first_type the argument's type before its
    // conversion (payload.name its typedef's spelling) and second_type the parameter's.
    CHECK_WARNING_EVENT_ABSOLUTE_VALUE,
    // A cast to a pointer from a narrower integer (#2914, check_warning_graph_int_pointer_cast), at the cast's `(`: "cast to
    // T from smaller integer type S", payload.second_type the cast's type (its value type, unqualified) and payload.data its
    // typedef's spelling, payload.first_type the operand's type after its lvalue conversion and payload.name its spelling.
    CHECK_WARNING_EVENT_INT_TO_POINTER_CAST,
    // A braced initializer's pointer conversion (#3563). first_type is the destination, second_type the source
    // before decay, data its graph node, token the initializer's first token, detail the selected member (or 0).
    CHECK_WARNING_EVENT_INITIALIZER_POINTER,
    CHECK_WARNING_EVENT_LOGICAL_OP_PARENTHESES,
    CHECK_WARNING_EVENT_ENUM_FORWARD_REFERENCE,
    CHECK_WARNING_EVENT_ASSUME_ALIGNED_LIMIT,
    CHECK_WARNING_EVENT_COMPLEX_COMPONENT_INIT,
    CHECK_WARNING_EVENT_MAIN_RETURN_TYPE,
    CHECK_WARNING_EVENT_MAIN_STATIC,
    CHECK_WARNING_EVENT_MAIN_VARIADIC,
    // A hosted main declared _Noreturn (#4744), at the keyword, with a CHECK_WARNING_NOTE_MAIN_NORETURN at it.
    CHECK_WARNING_EVENT_MAIN_NORETURN,
    CHECK_WARNING_EVENT_MAIN_ONE_PARAMETER,
    CHECK_WARNING_EVENT_MAIN_VARIABLE,
    // A K&R definition's parameter, at its declaration list's declarator, which merges with a library builtin's prototype
    // as clang's GNU rule has it (#4535): payload.name the function's name, detail the parameter's index (from 0),
    // payload.first_type its promoted type, payload.data that type's typedef spelling (or 0) and payload.second_type the
    // builtin's parameter type, which the renderer spells from the builtin's row where it can.
    CHECK_WARNING_EVENT_KNR_PROMOTED_PARAMETER,
    // A scalar sub-object's one value in braces of its own (#4531, clang's warn_braces_around_init), at its `{`, the
    // braces its range.
    CHECK_WARNING_EVENT_BRACED_SCALAR_INIT,
    // A va_arg of a promotable type or of array type (#4858, check_warning_graph_varargs), at its type name's first
    // token that isn't a qualifier, the type name its range: payload.first_type the requested type as written
    // (qualifiers kept), payload.second_type a promotable one's promoted type, payload.name its typedef's spelling
    // (or 0) and payload.data BUSTER_CHECK_VARARGS_EVENT_*.
    CHECK_WARNING_EVENT_VARARGS,
    // `_ExtInt` as a type specifier or in a type name (#4882), at its keyword.
    CHECK_WARNING_EVENT_DEPRECATED_TYPE,
    // A call of a function declared with the warning attribute (#4744), at the callee: payload.name the callee's
    // name, payload.token its message's string token.
    CHECK_WARNING_EVENT_ATTRIBUTE_WARNING,
    // A sentinel attribute on a function that is not variadic (#4744, check_input_attribute_subjects): "'sentinel'
    // attribute only supported for variadic functions", at the attribute, named as CHECK_WARNING_EVENT_RETURN_POINTERS's.
    CHECK_WARNING_EVENT_SENTINEL_VARIADIC,
    // A warn_unused_result attribute on a function without a return value (#4744, check_input_attribute_subjects):
    // "attribute 'warn_unused_result' cannot be applied to functions without return value", at the attribute.
    CHECK_WARNING_EVENT_UNUSED_RESULT_NO_RETURN,
    // A bracketed nodiscard/warn_unused_result on a typedef (#4903, check_input_attribute_subjects): "'[[nodiscard]]'
    // attribute ignored when applied to a typedef; consider using ... instead", at the attribute as written.
    CHECK_WARNING_EVENT_NODISCARD_TYPEDEF,
    // Either spelling on a function-pointer variable, parameter or field (#4903): "'nodiscard' attribute only
    // applies to functions, classes, or enumerations", at the attribute.
    CHECK_WARNING_EVENT_NODISCARD_SUBJECT_FUNCTION,
    // An array parameter bound differing from the earlier declaration's (#4899, check_input_bind_checked): at
    // this declaration's parameter, CHECK_WARNING_NOTE_ARRAY_PARAMETER at the earlier one's. payload.first_type
    // and second_type its element types, payload.name the parameter's name (0 unnamed), payload.data this
    // declaration's bound (bound+1 in bits 0..30, 0 unsized; static at bit 31).
    CHECK_WARNING_EVENT_ARRAY_PARAMETER,
    // A const or volatile qualifier on a function type (#4744, -Wignored-qualifiers): at the qualifier, completing at
    // its specifiers' end, with payload as CHECK_WARNING_ID_IGNORED_QUALIFIERS's.
    CHECK_WARNING_EVENT_IGNORED_FUNCTION_QUALIFIER,
    CHECK_WARNING_EVENT_KIND_COUNT,
} CheckWarningEventKind;

// CHECK_WARNING_EVENT_GNU_DESIGNATOR's forms (#2202): an array designation without its `=` (at the value's first token), an
// old-style field designator (at its name) and an array range (at its `...`).
#define BUSTER_CHECK_GNU_DESIGNATOR_MISSING_EQUAL 0u
#define BUSTER_CHECK_GNU_DESIGNATOR_OLD_STYLE 1u
#define BUSTER_CHECK_GNU_DESIGNATOR_RANGE 2u

// CHECK_WARNING_EVENT_SWIFT_NAME's messages (#1447), as clang's SemaSwift words them.
#define BUSTER_CHECK_SWIFT_NAME_FUNCTION 0u
#define BUSTER_CHECK_SWIFT_NAME_BASE 1u
#define BUSTER_CHECK_SWIFT_NAME_CONTEXT 2u
#define BUSTER_CHECK_SWIFT_NAME_PARAMETER 3u
#define BUSTER_CHECK_SWIFT_NAME_DECLARATION 4u
#define BUSTER_CHECK_SWIFT_NAME_SUBSCRIPT_ACCESSOR 5u
#define BUSTER_CHECK_SWIFT_NAME_SUBSCRIPT_PARAMETER 6u
#define BUSTER_CHECK_SWIFT_NAME_SUBSCRIPT_SELF 7u
#define BUSTER_CHECK_SWIFT_NAME_MISSING_PARAMETERS 8u
#define BUSTER_CHECK_SWIFT_NAME_SETTER 9u
#define BUSTER_CHECK_SWIFT_NAME_SELVES 10u
#define BUSTER_CHECK_SWIFT_NAME_GETTER 11u
#define BUSTER_CHECK_SWIFT_NAME_NO_NEW_VALUE 12u
#define BUSTER_CHECK_SWIFT_NAME_NEW_VALUES 13u
#define BUSTER_CHECK_SWIFT_NAME_GETTER_NEW_VALUE 14u
#define BUSTER_CHECK_SWIFT_NAME_COUNT 15u
#define BUSTER_CHECK_SWIFT_NAME_NO_PARAMETERS 16u
#define BUSTER_CHECK_SWIFT_NAME_PROTOTYPE 17u

// CHECK_WARNING_EVENT_TARGET_CLONES_*'s payload (#1838): `name` the version's first byte in its string's decoded text (it
// ends at the next comma, trimmed), and `data` its place's offset from the trimmed text's start, with
// BUSTER_CHECK_TARGET_CLONES_CPU where an unsupported one is a CPU's.
#define BUSTER_CHECK_TARGET_CLONES_CPU (1u << 31)

// CHECK_WARNING_EVENT_UNUSED_RESULT's message (payload.data).
#define BUSTER_CHECK_UNUSED_COMMA 0u
#define BUSTER_CHECK_UNUSED_VOID_POINTER 1u
#define BUSTER_CHECK_UNUSED_EQUALITY 2u
#define BUSTER_CHECK_UNUSED_INEQUALITY 3u
#define BUSTER_CHECK_UNUSED_RELATIONAL 4u

// CHECK_WARNING_EVENT_VARARGS's form (payload.data, #4858): a type arguments are promoted from (float to double,
#define BUSTER_CHECK_VARARGS_EVENT_PROMOTABLE 0u
// _Bool and the small integers and their enumerations to int), or an array type.
#define BUSTER_CHECK_VARARGS_EVENT_ARRAY 1u

// CHECK_WARNING_EVENT_BOOL_CONVERSION's retained fact (payload.data). Floating facts preserve the written literal
// and its one unary sign; only the cold diagnostic consumer reads that literal again for its displayed value.
#define BUSTER_CHECK_BOOL_SHIFT_FALSE 1u
#define BUSTER_CHECK_BOOL_SHIFT_TRUE 2u
#define BUSTER_CHECK_BOOL_SHIFT_SIGNED 3u
#define BUSTER_CHECK_BOOL_CONDITIONAL_TRUE 4u
#define BUSTER_CHECK_BOOL_FLOAT_POSITIVE 5u
#define BUSTER_CHECK_BOOL_FLOAT_NEGATIVE 6u

// CHECK_WARNING_EVENT_TRANSPARENT_UNION's case, in its data's low byte (its bits above it), and its note's.
#define BUSTER_CHECK_TRANSPARENT_INCOMPLETE 1u
#define BUSTER_CHECK_TRANSPARENT_EMPTY 2u
#define BUSTER_CHECK_TRANSPARENT_FLOAT 3u
#define BUSTER_CHECK_TRANSPARENT_VECTOR 4u
#define BUSTER_CHECK_TRANSPARENT_SIZE 5u
#define BUSTER_CHECK_TRANSPARENT_ALIGNMENT 6u

typedef enum CheckNonPrototypeMessage
{
    CHECK_NON_PROTOTYPE_PREVIOUS,
    CHECK_NON_PROTOTYPE_SUBSEQUENT,
    CHECK_NON_PROTOTYPE_SUBSEQUENT_DEFINITION,
    CHECK_NON_PROTOTYPE_HAS_PARAMETERS,
    // A K&R definition's own warning when clang's merge with a written prototype gives it (#4632).
    CHECK_NON_PROTOTYPE_DEFINITION,
} CheckNonPrototypeMessage;

typedef enum CheckWarningNoteKind
{
    CHECK_WARNING_NOTE_PRIOR_INITIALIZATION,
    CHECK_WARNING_NOTE_INLINE_LINKAGE,
    CHECK_WARNING_NOTE_USED_HERE,
    CHECK_WARNING_NOTE_PREVIOUS_DEFINITION,
    CHECK_WARNING_NOTE_TRANSPARENT_FIRST_FIELD,
    CHECK_WARNING_NOTE_CONFLICTING_ATTRIBUTE,
    CHECK_WARNING_NOTE_DEPRECATED_HERE,
    // Why malloc_span's function returns no span-like structure (check_input_span_reason's data).
    CHECK_WARNING_NOTE_SPAN_REASON,
    CHECK_WARNING_NOTE_UNAVAILABLE_HERE,
    CHECK_WARNING_NOTE_PRIVATE_EXTERN,
    CHECK_WARNING_NOTE_NODEREF_DECLARATION,
    // An invalid availability version's canonical one (payload.data indexing CheckInput.availability_texts), and the
    // previous attribute of a redeclaration's availability (#1447).
    CHECK_WARNING_NOTE_IMPLICIT_VERSION,
    CHECK_WARNING_NOTE_PREVIOUS_ATTRIBUTE,
    // "'f' declared here" (clang's note_entity_declared_at), payload.name the entity's name.
    CHECK_WARNING_NOTE_DECLARED_HERE,
    // "declared here", without an entity name, for an array parameter's original declaration (#1394).
    CHECK_WARNING_NOTE_PARAMETER_DECLARED_HERE,
    // "from 'diagnose_if' attribute on 'f':" (#1447), payload.name the function and payload.token/data the condition's half-open range.
    CHECK_WARNING_NOTE_DIAGNOSE_IF,
    // "attribute 'packed' here" (#1447, CHECK_WARNING_EVENT_ODR_ATTRIBUTE's), payload.name the attribute's name.
    CHECK_WARNING_NOTE_ATTRIBUTE_HERE,
    // "member 'm' declared 'const' here" (#2168), payload.name the member's name.
    CHECK_WARNING_NOTE_CONST_MEMBER,
    // Suggest internal linkage at the definition's written type specifier (#2222).
    CHECK_WARNING_NOTE_DECLARE_STATIC,
    // "use '=' to turn this equality comparison into an assignment" (payload.data BUSTER_CHECK_UNUSED_EQUALITY), or "use '|='
    // to turn this inequality comparison into an or-assignment" (BUSTER_CHECK_UNUSED_INEQUALITY).
    CHECK_WARNING_NOTE_COMPARISON_ASSIGNMENT,
    CHECK_WARNING_NOTE_CONFLICTING_PROTOTYPE,
    CHECK_WARNING_NOTE_LOGICAL_BITWISE,
    CHECK_WARNING_NOTE_LOGICAL_REMOVE_CONSTANT,
    // -Wabsolute-value's notes (#2914, payload.data a BUSTER_CHECK_ABSOLUTE_* function and its builtin bit): "remove the
    // call to 'F' since unsigned values cannot be negative"; "use function 'F' instead"; and "include the header <H> or
    // explicitly provide a declaration for 'F'", which the renderer gives only where no declaration of F precedes the call
    // (check_driver_absolute_declared, as clang's emitReplacement looks it up), and where one that isn't the library's
    // function does, neither of the last two.
    CHECK_WARNING_NOTE_ABSOLUTE_REMOVE,
    CHECK_WARNING_NOTE_ABSOLUTE_REPLACE,
    CHECK_WARNING_NOTE_ABSOLUTE_HEADER,
    CHECK_WARNING_NOTE_LOGICAL_OP_PARENTHESES,
    CHECK_WARNING_NOTE_MAIN_RETURN_TYPE,
    // A hosted main declared _Noreturn's keyword (#4744): "remove '_Noreturn'", its fix-it deleting the keyword.
    CHECK_WARNING_NOTE_MAIN_NORETURN,
    // A library function's builtin declaration, spelled with its prototype (payload.first_type), for an incompatible
    // redeclaration (#4383): "'X' is a builtin with type T".
    CHECK_WARNING_NOTE_LIBRARY_BUILTIN,
    // A written prototype's parameter that a K&R definition's promoted parameter doesn't match (#4614): "previous
    // declaration is here".
    CHECK_WARNING_NOTE_PREVIOUS_DECLARATION,
    // An array parameter's earlier declaration (#4899): "previously declared as 'int[3]' here", payload.first_type
    // its element type, payload.data its bound (bound+1 in bits 0..30, 0 unsized; static at bit 31).
    CHECK_WARNING_NOTE_ARRAY_PARAMETER,
    CHECK_WARNING_NOTE_KIND_COUNT,
} CheckWarningNoteKind;

typedef enum CheckWarningCompletion
{
    // Complete with this parser token in lookahead, before consuming it.
    CHECK_WARNING_COMPLETE_AT_TOKEN,
    // Complete after consuming this delimiter and lexing the following parser token (or EOF).
    CHECK_WARNING_COMPLETE_AFTER_DELIMITER,
    // Complete after all EOF preprocessing events; the located declaration still governs source policy.
    CHECK_WARNING_COMPLETE_TU_END,
    CHECK_WARNING_COMPLETION_COUNT,
} CheckWarningCompletion;

// The order of the warnings completed at the translation unit's end, as their `suborder` (#2141): clang's
// Sema::ActOnEndOfTranslationUnit diagnoses unterminated pack pushes, then #pragma weak's undeclared identifiers, then
// internal functions used but not defined, then tentative definitions' const objects, and the unused file-scope
// declarations last. Those keep suborder 0, which
// orders after every nonzero one at the same boundary.
typedef enum CheckWarningUnitEnd
{
    CHECK_WARNING_UNIT_END_UNUSED,
    CHECK_WARNING_UNIT_END_PACK,
    CHECK_WARNING_UNIT_END_WEAK,
    CHECK_WARNING_UNIT_END_UNDEFINED,
} CheckWarningUnitEnd;

// Per-event source policy is independent of the ID: GNU array-bound folds warn by default, whereas an accepted
// nonstandard ICE fold can start ignored under the same -Wgnu-folding-constant policy. Completion/lookahead is also
// independent of the diagnostic location: a later preprocessing diagnostic can precede an earlier source warning.
#define BUSTER_CHECK_WARNING_DEFAULT_IGNORED 0x01u
// A semantic proof prevents publication, independently of every requested warning policy (for example sizeof).
#define BUSTER_CHECK_WARNING_SUPPRESSED 0x02u
// CHECK_WARNING_EVENT_PRAGMA's payload.data indexes CheckInputSymbolPragmas only with this discriminator.
#define BUSTER_CHECK_WARNING_SYMBOL_PRAGMA 0x04u
// CHECK_WARNING_EVENT_PRAGMA's payload.data indexes CheckInputMsPragmas only with this discriminator.
#define BUSTER_CHECK_WARNING_MS_PRAGMA 0x08u
// A CHECK_WARNING_EVENT_LATE_ATTRIBUTE of an implicit attribute, which clang gives no location (#147: interrupt's used
// after a definition), its token the attribute's that made it, for its policy's place.
#define BUSTER_CHECK_WARNING_UNLOCATED 0x10u
// CHECK_WARNING_EVENT_PRAGMA's payload.data indexes CheckInputPackPragmas only with this discriminator (#1849: a
// `#pragma pack`, `#pragma options align` or `#pragma align` warning, whose payload.name is its CheckPackMessage).
#define BUSTER_CHECK_WARNING_PACK_PRAGMA 0x20u
// An error by default, clang's DefaultError (#2213: -Welaborated-enum-base), which -Wno-error=NAME demotes to a warning;
// its flag has no "-Werror," while it is one.
#define BUSTER_CHECK_WARNING_DEFAULT_ERROR 0x40u
// A statement attribute's Sema warning. detail holds its subject's syntax-tree root plus one; rejected statements
// discard these warnings before severity mapping. The location and completion remain independent of that subject.
#define BUSTER_CHECK_WARNING_STATEMENT_ATTRIBUTE 0x80u
#define BUSTER_CHECK_WARNING_NO_SOURCE UINT32_MAX
// CHECK_WARNING_EVENT_DIAGNOSE_IF's payload.data bit of a grouped diagnose_if's "error" (#1447): its low bits are its
// warning group's index in pp_features_warning plus one, 0 for none.
#define BUSTER_CHECK_WARNING_GROUP_ERROR 0x80000000u
// CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE's payload.data bit of a C23 attribute's spelling, past its scope's identifier.
#define BUSTER_CHECK_WARNING_STANDARD_ATTRIBUTE 0x80000000u

typedef struct CheckWarningPayload CheckWarningPayload;
struct CheckWarningPayload
{
    // Only these two fields contain TypeIds and need type remapping when a deferred body's facts are merged.
    // A nonzero ID must be valid in the producing reader's type table; zero means that the kind needs no type.
    TypeId first_type;
    TypeId second_type;
    // An IdentId in source consumers; standalone graph clients need not include the interner.
    uint32_t name;
    // Related TU parser token when the kind uses one, or NO_SOURCE. UNUSED_VARIABLE retains a for-header's closing
    // parenthesis here, separate from completion at the body's end, so rejected-unit filtering finds the scope's start.
    // Other UNUSED_VARIABLE scopes have NO_SOURCE. Kinds without a related location ignore it;
    // their zero-initialized field is also a valid token whenever a primary can be published.
    uint32_t token;
    uint32_t data;
};

typedef struct CheckWarningEvent CheckWarningEvent;
struct CheckWarningEvent
{
    uint32_t id;
    uint32_t kind;
    uint32_t token;
    // PP output source index for an exact boundary, or NO_SOURCE for the ordinary source of token.
    uint32_t source;
    uint32_t flags;
    uint32_t completion_kind;
    // Parser token for AT_TOKEN/AFTER_DELIMITER; NO_SOURCE for TU_END. Attached notes inherit this completion.
    uint32_t completion;
    // A kind's extra datum: an overflow result's high half, a selected union member, or a statement attribute's root
    // plus one when BUSTER_CHECK_WARNING_STATEMENT_ATTRIBUTE is set.
    uint32_t detail;
    // Optional order inside a completed construct, independent of its source location and publication boundary.
    uint64_t suborder;
    CheckWarningPayload payload;
    // Optional highlighted source range, in translation-unit parser [begin, end) coordinates. end == 0 means none.
    // Kept where an event's diagnostic token is not its expression root (a nonliteral null conversion's, #2376).
    uint32_t range_begin;
    uint32_t range_end;
    uint32_t note_first;
    uint32_t note_count;
};

typedef struct CheckWarningNote CheckWarningNote;
struct CheckWarningNote
{
    uint32_t kind;
    uint32_t token;
    uint32_t source;
    CheckWarningPayload payload;
};

typedef struct CheckWarningEvents CheckWarningEvents;
struct CheckWarningEvents
{
    const CheckWarningEvent* events;
    uint32_t count;
    const CheckWarningNote* notes;
    uint32_t note_count;
};

typedef struct CheckWarningBuffer CheckWarningBuffer;
struct CheckWarningBuffer
{
    Arena* arena;
    CheckWarningEvent* events;
    uint32_t count;
    uint32_t capacity;
    CheckWarningNote* notes;
    uint32_t note_count;
    uint32_t note_capacity;
};

static __attribute__((unused)) CheckWarningEvents check_warning_view(const CheckWarningBuffer* buffer)
{
    const CheckWarningEvents result = {
        .events = buffer->count != 0 ? buffer->events : NULL,
        .count = buffer->count,
        .notes = buffer->note_count != 0 ? buffer->notes : NULL,
        .note_count = buffer->note_count,
    };
    return result;
}

// Statement-handler warnings use no kind-specific detail field. Their subject can share that field without adding
// storage to the common warning representation; argument expression warnings keep their original payload contract.
static bool check_warning_statement_attribute(uint32_t kind)
{
    return kind == CHECK_WARNING_EVENT_UNKNOWN_ATTRIBUTE || kind == CHECK_WARNING_EVENT_NO_CALLS ||
           kind == CHECK_WARNING_EVENT_NOINLINE_STATEMENT || kind == CHECK_WARNING_EVENT_ALWAYS_INLINE_STATEMENT ||
           kind == CHECK_WARNING_EVENT_PRECEDENCE_ALWAYS_INLINE || kind == CHECK_WARNING_EVENT_PRECEDENCE_NOINLINE ||
           kind == CHECK_WARNING_EVENT_PRECEDENCE_FLATTEN || kind == CHECK_WARNING_EVENT_ATTRIBUTE_IGNORED ||
           kind == CHECK_WARNING_EVENT_ASSUME_SIDE_EFFECTS || kind == CHECK_WARNING_EVENT_LIKELIHOOD_CONFLICT;
}

// Carrier publication and diagnostic rendering share the same flag contract. History discriminators describe a
// pragma's payload without affecting its warning policy, and are invalid on every other event kind.
static bool check_warning_flags_valid(uint32_t kind, uint32_t flags)
{
    const uint32_t histories = BUSTER_CHECK_WARNING_SYMBOL_PRAGMA | BUSTER_CHECK_WARNING_MS_PRAGMA | BUSTER_CHECK_WARNING_PACK_PRAGMA;
    const uint32_t payload = flags & histories;
    return (flags & ~(BUSTER_CHECK_WARNING_DEFAULT_IGNORED | BUSTER_CHECK_WARNING_SUPPRESSED | histories | BUSTER_CHECK_WARNING_UNLOCATED |
                      BUSTER_CHECK_WARNING_DEFAULT_ERROR | BUSTER_CHECK_WARNING_STATEMENT_ATTRIBUTE)) == 0 &&
           (payload == 0 || kind == CHECK_WARNING_EVENT_PRAGMA) && (payload & (payload - 1)) == 0 &&
           ((flags & BUSTER_CHECK_WARNING_STATEMENT_ATTRIBUTE) == 0 || check_warning_statement_attribute(kind)) &&
           ((flags & BUSTER_CHECK_WARNING_UNLOCATED) == 0 || kind == CHECK_WARNING_EVENT_LATE_ATTRIBUTE) &&
           ((flags & BUSTER_CHECK_WARNING_DEFAULT_ERROR) == 0 || (flags & BUSTER_CHECK_WARNING_DEFAULT_IGNORED) == 0);
}

static uint32_t check_warning_capacity(uint32_t capacity, uint32_t needed)
{
    uint32_t result = capacity != 0 ? capacity : 16;
    while (result < needed)
    {
        result = result <= UINT32_MAX / 2 ? result * 2 : needed;
    }
    return result;
}

// Append one primary and its attached notes atomically. Existing prefix records are never rewritten, including
// when either allocation fails. Arena suffix rollback preserves other owners' earlier allocations and views.
static __attribute__((unused)) bool check_warning_append(CheckWarningBuffer* buffer, const CheckWarningEvent* event,
                                                        const CheckWarningNote* notes, uint32_t note_count)
{
    bool valid = buffer != NULL && buffer->arena != NULL && event != NULL && event->id < CHECK_WARNING_ID_COUNT &&
                 event->kind < CHECK_WARNING_EVENT_KIND_COUNT && event->token != UINT32_MAX &&
                 check_warning_flags_valid(event->kind, event->flags) &&
                 event->completion_kind < CHECK_WARNING_COMPLETION_COUNT &&
                 ((event->completion_kind == CHECK_WARNING_COMPLETE_TU_END) == (event->completion == UINT32_MAX)) &&
                 buffer->count <= buffer->capacity && (buffer->count == 0 || buffer->events != NULL) &&
                 buffer->note_count <= buffer->note_capacity && (buffer->note_count == 0 || buffer->notes != NULL) &&
                 buffer->count < UINT32_MAX && note_count <= UINT32_MAX - buffer->note_count &&
                 (note_count == 0 || notes != NULL);
    for (uint32_t i = 0; valid && i < note_count; i += 1)
    {
        valid = notes[i].kind < CHECK_WARNING_NOTE_KIND_COUNT && notes[i].token != UINT32_MAX;
    }
    if (valid)
    {
        Arena* arena = buffer->arena;
        const uint64_t mark = arena->length;
        const uint32_t count = buffer->count + 1;
        const uint32_t note_end = buffer->note_count + note_count;
        const uint32_t capacity = check_warning_capacity(buffer->capacity, count);
        const uint32_t note_capacity = note_end != 0 ? check_warning_capacity(buffer->note_capacity, note_end) : buffer->note_capacity;
        CheckWarningEvent* events = buffer->events;
        CheckWarningNote* written_notes = buffer->notes;
        if (capacity != buffer->capacity)
        {
            events = BUSTER_ARENA_PUSH_ARRAY(arena, CheckWarningEvent, capacity);
            if (events != NULL && buffer->count != 0)
            {
                memcpy(events, buffer->events, (uint64_t)buffer->count * sizeof(*events));
            }
        }
        if (note_capacity != buffer->note_capacity)
        {
            written_notes = BUSTER_ARENA_PUSH_ARRAY(arena, CheckWarningNote, note_capacity);
            if (written_notes != NULL && buffer->note_count != 0)
            {
                memcpy(written_notes, buffer->notes, (uint64_t)buffer->note_count * sizeof(*written_notes));
            }
        }
        valid = events != NULL && (note_end == 0 || written_notes != NULL);
        if (valid)
        {
            // Save the input before publishing: it may itself be in an earlier immutable event view.
            CheckWarningEvent added = *event;
            added.note_first = buffer->note_count;
            added.note_count = note_count;
            if (note_count != 0)
            {
                memmove(written_notes + buffer->note_count, notes, (uint64_t)note_count * sizeof(*notes));
            }
            events[buffer->count] = added;
            buffer->events = events;
            buffer->count = count;
            buffer->capacity = capacity;
            buffer->notes = written_notes;
            buffer->note_count = note_end;
            buffer->note_capacity = note_capacity;
        }
        else
        {
            arena_pop_to(arena, mark);
        }
    }
    return valid;
}

#endif
