// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Compact #embed list items share the initializer's subobject cursor. A character-array run is one borrowed byte
// part, independently of resource length; brace elision splits runs only at aggregate boundaries. The preprocessor
// has already applied limit, offset and the optional token sequences. No terminator or implicit separator is added.
// Any other scalar element (an int, a long, a float, a struct's member: #4374) takes one byte at a time, as the integer
// constant C23 makes it, through the ordinary scalar initialization with the list item's node standing for that byte
// (check_init_constant_value). Its part keeps the converted constant and no source expression, which would be the
// resource's first byte.

static bool check_init_embed(CheckInitWalker* walker, const uint8_t* bytes, uint32_t length, uint32_t token, uint32_t stop, uint32_t node)
{
    uint32_t consumed = 0;
    bool excess = false;
    if (walker->repeat != NULL)
    {
        // A GNU range repeats only the first generated scalar, not the resource's entire comma-separated sequence.
        check_init_fail(walker, CHECK_INIT_UNSUPPORTED, token);
    }
    while (consumed < length && walker->result->status == CHECK_INIT_OK)
    {
        CheckInitFrame* frame = walker->frames + walker->depth - 1;
        CheckInitSelection selected = { 0 };
        if (!check_init_select(walker, frame, &selected))
        {
            if (frame->braced && walker->ignore_excess)
            {
                check_init_warning(walker, token, frame->type, false);
                consumed = length;
                excess = true;
            }
            else
            {
                check_init_fail(walker, CHECK_INIT_INVALID, token);
            }
        }
        else if (!check_init_storage(walker, &selected))
        {
            check_init_fail(walker, CHECK_INIT_INVALID, token);
        }
        else if (check_init_aggregate(walker->types, selected.type))
        {
            check_init_used(walker, frame, token, true);
            if (frame->wrapper)
            {
                check_init_fail(walker, CHECK_INIT_INVALID, token);
            }
            else
            {
                check_init_push(walker, &selected, false, token);
            }
        }
        else
        {
            const TypeId element = type_unqualified(type_strip_aligned(walker->types, selected.type));
            const TypeId array = type_strip_aligned(walker->types, frame->type);
            const uint8_t kind = type_kind(walker->types, array);
            const bool contiguous = !frame->wrapper && (kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY);
            uint64_t count = contiguous ? length - consumed : 1;
            if (contiguous && kind == BUSTER_TYPE_KIND_ARRAY)
            {
                const uint64_t available = walker->types->types.extent[type_index(array)] - frame->next;
                count = count < available ? count : available;
            }
            // Raw resource bytes represent conversions to char, signed char and unsigned char on this target. Other
            // scalar types and volatile stores convert element by element. A bit-field's truncation is refused: clang
            // warns it (-Wbitfield-constant-conversion) at the element, which no source expression carries here. An
            // inferring walk (an incomplete array's extent) has no nodes and only counts the elements.
            const bool raw = check_init_character(element) && type_size(walker->types, selected.type) == 1 && selected.width == 0 &&
                             (type_qualifiers(selected.type) & BUSTER_TYPE_VOLATILE) == 0;
            if (!raw && (selected.width != 0 || (!walker->infer && node == BUSTER_CHECK_NONE)))
            {
                check_init_fail(walker, CHECK_INIT_UNSUPPORTED, token);
            }
            else if (!raw)
            {
                const uint32_t first = walker->result->count;
                walker->embed_active = true;
                walker->embed_byte = bytes[consumed];
                walker->embed_node = node;
                check_init_used(walker, frame, token, true);
                check_init_value(walker, &selected, token, stop, node, NULL);
                walker->embed_active = false;
                for (uint32_t p = first; p < walker->result->count; p += 1)
                {
                    walker->result->parts[p].node = BUSTER_CHECK_NONE;
                }
                check_init_advance(walker);
                consumed += 1;
            }
            else if (count == 0 || count - 1 > UINT64_MAX - frame->next || count > (UINT64_MAX - selected.offset) / 8)
            {
                check_init_fail(walker, CHECK_INIT_RESOURCE, token);
            }
            else
            {
                const CheckInitPart part = {
                    .kind = CHECK_INIT_BYTES,
                    .type = selected.type,
                    .node = BUSTER_CHECK_NONE,
                    .token = token,
                    .bit_offset = selected.offset,
                    .bytes = bytes + consumed,
                    .byte_count = count,
                };
                check_init_used(walker, frame, token, true);
                check_init_append(walker, &part);
                frame->next += count - 1;
                check_init_used(walker, frame, token, false);
                check_init_advance(walker);
                consumed += (uint32_t)count;
            }
        }
    }
    return excess;
}
