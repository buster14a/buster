// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Four direct Swift components touch at most eight eightbytes, even in a
// sparse object. Index only occupied cells. An overlapping alternative that
// changes a byte's LLVM scalar type or position makes that byte opaque.
enum
{
    CHECK_SWIFT_OPAQUE = 1,
    CHECK_SWIFT_HALF, CHECK_SWIFT_BFLOAT, CHECK_SWIFT_FLOAT, CHECK_SWIFT_DOUBLE,
    CHECK_SWIFT_QUAD, CHECK_SWIFT_EXTENDED, CHECK_SWIFT_I128, CHECK_SWIFT_VECTOR = 16,
};

typedef struct CheckSwiftCell CheckSwiftCell;
struct CheckSwiftCell
{
    uint32_t offset;
    uint16_t bytes[8], lanes[8];
    uint8_t vector_bytes;
};
typedef struct CheckSwiftStorage CheckSwiftStorage;
struct CheckSwiftStorage { CheckSwiftCell cells[8]; uint32_t count; };

static uint32_t check_swift_scalar(const TypeTable* types, TypeId type)
{
    return type == BUSTER_TYPE_FLOAT16 || type == BUSTER_TYPE_HALF ? CHECK_SWIFT_HALF :
           type == BUSTER_TYPE_BF16 ? CHECK_SWIFT_BFLOAT : type == BUSTER_TYPE_FLOAT ? CHECK_SWIFT_FLOAT :
           type == BUSTER_TYPE_DOUBLE ? CHECK_SWIFT_DOUBLE : type == BUSTER_TYPE_FLOAT128 ? CHECK_SWIFT_QUAD :
           type == BUSTER_TYPE_LONG_DOUBLE ? CHECK_SWIFT_EXTENDED : type == BUSTER_TYPE_INT128 || type == BUSTER_TYPE_UINT128 ? CHECK_SWIFT_I128 :
           check_lower_swift_scalar(types, type) ? CHECK_SWIFT_OPAQUE : 0;
}

static uint32_t check_swift_value_bytes(uint32_t scalar)
{
    static const uint8_t bytes[] = { 0, 0, 2, 2, 4, 8, 16, 10, 16 };
    return scalar >= CHECK_SWIFT_VECTOR ? (scalar - CHECK_SWIFT_VECTOR) / 16 + 1 : bytes[scalar];
}

static uint32_t check_swift_pow2(uint32_t bytes)
{
    return bytes <= 1 ? 1u : 1u << (32u - (uint32_t)__builtin_clz(bytes - 1));
}

static uint32_t check_swift_cell(const CheckSwiftStorage* storage, uint32_t offset)
{
    uint32_t cell = 0;
    while (cell < storage->count && storage->cells[cell].offset < (offset & ~7u))
    {
        cell += 1;
    }
    return cell;
}

static uint16_t check_swift_byte(const CheckSwiftStorage* storage, uint32_t offset)
{
    const uint32_t c = check_swift_cell(storage, offset);
    return c < storage->count && storage->cells[c].offset == (offset & ~7u) ? storage->cells[c].bytes[offset & 7u] : 0;
}

static void check_swift_mark(CheckSwiftStorage* storage, uint32_t start, uint32_t bytes, uint32_t scalar)
{
    for (uint32_t j = 0; j < bytes && storage->count <= BUSTER_ARRAY_LENGTH(storage->cells); j += 1)
    {
        const uint32_t at = start + j;
        const uint32_t c = check_swift_cell(storage, at);
        if (c == storage->count || storage->cells[c].offset != (at & ~7u))
        {
            if (storage->count == BUSTER_ARRAY_LENGTH(storage->cells))
            {
                storage->count += 1;
                return;
            }
            memmove(storage->cells + c + 1, storage->cells + c, (storage->count - c) * sizeof(CheckSwiftCell));
            storage->cells[c] = (CheckSwiftCell){ .offset = at & ~7u };
            storage->count += 1;
        }
        CheckSwiftCell* cell = &storage->cells[c];
        uint16_t* byte = cell->bytes + (at & 7u);
        const uint16_t tag = scalar == CHECK_SWIFT_OPAQUE ? CHECK_SWIFT_OPAQUE : (uint16_t)((scalar << 4) | j);
        *byte = *byte == 0 || *byte == tag ? tag : CHECK_SWIFT_OPAQUE;
        uint16_t lane = tag;
        if (scalar >= CHECK_SWIFT_VECTOR)
        {
            const uint32_t element = (scalar - CHECK_SWIFT_VECTOR) & 15u;
            const uint32_t element_type = element > 5 ? element - 5 : CHECK_SWIFT_OPAQUE;
            lane = element_type == CHECK_SWIFT_OPAQUE ? CHECK_SWIFT_OPAQUE :
                   (uint16_t)((element_type << 4) | (j % check_swift_value_bytes(element_type)));
            cell->vector_bytes |= (uint8_t)(1u << (at & 7u));
        }
        byte = cell->lanes + (at & 7u);
        *byte = *byte == 0 || *byte == lane ? lane : CHECK_SWIFT_OPAQUE;
    }
}

// A vector wider than one XMM register contributes legal pieces, then scalar
// lanes. A three-lane piece whose store size rounds to sixteen is legal too.
static bool check_swift_vector_storage(CheckSwiftStorage* storage, const TypeTable* types, TypeId type, uint32_t start)
{
    const TypeId element = type_unqualified(type_element(types, type));
    uint32_t lanes = (uint32_t)types->types.extent[type_index(type)];
    const uint32_t stride = (uint32_t)type_size(types, element);
    const uint32_t code = check_swift_scalar(types, element);
    const bool bits = element == BUSTER_TYPE_BOOL;
    if (lanes == 0 || stride == 0 || (code == 0 && !bits))
    {
        return false;
    }
    if (code == CHECK_SWIFT_EXTENDED)
    {
        // LLVM vectors pack the 80 value bits of each lane. A lane at a
        // sixteen-byte boundary stays x87; the others contribute opaque bytes.
        for (uint32_t lane = 0; lane < lanes && storage->count <= BUSTER_ARRAY_LENGTH(storage->cells); lane += 1)
        {
            const uint32_t offset = start + 10 * lane;
            check_swift_mark(storage, offset, 10, offset % 16 == 0 ? CHECK_SWIFT_EXTENDED : CHECK_SWIFT_OPAQUE);
        }
        return true;
    }
    if (bits)
    {
        const uint32_t bytes = (lanes + 7u) / 8;
        if (bytes < 16)
        {
            check_swift_mark(storage, start, bytes, CHECK_SWIFT_OPAQUE);
            return true;
        }
        if (lanes % 128 != 0)
        {
            return false;
        }
    }
    const uint32_t element_id = bits ? 0u : code == CHECK_SWIFT_OPAQUE || code == CHECK_SWIFT_I128 ? 1u + (uint32_t)__builtin_ctz(stride) : 5u + code;
    const uint32_t per = bits ? 128 : 16u / stride;
    const bool wide_integer = code == CHECK_SWIFT_I128 && lanes > 1;
    for (uint32_t index = 0; index < lanes && storage->count <= BUSTER_ARRAY_LENGTH(storage->cells);)
    {
        const uint32_t count = lanes - index > per ? per : lanes - index;
        const uint32_t bytes = bits ? count / 8 : count * stride;
        const uint32_t at = start + (bits ? index / 8 : index * stride);
        const bool xmm = !wide_integer && check_swift_pow2(bytes) == 16;
        if (xmm && at % 16 == 0)
        {
            const uint32_t scalar = CHECK_SWIFT_VECTOR + (bytes - 1) * 16 + element_id;
            check_swift_mark(storage, at, bytes, scalar);
        }
        else if (bits)
        {
            check_swift_mark(storage, at, bytes, CHECK_SWIFT_OPAQUE);
        }
        else
        {
            for (uint32_t lane = 0; lane < count; lane += 1)
            {
                const uint32_t offset = at + lane * stride;
                check_swift_mark(storage, offset, stride, offset % stride == 0 ? code : CHECK_SWIFT_OPAQUE);
            }
        }
        index += count;
    }
    return true;
}

static bool check_swift_collect_storage(CheckSwiftStorage* storage, const TypeTable* types, TypeId root)
{
    struct Visit { TypeId type; uint32_t offset, next; };
    struct Visit pending[64] = { { .type = root } };
    uint32_t depth = 1;
    while (depth != 0 && storage->count <= BUSTER_ARRAY_LENGTH(storage->cells))
    {
        struct Visit* visit = pending + depth - 1;
        const TypeId type = type_unqualified(type_strip_aligned(types, visit->type));
        const uint32_t kind = type_kind(types, type);
        const uint64_t size = type_size(types, type);
        TypeId child = 0;
        uint64_t offset = 0;
        if (kind == BUSTER_TYPE_KIND_ATOMIC)
        {
            visit->type = type_element(types, type);
            continue;
        }
        if (kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION)
        {
            const uint32_t tag = types->types.index[type_index(type)];
            const uint32_t count = types->tags.member_count[tag];
            if (visit->next == count)
            {
                depth -= 1;
                continue;
            }
            const uint32_t member = types->tags.member_begin[tag] + visit->next++;
            const uint64_t bit = types->members.offset[member];
            offset = bit / 8;
            const uint8_t flags = types->members.flags[member];
            if (flags & BUSTER_TYPE_MEMBER_INVALID)
            {
                return false;
            }
            if (flags & BUSTER_TYPE_MEMBER_BIT_FIELD)
            {
                const uint32_t width = types->members.bit_width[member];
                if (bit > size * 8 || width > size * 8 - bit)
                {
                    return false;
                }
                if (width != 0)
                {
                    check_swift_mark(storage, visit->offset + (uint32_t)offset, (uint32_t)((bit % 8 + width + 7) / 8), CHECK_SWIFT_OPAQUE);
                }
                continue;
            }
            if (bit % 8 != 0)
            {
                return false;
            }
            child = types->members.type[member];
            if (type_kind(types, type_strip_aligned(types, child)) == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY && visit->next == count)
            {
                // A flexible tail contributes no bytes to the by-value record.
                continue;
            }
        }
        else if (kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_COMPLEX)
        {
            child = type_element(types, type);
            const uint64_t stride = type_storage_stride(types, child);
            const uint64_t count = kind == BUSTER_TYPE_KIND_COMPLEX ? 2 : types->types.extent[type_index(type)];
            if (stride == 0 || visit->next >= count)
            {
                depth -= 1;
                continue;
            }
            offset = (uint64_t)visit->next++ * stride;
        }
        else
        {
            if (kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR)
            {
                if (!check_swift_vector_storage(storage, types, type, visit->offset))
                {
                    return false;
                }
            }
            else if (kind == BUSTER_TYPE_KIND_BIT_INT)
            {
                const uint32_t bits = type_integer_width(types, type);
                const uint32_t scalar = bits == 128 && visit->offset % 16 == 0 ? CHECK_SWIFT_I128 : CHECK_SWIFT_OPAQUE;
                check_swift_mark(storage, visit->offset, (bits + 7u) / 8, scalar);
            }
            else
            {
                const uint32_t scalar = check_swift_scalar(types, type);
                if (scalar == 0 || size == 0)
                {
                    return false;
                }
                const uint32_t bytes = scalar == CHECK_SWIFT_OPAQUE ? (uint32_t)size : check_swift_value_bytes(scalar);
                check_swift_mark(storage, visit->offset, bytes, visit->offset % size == 0 ? scalar : CHECK_SWIFT_OPAQUE);
            }
            depth -= 1;
            continue;
        }
        if (depth == BUSTER_ARRAY_LENGTH(pending) || offset > size || type_size(types, child) > size - offset)
        {
            return false;
        }
        pending[depth++] = (struct Visit){ .type = child, .offset = visit->offset + (uint32_t)offset };
    }
    return true;
}

// Keep a typed scalar only when its whole value survived every overlapping
// union alternative. Otherwise its bytes coalesce with the integer storage.
static bool check_swift_scalar_intact(const CheckSwiftStorage* storage, uint32_t offset, uint16_t tag)
{
    const uint32_t scalar = tag >> 4;
    const uint32_t start = offset - (tag & 15u);
    const uint32_t bytes = check_swift_value_bytes(scalar);
    for (uint32_t k = 0; k < bytes; k += 1)
    {
        if (check_swift_byte(storage, start + k) != ((scalar << 4) | k))
        {
            return false;
        }
    }
    return true;
}

static void check_swift_resolve_storage(CheckSwiftStorage* storage)
{
    // A conflicting alternative splits a vector before resolving its lanes.
    // Unaffected floating lanes still occupy independent SSE registers.
    for (uint32_t c = 0; c < storage->count; c += 1)
    {
        CheckSwiftCell* cell = &storage->cells[c];
        for (uint32_t j = 0; j < 8; j += 1)
        {
            const uint16_t tag = cell->bytes[j];
            if ((cell->vector_bytes & (1u << j)) != 0 && ((tag >> 4) < CHECK_SWIFT_VECTOR || !check_swift_scalar_intact(storage, cell->offset + j, tag)))
            {
                cell->bytes[j] = cell->lanes[j];
            }
        }
    }
    for (uint32_t c = 0; c < storage->count; c += 1)
    {
        CheckSwiftCell* cell = &storage->cells[c];
        for (uint32_t j = 0; j < 8; j += 1)
        {
            const uint16_t tag = cell->bytes[j];
            if (tag > CHECK_SWIFT_OPAQUE && !check_swift_scalar_intact(storage, cell->offset + j, tag))
            {
                cell->bytes[j] = CHECK_SWIFT_OPAQUE;
            }
        }
    }
}

static void check_swift_storage_part(AbiSwiftLayout* layout, uint32_t scalar, uint32_t start, uint32_t width, uint32_t copy)
{
    const uint32_t k = layout->count;
    const bool pair = scalar == CHECK_SWIFT_I128;
    layout->count += pair ? 2u : 1u;
    if (layout->count > BUSTER_ABI_RESULT_PARTS)
    {
        return;
    }
    const bool extended = scalar == CHECK_SWIFT_EXTENDED;
    const bool floating = !pair && !extended && scalar != CHECK_SWIFT_OPAQUE;
    layout->indirect_result |= floating && width == 2 && __builtin_popcount(layout->floating) == 3;
    layout->indirect_result |= extended && __builtin_popcount(layout->extended) == 2;
    layout->byte_parts |= (uint8_t)((uint32_t)(width == 1) << k);
    layout->integer_pairs |= (uint8_t)((uint32_t)pair << k);
    layout->extended |= (uint8_t)((uint32_t)extended << k);
    layout->floating |= (uint8_t)((uint32_t)floating << k);
    layout->wide |= (uint8_t)((pair ? 10u : width == 1 ? 3u : (uint32_t)__builtin_ctz(width) - 1) << (2 * k));
    layout->scalar_bytes[k] = pair ? 8u : (uint8_t)width;
    layout->object_offsets[k] = start;
    layout->value_bytes[k] = pair ? 8u : (uint8_t)copy;
    if (pair)
    {
        layout->scalar_bytes[k + 1] = 8;
        layout->object_offsets[k + 1] = start + 8;
        layout->value_bytes[k + 1] = 8;
    }
}

static AbiSwiftLayout check_lower_swift_storage(const TypeTable* types, TypeId type)
{
    AbiSwiftLayout layout = { 0 };
    const TypeId base = type_unqualified(type_strip_aligned(types, type));
    const uint32_t kind = type_kind(types, base);
    const uint64_t size = type_size(types, base);
    if ((kind != BUSTER_TYPE_KIND_STRUCT && kind != BUSTER_TYPE_KIND_UNION) || !type_is_complete(types, base) || size > UINT32_MAX)
    {
        return layout;
    }
    CheckSwiftStorage storage = { 0 };
    if (!check_swift_collect_storage(&storage, types, base))
    {
        return layout;
    }
    if (storage.count > BUSTER_ARRAY_LENGTH(storage.cells))
    {
        return (AbiSwiftLayout){ .count = BUSTER_ABI_RESULT_PARTS + 1, .starts = 1, .storage = true };
    }
    check_swift_resolve_storage(&storage);
    for (uint32_t c = 0; c < storage.count && layout.count <= BUSTER_ABI_RESULT_PARTS; c += 1)
    {
        const CheckSwiftCell* cell = &storage.cells[c];
        for (uint32_t j = 0; j < 8 && layout.count <= BUSTER_ABI_RESULT_PARTS; j += 1)
        {
            const uint32_t tag = cell->bytes[j];
            if (tag == CHECK_SWIFT_OPAQUE)
            {
                uint32_t last = j;
                for (uint32_t n = j + 1; n < 8 && cell->bytes[n] <= CHECK_SWIFT_OPAQUE; n += 1)
                {
                    last = cell->bytes[n] != 0 ? n : last;
                }
                const uint32_t width = check_swift_pow2((j ^ last) + 1);
                const uint32_t start = cell->offset + (j & ~(width - 1));
                const uint32_t copy = width > size - start ? (uint32_t)(size - start) : width;
                check_swift_storage_part(&layout, CHECK_SWIFT_OPAQUE, start, width, copy);
                j = last;
            }
            else if (tag != 0 && (tag & 15u) == 0)
            {
                const uint32_t scalar = tag >> 4;
                const uint32_t bytes = check_swift_value_bytes(scalar);
                check_swift_storage_part(&layout, scalar, cell->offset + j, check_swift_pow2(bytes), bytes);
            }
        }
    }
    layout.storage = true;
    layout.starts = layout.count != 0;
    return layout;
}
