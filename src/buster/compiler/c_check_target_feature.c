// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Code generation's check of target features (#775), as clang 23.1.1 makes it at -c and when it links, but not at
// -fsyntax-only (CodeGenFunction::EmitCall and checkTargetFeatures). A direct call of an always_inline function where
// either function has a target attribute, or a call in a flatten function where either has one, is an error when the
// callee's features hold one its caller's lack:
//
// - where the callee's target attribute applies (one version: no target_clones, "default" or other strings), the first
//   such feature: its attribute's own features first, in the attribute's order, then the rest of its features;
// - otherwise, where the caller's applies, each such feature, an error each.
//
// And a call of an x86 builtin whose required features (clang's expression of them, BuiltinIntrinsicInfo.features)
// the function's don't satisfy is one (#148, err_builtin_needs_feature), whatever either function's attributes, where
// clang emits the call (check_target_feature_emitted); before it, SSE's compares of a predicate past 7 in a function
// without AVX (check_target_feature_predicate). Clang checks a builtin's call before it emits its arguments, so its
// errors come before its arguments' calls': it is ordered by its beginning, a function's call by its end.
//
// #4744's other two: an emitted function whose result (or parameter) is a double where SSE2 is disabled and x87 is
// not (clang's "SSE2 register return with SSE2 disabled" at the function's name; a double parameter alone clang
// only reaches by crashing in its FP stackifier, so buster says "argument"), and a long double use where x87 is
// disabled (clang's Sema "'X' requires  'long double' type support, but target '...' does not support it", at the
// use and, for a long double parameter or result, at the function). Neither ends the emission, as clang's don't.
//
// A function's features are predefines_apply's for its attribute, or the unit's without one (ASTContext::
// getFunctionFeatureMap), and its attributes those of its declarations before the call (the callee's) or up to its
// definition (the caller's), as a declaration's inherited attributes are. A target_clones body's features are its first
// version's, and its errors come once per copy clang emits (#2211, check_target_feature_map). The calls are those clang emits: the walk
// of #487's diagnostics (c_check_x86_diagnostic.c) reaches what a constant condition leaves running, not a dead
// branch's or operand's — an operand a label can enter aside — sizeof's or what follows a return; a callee is direct
// where it is the function's name alone, not `(*f)` or `(&f)` (CodeGenFunction::EmitCallee). A cleanup attribute's call is one too
// (CallCleanupFunction::Emit, #147's CHECK_CONTROL_CLEANUP): of the function its argument names, with that function's
// attributes from its declarations before the argument, reported at the attribute (its first token:
// [[gnu::cleanup(f)]]'s scope's), and only where the variable's own declaration was emitted — an `if (0)` arm's is,
// its cleanup's call among them, where a label's jump could enter it — and once for each variable whose scope an exit
// the walk reaches leaves: at the
// scope's end, where clang pops the cleanup and emits its call, after the scope's statements, the innermost variable's
// first, whichever exits reach it. Clang's errors are unrecoverable: it emits the functions it must
// emit where the unit defines them (ASTContext::DeclMustBeEmitted: an external definition, by GNU's and C99's rules of
// inline functions, or one with a used, constructor or destructor attribute, both by the declarations up to the
// definition, as the parser has them when it hands the definition over), and none after the first that has one, nor
// the functions it defers to the unit's end; where none of those has one, it emits every deferred function, past their
// errors. A declaration after a definition is no emission point: one that makes an inline definition external (C99's
// `extern int f(int);`) only queues it for the unit's end, so the first ordinary function with an error, before that
// declaration or after it, is the one reported, and the queued function's errors go with the deferred ones. So this
// reports the first such function's errors alone, or else every deferred function's, by the selection's
// CheckProgram.body_eager, each function's in clang's emission order: by statement, in the lowering's order of them (a
// for loop's increment after its body), and in a statement by the calls' ends (an argument's call before its own; but
// where clang evaluates out of source order, an assignment's right side first). Clang emits the eager functions in
// source order, and the deferred ones in the order its emission first referred to them or a declaration queued them,
// depth first; this takes those in source order. Where the feature an error names is the first of the rest of a
// function's map (an attribute's arch= CPU's, or a caller's attribute that turns several off), it is the first in the
// order clang's StringMap iterates the map's keys (#2093, check_target_feature_order, c_check_feature_map.c), and a
// caller's attribute's errors come in that order; but under -march=native and for a cpu_specific version's map, where
// the order is predefines_features' (docs/x86-target.md).
//
// The walk is code generation's emission: #487's walk, Sema's reachability, with code generation's rules where they
// differ (CheckTargetFeatureEmission): nothing after an expression statement that ends in a call that doesn't return —
// one through `*` or `&` to a noreturn function's own declaration, or of one of the C library's functions clang knows
// doesn't return (exit, abort, _Exit, _exit, longjmp and kin, the builtins' attributes, which -ffreestanding,
// -fno-builtin and -fno-builtin-NAME lift; not a function pointer variable's) — loops' blocks emitted whatever their
// conditions, and code after a label whatever precedes it: a statement that holds a label from its start (an if, loop
// or switch after a point where its code stops, or the arm of an if or a switch that a constant condition would leave
// out), and an operand a constant condition leaves out where a statement expression in it holds a label, which
// check_program_references keeps (a labeled operand is code clang emits, so its references are the body's) — a label
// inside sizeof or alignof's operand too, as ContainsLabel is syntactic. A valued statement expression's last
// expression and labels emit after a statement whose code stops, as EnsureInsertPoint gives the value a block of its
// own; a void one's last statement is ordinary code, which a dead statement before it skips. The
// library builtins' noreturn merges into the user's declaration whatever its result type, but longjmp's named types
// must be file-scope typedefs before the declaration in effect at the call. A switch
// on a constant emits just the case the value takes where its scan can find that case through compounds and case
// labels and skip the rest — no label a skipped statement holds, no declaration at the body's scope, no case range
// the list's order puts first, no kept statement's own break — and the whole body where it can't (docs/x86-target.md).
// A whole switch emits the enclosing controls of each case, not just its target; named labels likewise retain every
// enclosing statement in the active body or statement expression. An unlabeled statement after a dead one stays dead.
//
// The pass is cold and scalar: it runs in a unit with a target attribute (CheckProgram.attribute_keys) or an x86
// builtin's call, and walks only a body that refers to a callee that may fail or calls a builtin that fails, whose call
// sites it then finds (clang's headers give every intrinsic one, but a unit compiled for the features its intrinsics
// need, the usual one, refers to none that fails).

#include "c_check_feature_map.c"

typedef struct CheckTargetFeatureError CheckTargetFeatureError;
struct CheckTargetFeatureError
{
    // The call's callee's token, where clang reports it (the call's beginning).
    uint32_t token;
    uint32_t caller;
    uint32_t callee;
    // The feature, an index in predefines_features.
    uint32_t feature;
    // err_flatten_function_needs_feature's form, where the callee isn't always_inline: else err_function_needs_feature's.
    bool flatten;
    // Whether clang defers the caller, emitting it after the unit's end (a static or inline function), where its errors go.
    bool deferred;
    // An x86 builtin's call whose required features the caller lacks (#148, err_builtin_needs_feature: the builtin's
    // name and clang's expression of its features), or null for a call of a function.
    const BuiltinIntrinsicInfo* builtin;
    // The builtin's error is an SSE compare's predicate past 7 (check_target_feature_predicate), whose expression is avx.
    bool predicate;
    // clang's AVX calling-convention diagnostic of a direct call (#2367, X86_64TargetCodeGenInfo::checkFunctionCallABI):
    // a vector argument or result wider than 128 bits, of `abi_type`, which `feature` (avx, or avx512f past 256 bits)
    // passes otherwise, where the caller or the callee lacks it; `warning` where both lack it (-Wpsabi), else an error.
    // `abi_call` is the call's node and `abi_argument` the argument's index, UINT32_MAX for the result: the driver finds
    // the parameter's or the callee's declared type's spelling by them. Not an error of the function's features.
    // With `abi_definition`, the check of the definition of the caller itself (checkFunctionABI), whose declaration's
    // name `abi_call` is: its result's (`abi_argument` UINT32_MAX) or its parameter's, a warning; `token` is then its body's
    // opening brace, which places its publication.
    bool abi;
    bool abi_definition;
    bool warning;
    // An SSE/SSE2 register return or argument (#4744): `feature` is PREDEFINES_FEATURE_SSE or _SSE2, and
    // `sse_argument` where a parameter, not the result, carries the double.
    bool sse2;
    bool sse_argument;
    // A long double use where x87 is disabled (#4744), at its token (whose name the message reads).
    bool long_double;
    TypeId abi_type;
    uint32_t abi_call;
    uint32_t abi_argument;
};

// The errors among `count`, which refuse the unit: not -Wpsabi's warnings (#2367).
static uint32_t check_target_feature_hard(const CheckTargetFeatureError* errors, uint32_t count)
{
    uint32_t hard = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        hard += !errors[i].warning;
    }
    return hard;
}

// The errors among `count` after which clang emits no further function: the target features' alone, not the AVX
// calling convention's (#2367), after which it goes on, nor the SSE2 register (#4744) and long double (#4744)
// errors, after which it likewise goes on to the next function.
static uint32_t check_target_feature_stops(const CheckTargetFeatureError* errors, uint32_t count)
{
    uint32_t stops = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        stops += !errors[i].abi && !errors[i].sse2 && !errors[i].long_double;
    }
    return stops;
}

// A function's attributes that the check reads, from its declarations before a token.
typedef struct CheckTargetFeatureAttributes CheckTargetFeatureAttributes;
struct CheckTargetFeatureAttributes
{
    // The target attribute that applies, where it is a version's (predefines_target_attribute's), or null.
    const CheckInputAttribute* version;
    // A cpu_specific version's attribute (#1447), whose CPUs' features the function has (getFunctionFeatureMap's), or null.
    const CheckInputAttribute* specific;
    // A target_clones attribute (#2211), whose first version's features every copy of the body is checked against, or null.
    const CheckInputAttribute* clones;
    // Whether a target attribute applies: a version's or "default" (clang's hasAttr<TargetAttr>).
    bool targeted;
    // GNU's function multiversioning: target_clones, "default", or target attributes of other strings
    // (FunctionDecl::isMultiVersion).
    bool versions;
    bool always_inline;
    bool flatten;
    // A call of it doesn't return: code generation emits nothing after the statement it ends (CheckTargetFeatureEmission).
    bool noreturn;
};

// The maps of the attribute strings the pass has resolved, by their bytes' hash: a unit's attributes have few strings
// (clang's headers give each header's functions one, through a macro), and a body that calls several intrinsics reads
// several of them in turn.
#define BUSTER_CHECK_TARGET_FEATURE_CACHE 64

typedef struct CheckTargetFeatureCached CheckTargetFeatureCached;
struct CheckTargetFeatureCached
{
    String8 text;
    PredefinesFeatures features;
    bool valid;
};

// The walk's filter's answers for callees of a function without a target or flatten attribute of its own, the usual
// caller, whose answer depends on the callee alone: by object, as a body calls few functions, an intrinsic many times.
#define BUSTER_CHECK_TARGET_FEATURE_CALLEES 64

typedef struct CheckTargetFeatureCallee CheckTargetFeatureCallee;
struct CheckTargetFeatureCallee
{
    // The callee's object, or 0 for none.
    uint32_t object;
    bool fails;
};

// The x86 builtins' required features (#148): clang's expression of each builtin's (BuiltinIntrinsicInfo.features),
// evaluated against a function's map as checkTargetFeatures evaluates it (Builtin::evaluateRequiredTargetFeatures), by a
// table of predefines_features' names whose availabilities are the map's, made again when the map changes, and the
// answers for that map by the expression's address: a unit's builtins share a few expressions, and its functions a few
// maps.
#define BUSTER_CHECK_TARGET_FEATURE_ANSWERS 64

typedef struct CheckTargetFeatureAnswer CheckTargetFeatureAnswer;
struct CheckTargetFeatureAnswer
{
    const char* features;
    bool fails;
};

typedef struct CheckTargetFeatureBuiltins CheckTargetFeatureBuiltins;
struct CheckTargetFeatureBuiltins
{
    CBuiltinIntrinsicFeature table[BUSTER_ARRAY_LENGTH(predefines_features)];
    PredefinesFeatures map;
    bool ready;
    CheckTargetFeatureAnswer answers[BUSTER_CHECK_TARGET_FEATURE_ANSWERS];
};

// The functions' feature maps: the unit's, and those of the attribute strings resolved so far; the filter's answers; and
// the builtins' table.
typedef struct CheckTargetFeatureMaps CheckTargetFeatureMaps;
struct CheckTargetFeatureMaps
{
    // The program, whose cpu_specific versions' CPUs give their features (#1447).
    const CheckProgram* program;
    const PredefinesOptions* options;
    PredefinesHost host;
    PredefinesFeatures unit;
    CheckTargetFeatureCached cache[BUSTER_CHECK_TARGET_FEATURE_CACHE];
    CheckTargetFeatureCallee callees[BUSTER_CHECK_TARGET_FEATURE_CALLEES];
    CheckTargetFeatureBuiltins builtins;
    // The unit's types hold a vector wider than 128 bits: its direct calls take the AVX calling-convention check (#2367).
    bool abi;
};

typedef struct CheckTargetFeatureEmission CheckTargetFeatureEmission;

// CheckTargetFeatureEmission.subtree_bits: the subtree holds a label, a case of a switch outside it is implied by
// min_case_owner, and it holds a `do` (check_target_feature_label_roots's terminator test).
#define BUSTER_CHECK_TARGET_FEATURE_LABEL 1u
#define BUSTER_CHECK_TARGET_FEATURE_DO 2u

// CheckTargetFeatureEmission.type_names: `jmp_buf` and `sigjmp_buf`, the typedefs the noreturn library builtins'
// signatures' named types resolve to (Sema::LookupNecessaryTypesForBuiltin).
#define BUSTER_CHECK_TARGET_FEATURE_TYPE_NAMES 2u
#define BUSTER_CHECK_TARGET_FEATURE_JMP_BUF 0u
#define BUSTER_CHECK_TARGET_FEATURE_SIGJMP_BUF 1u

// `object`'s attributes from its declarations before token `limit` (CheckProgram.attribute_keys: each object's target
// attributes' declarations come first, in token order, so the first that applies is the first read).
static CheckTargetFeatureAttributes check_target_feature_attributes(const CheckProgram* program, uint32_t object, uint32_t limit)
{
    CheckTargetFeatureAttributes result = { 0 };
    const uint64_t* keys = program->attribute_keys;
    const uint32_t count = program->attribute_key_count;
    uint32_t low = 0;
    uint32_t high = count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        low = (uint32_t)(keys[middle] >> 32) < object ? middle + 1 : low;
        high = (uint32_t)(keys[middle] >> 32) < object ? high : middle;
    }
    String8 first_text = { 0 };
    for (uint32_t k = low; k < count && (uint32_t)(keys[k] >> 32) == object; k += 1)
    {
        const uint32_t token = (uint32_t)keys[k];
        const CheckInputAttributes* attributes = token < limit ? check_input_attributes_at(program->input, token) : 0;
        for (uint32_t i = 0; attributes != 0 && i < attributes->count; i += 1)
        {
            const CheckInputAttribute* attribute = &attributes->records[i];
            if (!attribute->ignored)
            {
                result.always_inline |= attribute->kind == CHECK_ATTRIBUTE_ALWAYS_INLINE;
                result.flatten |= attribute->kind == CHECK_ATTRIBUTE_FLATTEN;
                result.noreturn |= attribute->kind == CHECK_ATTRIBUTE_NORETURN;
                result.versions |= attribute->kind == CHECK_ATTRIBUTE_TARGET_CLONES || attribute->kind == CHECK_ATTRIBUTE_CPU_SPECIFIC ||
                                   attribute->kind == CHECK_ATTRIBUTE_CPU_DISPATCH;
                result.specific = result.specific == 0 && attribute->kind == CHECK_ATTRIBUTE_CPU_SPECIFIC ? attribute : result.specific;
                result.clones = result.clones == 0 && attribute->kind == CHECK_ATTRIBUTE_TARGET_CLONES ? attribute : result.clones;
                int32_t cpu = -1;
                // What clang ignores with a warning isn't the function's attribute at all.
                const PredefinesTargetAttribute kind = attribute->kind == CHECK_ATTRIBUTE_TARGET && attribute->text.length < UINT32_MAX ?
                                                           predefines_target_attribute(attribute->text.pointer, (uint32_t)attribute->text.length, &cpu) :
                                                           PREDEFINES_TARGET_ATTRIBUTE_IGNORED;
                if (kind != PREDEFINES_TARGET_ATTRIBUTE_IGNORED && !result.targeted)
                {
                    result.targeted = true;
                    result.version = kind == PREDEFINES_TARGET_ATTRIBUTE_VERSION ? attribute : 0;
                    result.versions |= kind == PREDEFINES_TARGET_ATTRIBUTE_DEFAULT;
                    first_text = attribute->text;
                }
                else if (kind != PREDEFINES_TARGET_ATTRIBUTE_IGNORED)
                {
                    result.versions |= !check_program_text_equal(attribute->text, first_text);
                }
            }
        }
    }
    return result;
}

// The `index`-th version string of a target_clones attribute, trimmed as the checker reads them
// (check_target_version_slice), or an empty one past its last.
static String8 check_target_feature_clone(const CheckInputAttribute* clones, uint32_t index)
{
    const String8 text = clones->text;
    String8 result = { 0 };
    uint32_t item = 0;
    for (uint32_t cursor = 0; text.pointer != NULL && item <= index && cursor <= text.length; item += 1)
    {
        uint32_t end = cursor;
        while (end < text.length && text.pointer[end] != ',')
        {
            end += 1;
        }
        result = item == index ? check_target_version_slice(text, cursor, end) : result;
        cursor = end + 1;
    }
    return result;
}

// How many copies of a target_clones body clang emits, each checked (#2211): its versions, a repeated one once.
static uint32_t check_target_feature_clone_count(const CheckInputAttribute* clones)
{
    uint32_t count = 0;
    bool more = true;
    for (uint32_t i = 0; more; i += 1)
    {
        const String8 item = check_target_feature_clone(clones, i);
        more = item.pointer != NULL;
        bool repeated = false;
        for (uint32_t earlier = 0; more && !repeated && earlier < i; earlier += 1)
        {
            repeated = check_target_versions_text_equal(check_target_feature_clone(clones, earlier), item);
        }
        count += more && !repeated ? 1 : 0;
    }
    return count;
}

// The features of a target attribute's string `text` (predefines_function_target's), cached by its bytes.
static PredefinesFeatures check_target_feature_text_map(CheckTargetFeatureMaps* maps, String8 text)
{
    uint32_t hash = 2166136261u;
    for (uint64_t i = 0; i < text.length; i += 1)
    {
        hash = (hash ^ (uint8_t)text.pointer[i]) * 16777619u;
    }
    CheckTargetFeatureCached* cached = maps->cache + hash % BUSTER_CHECK_TARGET_FEATURE_CACHE;
    if (!(cached->valid && check_program_text_equal(text, cached->text)))
    {
        int32_t cpu = -1;
        predefines_target_attribute(text.pointer, (uint32_t)text.length, &cpu);
        cached->features = predefines_apply(maps->options, &maps->host, cpu >= 0 ? cpu : maps->host.cpu, text.pointer, (uint32_t)text.length);
        cached->text = text;
        cached->valid = true;
    }
    return cached->features;
}

// The features of a function of `attributes`: its target attribute's, as predefines_function_target resolves them, or
// the unit's. A target_clones function's are its first version's, for every copy (#2211): clang's checkTargetFeatures
// asks getFunctionFeatureMap for the function's GlobalDecl, whose version index is 0, whichever copy it emits. Its
// string is a target attribute's ("avx2" is "+avx2", "arch=X" X's CPU), and "default" the unit's.
static PredefinesFeatures check_target_feature_map(CheckTargetFeatureMaps* maps, const CheckTargetFeatureAttributes* attributes)
{
    PredefinesFeatures result = maps->unit;
    if (attributes->version == 0 && attributes->specific != 0)
    {
        // A cpu_specific version's (#1447): the unit's and its CPUs' features, as its body is compiled
        // (check_program_targets). Rare: not cached.
        char text[BUSTER_CHECK_PROGRAM_CPU_FEATURES];
        const uint64_t length = check_program_cpu_features_write(maps->program, attributes->specific, text, sizeof(text));
        result = predefines_apply(maps->options, &maps->host, maps->host.cpu, text, (uint32_t)length);
    }
    else if (attributes->version != 0)
    {
        result = check_target_feature_text_map(maps, attributes->version->text);
    }
    else if (attributes->clones != 0)
    {
        const String8 first = check_target_feature_clone(attributes->clones, 0);
        result = first.length != 0 && !check_input_attribute_equal(first, "default") ? check_target_feature_text_map(maps, first) : maps->unit;
    }
    return result;
}

// Whether `callee` holds a feature `caller` lacks: from feature `from` on, the first such feature, or -1. A word of
// features at a time, as the usual call lacks none.
static int32_t check_target_feature_lacked(PredefinesFeatures callee, PredefinesFeatures caller, uint32_t from)
{
    int32_t result = -1;
    for (uint32_t w = from / 64; w < BUSTER_PREDEFINES_FEATURE_WORDS && result < 0; w += 1)
    {
        const uint64_t lacked = callee.words[w] & ~caller.words[w] & (w == from / 64 ? ~0ull << (from % 64) : ~0ull);
        result = lacked != 0 ? (int32_t)(w * 64 + (uint32_t)__builtin_ctzll(lacked)) : -1;
    }
    return result;
}

// The order of the true features of a function's map, as clang's checkTargetFeatures iterates it (#2093,
// c_check_feature_map.c): `order`'s predefines_features indices, and their count, or 0 where it isn't known (a
// cpu_specific version's map, and -march=native's, whose features the driver lists in the host's own map's order). The
// map is initFeatureMap's of the CPU and a list (ASTContext::getFunctionFeatureMap): a target attribute's of its arch=
// CPU, or the unit's, and of the command line's -m features (the driver's, its last of each, in order) followed by the
// attribute's items; a target_clones function's first version's, of its arch= CPU or the unit's and "+" its string
// alone; and a function without either's, the command line's own map.
static uint32_t check_target_feature_order(const CheckTargetFeatureMaps* maps, const CheckTargetFeatureAttributes* attributes, int32_t* order)
{
    uint32_t count = 0;
    const PredefinesOptions* options = maps->options;
    if (attributes->specific == 0 && !maps->host.native)
    {
        uint16_t list[256];
        uint32_t listed = 0;
        const char* cpu = maps->host.name;
        String8 text = { 0 };
        const String8 first = attributes->clones != 0 ? check_target_feature_clone(attributes->clones, 0) : (String8){ 0 };
        const bool clone = attributes->version == 0 && attributes->clones != 0 && first.length != 0 && !check_input_attribute_equal(first, "default");
        if (attributes->version != 0)
        {
            text = attributes->version->text;
        }
        // The command line's -m features, each one's last, in the order of those (the driver's unifyTargetFeatures).
        for (uint32_t i = 0; !clone && i < options->feature_count; i += 1)
        {
            bool later = false;
            for (uint32_t j = i + 1; j < options->feature_count; j += 1)
            {
                later |= (options->features[j] >> 1) == (options->features[i] >> 1);
            }
            const char* name = predefines_features[options->features[i] >> 1].name;
            if (!later)
            {
                check_feature_map_item(list, &listed, BUSTER_ARRAY_LENGTH(list), name, (uint32_t)strlen(name), (options->features[i] & 1) != 0);
            }
        }
        if (clone && predefines_item_starts(first.pointer, (uint32_t)first.length, "arch="))
        {
            cpu = 0;
            text = first;
        }
        else if (clone)
        {
            check_feature_map_item(list, &listed, BUSTER_ARRAY_LENGTH(list), first.pointer, (uint32_t)first.length, true);
        }
        // The attribute's items: arch='s CPU, a no- item's feature off and any other on, but tune=, fpmath= and
        // branch-protection=, and the names clang doesn't know (filterFunctionTargetAttrs).
        uint32_t cursor = 0;
        const char* item = 0;
        uint32_t item_length = 0;
        const char* arch = 0;
        uint32_t arch_length = 0;
        while (text.length != 0 && predefines_attribute_item(text.pointer, (uint32_t)text.length, &cursor, &item, &item_length))
        {
            if (predefines_item_starts(item, item_length, "arch="))
            {
                uint32_t start = 5;
                while (start < item_length && predefines_space(item[start]))
                {
                    start += 1;
                }
                arch = arch == 0 ? item + start : arch;
                arch_length = arch_length == 0 ? item_length - start : arch_length;
            }
            else if (!clone && !predefines_item_starts(item, item_length, "tune=") && !predefines_item_starts(item, item_length, "fpmath=") &&
                     !predefines_item_starts(item, item_length, "branch-protection="))
            {
                const bool off = predefines_item_starts(item, item_length, "no-");
                check_feature_map_item(list, &listed, BUSTER_ARRAY_LENGTH(list), item + (off ? 3 : 0), item_length - (off ? 3u : 0u), !off);
            }
        }
        uint64_t known[2] = { 0, 0 };
        const bool valid_arch = arch != 0 && check_feature_map_cpu(arch, arch_length, known);
        const char* name = valid_arch ? arch : cpu != 0 ? cpu : maps->host.name;
        const uint32_t length = valid_arch ? arch_length : (uint32_t)strlen(name);
        CheckFeatureMap map;
        check_feature_map_initialize(&map, name, length, list, listed);
        uint8_t keys[BUSTER_CHECK_FEATURE_MAP_BUCKETS];
        const uint32_t total = check_feature_map_order(&map, keys);
        for (uint32_t k = 0; k < total; k += 1)
        {
            const char* key = check_feature_map_features[keys[k]].name;
            const int32_t feature = predefines_feature_index(key, strlen(key));
            if (feature >= 0)
            {
                order[count++] = feature;
            }
        }
    }
    return count;
}

// The first of `order`'s `count` features (a map's, check_target_feature_order) in `callee` that `caller` lacks, or
// where the order isn't known, the first by index (predefines_features'); -1 for none.
static int32_t check_target_feature_first_lacked(const int32_t* order, uint32_t count, PredefinesFeatures callee, PredefinesFeatures caller)
{
    int32_t result = count == 0 ? check_target_feature_lacked(callee, caller, 0) : -1;
    for (uint32_t i = 0; i < count && result < 0; i += 1)
    {
        result = predefines_has(callee, (uint32_t)order[i]) && !predefines_has(caller, (uint32_t)order[i]) ? order[i] : -1;
    }
    return result;
}

// The feature a callee's error names where its target attribute applies, or -1 for none (checkTargetFeatures'
// required features): the attribute's own features, in its order, of those its map has, then the rest of its map, in
// the map's order where that is known (`order`, check_target_feature_order).
static int32_t check_target_feature_required(const CheckInputAttribute* version, PredefinesFeatures callee, PredefinesFeatures caller, const int32_t* order,
                                             uint32_t order_count)
{
    // The first the caller lacks of the whole map, where the attribute's own lacks none; the usual call lacks none at all,
    // which needs no reading of the attribute.
    const int32_t any = check_target_feature_lacked(callee, caller, 0);
    int32_t result = -1;
    const char* text = version->text.pointer;
    const uint32_t length = (uint32_t)version->text.length;
    uint32_t cursor = 0;
    const char* item = 0;
    uint32_t item_length = 0;
    while (any >= 0 && result < 0 && predefines_attribute_item(text, length, &cursor, &item, &item_length))
    {
        const bool named = !predefines_item_starts(item, item_length, "arch=") && !predefines_item_starts(item, item_length, "tune=") &&
                           !predefines_item_starts(item, item_length, "no-");
        const int32_t feature = named ? predefines_feature_index(item, item_length) : -1;
        result = feature >= 0 && predefines_has(callee, (uint32_t)feature) && !predefines_has(caller, (uint32_t)feature) ? feature : -1;
    }
    return result >= 0 || any < 0 ? result : check_target_feature_first_lacked(order, order_count, callee, caller);
}

// Whether clang checks a call of a function of `callee`'s attributes in a function of `caller`'s (CodeGenFunction::EmitCall).
static bool check_target_feature_checked(const CheckTargetFeatureAttributes* caller, const CheckTargetFeatureAttributes* callee)
{
    return (callee->always_inline && (callee->targeted || caller->targeted)) || (caller->flatten && (caller->targeted || callee->targeted));
}

// Whether a call of a function of `callee`'s attributes, in a function of `caller`'s, may fail the check, wherever it is
// (the walk's filter): it is checked, and its callee's attribute applies and needs a feature the caller lacks, or the
// caller's does and lacks one of the callee's.
static bool check_target_feature_fails(CheckTargetFeatureMaps* maps, const CheckTargetFeatureAttributes* caller, PredefinesFeatures caller_map,
                                       const CheckTargetFeatureAttributes* callee)
{
    bool result = false;
    if (check_target_feature_checked(caller, callee) && callee->targeted && !callee->versions)
    {
        result = check_target_feature_required(callee->version, check_target_feature_map(maps, callee), caller_map, NULL, 0) >= 0;
    }
    else if (check_target_feature_checked(caller, callee) && caller->targeted && !caller->versions)
    {
        result = check_target_feature_lacked(check_target_feature_map(maps, callee), caller_map, 0) >= 0;
    }
    return result;
}

// Appends an error to `output`'s run of them. Returns false without room.
static bool check_target_feature_report(Arena* output, CheckTargetFeatureError** errors, uint32_t* count, CheckTargetFeatureError error)
{
    CheckTargetFeatureError* slot = BUSTER_ARENA_PUSH_ARRAY(output, CheckTargetFeatureError, 1);
    if (slot != 0)
    {
        *slot = error;
        *errors = *count == 0 ? slot : *errors;
        *count += 1;
    }
    return slot != 0;
}

// The direct callee's object of call `node`, or 0: a function's name alone, or an overload's selection.
static uint32_t check_target_feature_callee(const CheckProgram* program, uint32_t node)
{
    const CheckGraph* graph = &program->input->graph;
    const CheckStream* stream = program->stream;
    const uint32_t callee = graph->operand0[node];
    const uint32_t overload = check_program_builtin_index(stream->overloads, stream->overload_count, sizeof(CheckOverloadEffect), node);
    const CheckValue value = callee < graph->count ? check_stream_value(stream, callee) : (CheckValue){ 0 };
    uint32_t object = overload != BUSTER_CHECK_NONE ? stream->overloads[overload].selected.object : 0;
    if (overload == BUSTER_CHECK_NONE && callee < graph->count && graph->ops[callee] == CHECK_OP_VALUE && value.category == CHECK_FUNCTION)
    {
        object = value.object;
    }
    return object < program->object_count ? object : 0;
}

// The call designator's function for the doesn't-return question: the function its expression names, through `*` and
// `&` (CallExpr::getCalleeDecl, which strips them; EmitCallee's directness is the feature check's, not this one's).
static uint32_t check_target_feature_noreturn_object(const CheckProgram* program, uint32_t node, uint32_t* name)
{
    const CheckGraph* graph = &program->input->graph;
    uint32_t operand = graph->operand0[node];
    uint32_t steps = 0;
    while (operand < graph->count && (graph->ops[operand] == CHECK_OP_DEREFERENCE || graph->ops[operand] == CHECK_OP_ADDRESS) &&
           steps++ < graph->count)
    {
        operand = graph->operand0[operand];
    }
    // The designator's category and object, from the stream's columns.
    const bool function = operand < graph->count && graph->ops[operand] == CHECK_OP_VALUE && check_stream_category(program->stream, operand) == CHECK_FUNCTION;
    *name = operand < graph->count ? graph->tokens[operand] : 0;
    const uint32_t overload = check_program_builtin_index(program->stream->overloads, program->stream->overload_count, sizeof(CheckOverloadEffect), node);
    const uint32_t object = overload != BUSTER_CHECK_NONE ? program->stream->overloads[overload].selected.object :
                            function ? check_stream_object(program->stream, operand) : 0;
    return object < program->object_count ? object : 0;
}

// Whether a call of `object` doesn't return by the function's name alone: one of the C library's functions clang's
// builtin table says doesn't ('r' in BuiltinIntrinsicInfo.attributes: exit, abort, _Exit, _exit, longjmp's and their
// kin), where the name is a library builtin of the unit as clang's builtin resolution makes it: a function with
// external linkage, under the options that keep the library builtins (check_input_library_enabled's gate: the
// language's, no features, not -fno-builtin, -ffreestanding or -fno-builtin-NAME). The callee's own noreturn
// attribute, which needs no name, is asked separately.
//
// It isn't the declaration's signature that decides but the builtin declaration clang creates to redeclare it
// (Sema::LazilyCreateBuiltin), whose noreturn the redeclaration merge propagates (SemaDecl.cpp's
// mergeTypeWithPrevious: `OldTypeInfo.getNoReturn() && !NewTypeInfo.getNoReturn()`): the declaration merges it
// whatever its type — `void exit(void *)` and `int exit(int)` both don't return — where the builtin's type can be
// built at all. That needs the typedef names its signature's letters name (LookupNecessaryTypesForBuiltin: `jmp_buf`,
// `sigjmp_buf`) at file scope before the function's declaration, or clang's allowTypeMismatch still leaves the
// declaration alone — `void longjmp(void *, int)` without `jmp_buf` returns. The declaration is the one the call's
// callee resolves to (`use`, `CheckInput.declarations`): a later redeclaration that gains noreturn from a `jmp_buf`
// declared since doesn't make an earlier call one.
static bool check_target_feature_library_noreturn(const CheckProgram* program, const PPOptions* options, const uint32_t* type_names,
                                                  uint32_t object, uint32_t use)
{
    const CheckInput* input = program->input;
    const Parser* parser = program->parser;
    const uint32_t resolved = use < input->token_count && input->declarations != NULL ? input->declarations[use] : BUSTER_CHECK_NONE;
    const uint32_t declaration = resolved != BUSTER_CHECK_NONE ? resolved :
                                 object < program->object_count ? program->object_declarations[object] : BUSTER_CHECK_NONE;
    const bool function = declaration < parser->tokens.count && input->declaration_kinds[declaration] == C_BINDING_FUNCTION &&
                          check_input_linkage(input->declaration_bits, declaration) == 2;
    const uint32_t name = function ? parser->tokens.names[declaration] : 0;
    const BuiltinIntrinsicInfo* info = name != 0 ? builtin_intrinsic_lookup((const char*)intern_bytes(program->identifiers, name),
                                                                          intern_length(program->identifiers, name)) :
                                               NULL;
    const bool library = info != NULL && memchr(info->attributes, 'f', info->attributes_length) != NULL &&
                         memchr(info->attributes, 'r', info->attributes_length) != NULL;
    bool noreturn = library && check_input_library_enabled(info, options);
    if (noreturn)
    {
        // The named types the builtin's signature needs (LookupNecessaryTypesForBuiltin): each must be declared before
        // the function's declaration, or the builtin's declaration is never made to merge noreturn from.
        for (uint32_t e = 0; noreturn && e < info->encoding_length; e += 1)
        {
            const uint32_t needed = e != 0 && info->encoding[e - 1] == 'S' && info->encoding[e] == 'J' ?
                                        BUSTER_CHECK_TARGET_FEATURE_SIGJMP_BUF :
                                    info->encoding[e] == 'J' ? BUSTER_CHECK_TARGET_FEATURE_JMP_BUF :
                                        BUSTER_CHECK_TARGET_FEATURE_TYPE_NAMES;
            noreturn = needed == BUSTER_CHECK_TARGET_FEATURE_TYPE_NAMES ||
                       (type_names != NULL && type_names[needed] < declaration);
        }
    }
    return noreturn;
}

// Whether x86 builtin call `node` doesn't return, as clang's EmitBuiltinExpr of a builtin whose attributes say so
// leaves nothing reachable after it ('r' in BuiltinIntrinsicInfo.attributes: __builtin_abort, __builtin_longjmp,
// __builtin_eh_return, __builtin_verbose_trap; __builtin_trap and __builtin_unreachable go by CHECK_OP_BUILTIN_MISC).
static bool check_target_feature_intrinsic_noreturn(const CheckProgram* program, uint32_t node)
{
    const BuiltinIntrinsicInfo* info = check_program_intrinsic_info(program, node);
    return info != NULL && memchr(info->attributes, 'r', info->attributes_length) != NULL;
}

// Whether builtin expression `features` (`length` bytes, clang's grammar) fails in a function of features `map`: any
// answer but available, as clang's map has no other names than predefines_features', which test-checker checks of every
// x86 builtin's expression (check_test_target_feature_builtins), as it checks the table's names.
static bool check_target_feature_expression_fails(CheckTargetFeatureBuiltins* builtins, PredefinesFeatures map, const char* features, uint32_t length)
{
    if (!builtins->ready || memcmp(&builtins->map, &map, sizeof(map)) != 0)
    {
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(predefines_features); i += 1)
        {
            builtins->table[i] = (CBuiltinIntrinsicFeature){
                .name = predefines_features[i].name,
                .name_length = (uint32_t)strlen(predefines_features[i].name),
                .available = predefines_has(map, i),
            };
        }
        builtins->map = map;
        builtins->ready = true;
        memset(builtins->answers, 0, sizeof(builtins->answers));
    }
    CheckTargetFeatureAnswer* answer = builtins->answers + ((uintptr_t)features >> 3) % BUSTER_CHECK_TARGET_FEATURE_ANSWERS;
    if (answer->features != features)
    {
        CBuiltinIntrinsicFeatureFrame frames[8];
        const CBuiltinIntrinsicFeatureStatus status =
            c_builtin_intrinsic_features_evaluate_valid(features, length, builtins->table, BUSTER_ARRAY_LENGTH(builtins->table), frames, BUSTER_ARRAY_LENGTH(frames));
        answer->features = features;
        answer->fails = status != CBUILTIN_INTRINSIC_FEATURE_AVAILABLE;
    }
    return answer->fails;
}

// The x86 builtin of call `node` (CHECK_OP_BUILTIN_X86) where clang emits the call, or null. Clang checks a builtin's
// features where it emits the call (CodeGenFunction::EmitBuiltinExpr's checkTargetFeatures), which it doesn't where it
// folds the call first: a builtin it may evaluate (its metadata's E attribute) whose result is an integer or a floating
// value and whose arguments are constants (EvaluateAsRValue, whose result is then an integer's or a floating value's),
// or a call in a constant context (CheckX86Call.constant_evaluated_context), which it evaluates and never emits. An
// argument's constant counts where clang's evaluation of it has no side effect (!hasSideEffects(): not `(f(), 5)`'s)
// and no floating work under FENV_ACCESS (BUSTER_CHECK_FP_ENVIRONMENT), whose inexact operations clang doesn't fold
// (checkFloatingPointResult). A fault clang's evaluation stops at (a division by zero) leaves the argument no constant,
// and one it notes and goes past (a signed overflow, a shift's count) the constant GNU's extension gives it. Where
// clang folds such a call and the checker doesn't, the lowering refuses it by name.
static const BuiltinIntrinsicInfo* check_target_feature_emitted(const CheckProgram* program, uint32_t node)
{
    const CheckGraph* graph = &program->input->graph;
    const CheckStream* stream = program->stream;
    const uint32_t effect = check_program_builtin_index(stream->x86, stream->x86_count, sizeof(CheckBuiltinX86Effect), node);
    const uint32_t call = check_program_builtin_index(graph->x86_calls, graph->x86_count, sizeof(CheckX86Call), node);
    const BuiltinIntrinsicInfo* info = effect != BUSTER_CHECK_NONE ? stream->x86[effect].info : NULL;
    const uint8_t kind = info != NULL ? check_action_kind(program->types, check_stream_type(stream, node)) : BUSTER_TYPE_KIND_NONE;
    bool folded = info != NULL && info->constant_evaluable_attribute && (kind == BUSTER_TYPE_KIND_INTEGER || kind == BUSTER_TYPE_KIND_FLOATING);
    for (uint32_t i = 0; folded && i < graph->argument_counts[node]; i += 1)
    {
        const uint32_t argument = graph->argument_nodes[graph->argument_offsets[node] + i];
        const CheckConstantKind constant = argument < graph->count ? check_stream_constant_kind(stream, argument) : CHECK_CONSTANT_NONE;
        folded = (constant == CHECK_CONSTANT_INTEGER || constant == CHECK_CONSTANT_FLOATING) &&
                 (check_stream_flags(stream, argument) & (BUSTER_CHECK_SIDE_EFFECT | BUSTER_CHECK_FP_ENVIRONMENT)) == 0;
    }
    const bool constant = call != BUSTER_CHECK_NONE && graph->x86_calls[call].constant_evaluated_context;
    return info != NULL && !folded && !constant ? info : NULL;
}

// The x86 builtin of call `node` whose required features a function of features `map` lacks where clang emits the call
// (check_target_feature_emitted), or null.
static const BuiltinIntrinsicInfo* check_target_feature_builtin(const CheckProgram* program, CheckTargetFeatureMaps* maps, PredefinesFeatures map, uint32_t node)
{
    const BuiltinIntrinsicInfo* info = check_target_feature_emitted(program, node);
    const bool fails = info != NULL && check_target_feature_expression_fails(&maps->builtins, map, info->features, info->features_length);
    return fails ? info : NULL;
}

// SSE's compares, __builtin_ia32_cmpps, cmpss, cmppd and cmpsd, take AVX's 32 predicates too, and clang's code
// generation checks one past SSE's 8 before the builtin's own features, where it emits the call: in a function without
// AVX, "needs target feature avx" (CodeGenFunction::checkTargetFeatures, at the call's beginning). The builtin of call
// `node` where it is such a compare of a predicate past 7 in a function of features `map` without AVX, or null; Sema has
// checked that the predicate is a constant from 0 to 31.
static const BuiltinIntrinsicInfo* check_target_feature_predicate(const CheckProgram* program, PredefinesFeatures map, uint32_t node)
{
    static const char* const compares[] = { "__builtin_ia32_cmpps", "__builtin_ia32_cmpss", "__builtin_ia32_cmppd", "__builtin_ia32_cmpsd" };
    const CheckGraph* graph = &program->input->graph;
    const CheckStream* stream = program->stream;
    const BuiltinIntrinsicInfo* info = check_target_feature_emitted(program, node);
    bool compare = false;
    for (uint32_t i = 0; info != NULL && i < BUSTER_ARRAY_LENGTH(compares); i += 1)
    {
        compare |= info->name_length == strlen(compares[i]) && memcmp(info->name, compares[i], info->name_length) == 0;
    }
    const uint32_t predicate = compare && graph->argument_counts[node] == 3 ? graph->argument_nodes[graph->argument_offsets[node] + 2] : BUSTER_CHECK_NONE;
    const bool past = predicate < graph->count && check_stream_constant_kind(stream, predicate) == CHECK_CONSTANT_INTEGER && check_stream_value(stream, predicate).integer > 7;
    const int32_t avx = past ? predefines_feature_index("avx", 3) : -1;
    return avx >= 0 && !predefines_has(map, (uint32_t)avx) ? info : NULL;
}

// Where clang reports x86 builtin call `node`'s error: the call's beginning, its name (CheckInputIntrinsicCall.keyword).
static uint32_t check_target_feature_builtin_token(const CheckInput* input, uint32_t node)
{
    const uint32_t closing = input->graph.tokens[node];
    const uint32_t id = input->intrinsic_ids != NULL && closing < input->token_count ? input->intrinsic_ids[closing] : 0;
    return id != 0 && id <= input->intrinsic_call_count ? input->intrinsic_calls[id - 1].keyword : closing;
}

// Where clang reports cleanup `record`'s call (CallCleanupFunction::Emit, at its attribute's location): the applied
// attribute's first token, the scope's of [[gnu::cleanup(f)]], or else its argument.
static uint32_t check_target_feature_cleanup_token(const CheckInput* input, const CheckInputCleanup* record)
{
    const CheckInputAttributes* attributes = record->declaration < input->token_count ? check_input_attributes_at(input, record->declaration) : 0;
    uint32_t result = record->argument;
    for (uint32_t i = 0; attributes != 0 && i < attributes->count; i += 1)
    {
        const CheckInputAttribute* attribute = attributes->records + i;
        const bool applied = attribute->kind == CHECK_ATTRIBUTE_CLEANUP && !attribute->ignored && attribute->argument_first == record->argument;
        result = applied ? attribute->first : result;
    }
    return result;
}

// Code generation's emission (CodeGenFunction::EmitStmt and the emitters it calls), where it differs from #487's walk,
// Sema's reachability, which the check's walk follows otherwise (check_target_feature_control):
//
// - An expression statement whose code ends in a block that nothing branches to ends what code generation emits, until a
//   block it always emits: a call of a function that doesn't return leaves such a block (EmitCall's dummy block), and so
//   does __builtin_unreachable() ("unreachable.cont"), and EmitStmt erases it where only straight-line code followed the
//   call in the statement. A join after the call (&&, || or ?: whose condition isn't a constant, but a ?: of two
//   constants, a select; va_arg; a statement expression with statements before its value) has the call's block as a
//   predecessor, and the statement ends where code goes on; so does a declaration's initializer, which EmitStmt doesn't
//   erase (check_target_feature_dead_end).
// - A while or for statement's body is emitted whatever its condition: `while (0)`'s too. Its end is emitted where a
//   branch reaches it: a for statement's condition always branches there, a constant one too; a while statement's
//   doesn't where it is a constant that is true. A do statement's condition and end are emitted whatever its body's
//   code leaves, and so is a for statement's increment, once their statement's code begins (the extra edges,
//   check_target_feature_emission_prepare).
// - A label begins a block whatever code precedes it: each of the body's source labels is a root of the walk
//   (CheckProgram.label_positions), a statement expression's own where its expression's statement emits
//   (check_target_feature_emission_prepare's extra edges), and a statement that holds one emits from its start, as
//   clang's ContainsLabel leaves no statement's code out.
struct CheckTargetFeatureEmission
{
    // The dead-end analysis's bits per node, its stack of `capacity` items (each node at most twice: before and after
    // its operands), and the stack's live length: the region analysis's calls run inside the body's own, so a call
    // keeps the tail beyond `depth` and the length restores on return.
    uint8_t* bits;
    uint64_t* stack;
    uint64_t capacity;
    uint64_t depth;
    // The body's extra edges: per control, the first control that its statement's code always emits beside it, and per
    // such control, the next of the same control's, BUSTER_CHECK_NONE ending each list.
    uint32_t* first;
    uint32_t* next;
    // Per statement expression, whether its block's emission reaches its end's block through a path with a
    // predecessor: 1 where it does (its statement's code goes on), 2 where it doesn't (an orphan block, as clang's
    // EnsureInsertPoint leaves the result's, or none). check_target_feature_emission_prepare computes the body's
    // regions innermost first, so the analysis never descends into a statement expression's own walk.
    uint8_t* regions;
    // The parse tree's subtree answers (check_target_feature_columns_fill), each top-level declaration's once, the
    // first time a walk reaches its tokens: per token, its subtree's first token (the extent's low end) and last token
    // (the high end), the subtree bits below, and the smallest switch token owning a case label inside the subtree,
    // BUSTER_CHECK_NONE for none; and its first child and next sibling, which check_target_feature_arms reads. The C
    // driver's parse is tree_only and the reader's own columns are its scratch's, so the check derives the three
    // columns it keeps from the parents. Each is a column of the unit's tokens, but only the filled declarations'
    // pages are written.
    uint32_t* extent_first;
    uint32_t* ends;
    uint32_t* first_child;
    uint32_t* next_child;
    uint8_t* subtree_bits;
    uint32_t* min_case_owner;
    // A prefix count of the labels of each filled declaration, from its first token (check_target_feature_label_between's
    // ranges are arbitrary, not subtrees, but always inside one declaration).
    uint32_t* label_prefix;
    // A statement head's first control, in its body's numbering, or BUSTER_CHECK_NONE until found. A source head
    // belongs to one body, including its appended regions. Several labels can share its ancestor chain; cache the
    // control lookup rather than rescan that body for each label and each ancestor.
    uint32_t* starts;
    // Default labels are absent from the CASE controls; map each switch head to its default's syntax token.
    uint32_t* defaults;
    // Per expression, whether its subtree holds a label: a statement expression's whose block does
    // (check_target_feature_labeled's answer, memoized over the graph, whose operands precede their node). A `sizeof`
    // or `__alignof__` operand's labels count, as ContainsLabel is syntactic.
    uint8_t* node_labeled;
    // The typedefs the library builtins' types need (clang's LookupNecessaryTypesForBuiltin): `jmp_buf` and `sigjmp_buf`,
    // each its first file-scope name token's declaration, or BUSTER_CHECK_NONE where the unit declares none.
    // BUSTER_CHECK_TARGET_FEATURE_TYPE_NAMES entries.
    uint32_t* type_names;
    // The unit's options, for the library builtins' gate (check_target_feature_library_noreturn).
    const PPOptions* options;
    // The filled declarations' postorder and their tokens' positions in it (parse_tree_columns_range's), columns of
    // the unit's tokens as the answers are.
    uint32_t* postorder;
    uint32_t* positions;
    // A bit per top-level root whose declaration is filled, and whether the whole unit is (a run that isn't closed under
    // its parents fills it all).
    uint64_t* filled;
    bool whole;
    // The switches' default labels, each its switch's token and its own, which a fill writes into `defaults` for its
    // declaration's switches.
    uint32_t* fallbacks;
    uint32_t fallback_count;
};

#define BUSTER_CHECK_TARGET_FEATURE_DEAD 1u
#define BUSTER_CHECK_TARGET_FEATURE_STRAIGHT 2u
// The analysis computed the node's bits (emission->bits's memo: a node with none of the other bits still counts).
#define BUSTER_CHECK_TARGET_FEATURE_COMPUTED 4u

// Whether ?: `node` is a select, which branches nowhere (ScalarExprEmitter's isCheapEnoughToEvaluateUnconditionally):
// both its arms constants, of a scalar type or void.
static bool check_target_feature_select(const CheckProgram* program, uint32_t node)
{
    const CheckGraph* graph = &program->input->graph;
    const CheckStream* stream = program->stream;
    const uint32_t flags = BUSTER_CHECK_ICE | BUSTER_CHECK_FLOAT_LITERAL | BUSTER_CHECK_GNU_CONSTANT;
    const uint32_t arms[] = { graph->operand1[node], graph->operand2[node] };
    bool constant = true;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(arms); i += 1)
    {
        constant = constant && arms[i] < graph->count && (check_stream_flags(stream, arms[i]) & flags) != 0 &&
                   (check_stream_flags(stream, arms[i]) & BUSTER_CHECK_SIDE_EFFECT) == 0;
    }
    const uint32_t kind = type_kind(program->types, type_strip_aligned(program->types, check_stream_type(stream, node)));
    return constant && kind != BUSTER_TYPE_KIND_STRUCT && kind != BUSTER_TYPE_KIND_UNION && kind != BUSTER_TYPE_KIND_COMPLEX;
}

// Whether code generation's code of `node` joins branches, whatever precedes it (its operands then don't decide where
// its statement ends): &&, || and ?: whose condition isn't a constant, but a ?: that is a select, va_arg (the System V
// ABI's register and stack paths), and a statement expression with statements before its value.
static bool check_target_feature_join(CheckTargetFeatureEmission* emission, CheckProgram* program, uint32_t node)
{
    const CheckInput* input = program->input;
    const CheckGraph* graph = &input->graph;
    const CheckOp op = graph->ops[node];
    bool truth = false;
    const bool decided = op == CHECK_OP_LOGICAL_AND || op == CHECK_OP_LOGICAL_OR || op == CHECK_OP_CONDITIONAL;
    const bool select = op == CHECK_OP_CONDITIONAL && check_target_feature_select(program, node);
    const uint32_t condition = decided ? graph->operand0[node] : BUSTER_CHECK_NONE;
    const bool labeled = condition < graph->count && emission->node_labeled[condition] != 0;
    const uint32_t region = op == CHECK_OP_STATEMENT_VALUE && graph->tokens[node] < input->token_count ?
                            input->expression_regions[graph->tokens[node]] : 0;
    const bool statements = region != 0 && (region > program->region_count || program->regions[region - 1].count != 1);
    return (decided && !select && (labeled || !check_program_emission_truth(program, node, graph->operand0[node], &truth))) ||
           op == CHECK_OP_VARARGS || statements;
}

// The `k`th operand of `node` that code generation's code evaluates, in its order, or BUSTER_CHECK_NONE: an assignment's
// right side before its left, a call's callee before its arguments, the operand a constant condition selects alone, and
// none of a join's (check_target_feature_join), nor of an operand that isn't evaluated (sizeof's, a builtin's query).
static uint32_t check_target_feature_operand(CheckTargetFeatureEmission* emission, CheckProgram* program, uint32_t node, uint32_t k)
{
    const CheckInput* input = program->input;
    const CheckGraph* graph = &input->graph;
    const CheckOp op = graph->ops[node];
    uint32_t operands[] = { graph->operand0[node], graph->operand1[node], graph->operand2[node] };
    bool truth = false;
    const bool assignment = op == CHECK_OP_ASSIGN || (op >= CHECK_OP_ADD_ASSIGN && op <= CHECK_OP_BIT_XOR_ASSIGN);
    const bool decided = op == CHECK_OP_LOGICAL_AND || op == CHECK_OP_LOGICAL_OR || op == CHECK_OP_CONDITIONAL;
    const bool labeled = decided && operands[0] < graph->count && emission->node_labeled[operands[0]] != 0;
    uint32_t result = BUSTER_CHECK_NONE;
    if (op == CHECK_OP_VALUE || op == CHECK_OP_SIZEOF || op == CHECK_OP_ALIGNOF || op == CHECK_OP_BUILTIN_QUERY || check_target_feature_join(emission, program, node))
    {
        result = BUSTER_CHECK_NONE;
    }
    else if (op == CHECK_OP_STATEMENT_VALUE)
    {
        const uint32_t region = graph->tokens[node] < input->token_count ? input->expression_regions[graph->tokens[node]] : 0;
        result = k == 0 && region != 0 && region <= program->region_count ? program->regions[region - 1].result : BUSTER_CHECK_NONE;
    }
    else if (decided && !labeled && check_program_emission_truth(program, node, operands[0], &truth))
    {
        // `1 && x` and `0 || x` emit x alone, `0 && x` and `1 || x` nothing; `c ? a : b` the arm c selects — a label
        // inside the condition keeps the fold out, so every operand's code goes.
        const uint32_t live = op == CHECK_OP_CONDITIONAL ? operands[truth ? 1 : 2] : truth == (op == CHECK_OP_LOGICAL_AND) ? operands[1] : BUSTER_CHECK_NONE;
        result = k == 0 ? live : BUSTER_CHECK_NONE;
    }
    else
    {
        if (assignment)
        {
            operands[0] = graph->operand1[node];
            operands[1] = graph->operand0[node];
        }
        uint32_t seen = 0;
        for (uint32_t i = 0; result == BUSTER_CHECK_NONE && i < BUSTER_ARRAY_LENGTH(operands); i += 1)
        {
            result = operands[i] < graph->count && seen++ == k ? operands[i] : BUSTER_CHECK_NONE;
        }
        const uint32_t mask = result == BUSTER_CHECK_NONE && check_graph_has_arguments(op) ? check_program_argument_mask(program, node) : 0;
        for (uint32_t i = 0; result == BUSTER_CHECK_NONE && check_graph_has_arguments(op) && i < graph->argument_counts[node]; i += 1)
        {
            const bool evaluated = op == CHECK_OP_CALL || op == CHECK_OP_BUILTIN_X86 || (i < 32 && (mask & (1u << i)) != 0);
            const uint32_t argument = graph->argument_nodes[graph->argument_offsets[node] + i];
            result = evaluated && argument < graph->count && seen++ == k ? argument : BUSTER_CHECK_NONE;
        }
    }
    return result;
}

// Whether code generation's code of the expression statement `root` ends in a block that nothing branches to
// (CheckTargetFeatureEmission), by a postorder walk of the operands it evaluates: a node's code is straight-line where
// none of its own or its operands' joins branches, and ends in such a block where it calls a function that doesn't
// return — by the callee's declarations before the call, by __builtin_unreachable() or a builtin that doesn't, or by
// the library's functions clang knows as such (exit, abort, by name and external linkage) — or where an operand's
// code does and only straight-line code follows, or a statement expression's block ends in one
// (check_target_feature_region_dead). Without room on its stack, false: the statement goes on.
static bool check_target_feature_dead_end(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, uint32_t root);

// Whether the body's control `index`, visited, always leaves its code into the next one's.
static bool check_target_feature_falls(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, uint32_t index);

// Whether statement expression `region`'s emission reaches its end's block through a path with a predecessor
// (CheckTargetFeatureEmission.regions): clang's EmitCompoundStmtWithoutScope evaluates the block's last expression
// where the block's code ends, or in a fresh block that nothing reaches (EnsureInsertPoint) where it doesn't, which
// the statement's end erases — its code doesn't go on. A label's block has a predecessor where a jump or a fall-
// through that emitted reaches it — one entered where the code before it stopped has none — and a block a goto's
// emitted edge reaches has one whatever the goto's own block leaves.
static bool check_target_feature_region_dead(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, uint32_t region)
{
    CheckProgram* program = walk->program;
    const CheckProgramBody* body = walk->body;
    const CheckControl* controls = program->controls + body->first;
    const CheckProgramRegion* item = program->regions + region - 1;
    const uint32_t kept = item->count - item->cleanups;
    const uint32_t end = kept != 0 ? item->first + kept - 1 : BUSTER_CHECK_NONE;
    const uint64_t mark = walk->calls->length;
    uint8_t* states = BUSTER_ARENA_PUSH_ARRAY(walk->calls, uint8_t, body->count);
    uint32_t* stack = BUSTER_ARENA_PUSH_ARRAY(walk->calls, uint32_t, (uint64_t)body->count * 2);
    bool valid = states != NULL && stack != NULL;
    uint32_t depth = 0;
    if (valid)
    {
        memset(states, 0, (uint64_t)body->count);
        stack[depth++] = item->first;
        states[item->first] = 2;
        // A label's block without an emitted predecessor: emitted, but an orphan.
        for (uint32_t l = 0; l < body->label_count; l += 1)
        {
            const uint32_t position = program->label_positions[body->label_first + l];
            if (position >= item->first && position < item->first + item->count && states[position] == 0)
            {
                states[position] = 1;
                stack[depth++] = position;
            }
        }
    }
    while (valid && depth != 0)
    {
        const uint32_t index = stack[--depth];
        const CheckControl* entry = controls + index;
        const uint8_t state = states[index];
        if (entry->kind == CHECK_CONTROL_EVALUATE)
        {
            // The expression's code ends the block where it ends in a block with no predecessors: nothing follows it.
            // Where it is straight-line, the next statement's block is this one, whose state stands; a join's block has
            // its branches' predecessors.
            const bool ends = check_target_feature_dead_end(walk, emission, entry->node);
            const uint8_t next = ends ? 0 : (emission->bits[entry->node] & BUSTER_CHECK_TARGET_FEATURE_STRAIGHT) != 0 ? state : 2;
            if (!ends && index + 1 < item->first + item->count && states[index + 1] < next)
            {
                states[index + 1] = next;
                stack[depth++] = index + 1;
            }
        }
        else if (entry->kind == CHECK_CONTROL_JUMP && entry->target < item->first + item->count)
        {
            // The goto's edge emits whatever its own block leaves: its target has a predecessor.
            if (states[entry->target] < 2)
            {
                states[entry->target] = 2;
                stack[depth++] = entry->target;
            }
        }
        else if (entry->kind >= CHECK_CONTROL_BRANCH_FALSE)
        {
            const uint32_t targets[] = { index + 1, entry->target };
            for (uint32_t t = 0; t < BUSTER_ARRAY_LENGTH(targets); t += 1)
            {
                if (targets[t] < item->first + item->count && states[targets[t]] < 2)
                {
                    states[targets[t]] = 2;
                    stack[depth++] = targets[t];
                }
            }
        }
        else if (index + 1 < item->first + item->count && states[index + 1] < state)
        {
            states[index + 1] = state;
            stack[depth++] = index + 1;
        }
    }
    const bool dead = states != NULL && end < body->count && states[end] != 2;
    arena_pop_to(walk->calls, mark);
    return valid && dead;
}

static bool check_target_feature_dead_end(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, uint32_t root)
{
    CheckProgram* program = walk->program;
    const CheckInput* input = program->input;
    const CheckGraph* graph = &input->graph;
    const uint64_t base = emission->depth;
    uint64_t depth = base;
    bool room = root < graph->count && depth < emission->capacity;
    if (room)
    {
        emission->stack[depth++] = root;
    }
    while (room && depth != base)
    {
        const uint64_t item = emission->stack[--depth];
        emission->depth = depth;
        const uint32_t node = (uint32_t)item;
        uint32_t operand = 0;
        if ((emission->bits[node] & BUSTER_CHECK_TARGET_FEATURE_COMPUTED) != 0)
        {
            continue;
        }
        if ((item >> 32) == 0)
        {
            // The node's turn after its operands', which go on the stack above it.
            emission->stack[depth++] = ((uint64_t)1 << 32) | node;
            for (uint32_t k = 0; room && (operand = check_target_feature_operand(emission, program, node, k)) != BUSTER_CHECK_NONE; k += 1)
            {
                room = depth < emission->capacity;
                if (room)
                {
                    emission->stack[depth++] = operand;
                }
            }
        }
        else
        {
            // Its operands' code in order, each ending in such a block, or after one with only straight-line code; then
            // its own: a join's ends where code goes on.
            const bool join = check_target_feature_join(emission, program, node);
            bool dead = false;
            bool straight = !join;
            for (uint32_t k = 0; (operand = check_target_feature_operand(emission, program, node, k)) != BUSTER_CHECK_NONE; k += 1)
            {
                const uint8_t bits = emission->bits[operand];
                dead = (bits & BUSTER_CHECK_TARGET_FEATURE_DEAD) != 0 || (dead && (bits & BUSTER_CHECK_TARGET_FEATURE_STRAIGHT) != 0);
                straight = straight && (bits & BUSTER_CHECK_TARGET_FEATURE_STRAIGHT) != 0;
            }
            const CheckOp op = graph->ops[node];
            // The doesn't-return question's callee is the function the designator names through `*` and `&`, as
            // clang's getCalleeDecl strips them — a wider reach than the feature check's direct callee.
            uint32_t name = 0;
            const uint32_t callee = op == CHECK_OP_CALL ? check_target_feature_noreturn_object(program, node, &name) : 0;
            const bool noreturn = callee != 0 && (check_target_feature_attributes(program, callee, name).noreturn ||
                                                (emission->options != NULL &&
                                                 check_target_feature_library_noreturn(program, emission->options, emission->type_names, callee, name)));
            const bool unreachable = op == CHECK_OP_BUILTIN_MISC && graph->members[node] == CBUILTIN_UNREACHABLE;
            const bool builtin = op == CHECK_OP_BUILTIN_X86 && check_target_feature_intrinsic_noreturn(program, node);
            const uint32_t region = op == CHECK_OP_STATEMENT_VALUE && graph->tokens[node] < input->token_count ?
                                    input->expression_regions[graph->tokens[node]] : 0;
            const bool region_dead = region != 0 && region <= program->region_count && emission->regions[region - 1] == 2;
            // A join's branches still go on, but a statement expression's whose block ends dead has none left.
            dead = (!join || region_dead) && (dead || noreturn || unreachable || builtin || region_dead);
            emission->bits[node] = (uint8_t)((dead ? BUSTER_CHECK_TARGET_FEATURE_DEAD : 0) |
                                             (straight ? BUSTER_CHECK_TARGET_FEATURE_STRAIGHT : 0) |
                                             BUSTER_CHECK_TARGET_FEATURE_COMPUTED);
        }
    }
    emission->depth = base;
    return room && (emission->bits[root] & BUSTER_CHECK_TARGET_FEATURE_DEAD) != 0;
}

// The tokens `low`..`high` of `token`'s subtree: the parse tree nests, so a token's descendants are the contiguous
// tokens whose ancestors pass through it — extent_first's, ending at the parser's ends, computed once
// (check_target_feature_columns).
static void check_target_feature_extent(const CheckTargetFeatureEmission* emission, const CheckProgram* program, uint32_t token,
                                        uint32_t* low, uint32_t* high)
{
    *low = token < program->parser->tokens.count ? emission->extent_first[token] : 0;
    *high = token < program->parser->tokens.count ? emission->ends[token] : 0;
}

// Whether a jump can enter `token`'s subtree other than at its start: it holds a label, or a case of a switch outside
// it (check_control_enterable, clang's ContainsLabel). The subtree's answers are computed once: a label inside it, or
// a case label whose switch is outside it, which is an owner before the subtree's first token — a case's owner is
// its ancestor, so it cannot come after the subtree's end.
static bool check_target_feature_enterable(const CheckTargetFeatureEmission* emission, const CheckProgram* program, uint32_t token)
{
    return token < program->parser->tokens.count &&
           ((emission->subtree_bits[token] & BUSTER_CHECK_TARGET_FEATURE_LABEL) != 0 ||
            emission->min_case_owner[token] < emission->extent_first[token]);
}

// Whether `token`'s declaration is at file scope: its parent chain reaches a declaration's terminator whose own parent
// is the translation unit's root. A typedef in a function body reaches that body's closing brace instead
// (check_target_feature_columns's `jmp_buf` scan).
static bool check_target_feature_file_scope(const Parser* parser, uint32_t token)
{
    const uint32_t count = parser->tokens.count;
    uint32_t parent = token < count ? parser->tree.parents[token] : BUSTER_PARSE_ROOT;
    uint32_t steps = 0;
    while (parent < count && parser->tree.roles[parent] != PARSE_ROLE_TERMINATOR && steps++ < count)
    {
        parent = parser->tree.parents[parent];
    }
    return parent < count && parser->tree.parents[parent] == BUSTER_PARSE_ROOT;
}

// The first token of the top-level declaration that holds `token`: the one after the previous root (a token whose
// parent is the parse tree's root), which ends the declaration before it, or 0. 16 parents at a time, back from
// `token`.
static uint32_t check_target_feature_run_start(const uint32_t* parents, uint32_t token)
{
    uint32_t start = 0;
    uint32_t at = token;
    bool found = false;
    while (!found && at > 0)
    {
        const uint32_t width = at < 16 ? at : 16;
        const uint32_t from = at - width;
        const __mmask16 live = (__mmask16)_bzhi_u32(0xffffu, width);
        const __mmask16 roots = _mm512_mask_cmpeq_epi32_mask(live, _mm512_maskz_loadu_epi32(live, parents + from), _mm512_set1_epi32(-1));
        found = roots != 0;
        start = found ? from + 32 - (uint32_t)__builtin_clz((uint32_t)roots) : start;
        at = from;
    }
    return start;
}

// Whether every parent of tokens [`low`, `high`] is one of them or the root: the run is a forest of its own.
static bool check_target_feature_run_own(const uint32_t* parents, uint32_t low, uint32_t high)
{
    const __m512i none = _mm512_set1_epi32(-1);
    bool own = true;
    for (uint32_t t = low; own && t <= high; t += 16)
    {
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffffu, high - t + 1 < 16 ? high - t + 1 : 16);
        const __m512i parent = _mm512_maskz_loadu_epi32(lanes, parents + t);
        const __mmask16 inside = _mm512_mask_cmpge_epu32_mask(lanes, parent, _mm512_set1_epi32((int32_t)low)) &
                                 _mm512_mask_cmple_epu32_mask(lanes, parent, _mm512_set1_epi32((int32_t)high));
        own = (__mmask16)(inside | _mm512_mask_cmpeq_epi32_mask(lanes, parent, none)) == lanes;
    }
    return own;
}

// Fills the subtree answers of the top-level declaration whose tokens hold `token`, once (CheckTargetFeatureEmission's
// columns). The parse tree's roots are the declarations' last tokens (a declaration's `;`, a function's `}`): each
// declaration's tokens are a run from the one after the previous root to its own, closed under parents. A walk reads
// the answers of its body's tokens alone (its statements, labels, cases and statement expressions), so the check
// fills the runs of the bodies it walks rather than the unit's: RAD's raddbg_main.c walks 324 bodies of its 6.3 million
// tokens (#3880), where the unit's ten columns took a tenth of its Tier 0 compile. A run whose parents leave it, or
// that the token after its root belongs to, fills the whole unit instead. Returns false where `token` has no root.
static bool check_target_feature_columns_fill(const CheckProgram* program, CheckTargetFeatureEmission* emission, uint32_t token)
{
    const Parser* parser = program->parser;
    const CheckInput* input = program->input;
    const uint32_t* parents = parser->tree.parents;
    const uint32_t count = parser->tokens.count;
    uint32_t root = token < count ? token : BUSTER_CHECK_NONE;
    uint32_t steps = 0;
    while (root < count && parents[root] < count && steps < count)
    {
        root = parents[root];
        steps += 1;
    }
    const bool valid = emission->whole || (root < count && parents[root] == BUSTER_PARSE_ROOT);
    if (valid && !emission->whole && ((emission->filled[root / 64] >> (root % 64)) & 1) == 0)
    {
        uint32_t low = check_target_feature_run_start(parents, token);
        uint32_t high = root;
        uint32_t after = root + 1;
        steps = 0;
        while (after < count && after != root && steps < count)
        {
            after = parents[after];
            steps += 1;
        }
        const bool closed = after != root && check_target_feature_run_own(parents, low, high);
        low = closed ? low : 0;
        high = closed ? high : count - 1;
        emission->whole = !closed;
        emission->filled[root / 64] |= 1ull << (root % 64);
        parse_tree_columns_range(parents, low, high + 1, emission->postorder, emission->positions, emission->ends, emission->first_child,
                                 emission->next_child, NULL);
        // The postorder computes the subtree answers bottom up: a token's children all precede it.
        for (uint32_t p = low; p <= high; p += 1)
        {
            const uint32_t at = emission->postorder[p];
            const uint8_t role = parser->tree.roles[at];
            uint32_t first = at;
            uint8_t bits = role == PARSE_ROLE_LABEL ? BUSTER_CHECK_TARGET_FEATURE_LABEL : role == PARSE_ROLE_DO ? BUSTER_CHECK_TARGET_FEATURE_DO : 0;
            uint32_t owner = role == PARSE_ROLE_CLOSE_CASE ? check_sparse_get(input->control_owners, at) : BUSTER_CHECK_NONE;
            for (uint32_t child = emission->first_child[at]; child != BUSTER_CHECK_NONE; child = emission->next_child[child])
            {
                first = emission->extent_first[child] < first ? emission->extent_first[child] : first;
                bits |= emission->subtree_bits[child];
                owner = emission->min_case_owner[child] < owner ? emission->min_case_owner[child] : owner;
            }
            emission->extent_first[at] = first;
            emission->subtree_bits[at] = bits;
            emission->min_case_owner[at] = owner;
        }
        uint32_t labels = 0;
        for (uint32_t t = low; t <= high; t += 1)
        {
            labels += parser->tree.roles[t] == PARSE_ROLE_LABEL;
            emission->label_prefix[t] = labels;
        }
        const uint64_t bytes = ((uint64_t)high - low + 1) * sizeof(uint32_t);
        memset(emission->starts + low, 0xff, bytes);
        memset(emission->defaults + low, 0xff, bytes);
        for (uint32_t i = 0; i < emission->fallback_count; i += 1)
        {
            const uint32_t owner = emission->fallbacks[2 * i];
            if (low <= owner && owner <= high)
            {
                emission->defaults[owner] = emission->fallbacks[2 * i + 1];
            }
        }
    }
    return valid;
}

// The answers the check computes for the program, where its repeated parent walks and token scans were quadratic in a
// deeply nested function (#891): the subtree columns, which check_target_feature_columns_fill writes for each
// declaration a walk reaches, each token's subtree's first token, the subtree bits (a label inside; a `do`), each
// subtree's smallest case owner and the labels' prefix count; and, once for the unit, each expression's label answer.
// Regions' statement expressions nest only inward, so a region's answer's parts precede it in the postorder; an
// expression's operands precede it in the graph. Returns false without room.
static bool check_target_feature_columns(CheckProgram* program, CheckTargetFeatureEmission* emission, Arena* scratch)
{
    const Parser* parser = program->parser;
    const CheckInput* input = program->input;
    const uint32_t count = parser->tokens.count;
    bool valid = true;
    if (emission->extent_first == NULL)
    {
        // The unit's columns, of which a fill writes its declarations' pages alone.
        const uint64_t slots = (uint64_t)count + 1;
        uint32_t fallbacks = 0;
        for (uint32_t i = 0; i < program->case_count; i += 1)
        {
            fallbacks += program->cases[i].fallback && program->cases[i].owner < count;
        }
        emission->extent_first = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
        emission->ends = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
        emission->first_child = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
        emission->next_child = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
        emission->subtree_bits = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, slots);
        emission->min_case_owner = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
        emission->label_prefix = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
        emission->starts = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
        emission->defaults = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
        emission->postorder = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
        emission->positions = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
        emission->filled = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, slots / 64 + 1);
        emission->fallbacks = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, 2 * (uint64_t)fallbacks + 2);
        emission->type_names = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, BUSTER_CHECK_TARGET_FEATURE_TYPE_NAMES);
        emission->node_labeled = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, input->graph.count);
        valid = emission->extent_first != NULL && emission->ends != NULL && emission->first_child != NULL && emission->next_child != NULL &&
                emission->subtree_bits != NULL && emission->min_case_owner != NULL && emission->label_prefix != NULL && emission->starts != NULL &&
                emission->defaults != NULL && emission->postorder != NULL && emission->positions != NULL && emission->filled != NULL &&
                emission->fallbacks != NULL && emission->type_names != NULL && emission->node_labeled != NULL;
        if (valid)
        {
            memset(emission->filled, 0, (slots / 64 + 1) * sizeof(uint64_t));
            emission->whole = false;
            emission->fallback_count = 0;
            for (uint32_t i = 0; i < program->case_count; i += 1)
            {
                const CheckProgramCase* item = program->cases + i;
                if (item->fallback && item->owner < count)
                {
                    emission->fallbacks[2 * emission->fallback_count] = item->owner;
                    emission->fallbacks[2 * emission->fallback_count + 1] = item->token;
                    emission->fallback_count += 1;
                }
            }
            // The sentinel answers past the unit's last token.
            emission->extent_first[count] = count;
            emission->ends[count] = count;
            emission->first_child[count] = BUSTER_CHECK_NONE;
            emission->next_child[count] = BUSTER_CHECK_NONE;
            emission->subtree_bits[count] = 0;
            emission->min_case_owner[count] = BUSTER_CHECK_NONE;
            emission->label_prefix[count] = 0;
            emission->starts[count] = BUSTER_CHECK_NONE;
            emission->defaults[count] = BUSTER_CHECK_NONE;
            memset(emission->type_names, 0xff, BUSTER_CHECK_TARGET_FEATURE_TYPE_NAMES * sizeof(uint32_t));
            memset(emission->node_labeled, 0, input->graph.count);
            // The library builtins' named typedefs (Sema::LookupNecessaryTypesForBuiltin): the first file-scope
            // `jmp_buf` or `sigjmp_buf` typedef declaration, which the noreturn gate compares with the function's
            // declaration. A block-scope one is a different type name and builds no builtin (Longjmp's
            // `void longjmp(void *, int)` then returns).
            static const char* const names[BUSTER_CHECK_TARGET_FEATURE_TYPE_NAMES] = { "jmp_buf", "sigjmp_buf" };
            for (uint32_t n = 0; n < BUSTER_CHECK_TARGET_FEATURE_TYPE_NAMES; n += 1)
            {
                const IdentId name = intern_find(program->identifiers, (const uint8_t*)names[n], (uint32_t)strlen(names[n]));
                for (uint32_t token = 0; name != 0 && emission->type_names[n] == BUSTER_CHECK_NONE && token < count; token += 1)
                {
                    const bool found = input->declaration_kinds[token] == C_BINDING_TYPEDEF && parser->tokens.names[token] == name &&
                                       check_target_feature_file_scope(parser, token);
                    emission->type_names[n] = found ? token : emission->type_names[n];
                }
            }
            // Each expression's label answer: an operand precedes its node, so a node's is its operands' answers' or,
            // for a statement expression, whether its block's subtree is enterable, from its declaration's answers.
            for (uint32_t node = 0; valid && node < input->graph.count; node += 1)
            {
                const CheckOp op = input->graph.ops[node];
                bool labeled = false;
                if (op == CHECK_OP_STATEMENT_VALUE && input->graph.tokens[node] < input->token_count)
                {
                    const uint32_t region = input->expression_regions[input->graph.tokens[node]];
                    const bool held = region != 0 && region <= input->region_count;
                    valid = !held || check_target_feature_columns_fill(program, emission, input->regions[region - 1].block);
                    labeled = held && valid && check_target_feature_enterable(emission, program, input->regions[region - 1].block);
                }
                else
                {
                    const uint32_t operands[] = { input->graph.operand0[node], input->graph.operand1[node], input->graph.operand2[node] };
                    for (uint32_t k = 0; !labeled && k < BUSTER_ARRAY_LENGTH(operands); k += 1)
                    {
                        labeled = operands[k] < node && emission->node_labeled[operands[k]] != 0;
                    }
                    for (uint32_t a = 0; !labeled && check_graph_has_arguments(op) && a < input->graph.argument_counts[node]; a += 1)
                    {
                        const uint32_t argument = input->graph.argument_nodes[input->graph.argument_offsets[node] + a];
                        labeled = argument < node && emission->node_labeled[argument] != 0;
                    }
                }
                emission->node_labeled[node] = labeled;
            }
        }
    }
    return valid;
}

// The `)` condition's arms: `*body` the statement it always runs, `*alternate` an if statement's else's, or
// BUSTER_CHECK_NONE. `paren`'s children give both directly: the arm is the child whose subtree holds the token after
// `paren`, and an else is the child so roled, whose own first child is its arm.
static void check_target_feature_arms(const CheckTargetFeatureEmission* emission, const CheckProgram* program, uint32_t paren,
                                      uint32_t* body, uint32_t* alternate)
{
    const Parser* parser = program->parser;
    const uint8_t* roles = parser->tree.roles;
    *body = BUSTER_CHECK_NONE;
    *alternate = BUSTER_CHECK_NONE;
    for (uint32_t child = paren < parser->tokens.count ? emission->first_child[paren] : BUSTER_CHECK_NONE; child != BUSTER_CHECK_NONE;
         child = emission->next_child[child])
    {
        if (emission->extent_first[child] <= paren + 1 && paren + 1 <= emission->ends[child])
        {
            *body = child;
        }
        else if (roles[child] == PARSE_ROLE_ELSE)
        {
            *alternate = emission->first_child[child];
        }
    }
}

// The control where clang emits the statement of head token `head` from its start: the statement's first control. An
// if or while statement starts at its condition's branch, a switch at its dispatch, a do statement at its body's start,
// a for statement at its init or condition, and any other statement at its first control (`index` bound).
static uint32_t check_target_feature_start(const CheckTargetFeatureEmission* emission, const CheckProgram* program,
                                           const CheckProgramBody* body, uint32_t head, uint32_t index)
{
    const Parser* parser = program->parser;
    const uint8_t* roles = parser->tree.roles;
    const uint32_t* parents = parser->tree.parents;
    const CheckControl* controls = program->controls + body->first;
    const uint32_t count = body->count;
    uint32_t start = emission->starts[head];
    if (start == BUSTER_CHECK_NONE && roles[head] == PARSE_ROLE_TERMINATOR)
    {
        // A do statement's `;`: its body's start is the condition's branch's target. Any other statement's `;` (or a
        // declaration's) starts at its own first control.
        for (uint32_t i = 0; start == BUSTER_CHECK_NONE && i < count; i += 1)
        {
            const CheckControl* entry = controls + i;
            start = entry->kind == CHECK_CONTROL_BRANCH_TRUE && entry->token < parser->tokens.count && parents[entry->token] == head ?
                        entry->target :
                        BUSTER_CHECK_NONE;
        }
        if (start == BUSTER_CHECK_NONE)
        {
            uint32_t low = 0;
            uint32_t high = 0;
            check_target_feature_extent(emission, program, head, &low, &high);
            for (uint32_t i = 0; i < count; i += 1)
            {
                if (low <= controls[i].token && controls[i].token <= high)
                {
                    start = i;
                    break;
                }
            }
        }
    }
    else if (start == BUSTER_CHECK_NONE)
    {
        for (uint32_t i = 0; start == BUSTER_CHECK_NONE && i < count; i += 1)
        {
            const CheckControl* entry = controls + i;
            if (entry->kind == CHECK_CONTROL_BRANCH_FALSE && (entry->token == head || parents[entry->token] == head))
            {
                // An if or a while's condition's branch, a for's after its init's controls, a switch's dispatch.
                uint32_t first = i;
                while (roles[head] == PARSE_ROLE_CLOSE_FOR && first != 0)
                {
                    uint32_t ancestor = controls[first - 1].token;
                    for (uint32_t steps = 0; ancestor < parser->tokens.count && ancestor != head && steps++ < parser->tokens.count;
                         ancestor = parents[ancestor])
                    {
                    }
                    if (ancestor != head)
                    {
                        break;
                    }
                    first -= 1;
                }
                start = roles[head] == PARSE_ROLE_CLOSE_FOR ? first : i;
            }
            else if (entry->kind == CHECK_CONTROL_SWITCH && entry->token == head)
            {
                start = i;
            }
        }
        if (start == BUSTER_CHECK_NONE && roles[head] == PARSE_ROLE_CLOSE_FOR)
        {
            // A for with no condition has no BRANCH_FALSE. Its first actual statement control still includes the
            // initializer. CASE entries in an enclosing switch's dispatch table are not statement controls even
            // when their source tokens lie in this for's body.
            const uint32_t low = emission->extent_first[head];
            const uint32_t high = emission->ends[head];
            for (uint32_t i = 0; i < count; i += 1)
            {
                if (controls[i].kind != CHECK_CONTROL_CASE && low <= controls[i].token && controls[i].token <= high)
                {
                    start = i;
                    break;
                }
            }
        }
    }
    emission->starts[head] = start;
    return start != BUSTER_CHECK_NONE ? start : index;
}

// Each statement enclosing a label emits from its start, not just the outermost one: a return or noreturn call can
// separate two enclosing controls. Start at the label's syntax token, not the first control after it, which can be
// outside its statement when the labeled statement is empty. A case stops at its owning switch; a named label's
// caller bounds the active body or statement expression by its control interval. Syntax labels inside sizeof still
// make an enclosing statement contain a label, but their own region's controls must not become roots of its parent.
static void check_target_feature_label_roots(CheckX86DiagnosticWalk* walk, const CheckTargetFeatureEmission* emission, uint32_t token,
                                             uint32_t limit, uint32_t first, uint32_t count)
{
    const CheckProgram* program = walk->program;
    const Parser* parser = program->parser;
    const uint8_t* roles = parser->tree.roles;
    const uint32_t* parents = parser->tree.parents;
    const uint32_t tokens = parser->tokens.count;
    for (uint32_t ancestor = token, steps = 0; ancestor < tokens && ancestor != limit && steps++ < tokens; ancestor = parents[ancestor])
    {
        const uint8_t role = roles[ancestor];
        if (role == PARSE_ROLE_CLOSE_CONDITION || role == PARSE_ROLE_CLOSE_FOR || role == PARSE_ROLE_TERMINATOR)
        {
            const uint32_t start = check_target_feature_start(emission, program, walk->body, ancestor, BUSTER_CHECK_NONE);
            if (start >= first && start - first < count)
            {
                check_x86_diagnostic_push(walk, start, true);
            }
        }
        else if (role == PARSE_ROLE_CLOSE_BODY)
        {
            break;
        }
    }
}

// ContainsLabel is syntactic, while activation is per emitted body/region. The label's syntax, rather than a
// label_positions control's token, also retains enclosing conditions for labels on null statements. The subtree
// bit avoids a token scan in the usual unlabeled scope. No new roots enter #487's range-warning walk.
static void check_target_feature_named_roots(CheckX86DiagnosticWalk* walk, const CheckTargetFeatureEmission* emission, uint32_t scope,
                                             uint32_t first, uint32_t count)
{
    const Parser* parser = walk->program->parser;
    const uint32_t tokens = parser->tokens.count;
    if (scope < tokens && (emission->subtree_bits[scope] & BUSTER_CHECK_TARGET_FEATURE_LABEL) != 0)
    {
        const uint8_t* roles = parser->tree.roles;
        const uint32_t low = emission->extent_first[scope];
        const uint32_t high = emission->ends[scope];
        for (uint32_t token = low; token <= high; token += 1)
        {
            if (roles[token] == PARSE_ROLE_LABEL)
            {
                check_target_feature_label_roots(walk, emission, token, scope, first, count);
            }
        }
    }
}

// The loop whose condition the body's BRANCH_FALSE control `index` is, by the back edge where it branches to: 1 for a
// while statement's (its condition's token on both), 2 for a for statement's (its closing parenthesis on the back edge,
// the condition's `;` one of its children), 0 for an if statement's.
static uint32_t check_target_feature_loop(const CheckProgram* program, const CheckProgramBody* body, uint32_t index)
{
    const CheckControl* controls = program->controls + body->first;
    const Parser* parser = program->parser;
    const CheckControl* entry = controls + index;
    const CheckControl* back = entry->target - 1 > index && entry->target - 1 < body->count ? controls + entry->target - 1 : 0;
    const bool loop = back != 0 && back->kind == CHECK_CONTROL_JUMP && back->target == index;
    const bool by_for = loop && back->token < parser->tokens.count && entry->token < parser->tokens.count &&
                        parser->tree.roles[back->token] == PARSE_ROLE_CLOSE_FOR && parser->tree.parents[entry->token] == back->token;
    return loop && back->token == entry->token ? 1 : by_for ? 2 : 0;
}

// The body's extra edges (CheckTargetFeatureEmission.first and next, of `count` controls each, in `scratch`), and its
// labels' roots, onto `walk`'s stack: a do statement's condition from its body's first control, which its condition
// branches back to, and a for statement's increment from its condition, or its body's first control without one,
// which its back edge goes to; and each source label outside statement expressions (CheckProgram.label_positions).
// Returns false without room.
static bool check_target_feature_emission_prepare(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, Arena* scratch)
{
    const CheckProgram* program = walk->program;
    const CheckProgramBody* body = walk->body;
    const CheckControl* controls = program->controls + body->first;
    const Parser* parser = program->parser;
    const uint32_t count = body->count;
    emission->first = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, count);
    emission->next = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, count);
    // The body's declaration's subtree answers, which its walk reads.
    bool valid = emission->first != 0 && emission->next != 0 && check_target_feature_columns_fill(program, emission, body->opening);
    if (valid)
    {
        memset(emission->first, 0xff, (uint64_t)count * sizeof(uint32_t));
        memset(emission->next, 0xff, (uint64_t)count * sizeof(uint32_t));
    }
    for (uint32_t i = 0; valid && i < count; i += 1)
    {
        const CheckControl* control = controls + i;
        const bool closes_for = control->token < parser->tokens.count && parser->tree.roles[control->token] == PARSE_ROLE_CLOSE_FOR;
        uint32_t extra = BUSTER_CHECK_NONE;
        if (control->kind == CHECK_CONTROL_BRANCH_TRUE && control->target < count)
        {
            extra = i;
        }
        else if (control->kind == CHECK_CONTROL_JUMP && control->target < i && closes_for && i != 0 && controls[i - 1].kind == CHECK_CONTROL_EVALUATE &&
                 controls[i - 1].token == control->token)
        {
            extra = i - 1;
            while (extra != 0 && controls[extra - 1].kind == CHECK_CONTROL_EVALUATE && controls[extra - 1].token == control->token)
            {
                extra -= 1;
            }
        }
        if (extra != BUSTER_CHECK_NONE)
        {
            emission->next[extra] = emission->first[control->target];
            emission->first[control->target] = extra;
        }
    }
    if (valid && body->opening < parser->tokens.count)
    {
        check_target_feature_named_roots(walk, emission, parser->tree.parents[body->opening], 0, body->entry_count);
    }
    for (uint32_t l = 0; valid && l < body->label_count; l += 1)
    {
        const uint32_t position = program->label_positions[body->label_first + l];
        if (position < body->entry_count)
        {
            // EmitLabel's block always stands, a predecessor or not. Its enclosing statements were rooted by their
            // syntax above; the first control after an empty labeled statement need not be inside that statement.
            check_x86_diagnostic_push(walk, position, true);
        }
        else if (position < body->count)
        {
            // A statement expression's own label begins a block where its expression's statement emits: an extra edge
            // of its region's first control.
            uint32_t region = BUSTER_CHECK_NONE;
            for (uint32_t r = 0; region == BUSTER_CHECK_NONE && r < program->region_count; r += 1)
            {
                const CheckProgramRegion* item = program->regions + r;
                region = item->body == (uint32_t)(body - program->bodies) && item->first <= position &&
                                 position < item->first + item->count ?
                             r + 1 :
                             BUSTER_CHECK_NONE;
            }
            if (region != BUSTER_CHECK_NONE)
            {
                const uint32_t first = program->regions[region - 1].first;
                emission->next[position] = emission->first[first];
                emission->first[first] = position;
            }
        }
    }
    // The body's statement expressions' block states, innermost first: a statement expression's own analysis asks its
    // nested regions' states, which an expression's can only reference where they nest inside it — never its own —
    // so the dead-end analysis reads finished answers, and this never recurses into it (check-call-graph). The input
    // numbers regions in source order as it reads their openings, so a nested region's id is larger than its
    // enclosing one's: descending ids are innermost first, without a sort (a deeply nested function's used to make
    // this quadratic).
    if (valid && program->region_count != 0)
    {
        for (uint32_t r = program->region_count; r-- > 0;)
        {
            const CheckProgramRegion* item = program->regions + r;
            if (item->body == (uint32_t)(body - program->bodies) && emission->regions[r] == 0)
            {
                emission->regions[r] = check_target_feature_region_dead(walk, emission, r + 1) ? 2 : 1;
            }
        }
    }
    return valid;
}

// A label a jump could enter in the body's tokens in [low, high) — what clang's ContainsLabel reports of a skipped
// statement, or of the whole switch (case labels aren't labels for it: the collection sees them itself).
static bool check_target_feature_label_between(const CheckTargetFeatureEmission* emission, const Parser* parser, uint32_t low, uint32_t high)
{
    const uint32_t count = parser->tokens.count;
    return high <= count && low <= high && emission->label_prefix[high] != emission->label_prefix[low];
}

// Whether `token`'s statement is the switch body's own of head `body` — its parents to `body` its statement ends, the
// case labels and, `allow`'s bits say, a nested compound's ends (BUSTER_CHECK_TARGET_FEATURE_TOP_COMPOUND, for a
// break, which still ends the kept statements there) or a `label:`'s and a statement's attributes
// (BUSTER_CHECK_TARGET_FEATURE_TOP_LABEL, for a declaration) — not inside a statement that opens a scope other than a
// compound's, an if's, a loop's or a switch's, which clang's collection can't skip a declaration for
// (mightAddDeclToScope, which descends compounds and labels) or keep a break under (containsBreak: a break under a
// label or a scope fails it).
#define BUSTER_CHECK_TARGET_FEATURE_TOP_LABEL 1u
#define BUSTER_CHECK_TARGET_FEATURE_TOP_COMPOUND 2u
static bool check_target_feature_top_level(const Parser* parser, uint32_t token, uint32_t body, uint32_t allow)
{
    const uint8_t* roles = parser->tree.roles;
    const uint32_t* parents = parser->tree.parents;
    bool statement = false;
    bool top = true;
    for (uint32_t ancestor = parents[token]; ancestor < parser->tokens.count && ancestor != body && top; ancestor = parents[ancestor])
    {
        const uint8_t role = roles[ancestor];
        if (!statement)
        {
            statement = role == PARSE_ROLE_TERMINATOR;
        }
        else
        {
            top = role == PARSE_ROLE_TERMINATOR || role == PARSE_ROLE_CLOSE_CASE ||
                  ((allow & BUSTER_CHECK_TARGET_FEATURE_TOP_COMPOUND) != 0 && role == PARSE_ROLE_CLOSE_BLOCK) ||
                  ((allow & BUSTER_CHECK_TARGET_FEATURE_TOP_LABEL) != 0 &&
                   (role == PARSE_ROLE_LABEL || role == PARSE_ROLE_CLOSE_ATTRIBUTE_SPECIFIER));
        }
    }
    return top;
}

// FindCaseStatementsForValue's collector descends compounds and case labels, not ifs, loops, ordinary labels or
// attributed statements. Finding a matching value in the switch's case table is not sufficient: the collector must
// actually find that label in the body. Include the body's own role, since a switch body need not be a compound.
static bool check_target_feature_collectable_case(const Parser* parser, uint32_t token, uint32_t body)
{
    const uint32_t count = parser->tokens.count;
    const uint8_t* roles = parser->tree.roles;
    const uint32_t* parents = parser->tree.parents;
    bool found = false;
    bool collectable = true;
    for (uint32_t ancestor = token, steps = 0; collectable && !found && ancestor < count && steps++ < count; ancestor = parents[ancestor])
    {
        const uint8_t role = roles[ancestor];
        collectable = role == PARSE_ROLE_CLOSE_CASE || role == PARSE_ROLE_CLOSE_BLOCK;
        found = collectable && ancestor == body;
    }
    return found;
}

// The switch's emission where its dispatch's value is a constant (clang's FindCaseStatementsForValue in
// EmitSwitchStmt): the statements of the case it selects, the default's where none does, or nothing at all — but
// where a statement the selection skips holds a label (one a jump could enter, ContainsLabel) or is a declaration
// the body's scope gains (mightAddDeclToScope), or a break something other than a compound or a case holds
// (containsBreak), the collection fails and the whole body emits instead, save the dead statements before its
// first case label.
static void check_target_feature_switch(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, uint32_t index)
{
    CheckProgram* program = walk->program;
    const Parser* parser = program->parser;
    const CheckControl* controls = program->controls + walk->body->first;
    const CheckControl* entry = controls + index;
    const uint32_t node = entry->node;
    uint32_t next = index + 1;
    unsigned __int128 value = 0;
    // A label inside the selector's expression keeps clang's ConstantFoldsToSimpleInteger from folding it: the
    // switch's cases all emit, as an unknown one's do.
    const bool known = check_program_case_value(program, node, check_stream_type(program->stream, node), &value, NULL) &&
                       !(node < program->input->graph.count && emission->node_labeled[node] != 0);
    while (next < walk->body->count && controls[next].kind == CHECK_CONTROL_CASE)
    {
        next += 1;
    }
    const uint32_t fallback_token = emission->defaults[entry->token];
    if (!known)
    {
        // Each case opens a block, and every statement enclosing it inside this switch emits from its own start.
        // Rooting only the targets misses the condition of an if/loop that contains a case before the first block.
        for (uint32_t i = index + 1; i < next; i += 1)
        {
            const CheckProgramCase* item = program->cases + controls[i].target;
            check_target_feature_label_roots(walk, emission, item->token, entry->token, 0, walk->body->count);
            check_x86_diagnostic_push(walk, item->target, true);
        }
        if (fallback_token != BUSTER_CHECK_NONE)
        {
            check_target_feature_label_roots(walk, emission, fallback_token, entry->token, 0, walk->body->count);
        }
        check_x86_diagnostic_push(walk, next, true);
        return;
    }
    // clang's scan takes the switch's case list, the cases in the reverse of their source order — the entries
    // backwards — and stops at the first match; a case range it meets first fails the selection outright, which has
    // the whole body's code go, as a switch without a constant's (FindCaseStatementsForValue).
    bool whole = false;
    uint32_t selected = BUSTER_CHECK_NONE;
    uint32_t selected_token = BUSTER_CHECK_NONE;
    for (uint32_t i = next; !whole && selected == BUSTER_CHECK_NONE && i-- > index + 1;)
    {
        const CheckProgramCase* item = program->cases + controls[i].target;
        whole = item->range;
        if (!whole)
        {
            uint32_t width = 0;
            bool sign = false;
            check_action_integer_type(program->types, item->type, &width, &sign);
            const unsigned __int128 ordered = value ^ (sign ? (unsigned __int128)1 << (width - 1) : 0);
            if (ordered >= check_program_case_order(program, item, false) && ordered <= check_program_case_order(program, item, true))
            {
                selected = item->target;
                selected_token = item->token;
            }
        }
    }
    // The control after the case table jumps to the default label or the switch's end.
    if (!whole && selected == BUSTER_CHECK_NONE && fallback_token != BUSTER_CHECK_NONE)
    {
        selected = controls[next].target;
        selected_token = fallback_token;
    }
    // The body's statements, from the control after the table's jump.
    const uint32_t statements = next + 1;
    uint32_t body = entry->token + 1;
    for (uint32_t steps = 0; body < parser->tokens.count && parser->tree.parents[body] != entry->token && steps++ < parser->tokens.count;
         body = parser->tree.parents[body])
    {
    }
    // The body's own extent and its statements' end — the control after the last whose token is inside. The walk up
    // can only miss the switch's head where the control's token isn't its `)`, a sentinel the extent can't answer.
    uint32_t low = 0;
    uint32_t high = 0;
    if (body < parser->tokens.count)
    {
        check_target_feature_extent(emission, program, body, &low, &high);
    }
    uint32_t end = statements;
    for (uint32_t i = statements; i < walk->body->count; i += 1)
    {
        end = controls[i].token >= low && controls[i].token <= high ? i + 1 : end;
    }
    uint32_t kept_control_end = end;
    whole = whole || (selected != BUSTER_CHECK_NONE && !check_target_feature_collectable_case(parser, selected_token, body));
    if (!whole)
    {
        if (selected == BUSTER_CHECK_NONE)
        {
            // No case the value takes, no default: clang emits none of the body — unless a jump can enter it, a label
            // it holds, which emits the whole switch (its `!ContainsLabel(&S)`). Either way the code after the switch
            // goes on: the table's jump reaches it.
            whole = check_target_feature_label_between(emission, parser, low, high + 1);
        }
        else
        {
            // The kept statements, from the case the value selects or the default, end at the first break the body
            // itself makes — the switch's end, the control after the body's last. One a compound, an `if`, a label or
            // another statement holds fails the collection; so does a declaration a skipped statement adds at the
            // body's own scope — the kept ones may use it — or a label a skipped statement holds.
            uint32_t kept_end = high + 1;
            bool broke = false;
            for (uint32_t i = selected; !whole && i < end; i += 1)
            {
                if (controls[i].kind == CHECK_CONTROL_JUMP && controls[i].target == end &&
                    parser->tokens.kinds[controls[i].token] == PARSE_KIND_BREAK)
                {
                    if (check_target_feature_top_level(parser, controls[i].token, body, BUSTER_CHECK_TARGET_FEATURE_TOP_COMPOUND))
                    {
                        const uint32_t terminator = parser->tree.parents[controls[i].token];
                        kept_end = terminator < parser->tokens.count ? terminator + 1 : kept_end;
                        kept_control_end = i + 1;
                        broke = true;
                    }
                    else
                    {
                        whole = true;
                    }
                    break;
                }
            }
            // A declaration a skipped statement adds (mightAddDeclToScope): clang's collection recurses through
            // nested compounds and fails on any it skips, whether it is a case's own statement or one before the
            // first case — a declaration inside `if` or `for` is not the scan's.
            for (uint32_t token = low; !whole && token < selected_token && token <= high; token += 1)
            {
                whole = program->input->declaration_kinds[token] != 0 &&
                        check_target_feature_top_level(parser, token, body,
                                                       BUSTER_CHECK_TARGET_FEATURE_TOP_LABEL | BUSTER_CHECK_TARGET_FEATURE_TOP_COMPOUND);
            }
            // A declaration in the statements that fall out of the body's end without a break fails the collection
            // too (CollectStatementsForCase's AnyDecls): the switch body's own compound began before the case was
            // found, so it can't be emitted whole. The kept statements may use it, so the whole body's code goes.
            for (uint32_t token = selected_token; !whole && !broke && token <= high; token += 1)
            {
                whole = program->input->declaration_kinds[token] != 0 &&
                        check_target_feature_top_level(parser, token, body, BUSTER_CHECK_TARGET_FEATURE_TOP_LABEL);
            }
            whole = whole || check_target_feature_label_between(emission, parser, low, selected_token) ||
                    check_target_feature_label_between(emission, parser, kept_end, high + 1);
        }
    }
    if (whole)
    {
        // The collection failed. Cases and their enclosing statements are emission roots, bounded at this switch
        // so an inner dispatch cannot revive code outside it. Named-label roots are activated with their containing
        // body/region. Do not start the whole compound linearly: an ordinary pre-case prefix and unlabeled code
        // after a return/noreturn statement remain dead.
        for (uint32_t i = index + 1; i < next; i += 1)
        {
            const CheckProgramCase* item = program->cases + controls[i].target;
            check_target_feature_label_roots(walk, emission, item->token, entry->token, 0, walk->body->count);
            check_x86_diagnostic_push(walk, item->target, true);
        }
        if (fallback_token != BUSTER_CHECK_NONE)
        {
            check_target_feature_label_roots(walk, emission, fallback_token, entry->token, 0, walk->body->count);
        }
        check_x86_diagnostic_push(walk, controls[next].target, true);
    }
    else if (selected != BUSTER_CHECK_NONE)
    {
        // The kept statements walk from the first: each emits where it is, and EmitStmt's insertion-point rule skips
        // an unlabeled statement after one whose code stopped, as the walk's dead end does. The switch's merge emits
        // where the last kept control falls into it; a break's own jump reaches it, and a kept statement whose code
        // ends dead (a call that doesn't return) leaves the merge's block nothing.
        if (selected < kept_control_end)
        {
            check_x86_diagnostic_push(walk, selected, true);
        }
        if (check_target_feature_falls(walk, emission, kept_control_end - 1))
        {
            check_x86_diagnostic_push(walk, end, true);
        }
    }
    else
    {
        // The value takes no case and the body has no default: nothing of it emits, but the code after the switch does.
        check_x86_diagnostic_push(walk, controls[next].target, true);
    }
}

// The check's walk's step at the body's control `index`: code generation's emission (CheckTargetFeatureEmission) where
// it differs from #487's walk, which takes the other controls.
static void check_target_feature_control(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, uint32_t index)
{
    CheckProgram* program = walk->program;
    const CheckControl* entry = program->controls + walk->body->first + index;
    for (uint32_t extra = emission->first[index]; extra != BUSTER_CHECK_NONE; extra = emission->next[extra])
    {
        check_x86_diagnostic_push(walk, extra, true);
    }
    const uint32_t loop = entry->kind == CHECK_CONTROL_BRANCH_FALSE ? check_target_feature_loop(program, walk->body, index) : 0;
    if (entry->kind == CHECK_CONTROL_EVALUATE)
    {
        check_x86_diagnostic_push(walk, entry->node, false);
        if (!check_target_feature_dead_end(walk, emission, entry->node))
        {
            check_x86_diagnostic_push(walk, index + 1, true);
        }
    }
    else if (entry->kind == CHECK_CONTROL_BRANCH_TRUE || loop != 0)
    {
        // A do statement's condition, which its end follows whatever its value — clang's `br i1` reaches the exit even
        // under `while (1)`, whose block nothing else needs — or a while or for statement's, which its body follows
        // whatever its value; a constant one has no branch where it can't go: back from `do ... while (0)`, out of
        // `while (1)`. A label inside the condition keeps clang's ConstantFoldsToSimpleInteger from folding it.
        bool truth = false;
        const bool known = check_program_emission_truth(program, entry->node, entry->node, &truth) &&
                           !(entry->node < program->input->graph.count && emission->node_labeled[entry->node] != 0);
        const bool branch = entry->kind == CHECK_CONTROL_BRANCH_TRUE ? !known || truth : loop == 2 || !known || !truth;
        check_x86_diagnostic_push(walk, entry->node, false);
        if (branch)
        {
            check_x86_diagnostic_push(walk, entry->target, true);
        }
        check_x86_diagnostic_push(walk, index + 1, true);
    }
    else if (entry->kind == CHECK_CONTROL_BRANCH_FALSE)
    {
        // An if statement's condition: the arm a constant one leaves out still emits where a jump can enter it — it
        // holds a label, or a case of a switch outside it (ConstantFoldsToSimpleInteger and ContainsLabel, which also
        // keeps the condition itself from folding where it holds a label).
        bool truth = false;
        const bool known = check_program_emission_truth(program, entry->node, entry->node, &truth) &&
                           !(entry->node < program->input->graph.count && emission->node_labeled[entry->node] != 0);
        check_x86_diagnostic_push(walk, entry->node, false);
        uint32_t body = BUSTER_CHECK_NONE;
        uint32_t alternate = BUSTER_CHECK_NONE;
        check_target_feature_arms(emission, program, entry->token, &body, &alternate);
        if (!known)
        {
            check_x86_diagnostic_push(walk, entry->target, true);
            check_x86_diagnostic_push(walk, index + 1, true);
        }
        else
        {
            const uint32_t skipped = truth ? alternate : body;
            check_x86_diagnostic_push(walk, truth ? index + 1 : entry->target, true);
            if (skipped != BUSTER_CHECK_NONE && check_target_feature_enterable(emission, program, skipped))
            {
                check_x86_diagnostic_push(walk, truth ? entry->target : index + 1, true);
            }
        }
    }
    else if (entry->kind == CHECK_CONTROL_SWITCH)
    {
        check_x86_diagnostic_push(walk, entry->node, false);
        check_target_feature_switch(walk, emission, index);
    }
    else
    {
        check_x86_diagnostic_control(walk, index);
    }
}

// Whether `node`'s code holds a label — a statement expression's whose block does — which code generation emits even
// in the operand a constant condition leaves out: clang's ContainsLabel is the whole subtree's, and a label is a
// statement's, so an operand can hold one only through a statement expression. The answer is memoized per node
// (check_target_feature_columns).
static bool check_target_feature_labeled(CheckTargetFeatureEmission* emission, CheckProgram* program, uint32_t node)
{
    return node < program->input->graph.count && emission->node_labeled[node] != 0;
}

// The check's walk's step at expression `node`: #487's walk's, the operand a constant condition leaves out where it
// holds a label, which code generation still emits (check_target_feature_labeled), and a statement expression's final
// statement, which clang emits wherever the expression's statement emits — EnsureInsertPoint makes its block even
// where the block's own code stopped (EmitCompoundStmtWithoutScope's value).
static void check_target_feature_expression(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, uint32_t node)
{
    CheckProgram* program = walk->program;
    const CheckGraph* graph = &program->input->graph;
    const CheckOp op = graph->ops[node];
    if (op == CHECK_OP_LOGICAL_AND || op == CHECK_OP_LOGICAL_OR || op == CHECK_OP_CONDITIONAL)
    {
        uint32_t operands[] = { graph->operand0[node], graph->operand1[node], graph->operand2[node] };
        // A label inside the condition keeps clang's ConstantFoldsToSimpleInteger from folding it: every operand's
        // code emits, whichever the constant would have left out.
        const bool labeled_condition = check_target_feature_labeled(emission, program, operands[0]);
        bool truth = false;
        const CheckEmissionTruth known = labeled_condition ? CHECK_EMISSION_UNKNOWN : check_program_emission_truth(program, node, operands[0], &truth);
        if (known != CHECK_EMISSION_UNKNOWN && (op == CHECK_OP_CONDITIONAL || truth == (op == CHECK_OP_LOGICAL_OR)))
        {
            const uint32_t skipped = op == CHECK_OP_CONDITIONAL && truth ? 2 : 1;
            if (!check_target_feature_labeled(emission, program, operands[skipped]))
            {
                operands[skipped] = BUSTER_CHECK_NONE;
            }
        }
        if (known == CHECK_EMISSION_INITIALIZER)
        {
            operands[0] = BUSTER_CHECK_NONE;
        }
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(operands); k += 1)
        {
            check_x86_diagnostic_push(walk, operands[k], false);
        }
        return;
    }
    else if (op == CHECK_OP_STATEMENT_VALUE && graph->tokens[node] < program->input->token_count)
    {
        const uint32_t region = program->input->expression_regions[graph->tokens[node]];
        const uint32_t type = check_stream_type(program->stream, node);
        const bool valued = type != 0 && type_kind(program->types, type_strip_aligned(program->types, type)) != BUSTER_TYPE_KIND_VOID;
        if (region != 0 && region <= program->region_count)
        {
            const CheckProgramRegion* item = program->regions + region - 1;
            check_target_feature_named_roots(walk, emission, program->input->regions[region - 1].block, item->first, item->count);
        }
        if (valued && region != 0 && region <= program->region_count && program->input->regions[region - 1].final_statement != BUSTER_CHECK_NONE)
        {
            // EmitCompoundStmtWithoutScope's value: EnsureInsertPoint gives the last expression a block of its own
            // where the block's code stopped, so it and the block's cleanups run (and their calls are checked) however
            // dead the statements before them are. The region's END control pushes the result and then its cleanups. A
            // void statement expression has no value (GetLast is false), so its last statement is an ordinary one,
            // which the region's own controls already skip where the code before it stopped.
            const CheckProgramRegion* item = program->regions + region - 1;
            const uint32_t end = item->count > item->cleanups ? item->first + item->count - item->cleanups - 1 : BUSTER_CHECK_NONE;
            if (end < walk->body->count && program->controls[walk->body->first + end].kind == CHECK_CONTROL_END)
            {
                check_x86_diagnostic_push(walk, end, true);
            }
        }
    }
    check_x86_diagnostic_expression(walk, node);
}

// Whether the body's control `index`, visited, always leaves its code into the next one's: an expression statement's
// where its code goes on (not a dead end, check_target_feature_dead_end), and any control's but a jump's, a return's,
// a statement expression's END's, or a switch's (whose dispatch's edges are its cases', not a fall).
static bool check_target_feature_falls(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, uint32_t index)
{
    CheckProgram* program = walk->program;
    const CheckControl* entry = program->controls + walk->body->first + index;
    return entry->kind != CHECK_CONTROL_JUMP && entry->kind != CHECK_CONTROL_RETURN && entry->kind != CHECK_CONTROL_END &&
           entry->kind != CHECK_CONTROL_JUMP_INDIRECT && entry->kind != CHECK_CONTROL_SWITCH &&
           (entry->kind != CHECK_CONTROL_EVALUATE || !check_target_feature_dead_end(walk, emission, entry->node));
}

// A body's visited controls as check_target_feature_cleanup_emitted asks about them, so that each record's question is
// two binary searches, not a scan of the body's controls (#1370: a body of many cleanups and many statements cost their
// product): the visited controls' tokens, sorted, each in a key's high half; the visited pairs of consecutive controls
// whose code joins (the first falls into the second, check_target_feature_falls) across a span of tokens, from the
// first's token to the second's, the span's start in a key's high half and its end in the low, sorted by start, with the
// greatest end of each prefix of them. Reserved from scratch before the body's walk (whose calls' run must stay
// contiguous after it), filled after it; each sort's result in one of its two buffers.
typedef struct CheckTargetFeatureEmitted CheckTargetFeatureEmitted;
struct CheckTargetFeatureEmitted
{
    uint64_t* buffers[4];
    const uint64_t* tokens;
    const uint64_t* joins;
    uint32_t* reach;
    uint32_t token_count;
    uint32_t join_count;
    bool ready;
};

static CheckTargetFeatureEmitted check_target_feature_emitted_reserve(Arena* scratch, uint32_t count)
{
    CheckTargetFeatureEmitted index = { 0 };
    const uint32_t room = count != 0 ? count : 1;
    index.ready = true;
    for (uint32_t i = 0; i < 4; i += 1)
    {
        index.buffers[i] = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, room);
        index.ready = index.ready && index.buffers[i] != 0;
    }
    index.reach = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, room);
    index.ready = index.ready && index.reach != 0;
    return index;
}

// Fills the index from the walk's visited controls: one pass over the body, the two sorts (c_bindings_sort's stable
// radix sort by the high half), and the prefix maxima.
static void check_target_feature_emitted_fill(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, CheckTargetFeatureEmitted* index)
{
    CheckProgram* program = walk->program;
    const CheckInput* input = program->input;
    const CheckProgramBody* body = walk->body;
    const CheckControl* controls = program->controls + body->first;
    const uint64_t first = (uint64_t)input->graph.count + body->first;
    uint64_t* tokens = index->buffers[0];
    uint64_t* joins = index->buffers[2];
    uint32_t token_count = 0;
    uint32_t join_count = 0;
    uint32_t token_varying = 0;
    uint32_t join_varying = 0;
    for (uint32_t i = 0; index->ready && i < body->count; i += 1)
    {
        const bool seen = walk->seen[first + i] != 0;
        if (seen)
        {
            tokens[token_count] = (uint64_t)controls[i].token << 32 | i;
            token_varying |= controls[i].token ^ (uint32_t)(tokens[0] >> 32);
            token_count += 1;
        }
        if (seen && i != 0 && walk->seen[first + i - 1] != 0 && controls[i - 1].token < controls[i].token && check_target_feature_falls(walk, emission, i - 1))
        {
            joins[join_count] = (uint64_t)controls[i - 1].token << 32 | controls[i].token;
            join_varying |= controls[i - 1].token ^ (uint32_t)(joins[0] >> 32);
            join_count += 1;
        }
    }
    if (index->ready)
    {
        index->tokens = c_bindings_sort(tokens, index->buffers[1], token_count, token_varying);
        index->joins = c_bindings_sort(joins, index->buffers[3], join_count, join_varying);
        uint32_t reach = 0;
        for (uint32_t j = 0; j < join_count; j += 1)
        {
            reach = reach > (uint32_t)index->joins[j] ? reach : (uint32_t)index->joins[j];
            index->reach[j] = reach;
        }
    }
    index->token_count = token_count;
    index->join_count = join_count;
}

// Whether cleanup `record`'s declaration was emitted — then its call runs at each exit of its scope the walk reached;
// clang's EmitVarDecl registers it where the declaration's statement emits, and never where that statement's code is
// left out (a dead path, or a jump that enters its scope past it). A declaration with no controls of its own emits
// where the code of the statement before it goes on into the one after it: a visited control inside its tokens, or a
// visited pair of controls the walk's code joins across its first token (the body's index of them, `index`).
static bool check_target_feature_cleanup_emitted(CheckX86DiagnosticWalk* walk, CheckTargetFeatureEmission* emission, const CheckTargetFeatureEmitted* index,
                                                 uint32_t record)
{
    CheckProgram* program = walk->program;
    const CheckInput* input = program->input;
    const CheckProgramBody* body = walk->body;
    const CheckControl* controls = program->controls + body->first;
    const uint64_t first = (uint64_t)input->graph.count + body->first;
    uint32_t low = 0;
    uint32_t high = 0;
    check_target_feature_extent(emission, program, input->cleanups[record].declaration, &low, &high);
    bool emitted = controls[0].token < input->token_count && low < controls[0].token && walk->seen[first] != 0;
    // The first visited control at the declaration's first token or after it, which is inside it up to its last.
    uint32_t below = 0;
    uint32_t above = index->token_count;
    while (below < above)
    {
        const uint32_t middle = below + (above - below) / 2;
        const bool before = (uint32_t)(index->tokens[middle] >> 32) < low;
        below = before ? middle + 1 : below;
        above = before ? above : middle;
    }
    emitted = emitted || (below < index->token_count && (uint32_t)(index->tokens[below] >> 32) <= high);
    // The joins that start at the first token or before it: one of them ends past it where their greatest end does.
    below = 0;
    above = index->join_count;
    while (below < above)
    {
        const uint32_t middle = below + (above - below) / 2;
        const bool at_or_before = (uint32_t)(index->joins[middle] >> 32) <= low;
        below = at_or_before ? middle + 1 : below;
        above = at_or_before ? above : middle;
    }
    emitted = emitted || (below != 0 && index->reach[below - 1] > low);
    return emitted;
}

// The size in bits of a vector type wider than 128 bits, after an aligned typedef, or 0 for any other type: the types
// whose passing AVX and AVX-512F change (#2367).
static uint64_t check_target_feature_abi_bits(const TypeTable* types, TypeId type)
{
    const TypeId base = type != 0 ? type_unqualified(type_strip_aligned(types, type)) : 0;
    const uint8_t kind = base != 0 ? type_kind(types, base) : 0;
    const uint64_t bits = kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR ? 8 * type_size(types, base) : 0;
    return bits > 128 ? bits : 0;
}

// Whether a feature map has feature `feature` (an index in predefines_features).
static bool check_target_feature_has(PredefinesFeatures map, uint32_t feature)
{
    return ((map.words[feature / 64] >> (feature % 64)) & 1) != 0;
}

// clang's checkAVXParam for a type of `bits` (check_target_feature_abi_bits): past 256 bits avx512f, past 128 avx; where
// neither the caller nor the callee has it a warning, but for a `permissive` callee (internal, or always_inline: "no
// explicit features and the function is internal, be permissive"), and where one lacks it an error. Fills `error` and
// returns true where it diagnoses, which ends the call's checks.
static bool check_target_feature_abi_param(PredefinesFeatures caller, PredefinesFeatures callee, bool permissive, uint64_t bits, CheckTargetFeatureError* error)
{
    const uint32_t feature = bits > 256 ? PREDEFINES_FEATURE_AVX512F : PREDEFINES_FEATURE_AVX;
    const bool caller_has = check_target_feature_has(caller, feature);
    const bool callee_has = check_target_feature_has(callee, feature);
    error->feature = feature;
    error->warning = !caller_has && !callee_has;
    return bits != 0 && !(caller_has && callee_has) && !(error->warning && permissive);
}

// Whether clang is permissive with `object`'s AVX calling convention (check_target_feature_abi_param): an internal
// function's, or an always_inline one's.
static bool check_target_feature_abi_permissive(const CheckProgram* program, uint32_t object, const CheckTargetFeatureAttributes* attributes)
{
    const CheckInput* input = program->input;
    const uint32_t declaration = object < program->object_count ? program->object_declarations[object] : BUSTER_CHECK_NONE;
    const bool internal = declaration < input->token_count && check_input_linkage(input->declaration_bits, declaration) == 1;
    return internal || attributes->always_inline;
}

// An object's declared type, by its declaration (CheckProgram.object_declarations), or 0.
static TypeId check_target_feature_object_type(const CheckProgram* program, uint32_t object)
{
    const CheckInput* input = program->input;
    const uint32_t declaration = object < program->object_count ? program->object_declarations[object] : BUSTER_CHECK_NONE;
    return declaration < input->token_count && input->declared_types != NULL ? type_strip_aligned(program->types, input->declared_types[declaration]) : 0;
}

// The function type of call `node`'s callee: its designator's, or a pointer's element; 0 for none.
static TypeId check_target_feature_callee_type(const CheckProgram* program, uint32_t node)
{
    const CheckGraph* graph = &program->input->graph;
    const TypeTable* types = program->types;
    const uint32_t callee = graph->operand0[node];
    TypeId type = callee < graph->count ? type_strip_aligned(types, check_stream_type(program->stream, callee)) : 0;
    type = type != 0 && type_kind(types, type) == BUSTER_TYPE_KIND_POINTER ? type_strip_aligned(types, type_element(types, type)) : type;
    return type != 0 && type_kind(types, type) == BUSTER_TYPE_KIND_FUNCTION ? type : 0;
}

// clang's AVX calling-convention check of direct call `node` (#2367, checkFunctionCallABI): each argument that is a vector
// wider than 128 bits, of its converted type (a variadic one's promoted one), named by its parameter's declared type
// where it has one; then, where none is diagnosed, the callee's vector result. The first diagnosed ends the call's checks.
// Appends it to `errors`; returns false without room.
static bool check_target_feature_abi(const CheckProgram* program, CheckTargetFeatureMaps* maps, PredefinesFeatures caller_map,
                                     const CheckTargetFeatureAttributes* callee, uint32_t node, CheckTargetFeatureError base, Arena* output,
                                     CheckTargetFeatureError** errors, uint32_t* error_count)
{
    const CheckGraph* graph = &program->input->graph;
    const CheckStream* stream = program->stream;
    const TypeTable* types = program->types;
    const TypeId function = check_target_feature_callee_type(program, node);
    uint32_t parameter_count = 0;
    const TypeId* parameters = function != 0 ? type_parameters(types, function, &parameter_count) : NULL;
    (void)parameters;
    const uint32_t first = graph->argument_offsets != NULL ? graph->argument_offsets[node] : 0;
    const uint32_t count = graph->argument_counts != NULL ? graph->argument_counts[node] : 0;
    const bool permissive = check_target_feature_abi_permissive(program, base.callee, callee);
    PredefinesFeatures callee_map = { 0 };
    bool mapped = false;
    bool reported = false;
    bool valid = true;
    for (uint32_t i = 0; function != 0 && !reported && i < count; i += 1)
    {
        const TypeId type = stream->argument_conversions[first + i].type;
        const uint64_t bits = check_target_feature_abi_bits(types, type);
        callee_map = bits != 0 && !mapped ? check_target_feature_map(maps, callee) : callee_map;
        mapped = mapped || bits != 0;
        CheckTargetFeatureError error = base;
        error.abi = true;
        error.abi_call = node;
        error.abi_argument = i;
        error.abi_type = i < parameter_count ? parameters[i] : type;
        reported = check_target_feature_abi_param(caller_map, callee_map, permissive, bits, &error);
        valid = !reported || check_target_feature_report(output, errors, error_count, error);
    }
    const TypeId result = function != 0 ? type_return(types, function) : 0;
    const uint64_t bits = check_target_feature_abi_bits(types, result);
    if (!reported && bits != 0)
    {
        callee_map = mapped ? callee_map : check_target_feature_map(maps, callee);
        CheckTargetFeatureError error = base;
        error.abi = true;
        error.abi_call = node;
        error.abi_argument = UINT32_MAX;
        error.abi_type = result;
        reported = check_target_feature_abi_param(caller_map, callee_map, permissive, bits, &error);
        valid = !reported || check_target_feature_report(output, errors, error_count, error);
    }
    return valid;
}

// clang's AVX calling-convention check of body `b`'s own definition (#2367, X86_64TargetCodeGenInfo::checkFunctionABI),
// when it emits it, before its calls': its result's, whatever follows, then its parameters' up to the first diagnosed,
// against its own features (`map`) as both caller and callee, so a warning alone, and none for an internal or an
// always_inline function. Appends them; returns false without room.
static bool check_target_feature_abi_definition(const CheckProgram* program, uint32_t b, bool deferred, const CheckTargetFeatureAttributes* attributes,
                                                PredefinesFeatures map, Arena* output, CheckTargetFeatureError** errors, uint32_t* error_count)
{
    const CheckProgramBody* body = program->bodies + b;
    const TypeTable* types = program->types;
    const TypeId function = check_target_feature_object_type(program, body->object);
    const bool checked = function != 0 && type_kind(types, function) == BUSTER_TYPE_KIND_FUNCTION &&
                         !check_target_feature_abi_permissive(program, body->object, attributes);
    uint32_t count = 0;
    const TypeId* parameters = checked ? type_parameters(types, function, &count) : NULL;
    const CheckTargetFeatureError base = {
        .token = body->opening,
        .caller = body->object,
        .callee = body->object,
        .deferred = deferred,
        .abi = true,
        .abi_definition = true,
        .abi_call = program->object_declarations[body->object],
    };
    bool valid = true;
    bool reported = false;
    for (uint32_t i = 0; checked && !reported && i <= count; i += 1)
    {
        // The result first, then the parameters.
        CheckTargetFeatureError error = base;
        error.abi_argument = i == 0 ? UINT32_MAX : i - 1;
        error.abi_type = i == 0 ? type_return(types, function) : parameters[i - 1];
        const bool diagnosed = check_target_feature_abi_param(map, map, false, check_target_feature_abi_bits(types, error.abi_type), &error);
        reported = diagnosed && i != 0;
        valid = valid && (!diagnosed || check_target_feature_report(output, errors, error_count, error));
    }
    return valid;
}

// Whether a function type passes or returns a vector wider than 128 bits, or is variadic, whose arguments may be such
// vectors (#2367): its direct calls are the AVX calling-convention check's.
static bool check_target_feature_abi_type(const TypeTable* types, TypeId function)
{
    bool result = function != 0 && type_kind(types, function) == BUSTER_TYPE_KIND_FUNCTION;
    if (result)
    {
        uint32_t count = 0;
        const TypeId* parameters = type_parameters(types, function, &count);
        result = (types->types.flags[type_index(function)] & BUSTER_TYPE_FLAG_VARIADIC) != 0 || check_target_feature_abi_bits(types, type_return(types, function)) != 0;
        for (uint32_t i = 0; !result && i < count; i += 1)
        {
            result = check_target_feature_abi_bits(types, parameters[i]) != 0;
        }
    }
    return result;
}

// A type stripped of its aligned, qualified and atomic wrappers, as the comparisons below read it.
static TypeId check_target_feature_bare(const TypeTable* types, TypeId type)
{
    TypeId result = type_unqualified(type_strip_aligned(types, type));
    while (type_kind(types, result) == BUSTER_TYPE_KIND_ATOMIC)
    {
        result = type_unqualified(type_strip_aligned(types, type_element(types, result)));
    }
    return result;
}

// Whether `type` classifies in an SSE register on x86-64 (#4744): a double, a _Complex double, a vector of
// doubles, or a struct of at most 16 bytes holding one (clang's return classification; a union's merges away, and
// a wider record is memory's). `depth` bounds the recursion through nested records.
static bool check_target_feature_double_register(const TypeTable* types, TypeId type, uint32_t depth)
{
    bool result = false;
    if (depth != 0)
    {
        const TypeId bare = check_target_feature_bare(types, type);
        const uint8_t kind = type_kind(types, bare);
        if (bare == BUSTER_TYPE_DOUBLE)
        {
            result = true;
        }
        else if (kind == BUSTER_TYPE_KIND_COMPLEX || kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR)
        {
            result = check_target_feature_bare(types, type_element(types, bare)) == BUSTER_TYPE_DOUBLE;
        }
        else if (type_kind_is_array(kind) && type_size(types, bare) <= 16)
        {
            result = check_target_feature_double_register(types, type_element(types, bare), depth - 1);
        }
        else if (kind == BUSTER_TYPE_KIND_STRUCT && type_size(types, bare) <= 16)
        {
            const uint32_t tag = types->types.index[type_index(bare)];
            const uint32_t first = types->tags.member_begin[tag];
            const uint32_t count = types->tags.member_count[tag];
            for (uint32_t m = first; !result && m < first + count; m += 1)
            {
                result = check_target_feature_double_register(types, types->members.type[m], depth - 1);
            }
        }
    }
    return result;
}

// Whether `type` is the scalar long double (#4744): clang's target check reads it, not the complex of it.
static bool check_target_feature_long_double(const TypeTable* types, TypeId type)
{
    return check_target_feature_bare(types, type) == BUSTER_TYPE_LONG_DOUBLE;
}

// The closing brace token of the body whose opening is `opening` (its tokens' kinds by braces), or the token count
// where none closes it: the token range a body's scan reads.
static uint32_t check_target_feature_close(const Parser* parser, uint32_t opening)
{
    uint32_t result = parser->tokens.count;
    uint32_t depth = 0;
    for (uint32_t at = opening; result == parser->tokens.count && at < parser->tokens.count; at += 1)
    {
        depth += parser->tokens.kinds[at] == PARSE_KIND_L_BRACE ? 1u : 0u;
        depth -= parser->tokens.kinds[at] == PARSE_KIND_R_BRACE ? 1u : 0u;
        result = depth == 0 && at > opening ? at : result;
    }
    return result;
}

// Whether graph node `node` stands in an unevaluated operand of its graph (#4744): a sizeof or alignof operand, or
// a _Generic / choose_expr arm the selection did not take (its operand1/2, where the controlling operand0 is
// evaluated). `parent` is each node's first parent, or BUSTER_CHECK_NONE.
static bool check_target_feature_unevaluated(const CheckGraph* graph, const uint32_t* parent, uint32_t node)
{
    bool result = false;
    for (uint32_t at = node, steps = 0; !result && at < graph->count && steps <= graph->count; steps += 1)
    {
        const uint32_t above = parent[at];
        if (above >= graph->count)
        {
            at = above;
        }
        else
        {
            const CheckOp op = graph->ops[above];
            result = op == CHECK_OP_SIZEOF || op == CHECK_OP_ALIGNOF || (op == CHECK_OP_SELECT && at != graph->operand0[above]);
            at = above;
        }
    }
    return result;
}

// Each graph node's first parent (or BUSTER_CHECK_NONE), in `scratch`: the long double scan's unevaluated test
// reads it. Built once for a pass that needs it, in the cold path where some function's features lack x87.
static uint32_t* check_target_feature_parents(CheckProgram* program, Arena* scratch)
{
    const CheckGraph* graph = &program->input->graph;
    uint32_t* parent = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, graph->count != 0 ? graph->count : 1);
    for (uint32_t node = 0; parent != NULL && node < graph->count; node += 1)
    {
        parent[node] = BUSTER_CHECK_NONE;
    }
    for (uint32_t node = 0; parent != NULL && node < graph->count; node += 1)
    {
        const uint32_t operands[] = { graph->operand0[node], graph->operand1[node], graph->operand2[node] };
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(operands); k += 1)
        {
            if (operands[k] < graph->count && parent[operands[k]] == BUSTER_CHECK_NONE)
            {
                parent[operands[k]] = node;
            }
        }
        const uint32_t offset = graph->argument_offsets != NULL ? graph->argument_offsets[node] : 0;
        const uint32_t arguments = graph->argument_counts != NULL && graph->argument_nodes != NULL ? graph->argument_counts[node] : 0;
        for (uint32_t a = 0; a < arguments; a += 1)
        {
            const uint32_t argument = graph->argument_nodes[offset + a];
            if (argument < graph->count && parent[argument] == BUSTER_CHECK_NONE)
            {
                parent[argument] = node;
            }
        }
    }
    return parent;
}

// Body `b`'s long double errors where its features lack x87 (#4744): each first use of a long double object (a
// variable, parameter or local's value, a long double member or an array element of them), deduped by object in
// `reported`'s bitset over the program's objects, at the use; then one at the function's name for each long double
// parameter and, where its result is one, for the result. The scan reads every node of the body's token range, dead
// code included, as Sema reads it, but no operand sizeof or a selection leaves unevaluated. Appends to `errors`;
// returns false without room.
static bool check_target_feature_long_doubles(CheckProgram* program, const CheckProgramBody* body, bool deferred, uint64_t* reported,
                                              const uint32_t* parent, Arena* output, CheckTargetFeatureError** errors, uint32_t* error_count)
{
    const CheckInput* input = program->input;
    const CheckGraph* graph = &input->graph;
    const CheckStream* stream = program->stream;
    const TypeTable* types = program->types;
    const uint32_t name = body->object < program->object_count ? program->object_declarations[body->object] : BUSTER_CHECK_NONE;
    const uint32_t close = check_target_feature_close(program->parser, body->opening);
    bool valid = true;
    for (uint32_t node = 0; valid && node < graph->count; node += 1)
    {
        const uint32_t token = graph->tokens[node];
        const CheckOp op = graph->ops[node];
        // A literal's constant kind (floating, integer, complex) is not a use; a variable's address kind is.
        const CheckConstantKind constant = check_stream_constant_kind(stream, node);
        const bool relevant = (op == CHECK_OP_VALUE || op == CHECK_OP_MEMBER || op == CHECK_OP_ARROW || op == CHECK_OP_SUBSCRIPT) &&
                              token >= body->opening && token <= close && token < input->token_count &&
                              check_target_feature_long_double(types, check_stream_type(stream, node)) &&
                              constant != CHECK_CONSTANT_FLOATING && constant != CHECK_CONSTANT_INTEGER && constant != CHECK_CONSTANT_COMPLEX &&
                              !check_target_feature_unevaluated(graph, parent, node);
        uint32_t object = op == CHECK_OP_VALUE ? check_stream_object(stream, node) : BUSTER_CHECK_NONE;
        uint32_t place = token;
        uint32_t member_name = 0;
        if (op == CHECK_OP_SUBSCRIPT && graph->operand0[node] < graph->count)
        {
            // An array element's use is its array's: the operand's token and object name it.
            object = check_stream_object(stream, graph->operand0[node]);
            place = graph->tokens[graph->operand0[node]];
        }
        else if (op != CHECK_OP_VALUE && graph->operand0[node] < graph->count)
        {
            object = check_stream_object(stream, graph->operand0[node]);
        }
        if (op == CHECK_OP_MEMBER || op == CHECK_OP_ARROW)
        {
            // The node's token is the '.' or '->'; its member's name id rides in `feature`, and the name's own
            // token follows where it spells the member.
            member_name = graph->members != NULL ? graph->members[node] : 0;
            place = token + 1 < program->parser->tokens.count && program->parser->tokens.names[token + 1] == member_name ? token + 1 : place;
        }
        const bool fresh = object >= program->object_count || ((reported[object / 64] >> (object % 64)) & 1) == 0;
        if (relevant && fresh)
        {
            if (object < program->object_count)
            {
                reported[object / 64] |= 1ull << (object % 64);
            }
            const CheckTargetFeatureError error = { .token = place,
                                                    .caller = body->object,
                                                    .callee = body->object,
                                                    .feature = member_name,
                                                    .deferred = deferred,
                                                    .long_double = true };
            valid = check_target_feature_report(output, errors, error_count, error);
        }
    }
    // The signature's: a long double parameter (one error each) and a long double result read at the function's name.
    const TypeId function = check_target_feature_object_type(program, body->object);
    uint32_t parameters_count = 0;
    const TypeId* parameters = function != 0 && type_kind(types, function) == BUSTER_TYPE_KIND_FUNCTION ? type_parameters(types, function, &parameters_count) : NULL;
    for (uint32_t p = 0; valid && p < parameters_count; p += 1)
    {
        if (check_target_feature_long_double(types, parameters[p]))
        {
            const CheckTargetFeatureError error = { .token = name,
                                                    .caller = body->object,
                                                    .callee = body->object,
                                                    .deferred = deferred,
                                                    .long_double = true };
            valid = check_target_feature_report(output, errors, error_count, error);
        }
    }
    if (valid && parameters != NULL && check_target_feature_long_double(types, type_return(types, function)))
    {
        const CheckTargetFeatureError error = { .token = name,
                                                .caller = body->object,
                                                .callee = body->object,
                                                .deferred = deferred,
                                                .long_double = true };
        valid = check_target_feature_report(output, errors, error_count, error);
    }
    return valid;
}

// Whether a unit's types hold a vector wider than 128 bits, which only the AVX calling-convention check (#2367) needs:
// a scan for the vector kinds' types, which a unit without vectors ends at once.
static bool check_target_feature_abi_unit(const TypeTable* types)
{
    bool found = false;
    for (uint32_t index = 1; !found && index < types->types.count; index += 1)
    {
        const uint8_t kind = types->types.kind[index];
        found = (kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR) && types->types.size[index] > 16;
    }
    return found;
}

// Checks body `b`'s calls, which its walk reached (`calls`, `count` of them in clang's emission order: a call's node in
// the low half, or with the high half 1, a cleanup's scope's end, its CHECK_CONTROL_CLEANUP's index in the body):
// appends each error. Returns false without room.
static bool check_target_feature_calls(CheckProgram* program, CheckTargetFeatureMaps* maps, uint32_t b, bool deferred,
                                       const CheckTargetFeatureAttributes* caller, PredefinesFeatures caller_map, const uint64_t* calls,
                                       uint32_t count, Arena* output, CheckTargetFeatureError** errors, uint32_t* error_count)
{
    const CheckInput* input = program->input;
    const CheckGraph* graph = &input->graph;
    bool valid = true;
    for (uint32_t c = 0; valid && c < count; c += 1)
    {
        const uint32_t node = (uint32_t)calls[c];
        const bool cleanup = (calls[c] >> 32) != 0;
        // An x86 builtin's call: its own features against the caller's (#148), whatever either function's attributes.
        const bool builtin = !cleanup && graph->ops[node] == CHECK_OP_BUILTIN_X86;
        // A cleanup's function, by its declarations before the attribute's argument, where the argument looks it up.
        const CheckInputCleanup* record = cleanup ? input->cleanups + program->controls[program->bodies[b].first + node].target : 0;
        const uint32_t function = cleanup && record->function < input->token_count ? input->objects[record->function] : 0;
        const uint32_t object = cleanup ? (function < program->object_count ? function : 0) : builtin ? 0 : check_target_feature_callee(program, node);
        const uint32_t token = cleanup ? check_target_feature_cleanup_token(input, record) :
                               builtin ? check_target_feature_builtin_token(input, node) : graph->tokens[graph->operand0[node]];
        const uint32_t limit = cleanup ? record->argument : token;
        const CheckTargetFeatureAttributes callee = object != 0 ? check_target_feature_attributes(program, object, limit) : (CheckTargetFeatureAttributes){ 0 };
        const CheckTargetFeatureError base = {
            .token = token,
            .caller = program->bodies[b].object,
            .callee = object,
            .flatten = !callee.always_inline,
            .deferred = deferred,
        };
        // An SSE compare's predicate past 7 first, then the builtin's own features, as clang checks them.
        const BuiltinIntrinsicInfo* predicate = builtin ? check_target_feature_predicate(program, caller_map, node) : NULL;
        if (predicate != NULL)
        {
            CheckTargetFeatureError error = base;
            error.builtin = predicate;
            error.predicate = true;
            valid = check_target_feature_report(output, errors, error_count, error);
        }
        const BuiltinIntrinsicInfo* lacked = builtin ? check_target_feature_builtin(program, maps, caller_map, node) : NULL;
        if (builtin)
        {
            CheckTargetFeatureError error = base;
            error.builtin = lacked;
            valid = valid && (lacked == NULL || check_target_feature_report(output, errors, error_count, error));
        }
        else if (object != 0 && check_target_feature_checked(caller, &callee) && callee.targeted && !callee.versions)
        {
            const PredefinesFeatures callee_map = check_target_feature_map(maps, &callee);
            int32_t order[BUSTER_CHECK_FEATURE_MAP_BUCKETS];
            const uint32_t order_count = check_target_feature_lacked(callee_map, caller_map, 0) >= 0 ? check_target_feature_order(maps, &callee, order) : 0;
            const int32_t feature = check_target_feature_required(callee.version, callee_map, caller_map, order, order_count);
            CheckTargetFeatureError error = base;
            error.feature = (uint32_t)feature;
            valid = feature < 0 || check_target_feature_report(output, errors, error_count, error);
        }
        else if (object != 0 && check_target_feature_checked(caller, &callee) && caller->targeted && !caller->versions)
        {
            // An error for each feature of the callee's map the caller lacks, in the map's order where that is known.
            const PredefinesFeatures callee_map = check_target_feature_map(maps, &callee);
            int32_t order[BUSTER_CHECK_FEATURE_MAP_BUCKETS];
            const uint32_t order_count = check_target_feature_lacked(callee_map, caller_map, 0) >= 0 ? check_target_feature_order(maps, &callee, order) : 0;
            for (uint32_t i = 0; valid && i < order_count; i += 1)
            {
                CheckTargetFeatureError error = base;
                error.feature = (uint32_t)order[i];
                const bool lacked = predefines_has(callee_map, (uint32_t)order[i]) && !predefines_has(caller_map, (uint32_t)order[i]);
                valid = !lacked || check_target_feature_report(output, errors, error_count, error);
            }
            for (int32_t feature = order_count == 0 ? check_target_feature_lacked(callee_map, caller_map, 0) : -1; valid && feature >= 0;
                 feature = check_target_feature_lacked(callee_map, caller_map, (uint32_t)feature + 1))
            {
                CheckTargetFeatureError error = base;
                error.feature = (uint32_t)feature;
                valid = check_target_feature_report(output, errors, error_count, error);
            }
        }
        // After the call's feature errors, its AVX calling-convention check (#2367): a direct call's alone, as clang's
        // EmitCall makes it with the callee's declaration.
        if (valid && maps->abi && !builtin && !cleanup && object != 0)
        {
            valid = check_target_feature_abi(program, maps, caller_map, &callee, node, base, output, errors, error_count);
        }
    }
    return valid;
}

// Code generation's check of target features of `program`'s bodies (-c's selection): *errors, `*count` of them in
// `output`, as clang reports them: the first function's to have any of those it emits where the unit defines them
// (CheckProgram.body_eager, by the declarations up to each definition), or else every deferred one's. Returns false
// without room in either arena.
static __attribute__((unused)) bool check_program_target_features(CheckProgram* program, const PPOptions* pp, const PredefinesOptions* options,
                                                                  Arena* output, Arena* scratch, CheckTargetFeatureError** errors, uint32_t* count)
{
    *errors = 0;
    *count = 0;
    bool valid = true;
    // A unit with a target attribute (attribute_keys), or with an x86 builtin's call (#148), whose features its function
    // may lack.
    // Or with a vector wider than 128 bits (#2367), whose direct calls take the AVX calling-convention check, where some
    // function may lack avx512f: the unit, or one with an attribute.
    const bool abi = options != NULL && program->body_count != 0 && check_target_feature_abi_unit(program->types);
    // Or with a feature turned off by -mno-sse2, -mno-sse or -mno-80387 (#4744), which a function may lack (a
    // target attribute that turns x87 off where the unit has it enters by attribute_keys above).
    bool plain_fp = false;
    for (uint32_t f = 0; options != NULL && f < options->feature_count; f += 1)
    {
        const uint32_t feature = options->features[f] >> 1;
        plain_fp = plain_fp || ((options->features[f] & 1) == 0 && (feature == PREDEFINES_FEATURE_SSE || feature == PREDEFINES_FEATURE_SSE2 ||
                                                                     feature == PREDEFINES_FEATURE_X87));
    }
    if ((program->attribute_keys != 0 || program->stream->x86_count != 0 || abi || plain_fp) && options != NULL)
    {
        const CheckInput* input = program->input;
        const uint64_t mark = scratch->length;
        CheckTargetFeatureMaps maps = { .program = program, .options = options, .host = program->host_read ? program->host : predefines_host_of(options) };
        maps.unit = predefines_apply(options, &maps.host, maps.host.cpu, 0, 0);
        maps.abi = abi && (program->attribute_keys != 0 || !check_target_feature_has(maps.unit, PREDEFINES_FEATURE_AVX512F));
        // The objects with a key: a callee without one has no attribute, which only a flatten caller checks.
        const uint64_t words = ((uint64_t)program->object_count + 63) / 64;
        uint64_t* attributed = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, words);
        valid = attributed != 0;
        if (valid)
        {
            // The keys and their counts in locals: the stores into the bitset could otherwise be the program's fields.
            const uint64_t* keys = program->attribute_keys;
            const uint32_t key_count = program->attribute_key_count;
            const uint32_t object_count = program->object_count;
            memset(attributed, 0, words * sizeof(uint64_t));
            for (uint32_t k = 0; k < key_count; k += 1)
            {
                const uint32_t object = (uint32_t)(keys[k] >> 32);
                attributed[object / 64] |= object < object_count ? 1ull << (object % 64) : 0;
            }
        }
        // The objects some body references, and the long double objects already reported (#4744): a deferred
        // function another body references is one clang emits at the unit's end, and a long double object's first
        // use is its only report.
        uint64_t* referenced = valid ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, words) : 0;
        uint64_t* ld_reported = valid ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, words) : 0;
        valid = valid && referenced != NULL && ld_reported != NULL;
        if (valid)
        {
            memset(referenced, 0, words * sizeof(uint64_t));
            memset(ld_reported, 0, words * sizeof(uint64_t));
            for (uint32_t b = 0; b < program->body_count; b += 1)
            {
                const CheckProgramBody* referred = program->bodies + b;
                for (uint32_t r = 0; r < referred->reference_count; r += 1)
                {
                    const uint32_t object = program->references[referred->reference_first + r];
                    if (object < program->object_count)
                    {
                        referenced[object / 64] |= 1ull << (object % 64);
                    }
                }
            }
        }
        uint32_t* ld_parents = NULL;
        // The bodies with an x86 builtin's call whose features their functions' maps lack (#148), a byte each: each call's
        // body is the one its record names (CheckInputIntrinsicCall.function_body, the body's opening brace), and its
        // function's map its attributes', by the declarations up to its definition, as the walk's caller's below.
        uint8_t* lacking = valid && program->stream->x86_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, (uint64_t)program->body_count + 1) : 0;
        valid = valid && (program->stream->x86_count == 0 || lacking != 0);
        if (lacking != 0)
        {
            memset(lacking, 0, (uint64_t)program->body_count + 1);
            uint32_t last = UINT32_MAX;
            PredefinesFeatures last_map = maps.unit;
            for (uint32_t i = 0; i < program->stream->x86_count; i += 1)
            {
                const uint32_t node = program->stream->x86[i].node;
                const uint32_t closing = node < input->graph.count ? input->graph.tokens[node] : UINT32_MAX;
                const uint32_t id = input->intrinsic_ids != NULL && closing < input->token_count ? input->intrinsic_ids[closing] : 0;
                const uint32_t opening = id != 0 && id <= input->intrinsic_call_count ? input->intrinsic_calls[id - 1].function_body : BUSTER_CHECK_NONE;
                // The bodies are in source order: the last whose opening brace isn't past the call's body's.
                uint32_t low = 0;
                uint32_t high = program->body_count;
                while (low < high)
                {
                    const uint32_t middle = low + (high - low) / 2;
                    low = program->bodies[middle].opening <= opening ? middle + 1 : low;
                    high = program->bodies[middle].opening <= opening ? high : middle;
                }
                const uint32_t b = low != 0 && program->bodies[low - 1].opening == opening ? low - 1 : UINT32_MAX;
                if (b != UINT32_MAX && b != last)
                {
                    const CheckProgramBody* body = program->bodies + b;
                    const bool keyed = body->object < program->object_count && ((attributed[body->object / 64] >> (body->object % 64)) & 1) != 0;
                    const CheckTargetFeatureAttributes caller =
                        keyed ? check_target_feature_attributes(program, body->object, body->declaration + 1) : (CheckTargetFeatureAttributes){ 0 };
                    last_map = check_target_feature_map(&maps, &caller);
                    last = b;
                }
                if (b != UINT32_MAX && lacking[b] == 0)
                {
                    lacking[b] = check_target_feature_builtin(program, &maps, last_map, node) != NULL ||
                                 check_target_feature_predicate(program, last_map, node) != NULL;
                }
            }
        }
        const uint64_t items = (uint64_t)input->graph.count + program->control_count;
        CheckX86DiagnosticWalk walk = { .program = program, .calls = scratch };
        CheckTargetFeatureEmission emission = { 0 };
        // Clang's emission order: the functions it must emit, where the unit defines them (body_eager), the first with an
        // error the last (it emits no function after it, nor the deferred ones); then, where none has one, every deferred
        // function (its deferred emission goes on past an error).
        // The AVX calling convention's diagnostics (#2367) don't end the emission: the target features' errors do.
        for (uint32_t deferred = 0; valid && check_target_feature_stops(*errors, *count) == 0 && deferred < 2; deferred += 1)
        {
            for (uint32_t b = 0; valid && (deferred != 0 || check_target_feature_stops(*errors, *count) == 0) && b < program->body_count; b += 1)
            {
                const CheckProgramBody* body = program->bodies + b;
                const bool eager = program->body_eager != 0 && program->body_eager[b] != 0;
                bool candidate = false;
                CheckTargetFeatureAttributes caller = { 0 };
                PredefinesFeatures caller_map = maps.unit;
                // This body's SSE register error (#4744), held until its walk is known: clang's backend says it,
                // after the frontend's errors, and not at all where the walk left a stopping one.
                bool sse2_pending = false;
                uint32_t sse2_feature = 0;
                bool sse2_argument = false;
                const uint32_t stops_before = check_target_feature_stops(*errors, *count);
                if (eager == (deferred == 0))
                {
                    const bool keyed_caller = body->object < program->object_count && ((attributed[body->object / 64] >> (body->object % 64)) & 1) != 0;
                    caller = keyed_caller ? check_target_feature_attributes(program, body->object, body->declaration + 1) : (CheckTargetFeatureAttributes){ 0 };
                    caller_map = check_target_feature_map(&maps, &caller);
                    // A callee without an attribute of its own fails a flatten caller whose attribute lacks a unit's feature, and
                    // an x86 builtin's call one whose features the caller lacks.
                    candidate = (caller.flatten && caller.targeted && !caller.versions && check_target_feature_lacked(maps.unit, caller_map, 0) >= 0) ||
                                (lacking != 0 && lacking[b] != 0);
                    const bool plain = !caller.targeted && !caller.flatten;
                    // Its own definition's AVX calling-convention check (#2367), where it may lack avx512f.
                    candidate = candidate || (maps.abi && !check_target_feature_has(caller_map, PREDEFINES_FEATURE_AVX512F) &&
                                              check_target_feature_abi_type(program->types, check_target_feature_object_type(program, body->object)));
                    for (uint32_t r = 0; !candidate && r < body->reference_count; r += 1)
                    {
                        const uint32_t object = program->references[body->reference_first + r];
                        const bool keyed = object < program->object_count && ((attributed[object / 64] >> (object % 64)) & 1) != 0;
                        // A function whose calls take the AVX calling-convention check (#2367), where its caller or it may
                        // lack avx512f: the walk finds its calls and their types.
                        bool abi_candidate = false;
                        if (maps.abi && check_target_feature_abi_type(program->types, check_target_feature_object_type(program, object)))
                        {
                            const CheckTargetFeatureAttributes callee = keyed ? check_target_feature_attributes(program, object, UINT32_MAX) :
                                                                                (CheckTargetFeatureAttributes){ 0 };
                            abi_candidate = !check_target_feature_has(caller_map, PREDEFINES_FEATURE_AVX512F) ||
                                            !check_target_feature_has(check_target_feature_map(&maps, &callee), PREDEFINES_FEATURE_AVX512F);
                        }
                        candidate = abi_candidate;
                        CheckTargetFeatureCallee* answer = maps.callees + object % BUSTER_CHECK_TARGET_FEATURE_CALLEES;
                        if (!abi_candidate && keyed && plain && answer->object == object)
                        {
                            candidate = answer->fails;
                        }
                        else if (!abi_candidate)
                        {
                            const CheckTargetFeatureAttributes callee = keyed ? check_target_feature_attributes(program, object, UINT32_MAX) :
                                                                                (CheckTargetFeatureAttributes){ 0 };
                            candidate = check_target_feature_fails(&maps, &caller, caller_map, &callee);
                            answer->object = keyed && plain ? object : answer->object;
                            answer->fails = keyed && plain ? candidate : answer->fails;
                        }
                    }
                    // #4744's long double uses, where this function's features lack x87 (every body, emitted or
                    // not, as Sema reads it), and its SSE register result or parameter, where x87 is not (only a
                    // function clang emits: an eager one, or a deferred one another body references).
                    if (valid && !check_target_feature_has(caller_map, PREDEFINES_FEATURE_X87))
                    {
                        if (ld_parents == NULL)
                        {
                            ld_parents = check_target_feature_parents(program, scratch);
                        }
                        valid = ld_parents != NULL &&
                                check_target_feature_long_doubles(program, body, deferred != 0, ld_reported, ld_parents, output, errors, count);
                    }
                    if (valid && check_target_feature_has(caller_map, PREDEFINES_FEATURE_X87) && body->object < program->object_count)
                    {
                        const TypeId function = check_target_feature_object_type(program, body->object);
                        uint32_t parameter_count = 0;
                        const TypeId* parameters = function != 0 && type_kind(program->types, function) == BUSTER_TYPE_KIND_FUNCTION ?
                                                       type_parameters(program->types, function, &parameter_count) :
                                                       NULL;
                        bool argument = false;
                        for (uint32_t p = 0; parameters != NULL && !argument && p < parameter_count; p += 1)
                        {
                            argument = check_target_feature_double_register(program->types, parameters[p], 32);
                        }
                        const bool result = parameters != NULL && check_target_feature_double_register(program->types, type_return(program->types, function), 32);
                        const bool emitted = eager || ((referenced[body->object / 64] >> (body->object % 64)) & 1) != 0;
                        const uint32_t feature = check_target_feature_has(caller_map, PREDEFINES_FEATURE_SSE) ? PREDEFINES_FEATURE_SSE2 : PREDEFINES_FEATURE_SSE;
                        if (emitted && (result || argument) && !check_target_feature_has(caller_map, feature))
                        {
                            sse2_pending = true;
                            sse2_feature = feature;
                            sse2_argument = argument && !result;
                        }
                    }
                }
                if (candidate && walk.seen == 0)
                {
                    walk.seen = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, items);
                    walk.stack = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, items);
                    walk.cleanup_tags = input->cleanup_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, input->cleanup_count) : 0;
                    walk.cleanup_links = input->cleanup_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, input->cleanup_count) : 0;
                    // The dead-end analysis's: each node at most twice on its stack, before and after its operands.
                    emission.bits = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, input->graph.count);
                    emission.capacity = (uint64_t)input->graph.count * 2;
                    emission.stack = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, emission.capacity);
                    emission.regions = program->region_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, program->region_count) : 0;
                    emission.options = pp;
                    valid = walk.seen != 0 && walk.stack != 0 && (input->cleanup_count == 0 || (walk.cleanup_tags != 0 && walk.cleanup_links != 0)) && emission.bits != 0 &&
                            emission.stack != 0 && (program->region_count == 0 || emission.regions != 0);
                    if (valid)
                    {
                        memset(walk.seen, 0, items);
                        memset(emission.bits, 0, input->graph.count);
                    }
                    // The subtree and graph answers every body's walk shares, computed once: the per-body scratch the
                    // calls' own mark resets at each body's end does not reach them.
                    valid = valid && check_target_feature_columns(program, &emission, scratch);
                    if (valid && walk.cleanup_tags != 0)
                    {
                        memset(walk.cleanup_tags, 0, (uint64_t)input->cleanup_count * sizeof(uint32_t));
                        for (uint32_t record = 0; record < input->cleanup_count; record += 1)
                        {
                            walk.cleanup_links[record] = record;
                        }
                    }
                    if (valid && emission.regions != 0)
                    {
                        memset(emission.regions, 0, program->region_count);
                    }
                }
                if (valid && candidate)
                {
                    // The body's calls, as the walk reaches them, into a run of scratch, each with its statement: the control,
                    // one more than its index, whose expression holds it, which a statement expression's own controls take
                    // from the expression that reaches them (they follow the body's, but clang emits them where they are).
                    // The walk is code generation's emission (CheckTargetFeatureEmission): its extra edges and its labels' roots
                    // first, then the run.
                    const uint64_t calls_mark = scratch->length;
                    CheckTargetFeatureEmitted emitted = input->cleanup_count != 0 ? check_target_feature_emitted_reserve(scratch, body->count) :
                                                                                    (CheckTargetFeatureEmitted){ 0 };
                    walk.body = body;
                    walk.tag = 0;
                    check_x86_diagnostic_push(&walk, 0, true);
                    const bool prepared = check_target_feature_emission_prepare(&walk, &emission, scratch);
                    const uint64_t* calls = prepared ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, 0) : 0;
                    walk.call_count = 0;
                    walk.call_room = calls != 0;
                    while (walk.call_room && walk.depth != 0 && program->status == CHECK_PROGRAM_OK)
                    {
                        const uint64_t entry = walk.stack[--walk.depth];
                        const uint64_t item = entry & UINT32_MAX;
                        const uint32_t control = item >= input->graph.count ? (uint32_t)(item - input->graph.count) - body->first : UINT32_MAX;
                        walk.tag = control < body->entry_count ? control + 1 : (uint32_t)(entry >> 32);
                        if (item < input->graph.count)
                        {
                            check_target_feature_expression(&walk, &emission, (uint32_t)item);
                        }
                        else
                        {
                            check_target_feature_control(&walk, &emission, control);
                        }
                    }
                    walk.depth = 0;
                    walk.tag = 0;
                    valid = walk.call_room && program->status == CHECK_PROGRAM_OK;
                    // The cleanups' calls, each where clang emits it, once, whichever exits the walk reached it by: at its
                    // scope's end, the CLEANUP control at its scope's closing token, after the run's calls, the innermost
                    // variable's first, with that control's statement, or in a statement expression the one that reached it.
                    const uint32_t call_count = walk.call_count;
                    uint32_t item_count = call_count;
                    valid = valid && (walk.cleanup_count == 0 || emitted.ready);
                    if (valid && walk.cleanup_count != 0)
                    {
                        check_target_feature_emitted_fill(&walk, &emission, &emitted);
                    }
                    for (uint32_t i = 0; valid && walk.cleanup_count != 0 && i < body->count; i += 1)
                    {
                        const CheckControl* control = program->controls + body->first + i;
                        const uint32_t record = control->kind == CHECK_CONTROL_CLEANUP ? control->target : BUSTER_CHECK_NONE;
                        const uint32_t scope = record < input->cleanup_count ? input->cleanups[record].scope : BUSTER_CHECK_NONE;
                        if (scope < program->parser->tokens.count && walk.cleanup_tags[record] != 0 && control->token == program->parser->tree.parents[scope])
                        {
                            // The call runs only where the variable's declaration emitted (clang's registered
                            // cleanups, check_target_feature_cleanup_emitted): a reached exit alone doesn't make one.
                            if (check_target_feature_cleanup_emitted(&walk, &emission, &emitted, record))
                            {
                                uint64_t* item = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, 1);
                                valid = item != 0;
                                if (valid)
                                {
                                    const uint32_t statement = i < body->entry_count ? i + 1 : walk.cleanup_tags[record];
                                    *item = ((uint64_t)statement << 32) | i;
                                    item_count += 1;
                                }
                            }
                            walk.cleanup_tags[record] = 0;
                            walk.cleanup_links[record] = record;
                            walk.cleanup_count -= 1;
                        }
                    }
                    // Every variable reached has its scope's end, as the controls are written.
                    valid = valid && walk.cleanup_count == 0;
                    // The calls in clang's emission order: by their statements, whose controls are in the lowering's order,
                    // as clang emits them (a for loop's increment after its body), and in one statement by their ends (a
                    // call's node is its closing parenthesis, a cleanup's its scope's closing token), so that arguments'
                    // calls come before their call's. Two stable passes of the radix kernel, by end then by statement, of
                    // keys of the sort's key in the high half and the item's place in `calls` in the low; then the calls'
                    // nodes in the low half, and the cleanups' controls with the high half 1, in that order.
                    uint64_t* keys = valid && item_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, item_count) : 0;
                    uint64_t* temporary = keys != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, item_count) : 0;
                    valid = valid && (item_count == 0 || temporary != 0);
                    uint64_t* sorted = 0;
                    if (valid && item_count != 0)
                    {
                        uint32_t varying = 0;
                        for (uint32_t c = 0; c < item_count; c += 1)
                        {
                            // A builtin's call by its beginning, not its end: clang checks its features before it emits its
                            // arguments (CodeGenFunction::EmitBuiltinExpr), so before their calls' errors.
                            const uint32_t value = (uint32_t)calls[c];
                            const bool builtin = c < call_count && input->graph.ops[value] == CHECK_OP_BUILTIN_X86;
                            const uint32_t end = builtin ? check_target_feature_builtin_token(input, value) :
                                                 c < call_count ? input->graph.tokens[value] : program->controls[body->first + value].token;
                            keys[c] = ((uint64_t)end << 32) | c;
                            varying |= end ^ (uint32_t)(keys[0] >> 32);
                        }
                        uint64_t* by_end = c_bindings_sort(keys, temporary, item_count, varying);
                        uint64_t* other = by_end == keys ? temporary : keys;
                        varying = 0;
                        for (uint32_t j = 0; j < item_count; j += 1)
                        {
                            const uint32_t statement = (uint32_t)(calls[(uint32_t)by_end[j]] >> 32);
                            other[j] = ((uint64_t)statement << 32) | (uint32_t)by_end[j];
                            varying |= statement ^ (uint32_t)(calls[(uint32_t)by_end[0]] >> 32);
                        }
                        sorted = c_bindings_sort(other, by_end, item_count, varying);
                        for (uint32_t j = 0; j < item_count; j += 1)
                        {
                            const uint32_t place = (uint32_t)sorted[j];
                            sorted[j] = ((uint64_t)(place >= call_count) << 32) | (uint32_t)calls[place];
                        }
                    }
                    const uint32_t before = *count;
                    valid = valid && (!maps.abi || check_target_feature_abi_definition(program, b, deferred != 0, &caller, caller_map, output, errors, count));
                    valid = valid &&
                            check_target_feature_calls(program, &maps, b, deferred != 0, &caller, caller_map, sorted, item_count, output, errors, count);
                    // A target_clones body's errors once per copy clang emits, each checked against the first version's
                    // features (#2211, check_target_feature_map): its versions, a repeated one once.
                    const uint32_t copies = valid && *count != before && caller.clones != 0 && caller.version == 0 && caller.specific == 0 ?
                                            check_target_feature_clone_count(caller.clones) : 1;
                    const uint32_t produced = *count - before;
                    for (uint32_t copy = 1; valid && copy < copies; copy += 1)
                    {
                        for (uint32_t e = 0; valid && e < produced; e += 1)
                        {
                            valid = check_target_feature_report(output, errors, count, (*errors)[before + e]);
                        }
                    }
                    arena_pop_to(scratch, calls_mark);
                }
                // The body's SSE register error (#4744), where its walk left no stopping error: clang's backend
                // runs only past a clean frontend, so a builtin's or a call's stopping error silences it, and a
                // target_clones body's copies each carry it as they carry the walk's.
                if (valid && sse2_pending && check_target_feature_stops(*errors, *count) == stops_before)
                {
                    const CheckTargetFeatureError error = { .token = program->object_declarations[body->object],
                                                            .caller = body->object,
                                                            .callee = body->object,
                                                            .feature = sse2_feature,
                                                            .deferred = deferred != 0,
                                                            .sse2 = true,
                                                            .sse_argument = sse2_argument };
                    const uint32_t copies = caller.clones != 0 && caller.version == 0 && caller.specific == 0 ?
                                            check_target_feature_clone_count(caller.clones) :
                                            1;
                    for (uint32_t copy = 0; valid && copy < copies; copy += 1)
                    {
                        valid = check_target_feature_report(output, errors, count, error);
                    }
                }
            }
        }
        arena_pop_to(scratch, mark);
    }
    return valid;
}
