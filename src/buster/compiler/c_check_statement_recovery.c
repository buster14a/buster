// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Whether a rejected statement remains a subject for its attributes (#1844). The caller marks failed expression
// tokens: bit 0 means no expression survived parsing, bit 1 a builtin function used without a call, and bit 2 a cast
// whose resolved target is void. A return or void cast can recover a builtin placeholder while an expression statement
// cannot. Cast and subscript type failures belong on their closing expression nodes; operators whose type errors
// retain a recovery expression must not be marked as parser failures. The reduction adds bit 3, an operator clang 23's
// ParseRHSOfBinaryExpression kept as a RecoveryExpr of its left operand because its right operand failed, and bit 4, an
// operator whose first leaf (the cast expression the parser read first) failed. Bit 5 marks a call the type
// checker itself rebuilt as a recovery expression.
//
// This is an iterative reduction of the parser tree, paid only by rejected units with statement diagnostics. It
// models statement survival, not control-flow reachability: both if branches count even for a constant condition.

enum { CHECK_STATEMENT_CALL_IGNORED = 1u, CHECK_STATEMENT_CALL_RECOVERED = 2u, CHECK_STATEMENT_CALL_ARGUMENT = 4u,
       CHECK_STATEMENT_DEPENDENT = 8u };
enum { CHECK_STATEMENT_CALL_ERROR = 32u };

static bool check_input_recovery_subscript(CheckInputReader* reader, uint32_t open, uint32_t close);

// A local recovery hides a call. A discarded ancestor outside this attribute's subject does not change the
// attribute's check, which ran while that statement was parsed, for example inside a discarded statement expression.
static bool check_input_statement_call_recovered(const Parser* parser, const uint8_t* calls, const uint32_t* ignored_by,
                                                  uint32_t open, uint32_t first, uint32_t end)
{
    const uint32_t owner = ignored_by[open];
    const uint32_t close = parser->tree.parents[open];
    return (owner >= first && owner < end) ||
           (parser->tree.roles[open] == PARSE_ROLE_OPEN_CALL && close >= first && close < end &&
            (calls[close] & CHECK_STATEMENT_CALL_RECOVERED) != 0);
}

static bool check_input_statement_recovery(const Parser* parser, const uint8_t* failures, uint8_t* dropped, uint8_t* calls,
                                           uint32_t* ignored_by, CheckInputReader* subscript_reader, Arena* scratch)
{
    enum { STATE_FAILED = 1u, STATE_RECOVERED = 8u, STATE_LEADING = 16u };
    const uint32_t count = parser->tokens.count;
    const uint64_t slots = (uint64_t)count + 1;
    const uint64_t mark = scratch->length;
    const bool ready = parser->postorder != NULL && parser->ends != NULL && parser->first_children != NULL && parser->next_siblings != NULL;
    uint32_t* columns = !ready && count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, 5 * slots) : NULL;
    uint8_t* state = count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, slots) : NULL;
    const bool valid = count == 0 || (state != NULL && (ready || columns != NULL));
    if (count != 0)
    {
        memset(dropped, 0, count);
        if (calls != NULL)
        {
            memset(calls, 0, count);
        }
        if (ignored_by != NULL)
        {
            memset(ignored_by, 0xff, (uint64_t)count * sizeof(*ignored_by));
        }
    }
    if (valid && count != 0)
    {
        const uint32_t* postorder = ready ? parser->postorder : columns;
        const uint32_t* children = ready ? parser->first_children : columns + 3 * slots;
        const uint32_t* siblings = ready ? parser->next_siblings : columns + 4 * slots;
        if (!ready)
        {
            parse_tree_columns(parser->tree.parents, count, columns, columns + slots, columns + 2 * slots,
                               columns + 3 * slots, columns + 4 * slots, NULL);
        }
        memset(state, 0, slots);
        for (uint32_t position = 0; position < count; position += 1)
        {
            const uint32_t token = postorder[position];
            const uint8_t role = parser->tree.roles[token];
            const uint8_t kind = parser->tokens.kinds[token];
            uint8_t before = 0;
            uint8_t after = 0;
            bool dependent = false;
            uint32_t last = BUSTER_PARSE_NONE;
            uint32_t usable = 0;
            bool declaration = false;
            for (uint32_t child = children[token]; child < count; child = siblings[child])
            {
                before |= child < token ? state[child] : 0;
                after |= child > token ? state[child] : 0;
                dependent |= subscript_reader != NULL && (calls[child] & CHECK_STATEMENT_DEPENDENT) != 0;
                const uint8_t child_role = parser->tree.roles[child];
                declaration |= child_role == PARSE_ROLE_SPECIFIER;
                if (child_role != PARSE_ROLE_OPEN_BLOCK && child_role != PARSE_ROLE_OPEN_BODY)
                {
                    last = child;
                    usable += state[child] == 0;
                }
            }
            // A recovered void cast survives its statement but remains void through parentheses and another cast.
            // A non-void cast or subscript cannot consume that result; ordinary operators perform their own recovery.
            const bool void_chain = role == PARSE_ROLE_CLOSE_CAST || role == PARSE_ROLE_CLOSE_SUBSCRIPT || role == PARSE_ROLE_CLOSE_GROUP ||
                                    (role == PARSE_ROLE_PREFIX && kind == PARSE_KIND_EXTENSION);
            // A kept RecoveryExpr fails as any operand but an operator's right one: under a unary operator, in
            // parentheses, a cast, a member, a subscript. A statement keeps it whole.
            const uint8_t kept = (failures[token] & 3u) | ((before | after) & (void_chain ? 7u : 3u));
            uint8_t result = kept | (((before | after) & STATE_RECOVERED) != 0 ? STATE_FAILED : 0u);
            bool statement = false;
            const bool comma = role == PARSE_ROLE_COMMA ||
                               (subscript_reader != NULL && role == PARSE_ROLE_SEPARATOR && subscript_reader->expression_commas[token]);
            if ((role >= PARSE_ROLE_MULTIPLICATIVE && role <= PARSE_ROLE_ASSIGN) || comma || role == PARSE_ROLE_CLOSE_TERNARY)
            {
                // clang's ParseRHSOfBinaryExpression keeps an operator whose right operand failed as a RecoveryExpr of
                // its left operand, which fails in turn as a left operand; a right operand whose own operators failed
                // from their first leaf (`x + undeclared * 2`) fails the operator, and a failed left operand (or a
                // conditional's condition or middle operand, also before ':') has no recovery. A kept RecoveryExpr is
                // a right operand like any other. Type errors of completed operators retain a recovery expression and
                // do not arrive in failures.
                uint32_t first = BUSTER_PARSE_NONE;
                uint32_t right = BUSTER_PARSE_NONE;
                for (uint32_t child = children[token]; child < count; child = siblings[child])
                {
                    const bool opener = parse_role_rules[parser->tree.roles[child]] == PARSE_RULE_OPENER;
                    first = child < token && !opener && first >= count ? child : first;
                    right = child > token && right >= count ? child : right;
                }
                const uint8_t right_role = right < count ? parser->tree.roles[right] : PARSE_ROLE_NONE;
                const bool right_operator = (right_role >= PARSE_ROLE_MULTIPLICATIVE && right_role <= PARSE_ROLE_ASSIGN) || right_role == PARSE_ROLE_COMMA ||
                                            right_role == PARSE_ROLE_CLOSE_TERNARY;
                const uint8_t first_role = first < count ? parser->tree.roles[first] : PARSE_ROLE_NONE;
                const bool first_operator = (first_role >= PARSE_ROLE_MULTIPLICATIVE && first_role <= PARSE_ROLE_ASSIGN) || first_role == PARSE_ROLE_COMMA ||
                                            first_role == PARSE_ROLE_CLOSE_TERNARY;
                const bool left_failed = (failures[token] & 1u) != 0 || (before & (STATE_FAILED | STATE_RECOVERED)) != 0;
                const bool right_failed = (after & STATE_FAILED) != 0;
                const bool right_leading = right_operator && right < count && (state[right] & STATE_LEADING) != 0;
                const bool leading = first < count && (first_operator ? (state[first] & STATE_LEADING) != 0 : (state[first] & STATE_FAILED) != 0);
                const bool failed = left_failed || (right_failed && right_leading);
                result = failed ? (uint8_t)(STATE_FAILED | (leading ? STATE_LEADING : 0u)) : right_failed ? STATE_RECOVERED : 0u;
                if (calls != NULL && !failed && right_failed && right < count)
                {
                    // The RecoveryExpr leaves its right operand out, with its calls.
                    calls[right] |= CHECK_STATEMENT_CALL_IGNORED;
                    if (ignored_by != NULL)
                    {
                        ignored_by[right] = token;
                    }
                }
                dependent = comma && right < count && subscript_reader != NULL ?
                            (calls[right] & CHECK_STATEMENT_DEPENDENT) != 0 : dependent;
                // Comparisons and binary logical operators already have an integer result even on this operand.
                dependent &= role != PARSE_ROLE_RELATIONAL && role != PARSE_ROLE_EQUALITY &&
                             role != PARSE_ROLE_LOGICAL_AND && role != PARSE_ROLE_LOGICAL_OR;
            }
            else if (role == PARSE_ROLE_CLOSE_CALL)
            {
                // Argument parsing and call type errors retain a call-shaped recovery expression if its callee
                // survived. A failed callee cannot be recovered that way.
                uint32_t open = BUSTER_PARSE_NONE;
                for (uint32_t child = children[token]; child < count; child = siblings[child])
                {
                    open = parser->tree.roles[child] == PARSE_ROLE_OPEN_CALL ? child : open;
                }
                uint8_t callee = 0;
                for (uint32_t child = children[token]; child < open && child < count; child = siblings[child])
                {
                    callee |= state[child];
                }
                if (calls != NULL)
                {
                    uint8_t arguments = 0;
                    for (uint32_t child = children[token]; child < count; child = siblings[child])
                    {
                        if (child > open)
                        {
                            arguments |= state[child];
                            calls[child] |= CHECK_STATEMENT_CALL_ARGUMENT;
                        }
                    }
                    // A parsed callee with failed arguments retains a RecoveryExpr. Its usable arguments remain
                    // children, so their calls still count; an enclosing call can consume that recovery expression.
                    calls[token] |= arguments != 0 || (failures[token] & CHECK_STATEMENT_CALL_ERROR) != 0 ? CHECK_STATEMENT_CALL_RECOVERED : 0;
                    dependent |= arguments != 0;
                }
                result = (uint8_t)(((failures[token] | callee) & 1u) != 0);
            }
            else if (role == PARSE_ROLE_PREFIX || role == PARSE_ROLE_POSTFIX || role == PARSE_ROLE_MEMBER_OPERATOR)
            {
                // Ordinary unary and member operations recover their own type errors, but not a failed operand.
                // __extension__ leaves its operand unchanged; sizeof's operand checks do not have that recovery.
                result = kind == PARSE_KIND_EXTENSION ? result : kind == PARSE_KIND_SIZEOF ? (uint8_t)(result != 0) : (uint8_t)((result & 1u) != 0);
                dependent &= kind != PARSE_KIND_SIZEOF;
            }
            else if (role == PARSE_ROLE_CLOSE_CAST)
            {
                const bool accepts_builtin = (failures[token] & 4u) != 0 && (result & 1u) == 0;
                result = accepts_builtin ? (uint8_t)(result != 0 ? 4u : 0u) : (uint8_t)(result != 0);
                dependent = dependent && !check_action_is_integer(subscript_reader->types, subscript_reader->query_types[token]);
            }
            else if (role == PARSE_ROLE_CLOSE_SUBSCRIPT || role == PARSE_ROLE_CLOSE_SIZEOF || role == PARSE_ROLE_CLOSE_KEYWORD)
            {
                result = (uint8_t)(result != 0);
                dependent &= role != PARSE_ROLE_CLOSE_SIZEOF;
                if (subscript_reader != NULL && role == PARSE_ROLE_CLOSE_SUBSCRIPT && dependent && result == 0)
                {
                    uint32_t open = BUSTER_PARSE_NONE;
                    bool base_dependent = false;
                    bool index_dependent = false;
                    for (uint32_t child = children[token]; child < count; child = siblings[child])
                    {
                        const bool argument = (calls[child] & CHECK_STATEMENT_DEPENDENT) != 0;
                        base_dependent |= argument && child < open;
                        index_dependent |= argument && child > open;
                        open = parser->tree.roles[child] == PARSE_ROLE_OPEN_SUBSCRIPT ? child : open;
                    }
                    result = (uint8_t)(base_dependent && !index_dependent && open < token &&
                                       check_input_recovery_subscript(subscript_reader, open, token));
                }
            }
            else if (role == PARSE_ROLE_RETURN && kind == PARSE_KIND_RETURN)
            {
                // Return-result initialization can retain a builtin placeholder's failed conversion. An expression
                // that the parser could not form, unlike that conversion, discards the return statement; a kept
                // RecoveryExpr doesn't.
                result = kept & 1u;
            }
            else if (role == PARSE_ROLE_RETURN)
            {
                // A computed goto's target, which a kept RecoveryExpr is too.
                result = kept;
            }
            else if (role == PARSE_ROLE_TERMINATOR)
            {
                statement = true;
                result = declaration ? 0 : (uint8_t)(kept != 0);
            }
            else if (role == PARSE_ROLE_CLOSE_CONDITION || role == PARSE_ROLE_CLOSE_FOR)
            {
                // Balanced if/while/switch conditions have their own recovery. C's for condition instead remains
                // invalid, unlike its init and increment. An if keeps either surviving branch and replaces an
                // invalid one by null.
                statement = true;
                uint8_t keyword = PARSE_KIND_END;
                uint32_t body = BUSTER_PARSE_NONE;
                uint32_t otherwise = BUSTER_PARSE_NONE;
                uint32_t separators = 0;
                bool condition_dropped = false;
                for (uint32_t child = children[token]; child < count; child = siblings[child])
                {
                    if (child < token && parser->tree.roles[child] == PARSE_ROLE_LEAF_RIGHT)
                    {
                        keyword = parser->tokens.kinds[child];
                    }
                    if (child < token && role == PARSE_ROLE_CLOSE_FOR && parser->tree.roles[child] == PARSE_ROLE_TERMINATOR)
                    {
                        separators += 1;
                        condition_dropped |= separators == 2 && state[child] != 0;
                    }
                    if (child > token)
                    {
                        otherwise = parser->tree.roles[child] == PARSE_ROLE_ELSE ? child : otherwise;
                        body = parser->tree.roles[child] != PARSE_ROLE_ELSE && body == BUSTER_PARSE_NONE ? child : body;
                    }
                }
                const bool body_dropped = body < count && state[body] != 0;
                result = (uint8_t)(condition_dropped || (body_dropped && (keyword != PARSE_KIND_IF || otherwise >= count || state[otherwise] != 0)));
            }
            else if (role == PARSE_ROLE_DO || role == PARSE_ROLE_ELSE)
            {
                statement = true;
                result = (uint8_t)(after != 0);
            }
            else if (role == PARSE_ROLE_LABEL || role == PARSE_ROLE_CLOSE_CASE)
            {
                // A label remains when its invalid substatement is replaced by null. A failed case expression drops
                // that label alone, leaving its underlying statement as the attributed subject.
                statement = true;
                result = role == PARSE_ROLE_CLOSE_CASE && before != 0 ? (uint8_t)(after != 0) : 0;
            }
            else if (role == PARSE_ROLE_CLOSE_BLOCK || role == PARSE_ROLE_CLOSE_BODY)
            {
                statement = true;
                const uint32_t parent = parser->tree.parents[token];
                const bool expression = role == PARSE_ROLE_CLOSE_BLOCK && parent < count && parser->tree.roles[parent] == PARSE_ROLE_CLOSE_GROUP;
                // Ordinary compounds retain their usable children. A GNU statement expression must not accidentally
                // take an earlier child's value when its last statement failed; with no usable child it is void.
                result = (uint8_t)(expression && last < count && state[last] != 0 && usable != 0);
            }
            else if (role == PARSE_ROLE_CLOSE_ATTRIBUTE || role == PARSE_ROLE_CLOSE_ATTRIBUTE_SPECIFIER || role == PARSE_ROLE_CLOSE_ATTRIBUTE_LEFT ||
                     role == PARSE_ROLE_CLOSE_ATTRIBUTE_RIGHT || role == PARSE_ROLE_CLOSE_ATTRIBUTE_LIST)
            {
                // Prefix attributes can own the following expression in the parser tree. Their arguments do not
                // decide whether that subject survived, but that expression's failures still reach its statement.
                result = after;
            }
            state[token] = result;
            dropped[token] = statement ? (uint8_t)(result != 0) : 0;
            if (calls != NULL && statement && result != 0)
            {
                calls[token] |= CHECK_STATEMENT_CALL_IGNORED;
                if (ignored_by != NULL)
                {
                    ignored_by[token] = token;
                }
            }
            if (subscript_reader != NULL && dependent && result == 0 && !statement)
            {
                calls[token] |= CHECK_STATEMENT_DEPENDENT;
            }
        }
        // Flatten argument separators without treating their valid siblings as failed. Only a parser-invalid whole
        // argument disappears from a recovery call; a bare builtin's retained placeholder can still have children.
        // Parents precede children in reverse postorder, so discarded arguments and statements mask descendants once.
        for (uint32_t position = calls != NULL ? count : 0; position-- > 0;)
        {
            const uint32_t token = postorder[position];
            const bool argument = (calls[token] & CHECK_STATEMENT_CALL_ARGUMENT) != 0;
            const bool separator = parser->tree.roles[token] == PARSE_ROLE_SEPARATOR;
            const bool failed_argument = argument && !separator && (state[token] & (STATE_FAILED | STATE_RECOVERED)) != 0;
            calls[token] |= failed_argument ? CHECK_STATEMENT_CALL_IGNORED : 0;
            if (ignored_by != NULL && failed_argument)
            {
                ignored_by[token] = token;
            }
            const uint8_t inherit = (calls[token] & CHECK_STATEMENT_CALL_IGNORED) | (argument && separator ? CHECK_STATEMENT_CALL_ARGUMENT : 0);
            for (uint32_t child = children[token]; inherit != 0 && child < count; child = siblings[child])
            {
                calls[child] |= inherit;
                if (ignored_by != NULL && ignored_by[child] >= count)
                {
                    ignored_by[child] = ignored_by[token];
                }
            }
            calls[token] &= CHECK_STATEMENT_CALL_IGNORED | CHECK_STATEMENT_CALL_RECOVERED;
        }
    }
    arena_pop_to(scratch, mark);
    return valid;
}

static bool check_input_statement_discarded(const Parser* parser, const uint8_t* failures, uint8_t* dropped, Arena* scratch)
{
    return check_input_statement_recovery(parser, failures, dropped, NULL, NULL, NULL, scratch);
}
