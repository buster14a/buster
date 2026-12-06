// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #2524's node machine's C sweep (c_check_node_machine.c has the machine): node_machine_contexts walks the records
// down from the root and gives each evaluated one its template in its context (node_machine_classify, #1048's
// check_lower_template_classify rules read from the records, one case an operator, and node_machine_logical for `&&`,
// `||` and `?:`), and its evaluated operands their contexts and targets (in its loop, node_machine_evaluate_at, for the
// operands a case names; node_machine_evaluate for the rest); a call's by node_machine_classify_call, the lowering's
// plain call; an update's by its plan (node_machine_classify_update, node_machine_update_plan, check_lower_update's);
// an operator a condition takes as branches by node_machine_classify_branches (check_lower_branch's, #2890), which gives
// each operand a target and a sense in place of a value's context; then the labels' numbers
// (node_machine_number_labels). It reads the records T typed through the record accessors alone, and writes its own
// columns through them.
#ifndef BUSTER_C_CHECK_NODE_MACHINE_CONTEXTS_INCLUDED
#define BUSTER_C_CHECK_NODE_MACHINE_CONTEXTS_INCLUDED

// Whether record `r`'s constant's entries are a template's (check_lower_template_constant_takes).
static bool node_machine_constant_takes(const NodeMachine* machine, uint32_t r)
{
    const TypeId type = node_machine_record_type(machine, r);
    const uint8_t class = node_machine_class(machine, type);
    const uint8_t facts = node_machine_facts(machine, type);
    const CheckConstantKind constant_kind = node_machine_record_constant_kind(machine, r);
    bool takes = false;
    if (constant_kind == CHECK_CONSTANT_ADDRESS)
    {
        takes = node_machine_address_takes(machine, node_machine_record_object(machine, r));
    }
    else if ((facts & (BUSTER_CHECK_LOWER_TYPE_COMPLEX | BUSTER_CHECK_LOWER_TYPE_AGGREGATE)) == 0)
    {
        takes = (class >= BUSTER_TYPED_CLASS_I8 && class <= BUSTER_TYPED_CLASS_U64) ||
                (constant_kind == CHECK_CONSTANT_FLOATING && (class == BUSTER_TYPED_CLASS_F32 || class == BUSTER_TYPED_CLASS_F64));
    }
    return takes;
}

// The child's context as the tasks give it (check_lower_template_child_context): `address`, or its expansion's void
// context (check_lower_discards).
static uint8_t node_machine_child_context(const NodeMachine* machine, uint32_t child, bool address, TypeId target)
{
    uint8_t context = address ? BUSTER_CHECK_LOWER_TEMPLATE_ADDRESS : 0;
    if (!address && target == BUSTER_TYPE_VOID)
    {
        const CheckOp op = node_machine_record_op(machine, child);
        const bool store = op == CHECK_OP_ASSIGN || op == CHECK_OP_INITIALIZE;
        const uint32_t destination = node_machine_record_left(machine, child);
        const bool bit_field = (op == CHECK_OP_ASSIGN || (op >= CHECK_OP_PRE_INCREMENT && op <= CHECK_OP_BIT_XOR_ASSIGN)) && destination < child &&
                               (node_machine_record_flags(machine, destination) & BUSTER_CHECK_BIT_FIELD) != 0;
        const bool aggregate = (node_machine_record_facts(machine, child) & BUSTER_CHECK_LOWER_TYPE_AGGREGATE) != 0;
        const TypeId type = node_machine_record_type(machine, child);
        const uint8_t kind = aggregate ? type_kind(machine->types, type_conversion_operand(machine->types, type)) : 0;
        const bool record = kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION;
        const bool cast = op == CHECK_OP_CAST && (node_machine_record_conversion_flags(machine, child, 0) & BUSTER_CHECK_CONVERT_TO_UNION) == 0;
        // The comparison-only window and its reference keep unmarked reads (NodeMachine.marks). Forwarding a record's
        // discard is needed for the marked lowering's accesses, which those forms do not represent.
        const bool forwarded = machine->marks && record &&
                               (node_machine_record_category(machine, child) == CHECK_LVALUE || op == CHECK_OP_CONDITIONAL || op == CHECK_OP_SELECT ||
                                op == CHECK_OP_STATEMENT_VALUE || op == CHECK_OP_CONVERT || cast);
        context = (store && aggregate) || bit_field || op == CHECK_OP_COMMA || forwarded ? BUSTER_CHECK_LOWER_TEMPLATE_DISCARD : 0;
    }
    return context;
}

// Record `child` evaluated with `address` and `target`, below `depth` evaluated calls: C's loop's, for the operands its
// common cases leave to it (NodeMachineUse).
static inline __attribute__((always_inline)) void node_machine_evaluate_at(NodeMachine* machine, uint32_t child, bool address, TypeId target, uint32_t depth)
{
    node_machine_record_set_evaluated(machine, child);
    node_machine_record_set_context(machine, child, node_machine_child_context(machine, child, address, target));
    node_machine_record_set_target(machine, child, target);
    node_machine_record_set_call_depth(machine, child, depth);
}

// Record `child` evaluated by its consumer `consumer` with `address` and `target`: below one more call where its consumer
// is one. The rarer cases' (a call's, a logical operator's, an update's), out of C's loop.
static __attribute__((noinline)) void node_machine_evaluate(NodeMachine* machine, uint32_t consumer, uint32_t child, bool address, TypeId target)
{
    node_machine_evaluate_at(machine, child, address, target, node_machine_record_call_depth(machine, consumer) + (node_machine_record_op(machine, consumer) == CHECK_OP_CALL));
}

// Record `child` evaluated by its consumer `r` as a value converted to `target`, with `r`'s segment `hook`
// (BUSTER_NODE_MACHINE_AFTER_CONDITION or _AFTER_ARM) after its row.
static void node_machine_evaluate_hooked(NodeMachine* machine, uint32_t child, TypeId target, uint32_t r, uint8_t hook)
{
    node_machine_evaluate(machine, r, child, false, target);
    node_machine_record_set_hook(machine, child, r, hook);
}

// The operands a record's common case evaluates (node_machine_classify), which C's loop then evaluates in one place
// (node_machine_contexts): at most two, in slots 0 and 1, each with whether it is evaluated for its address and the type
// its consumer converts it to. The rarer cases (calls, the logical operators and the conditional, updates) evaluate their
// own by node_machine_evaluate.
typedef struct NodeMachineUse NodeMachineUse;
struct NodeMachineUse
{
    uint32_t count;
    uint32_t children[2];
    TypeId targets[2];
    bool addresses[2];
};

static inline __attribute__((always_inline)) void node_machine_use_one(NodeMachineUse* use, uint32_t a, bool address, TypeId target)
{
    use->count = 1;
    use->children[0] = a;
    use->addresses[0] = address;
    use->targets[0] = target;
}

static inline __attribute__((always_inline)) void node_machine_use_two(NodeMachineUse* use, uint32_t a, bool address_a, TypeId target_a, uint32_t b, bool address_b,
                                                                       TypeId target_b)
{
    use->count = 2;
    use->children[0] = a;
    use->addresses[0] = address_a;
    use->targets[0] = target_a;
    use->children[1] = b;
    use->addresses[1] = address_b;
    use->targets[1] = target_b;
}

// Whether a value of `type` takes check_lower_truth's test of it by a constant and NE (as the truth template does): a type of
// a class short of a vector's and not void, and no aggregate (a complex value's or a __float128's test is a task of its
// own) or vector (a vector condition's conditional is one too, check_lower_vector_logical).
static bool node_machine_testable(const NodeMachine* machine, TypeId type)
{
    const uint32_t word = node_machine_word(machine, type);
    const uint8_t class = (uint8_t)word;
    const uint8_t kind = (uint8_t)(word >> 16);
    return ((word >> 8) & BUSTER_CHECK_LOWER_TYPE_AGGREGATE) == 0 && class < BUSTER_TYPED_CLASS_VECTOR && class != BUSTER_TYPED_CLASS_VOID &&
           kind != BUSTER_TYPE_KIND_VECTOR && kind != BUSTER_TYPE_KIND_EXT_VECTOR;
}

// Whether the tasks put conditional or logical operator record `r`'s conversion into its arms
// (check_lower_conditional_target, #2678): its context a value's and its conversion to its target one that writes entries
// (node_machine_convert's), to an integer, _Bool or exact floating value that folds (check_lower_conditional_sinks), and `constant` (a logical
// operator's 0 or 1) or one of a conditional's arms `b` and `c` it evaluates (UINT32_MAX for one it doesn't) an integer
// constant (check_lower_integer_constant). X writes a record's conversion once, after its row, so C leaves such a record
// to the tasks. Out of line, as only these ask.
static __attribute__((noinline)) bool node_machine_sinks(const NodeMachine* machine, uint32_t r, uint32_t b, uint32_t c, bool constant)
{
    const TypeId from = node_machine_record_type(machine, r);
    const TypeId to = node_machine_record_target(machine, r);
    bool sinks = false;
    if (node_machine_record_context(machine, r) == 0 && to != 0 && from != to)
    {
        const uint8_t from_facts = node_machine_record_facts(machine, r);
        const uint8_t to_facts = node_machine_facts(machine, to);
        const uint8_t source = node_machine_record_class(machine, r);
        const uint8_t target = (to_facts & BUSTER_CHECK_LOWER_TYPE_AGGREGATE) != 0 ? BUSTER_TYPED_CLASS_U64 : node_machine_class(machine, to);
        const bool empty = check_lower_conversion_empty_by_class(source, from_facts, target, to_facts);
        const bool bounded = constant || check_lower_conditional_exact(source, target);
        bool exact = true;
        for (uint32_t k = 0; k < 2; k += 1)
        {
            const uint32_t arm = k == 0 ? b : c;
            if (arm != UINT32_MAX)
            {
                const uint8_t arm_class = node_machine_record_class(machine, arm);
                const uint8_t arm_facts = node_machine_record_facts(machine, arm);
                bool folds = check_lower_integer_constant(arm_class, arm_facts, node_machine_record_constant_kind(machine, arm), node_machine_record_fault(machine, arm),
                                                         node_machine_record_flags(machine, arm), node_machine_record_category(machine, arm), node_machine_record_op(machine, arm));
                constant |= folds;
                if (!bounded && folds)
                {
                    folds = check_lower_conditional_constant(arm_class, arm_facts, source, from_facts, target, to_facts, node_machine_record_integer(machine, arm));
                }
                exact &= folds;
            }
        }
        sinks = !empty && constant && (bounded || exact) && check_lower_conditional_sinks(source, from_facts, target, to_facts);
    }
    return sinks;
}

// Whether record `r` is an operator a condition takes as branches, the lowering's rule (check_lower_branch_operator,
// #2883) from the records: a `!`, `&&` or `||` of an `int` value that isn't a constant, an `&&` or `||` whose first
// operand's truth isn't known (as node_machine_logical knows it), or with `root` a statement's CONDITION too.
static bool node_machine_branch_operator(const NodeMachine* machine, uint32_t r, bool root)
{
    const CheckOp op = node_machine_record_op(machine, r);
    const bool logical = op == CHECK_OP_LOGICAL_AND || op == CHECK_OP_LOGICAL_OR;
    bool result = false;
    if (logical || op == CHECK_OP_NOT || (root && op == CHECK_OP_CONDITION))
    {
        const uint32_t flags = node_machine_record_flags(machine, r);
        const bool constant = node_machine_record_constant_kind(machine, r) != CHECK_CONSTANT_NONE && node_machine_record_fault(machine, r) == CHECK_FAULT_NONE &&
                              (flags & (BUSTER_CHECK_SIDE_EFFECT | BUSTER_CHECK_FP_ENVIRONMENT)) == 0;
        const uint32_t a = node_machine_record_left(machine, r);
        bool truth = false;
        const bool known = logical && a < r && node_machine_record_constant_kind(machine, a) != CHECK_CONSTANT_NONE &&
                           (node_machine_record_flags(machine, a) & BUSTER_CHECK_FP_ENVIRONMENT) == 0 && node_machine_record_fault(machine, a) == CHECK_FAULT_NONE &&
                           node_machine_record_truth(machine, a, &truth);
        result = !constant && node_machine_record_category(machine, r) == CHECK_RVALUE &&
                 (op == CHECK_OP_CONDITION || type_unqualified(node_machine_record_type(machine, r)) == BUSTER_TYPE_INT) && !known;
    }
    return result;
}

// Whether condition record `r` (a statement's CONDITION, or a conditional's, an `&&`'s or an `||`'s first operand) is
// branches, the lowering's rule (check_lower_branch_condition) from the records: under its `!`s, an `&&` or `||`
// (node_machine_branch_operator). C evaluates such a condition as branches (node_machine_classify_branches).
static bool node_machine_branch_condition(const NodeMachine* machine, uint32_t r)
{
    uint32_t at = r;
    bool found = false;
    bool peeling = true;
    for (uint32_t steps = 0; peeling && steps < machine->count; steps += 1)
    {
        const CheckOp op = node_machine_record_op(machine, at);
        const bool taken = node_machine_branch_operator(machine, at, at == r);
        const uint32_t next = node_machine_record_left(machine, at);
        found = taken && (op == CHECK_OP_LOGICAL_AND || op == CHECK_OP_LOGICAL_OR);
        peeling = taken && !found && next < at;
        at = peeling ? next : at;
    }
    return found;
}

// Operand `k` of branched operator `r`, record `child`, as a condition (check_lower_branch_operand's): a branch to
// `owner`'s label where its truth is `sense`. An operand that is an operator a condition takes as branches
// (node_machine_branch_operator) is branched in its turn. Any other is its value, converted to the operator's
// conversion's type, then its test and the branch, after its row (BUSTER_NODE_MACHINE_AFTER_BRANCH): its type has to be
// one a truth's entries test (node_machine_testable; a complex value's or a __float128's test is the tasks'). Whether
// the machine takes it. (The operand is a record of the expression: T refuses a shape with one outside it, and each of
// these operators has every operand it reads here.)
static bool node_machine_branch_operand(NodeMachine* machine, uint32_t r, uint32_t k, uint32_t child, uint32_t owner, bool sense)
{
    bool takes = true;
    if (node_machine_branch_operator(machine, child, false))
    {
        node_machine_evaluate(machine, r, child, false, 0);
        node_machine_record_set_branch(machine, child, owner, sense, true);
    }
    else
    {
        const TypeId type = node_machine_record_converted(machine, r, k);
        takes = node_machine_testable(machine, type);
        if (takes)
        {
            node_machine_evaluate(machine, r, child, false, type);
            node_machine_record_set_branch(machine, child, owner, sense, false);
        }
    }
    return takes;
}

// C's operator evaluated as branches at record `r` (BUSTER_NODE_MACHINE_BRANCHED; check_lower_branch's, the tasks'
// BRANCH): its operands as conditions in their turn, each a branch to a target where its truth is a sense, and the next
// entry where it isn't. Its own target is its hook's label and its sense its state's.
// - An `&&` where false and an `||` where true send both operands to its target with its sense.
// - An `&&` where true and an `||` where false branch on their first operand the other way, to a label of their own past
//   their second operand, which then decides: the record is a labeled one, of that one label.
// - A `!` swaps the sense; a statement's CONDITION hands its own on.
// NODE_MACHINE_TEMPLATE_BRANCHES, or CHECK_LOWER_TEMPLATE_NONE where an operand isn't taken. Out of C's loop, as the
// logical operators' values are.
static __attribute__((noinline)) CheckLowerTemplate node_machine_classify_branches(NodeMachine* machine, uint32_t r)
{
    const CheckOp op = node_machine_record_op(machine, r);
    const uint32_t a = node_machine_record_left(machine, r);
    const uint32_t owner = node_machine_record_hook(machine, r);
    const bool sense = (node_machine_record_state(machine, r) & BUSTER_NODE_MACHINE_BRANCH_TRUE) != 0;
    bool takes = false;
    if (op == CHECK_OP_LOGICAL_AND || op == CHECK_OP_LOGICAL_OR)
    {
        const bool past = node_machine_record_past(machine, r);
        if (past)
        {
            machine->stack[machine->labeled_count] = r;
            machine->labeled_count += 1;
            machine->label_count += 1;
        }
        takes = node_machine_branch_operand(machine, r, 0, a, past ? r : owner, past ? !sense : sense) &&
                node_machine_branch_operand(machine, r, 1, node_machine_record_right(machine, r), owner, sense);
    }
    else
    {
        takes = node_machine_branch_operand(machine, r, 0, a, owner, op == CHECK_OP_NOT ? !sense : sense);
    }
    return takes ? (CheckLowerTemplate)NODE_MACHINE_TEMPLATE_BRANCHES : CHECK_LOWER_TEMPLATE_NONE;
}

// C's logical operator or conditional at record `r` (`op`), of value class `class` (check_lower_logical's rules, which
// check_lower_expand reaches for one that isn't folded, of a scalar class, or a conditional's of void, whose condition is
// no vector): its template, with its evaluated operands given their targets and its segments after them, or
// CHECK_LOWER_TEMPLATE_NONE. A condition the program knows (check_program_runtime_truth's, from its record) leaves its
// untaken operand unevaluated and numbers no label; a conditional of one operand twice (`a ?: b`), whose condition the
// tasks keep in a temporary, is the tasks'. A condition that isn't known and is branches (node_machine_branch_condition:
// a conditional's, #2883, and an `&&`'s or an `||`'s first operand, #2891) is evaluated as branches to the record's
// alternate, where a conditional's condition and an `&&`'s first operand are false and an `||`'s is true: no value of it
// is made and tested after its row.
static inline __attribute__((always_inline)) CheckLowerTemplate node_machine_logical(NodeMachine* machine, uint32_t r, CheckOp op, uint8_t class)
{
    const uint32_t a = node_machine_record_left(machine, r);
    const uint32_t b = node_machine_record_right(machine, r);
    const bool conditional = op == CHECK_OP_CONDITIONAL;
    const uint32_t c = conditional ? node_machine_record_third(machine, r) : UINT32_MAX;
    const TypeId type = node_machine_record_type(machine, r);
    const TypeId type_a = node_machine_record_converted(machine, r, 0);
    const TypeId type_b = node_machine_record_converted(machine, r, 1);
    const bool scalar = class >= BUSTER_TYPED_CLASS_I8 && class <= BUSTER_TYPED_CLASS_F64 && (node_machine_record_facts(machine, r) & BUSTER_CHECK_LOWER_TYPE_AGGREGATE) == 0;
    const bool shape = a < r && b < r && (!conditional || (c < r && a != b));
    CheckLowerTemplate kind = CHECK_LOWER_TEMPLATE_NONE;
    if (shape && (scalar || (conditional && class == BUSTER_TYPED_CLASS_VOID)))
    {
        const uint32_t flags = node_machine_record_flags(machine, a);
        bool truth = false;
        const bool known = node_machine_record_constant_kind(machine, a) != CHECK_CONSTANT_NONE && (flags & BUSTER_CHECK_FP_ENVIRONMENT) == 0 &&
                           node_machine_record_fault(machine, a) == CHECK_FAULT_NONE && node_machine_record_truth(machine, a, &truth);
        const bool effects = (flags & (BUSTER_CHECK_SIDE_EFFECT | BUSTER_CHECK_FP_ENVIRONMENT)) != 0;
        // A conditional or a logical operator whose consumer's conversion the tasks put into its arms is theirs
        // (node_machine_sinks): a conditional's where an arm it evaluates is a constant, a logical operator's unless a known
        // condition leaves it its second operand's truth.
        const bool decided = known && !conditional && (op == CHECK_OP_LOGICAL_OR) == truth;
        const bool sunk = scalar && (conditional ? node_machine_sinks(machine, r, known && !truth ? UINT32_MAX : b, known && truth ? UINT32_MAX : c, false) :
                                     (!known || decided) && node_machine_sinks(machine, r, UINT32_MAX, UINT32_MAX, true));
        if (sunk)
        {
        }
        else if (known)
        {
            // The condition, for its effects alone, then the arm or the second operand it leaves the value to, if any.
            const bool second = !conditional && !decided;
            kind = conditional ? CHECK_LOWER_TEMPLATE_PASS : decided ? (CheckLowerTemplate)NODE_MACHINE_TEMPLATE_DECIDED :
                   node_machine_testable(machine, type_b) ? (CheckLowerTemplate)NODE_MACHINE_TEMPLATE_SECOND : CHECK_LOWER_TEMPLATE_NONE;
            if (kind != CHECK_LOWER_TEMPLATE_NONE && effects)
            {
                node_machine_evaluate(machine, r, a, false, BUSTER_TYPE_VOID);
            }
            if (kind != CHECK_LOWER_TEMPLATE_NONE && (conditional || second))
            {
                node_machine_evaluate(machine, r, conditional ? (truth ? b : c) : b, false, conditional ? type : type_b);
            }
        }
        else if (node_machine_testable(machine, type_a) && (conditional || node_machine_testable(machine, type_b)))
        {
            kind = (CheckLowerTemplate)NODE_MACHINE_TEMPLATE_BRANCH;
            machine->stack[machine->labeled_count] = r;
            machine->labeled_count += 1;
            machine->label_count += 2;
            // A condition that is branches (an `int`'s, so one the test above takes): to the alternate, where a
            // conditional's condition and an `&&`'s first operand are false and an `||`'s is true.
            if (node_machine_branch_condition(machine, a))
            {
                node_machine_evaluate(machine, r, a, false, 0);
                node_machine_record_set_branch(machine, a, r, op == CHECK_OP_LOGICAL_OR, true);
            }
            else
            {
                node_machine_evaluate_hooked(machine, a, type_a, r, BUSTER_NODE_MACHINE_AFTER_CONDITION);
            }
            if (conditional)
            {
                node_machine_evaluate_hooked(machine, b, type, r, BUSTER_NODE_MACHINE_AFTER_ARM);
                node_machine_evaluate(machine, r, c, false, type);
            }
            else
            {
                node_machine_evaluate(machine, r, b, false, type_b);
            }
        }
    }
    return kind;
}

// How the tasks write the division or remainder at record `r` (or its update's) in `class` (check_lower_power's answer,
// BUSTER_CHECK_LOWER_POWER_*), read from the records: by a constant power of two, a shift or a mask, its count or mask
// into `right`, or a signed one's bias sequence, its k into `right`. The templates leave such a node to the tasks; an
// update writes a shift or a mask as they do, and leaves a signed one's sequence to them. Out of line: C's binary
// operators ask it for a division or a remainder alone.
static __attribute__((noinline)) uint8_t node_machine_power(const NodeMachine* machine, uint32_t r, uint8_t class, uint8_t binary, uint64_t* right)
{
    uint8_t answer = BUSTER_CHECK_LOWER_POWER_NONE;
    const uint32_t b = node_machine_record_right(machine, r);
    const TypeId converted = node_machine_record_converted(machine, r, 1);
    *right = 0;
    if ((binary == BUSTER_TYPED_DIV || binary == BUSTER_TYPED_MOD) && class >= BUSTER_TYPED_CLASS_I32 && class <= BUSTER_TYPED_CLASS_U64 && b < r &&
        (node_machine_facts(machine, converted) & BUSTER_CHECK_LOWER_TYPE_BIT_INT) == 0)
    {
        const TypeId type = node_machine_record_type(machine, b);
        const CheckOp op = node_machine_record_op(machine, b);
        const uint8_t source_class = node_machine_class(machine, type);
        const bool plain_integer = source_class >= BUSTER_TYPED_CLASS_I8 && source_class <= BUSTER_TYPED_CLASS_U64 &&
                                   (node_machine_facts(machine, type) & BUSTER_CHECK_LOWER_TYPE_BIT_INT) == 0;
        const bool proven = plain_integer && node_machine_record_constant_kind(machine, b) == CHECK_CONSTANT_INTEGER && node_machine_record_fault(machine, b) == CHECK_FAULT_NONE &&
                            node_machine_record_category(machine, b) == CHECK_RVALUE && !node_machine_record_overloaded(machine, b) &&
                            (node_machine_record_flags(machine, b) & (BUSTER_CHECK_SIDE_EFFECT | BUSTER_CHECK_FP_ENVIRONMENT)) == 0 && op != CHECK_OP_STATEMENT_VALUE &&
                            op != CHECK_OP_INITIALIZE && op != CHECK_OP_BUILTIN_QUERY;
        uint8_t kind = binary;
        answer = proven ? check_lower_power_divisor(source_class, node_machine_record_integer(machine, b), class, &kind, right) : BUSTER_CHECK_LOWER_POWER_NONE;
    }
    return answer;
}

static bool node_machine_scalar_class(uint8_t class)
{
    return class >= BUSTER_TYPED_CLASS_I8 && class <= BUSTER_TYPED_CLASS_F64;
}

// The plan of the update at record `r`, into `update`: whether the machine takes it, as check_lower_update writes it. It
// takes a destination of a class I8 to F64 that is neither an aggregate, atomic, a _BitInt nor complex, nor a bit-field,
// a vector's element, a register variable's (a global one is its register's, check_lower_global_register_update; the
// census refuses every one) or in a segment's space, and a computation of such a class: a local's or a global's by name
// (`direct`), any other lvalue through its address, a pointer's by its pointee's size (not a variable-length array's).
static __attribute__((noinline)) bool node_machine_update_plan(const NodeMachine* machine, uint32_t r, NodeMachineUpdate* update)
{
    const TypeTable* types = machine->types;
    const CheckOp op = node_machine_record_op(machine, r);
    const uint32_t a = node_machine_record_left(machine, r);
    const uint32_t b = node_machine_record_right(machine, r);
    const bool increment = op >= CHECK_OP_PRE_INCREMENT && op <= CHECK_OP_POST_DECREMENT;
    const bool postfix = op == CHECK_OP_POST_INCREMENT || op == CHECK_OP_POST_DECREMENT;
    const bool subtract = op == CHECK_OP_PRE_DECREMENT || op == CHECK_OP_POST_DECREMENT || op == CHECK_OP_SUBTRACT_ASSIGN;
    const bool shaped = a < r && (increment ? b == UINT32_MAX : b < r);
    const uint32_t destination = shaped ? a : r;
    const TypeId stored = node_machine_record_type(machine, destination);
    const uint32_t destination_flags = node_machine_record_flags(machine, destination);
    const TypeId calculated = node_machine_record_converted(machine, r, 0);
    const TypeId right = node_machine_record_converted(machine, r, 1);
    const uint32_t stored_word = node_machine_word(machine, stored);
    const uint32_t calculated_word = node_machine_word(machine, calculated);
    const uint32_t right_word = node_machine_word(machine, right);
    const uint8_t stored_class = (uint8_t)stored_word;
    const uint8_t calculated_class = (uint8_t)calculated_word;
    const uint32_t excluded = BUSTER_CHECK_LOWER_TYPE_AGGREGATE | BUSTER_CHECK_LOWER_TYPE_ATOMIC | BUSTER_CHECK_LOWER_TYPE_BIT_INT | BUSTER_CHECK_LOWER_TYPE_COMPLEX;
    const bool pointer = ((stored_word >> 8) & BUSTER_CHECK_LOWER_TYPE_POINTER) != 0;
    const bool named = shaped && node_machine_record_op(machine, a) == CHECK_OP_VALUE;
    const uint32_t object = named ? node_machine_record_object(machine, a) : 0;
    const bool known = object != 0 && object < machine->object_count;
    const bool local = known && node_machine_local(machine, object);
    bool takes = shaped && node_machine_record_category(machine, destination) == CHECK_LVALUE && node_machine_scalar_class(stored_class) &&
                 node_machine_scalar_class(calculated_class) && (((stored_word | calculated_word) >> 8) & excluded) == 0 &&
                 (destination_flags & (BUSTER_CHECK_BIT_FIELD | BUSTER_CHECK_VECTOR_ELEMENT)) == 0 &&
                 (!named || (known && !check_input_bit(machine->declaration_bits, object - 1, BUSTER_CHECK_BITS_REGISTER)));
    // Operand 1's type, which check_lower_count reads for a shift's count, is of such a class too.
    takes = takes && (increment || pointer || (node_machine_scalar_class((uint8_t)right_word) && ((right_word >> 8) & excluded) == 0));
    takes = takes && check_lower_segment_override(types, stored) == 0;
    // A volatile destination's update (#3310): the lowering reads and stores it through its address, each with its mark;
    // but a local's by name, as any local's.
    takes = takes && !(machine->marks && check_lower_volatile(stored_class, stored) && !local);
    // A float's or a double's compound sum, where the unit's target fuses one with a product (NodeMachine.fuses): the
    // lowering's may be the fused operation's, which no plan here is.
    takes = takes && !(machine->fuses && (op == CHECK_OP_ADD_ASSIGN || op == CHECK_OP_SUBTRACT_ASSIGN) &&
                       (calculated_class == BUSTER_TYPED_CLASS_F32 || calculated_class == BUSTER_TYPED_CLASS_F64));
    const uint64_t stride = takes && pointer ? check_action_pointer_stride(types, stored) : 0;
    takes = takes && (!pointer || stride != 0);
    const uint8_t computing = check_lower_computed(calculated_class);
    uint8_t kind = increment ? (subtract ? BUSTER_TYPED_SUB : BUSTER_TYPED_ADD) : check_lower_binary(op);
    uint64_t constant = 0;
    const uint8_t answer = takes && !increment && !pointer ? node_machine_power(machine, r, computing, kind, &constant) : BUSTER_CHECK_LOWER_POWER_NONE;
    // A signed power of two's sequence (check_lower_signed_power_entries) is past an update's row
    // (BUSTER_NODE_MACHINE_ROW_MOST): the machine leaves the update to the tasks.
    takes = takes && answer != BUSTER_CHECK_LOWER_POWER_SIGNED;
    const bool power = answer == BUSTER_CHECK_LOWER_POWER_MASK;
    kind = power ? (kind == BUSTER_TYPED_DIV ? BUSTER_TYPED_SHR : BUSTER_TYPED_AND) : kind;
    constant = !increment                                    ? constant :
               calculated_class == BUSTER_TYPED_CLASS_F32 ? UINT32_C(0x3f800000) :
               calculated_class == BUSTER_TYPED_CLASS_F64 ? UINT64_C(0x3ff0000000000000) :
                                                            1;
    const uint8_t direct_store = postfix ? (local ? BUSTER_TYPED_SET_LOCAL : BUSTER_TYPED_SET_GLOBAL) : (local ? BUSTER_TYPED_STORE_LOCAL : BUSTER_TYPED_STORE_GLOBAL);
    *update = (NodeMachineUpdate){
        .destination = local ? object : known ? machine->object_symbols[object] : 0,
        .constant = constant,
        .stride = stride,
        .stored = stored,
        .calculated = calculated,
        .right = pointer ? BUSTER_TYPE_LONG : right,
        .stored_class = stored_class,
        .calculated_class = calculated_class,
        .computing = computing,
        .kind = kind,
        .get = local ? BUSTER_TYPED_LOCAL : BUSTER_TYPED_GLOBAL,
        .store = named ? direct_store : postfix ? BUSTER_TYPED_SET : BUSTER_TYPED_STORE,
        .increment = increment,
        .postfix = postfix,
        .subtract = subtract,
        .pointer = pointer,
        .power = power,
        .direct = named,
    };
    return takes;
}

// C's update at record `r`, out of its loop: its template, with its plan kept and its operands evaluated, or
// CHECK_LOWER_TEMPLATE_NONE. An update's first row follows its destination's entries: a direct one's destination isn't
// evaluated, and its first row reads it by name.
static __attribute__((noinline)) CheckLowerTemplate node_machine_classify_update(NodeMachine* machine, uint32_t r, uint32_t a, uint32_t b)
{
    CheckLowerTemplate kind = CHECK_LOWER_TEMPLATE_NONE;
    const uint32_t k = machine->update_count;
    NodeMachineUpdate* update = machine->updates + k;
    if (k < BUSTER_NODE_MACHINE_MOST / 2 && node_machine_update_plan(machine, r, update))
    {
        kind = BUSTER_NODE_MACHINE_TEMPLATE_UPDATE;
        machine->update_count = k + 1;
        if (!update->direct)
        {
            node_machine_evaluate(machine, r, a, true, 0);
        }
        if (!update->increment && !update->power)
        {
            node_machine_evaluate(machine, r, b, false, update->right);
        }
        node_machine_record_set_update(machine, r, a, k);
    }
    return kind;
}

// C's classification of record `r` in its context: its template, with its evaluated operands given their contexts and
// targets (check_lower_template_classify's rules, from the records), or CHECK_LOWER_TEMPLATE_NONE. `object` is the
// object a root INITIALIZE initializes. The refusals every operator shares and a folded constant come first, then one
// case an operator, each with its own tests alone (a record's case was a chain of tests on its facts, which C fetched for
// every record: docs/node-machine.md, "C's and X's dispatch").
static inline __attribute__((always_inline)) CheckLowerTemplate node_machine_classify(NodeMachine* machine, uint32_t r, uint32_t object, NodeMachineUse* use)
{
    const TypeTable* types = machine->types;
    const CheckOp op = node_machine_record_op(machine, r);
    const uint8_t context = node_machine_record_context(machine, r);
    const bool address = (context & BUSTER_CHECK_LOWER_TEMPLATE_ADDRESS) != 0;
    const bool discard = (context & BUSTER_CHECK_LOWER_TEMPLATE_DISCARD) != 0;
    const uint32_t a = node_machine_record_left(machine, r);
    const uint32_t b = node_machine_record_right(machine, r);
    const uint8_t facts = node_machine_record_facts(machine, r);
    const bool aggregate = (facts & BUSTER_CHECK_LOWER_TYPE_AGGREGATE) != 0;
    const bool address_value = (facts & BUSTER_CHECK_LOWER_TYPE_ADDRESS) != 0;
    const uint8_t class = node_machine_record_class(machine, r);
    const CheckCategory category = node_machine_record_category(machine, r);
    const CheckConstantKind constant_kind = node_machine_record_constant_kind(machine, r);
    const uint32_t known_object = node_machine_record_object(machine, r);
    const bool known = known_object != 0 && known_object < machine->object_count;
    const bool scalar_class = class >= BUSTER_TYPED_CLASS_I8 && class <= BUSTER_TYPED_CLASS_F64;
    // What every operator past the leaves and the address's lookups asks first (check_lower_template_classify's order):
    // a value of a scalar class and no aggregate, of which only a cast, a conversion and a unary plus need not be.
    const bool plain = scalar_class && !aggregate;
    CheckLowerTemplate kind = CHECK_LOWER_TEMPLATE_NONE;
    if (node_machine_record_overloaded(machine, r) || (facts & (BUSTER_CHECK_LOWER_TYPE_BIT_INT | BUSTER_CHECK_LOWER_TYPE_COMPLEX)) != 0 ||
        (op == CHECK_OP_CAST && (node_machine_record_conversion_flags(machine, r, 0) & BUSTER_CHECK_CONVERT_TO_UNION) != 0))
    {
    }
    else if (op == CHECK_OP_VALUE && known && check_input_bit(machine->declaration_bits, known_object - 1, BUSTER_CHECK_BITS_COMPOUND) &&
             !check_input_bit(machine->declaration_bits, known_object - 1, BUSTER_CHECK_BITS_STATIC))
    {
    }
    else if ((discard && aggregate) || (!address && category == CHECK_LVALUE && (facts & BUSTER_CHECK_LOWER_TYPE_ATOMIC) != 0))
    {
    }
    else if (machine->marks && !address && category == CHECK_LVALUE && check_lower_volatile(class, node_machine_record_type(machine, r)))
    {
        // A volatile lvalue's read (#3310), whose access the lowering's tasks mark (check_lower_access): no template of
        // the lowering's has it, and no row of X's its mark. Locals also need explicit LOADs to preserve their width
        // and discarded reads (#4281); a plain LOCAL row would let the backend fold either away.
    }
    else if (constant_kind != CHECK_CONSTANT_NONE && op != CHECK_OP_INITIALIZE && node_machine_record_fault(machine, r) == CHECK_FAULT_NONE &&
             (node_machine_record_flags(machine, r) & (BUSTER_CHECK_SIDE_EFFECT | BUSTER_CHECK_FP_ENVIRONMENT)) == 0 &&
             ((category == CHECK_RVALUE && !address) || ((address || address_value) && constant_kind == CHECK_CONSTANT_ADDRESS)))
    {
        kind = discard || node_machine_constant_takes(machine, r) ? CHECK_LOWER_TEMPLATE_CONSTANT : CHECK_LOWER_TEMPLATE_NONE;
    }
    else
    {
        switch (op)
        {
            case CHECK_OP_VALUE:
            {
                if (node_machine_record_type(machine, r) == BUSTER_TYPE_VOID)
                {
                    kind = CHECK_LOWER_TEMPLATE_VOID;
                }
                else if (address || address_value)
                {
                    kind = node_machine_address_takes(machine, known_object) ? CHECK_LOWER_TEMPLATE_ADDRESS : CHECK_LOWER_TEMPLATE_NONE;
                }
                else if (category == CHECK_LVALUE && known && plain)
                {
                    kind = node_machine_local(machine, known_object) ? CHECK_LOWER_TEMPLATE_LOCAL : CHECK_LOWER_TEMPLATE_GLOBAL;
                }
            } break;
            case CHECK_OP_CAST: case CHECK_OP_CONVERT: case CHECK_OP_POSITIVE:
            {
                // Whatever its class (a scalar's is below a vector's): its operand alone, converted to its type.
                if (class != UINT8_MAX && class < BUSTER_TYPED_CLASS_VECTOR)
                {
                    kind = CHECK_LOWER_TEMPLATE_PASS;
                    node_machine_use_one(use, a, false, node_machine_record_type(machine, r));
                }
            } break;
            case CHECK_OP_MEMBER: case CHECK_OP_ARROW:
            {
                const TypeId type_a = node_machine_record_converted(machine, r, 0);
                TypeId record = type_strip_aligned(types, op == CHECK_OP_ARROW ? type_element(types, type_a) : node_machine_record_type(machine, a));
                uint8_t record_kind = type_kind(types, record);
                if (__builtin_expect(record_kind == BUSTER_TYPE_KIND_ATOMIC, 0))
                {
                    record = type_strip_aligned(types, type_element(types, record));
                    record_kind = type_kind(types, record);
                }
                const bool bit_field = (node_machine_record_flags(machine, r) & BUSTER_CHECK_BIT_FIELD) != 0;
                const bool loads = !address && !address_value;
                if ((record_kind == BUSTER_TYPE_KIND_STRUCT || record_kind == BUSTER_TYPE_KIND_UNION) && !bit_field && node_machine_record_member_offset(machine, r) % 8 == 0 &&
                    (!loads || scalar_class))
                {
                    kind = CHECK_LOWER_TEMPLATE_MEMBER;
                    node_machine_use_one(use, a, op == CHECK_OP_MEMBER, type_a);
                }
            } break;
            case CHECK_OP_ADD: case CHECK_OP_SUBTRACT: case CHECK_OP_SUBSCRIPT:
            {
                const TypeId type_a = node_machine_record_converted(machine, r, 0);
                const TypeId type_b = node_machine_record_converted(machine, r, 1);
                const uint32_t word_a = node_machine_word(machine, type_a);
                const uint32_t word_b = node_machine_word(machine, type_b);
                const bool left_pointer = ((word_a >> 8) & BUSTER_CHECK_LOWER_TYPE_POINTER) != 0;
                const bool right_pointer = ((word_b >> 8) & BUSTER_CHECK_LOWER_TYPE_POINTER) != 0;
                const bool vector_element = (node_machine_record_flags(machine, r) & BUSTER_CHECK_VECTOR_ELEMENT) != 0;
                if (!vector_element && left_pointer && !right_pointer && check_action_pointer_stride(types, type_a) != 0 &&
                    (op != CHECK_OP_SUBSCRIPT || address || address_value || scalar_class))
                {
                    kind = CHECK_LOWER_TEMPLATE_POINTER;
                    node_machine_use_two(use, a, false, type_a, b, false, BUSTER_TYPE_LONG);
                }
                // (A float's or a double's sum has no template where the unit's target fuses one with a product: the
                // lowering's may be the fused operation's, NodeMachine.fuses.)
                else if (op != CHECK_OP_SUBSCRIPT && plain && !vector_element && !left_pointer && !right_pointer && node_machine_scalar_class((uint8_t)word_a) &&
                         node_machine_scalar_class((uint8_t)word_b) && !(machine->fuses && (class == BUSTER_TYPED_CLASS_F32 || class == BUSTER_TYPED_CLASS_F64)))
                {
                    kind = CHECK_LOWER_TEMPLATE_BINARY;
                    node_machine_use_two(use, a, false, type_a, b, false, type_b);
                }
            } break;
            case CHECK_OP_NEGATIVE: case CHECK_OP_BIT_NOT:
            {
                if (plain)
                {
                    kind = CHECK_LOWER_TEMPLATE_UNARY;
                    node_machine_use_one(use, a, false, node_machine_record_converted(machine, r, 0));
                }
            } break;
            case CHECK_OP_NOT: case CHECK_OP_CONDITION:
            {
                const TypeId type_a = node_machine_record_converted(machine, r, 0);
                const uint32_t word_a = node_machine_word(machine, type_a);
                const uint8_t operand_class = (uint8_t)word_a;
                // (A statement's condition with `&&` or `||` under its `!`s isn't here: node_machine_root branched it.)
                if (plain && ((word_a >> 8) & BUSTER_CHECK_LOWER_TYPE_AGGREGATE) == 0 && operand_class < BUSTER_TYPED_CLASS_VECTOR &&
                    operand_class != BUSTER_TYPED_CLASS_VOID)
                {
                    kind = CHECK_LOWER_TEMPLATE_TRUTH;
                    node_machine_use_one(use, a, false, type_a);
                }
            } break;
            case CHECK_OP_ASSIGN: case CHECK_OP_INITIALIZE:
            {
                const uint32_t destination_facts = a < r ? node_machine_facts(machine, node_machine_record_type(machine, a)) : 0;
                const bool bit_field = op == CHECK_OP_ASSIGN && a < r && (node_machine_record_flags(machine, a) & BUSTER_CHECK_BIT_FIELD) != 0;
                const TypeId type = node_machine_record_type(machine, r);
                const uint32_t target = op == CHECK_OP_INITIALIZE ? object :
                                        a < r && node_machine_record_op(machine, a) == CHECK_OP_VALUE ? node_machine_record_object(machine, a) : 0;
                const bool named = target != 0 && target < machine->object_count;
                // A volatile destination's store (#3310) is the tasks', which mark it; but a local's by name, their
                // STORE_LOCAL with no mark.
                const bool marked = machine->marks && op == CHECK_OP_ASSIGN && a < r && check_lower_volatile(class, node_machine_record_type(machine, a)) &&
                                    !(named && node_machine_local(machine, target));
                if (plain && (destination_facts & BUSTER_CHECK_LOWER_TYPE_ATOMIC) == 0 && !bit_field && !marked)
                {
                    if (named)
                    {
                        kind = node_machine_local(machine, target) ? CHECK_LOWER_TEMPLATE_STORE_LOCAL : CHECK_LOWER_TEMPLATE_STORE_GLOBAL;
                        node_machine_use_one(use, op == CHECK_OP_INITIALIZE ? a : b, false, type);
                    }
                    else if (op == CHECK_OP_ASSIGN)
                    {
                        kind = CHECK_LOWER_TEMPLATE_STORE;
                        node_machine_use_two(use, a, true, 0, b, false, type);
                    }
                }
            } break;
            case CHECK_OP_ADDRESS:
            {
                kind = CHECK_LOWER_TEMPLATE_PASS;
                node_machine_use_one(use, a, true, 0);
            } break;
            case CHECK_OP_SELECT:
            {
                kind = CHECK_LOWER_TEMPLATE_PASS;
                node_machine_use_one(use, a, address, 0);
            } break;
            case CHECK_OP_DEREFERENCE:
            {
                kind = aggregate || address || address_value || scalar_class ? CHECK_LOWER_TEMPLATE_DEREFERENCE : CHECK_LOWER_TEMPLATE_NONE;
                node_machine_use_one(use, a, false, node_machine_record_converted(machine, r, 0));
            } break;
            case CHECK_OP_COMMA:
            {
                if (plain)
                {
                    kind = CHECK_LOWER_TEMPLATE_PASS;
                    node_machine_use_two(use, a, false, BUSTER_TYPE_VOID, b, address, discard ? BUSTER_TYPE_VOID : node_machine_record_type(machine, r));
                }
            } break;
            case CHECK_OP_LOGICAL_AND: case CHECK_OP_LOGICAL_OR: case CHECK_OP_CONDITIONAL:
            {
                kind = address ? CHECK_LOWER_TEMPLATE_NONE : node_machine_logical(machine, r, op, class);
            } break;
            case CHECK_OP_PRE_INCREMENT: case CHECK_OP_PRE_DECREMENT: case CHECK_OP_POST_INCREMENT: case CHECK_OP_POST_DECREMENT: case CHECK_OP_ADD_ASSIGN:
            case CHECK_OP_SUBTRACT_ASSIGN: case CHECK_OP_MULTIPLY_ASSIGN: case CHECK_OP_DIVIDE_ASSIGN: case CHECK_OP_REMAINDER_ASSIGN: case CHECK_OP_SHIFT_LEFT_ASSIGN:
            case CHECK_OP_SHIFT_RIGHT_ASSIGN: case CHECK_OP_BIT_AND_ASSIGN: case CHECK_OP_BIT_OR_ASSIGN: case CHECK_OP_BIT_XOR_ASSIGN:
            {
                kind = plain && !address ? node_machine_classify_update(machine, r, a, b) : CHECK_LOWER_TEMPLATE_NONE;
            } break;
            default:
            {
                // The other binary operators (check_lower_binary's, short of the updates'), unless a division or a remainder
                // is by a power of two, which node_machine_power, out of line, is asked for alone.
                const uint8_t binary = check_lower_binary(op);
                if (plain && binary != BUSTER_TYPED_NONE && op < CHECK_OP_PRE_INCREMENT)
                {
                    const TypeId type_a = node_machine_record_converted(machine, r, 0);
                    const TypeId type_b = node_machine_record_converted(machine, r, 1);
                    const uint32_t word_a = node_machine_word(machine, type_a);
                    uint64_t power_right = 0;
                    const bool power = (binary == BUSTER_TYPED_DIV || binary == BUSTER_TYPED_MOD) &&
                                       node_machine_power(machine, r, class, binary, &power_right) != BUSTER_CHECK_LOWER_POWER_NONE;
                    if (node_machine_scalar_class((uint8_t)word_a) && node_machine_scalar_class(node_machine_class(machine, type_b)) &&
                        ((word_a >> 8) & BUSTER_CHECK_LOWER_TYPE_AGGREGATE) == 0 && !power)
                    {
                        kind = CHECK_LOWER_TEMPLATE_BINARY;
                        node_machine_use_two(use, a, false, type_a, b, false, type_b);
                    }
                }
            } break;
        }
    }
    return kind;
}

// C's classification of call record `r`: the lowering's plain call (check_lower_call_body's `plain`: a result of a plain
// scalar or void, parameters and arguments of plain scalars, none a transparent union's), evaluated for its value. Its
// callee is then evaluated for its value, without a conversion, where the call is through a pointer, and each argument to
// its conversion's type, as the call's tasks push them. BUSTER_NODE_MACHINE_TEMPLATE_CALL, or CHECK_LOWER_TEMPLATE_NONE
// for any other call: a struct's, a union's, a long double's, a 128-bit integer's, a half-precision or an atomic value's
// argument, parameter or result, which the lowering passes otherwise.
static inline __attribute__((always_inline)) CheckLowerTemplate node_machine_classify_call(NodeMachine* machine, uint32_t r)
{
    const TypeTable* types = machine->types;
    const uint32_t a = node_machine_record_left(machine, r);
    const TypeId function = node_machine_callee_function(machine, a);
    const uint32_t count = node_machine_record_argument_count(machine, r);
    bool plain = (node_machine_record_context(machine, r) & BUSTER_CHECK_LOWER_TEMPLATE_ADDRESS) == 0 && function != 0 &&
                 check_lower_plain_scalar(node_machine_word(machine, node_machine_record_type(machine, r)), true);
    uint32_t parameters = 0;
    const TypeId* parameter_types = plain ? type_parameters(types, function, &parameters) : NULL;
    for (uint32_t i = 0; plain && i < parameters; i += 1)
    {
        plain = check_lower_plain_scalar(node_machine_word(machine, parameter_types[i]), false);
    }
    for (uint32_t i = 0; plain && i < count; i += 1)
    {
        plain = check_lower_plain_scalar(node_machine_word(machine, node_machine_record_argument_converted(machine, r, i)), false) &&
                (node_machine_record_argument_conversion_flags(machine, r, i) & BUSTER_CHECK_CONVERT_TRANSPARENT_UNION) == 0;
    }
    if (plain && node_machine_direct_callee(machine, a) == 0)
    {
        node_machine_evaluate(machine, r, a, false, 0);
    }
    for (uint32_t i = 0; plain && i < count; i += 1)
    {
        node_machine_evaluate(machine, r, node_machine_record_argument(machine, r, i), false, node_machine_record_argument_converted(machine, r, i));
    }
    return plain ? BUSTER_NODE_MACHINE_TEMPLATE_CALL : CHECK_LOWER_TEMPLATE_NONE;
}

// The labels' numbers (NodeMachine.label_bases), each labeled record's first, in the order the tasks number them: the
// order they pop the records, a preorder from the root with each record's operands in the order of their entries, which
// is the records' (X's postorder). A labeled record's first label is the count of the labels of the labeled records
// before it in that order (two a value's, one a branched operator's own, node_machine_record_labels): those that are
// its ancestors (whose subtree, from its first record to it, holds it) and those before its subtree's first record (to
// its left). A subtree's first record is its least (node_machine_record_lowest, T's, a call's arguments included). Only
// an expression with labels runs it, and it reads the labeled records alone (C listed them in `stack`, their subtrees'
// first records after them): a walk of every record cost C 125 cycles a new taken node on sqlite3.c on the 9700X, three
// times its average, by its branches. Scalar: an expression has a few, and their order is the tree's.
static __attribute__((noinline)) void node_machine_number_labels(NodeMachine* machine)
{
    const uint32_t labeled = machine->labeled_count;
    uint32_t* records = machine->stack;
    uint32_t* firsts = machine->stack + labeled;
    for (uint32_t i = 0; i < labeled; i += 1)
    {
        firsts[i] = node_machine_record_lowest(machine, records[i]);
    }
    for (uint32_t i = 0; i < labeled; i += 1)
    {
        const uint32_t r = records[i];
        uint32_t base = 0;
        for (uint32_t j = 0; j < labeled; j += 1)
        {
            const uint32_t other = records[j];
            const bool before = (other > r && firsts[j] <= r) || other < firsts[i];
            base += before ? node_machine_record_labels(machine, other) : 0;
        }
        node_machine_record_set_label_base(machine, r, base);
    }
}

// The root's start, C's and the one sweep's (node_machine_lower): evaluated in `context`, its control's sense aside, and
// converted to `target`, below no call. A statement's CONDITION that is branches (node_machine_branch_condition, #2883)
// is branched to its control's own label, where its truth is the control's sense
// (BUSTER_NODE_MACHINE_ROOT_BRANCH_TRUE): the control's branch is then the condition's operands'.
static inline __attribute__((always_inline)) void node_machine_root(NodeMachine* machine, uint32_t root, uint8_t context, TypeId target)
{
    node_machine_record_set_evaluated(machine, root);
    node_machine_record_set_context(machine, root, context & (uint8_t)~BUSTER_NODE_MACHINE_ROOT_BRANCH_TRUE);
    node_machine_record_set_target(machine, root, target);
    node_machine_record_set_call_depth(machine, root, 0);
    if (node_machine_record_op(machine, root) == CHECK_OP_CONDITION && node_machine_branch_condition(machine, root))
    {
        node_machine_record_set_branch(machine, root, BUSTER_NODE_MACHINE_NO_OWNER, (context & BUSTER_NODE_MACHINE_ROOT_BRANCH_TRUE) != 0, true);
    }
}

// C: every evaluated record's template and its operands' contexts and targets, down from the root, which its consumer
// evaluates with `context` and converts to `target`; `object` is what a root INITIALIZE initializes. Then the labels'
// numbers, where a record numbers any.
static NodeMachineRefusal node_machine_contexts(NodeMachine* machine, uint8_t context, TypeId target, uint32_t object)
{
    NodeMachineRefusal refusal = NODE_MACHINE_TAKEN;
    const uint32_t count = machine->count;
    node_machine_records_set_unevaluated(machine, count);
    machine->label_count = 0;
    machine->labeled_count = 0;
    machine->update_count = 0;
    const uint32_t root = count - 1;
    node_machine_root(machine, root, context, target);
    uint32_t r = count;
    uint32_t stopped = root;
    while (refusal == NODE_MACHINE_TAKEN && r != 0)
    {
        r -= 1;
        const uint8_t state = node_machine_record_state(machine, r);
        if ((state & BUSTER_NODE_MACHINE_EVALUATED) != 0)
        {
            // A common case's operands are evaluated here, in one place, below the record's calls; the rarer cases evaluate
            // their own (node_machine_evaluate).
            NodeMachineUse use = {
                .count = 0,
            };
            const CheckLowerTemplate kind = __builtin_expect((state & BUSTER_NODE_MACHINE_BRANCHED) != 0, 0) ? node_machine_classify_branches(machine, r) :
                                            node_machine_record_op(machine, r) == CHECK_OP_CALL ? node_machine_classify_call(machine, r) :
                                                                                                   node_machine_classify(machine, r, r == root ? object : 0, &use);
            node_machine_record_set_template(machine, r, kind);
            refusal = kind == CHECK_LOWER_TEMPLATE_NONE ? NODE_MACHINE_REFUSED_TEMPLATE : NODE_MACHINE_TAKEN;
            stopped = r;
            if (use.count != 0)
            {
                const uint32_t depth = node_machine_record_call_depth(machine, r);
                node_machine_evaluate_at(machine, use.children[0], use.addresses[0], use.targets[0], depth);
                if (use.count == 2)
                {
                    node_machine_evaluate_at(machine, use.children[1], use.addresses[1], use.targets[1], depth);
                }
            }
        }
    }
    machine->stopped = stopped;
    if (__builtin_expect(refusal == NODE_MACHINE_TAKEN && machine->label_count != 0, 0))
    {
        node_machine_number_labels(machine);
    }
    return refusal;
}

#endif
