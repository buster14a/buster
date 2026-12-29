// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// String columns have to keep their relocations in order, even when a designator
// goes back into a completed group. A size comes from the source string in sizeof (#6506).
typedef char ClByte;
typedef char ClOther;
typedef struct __attribute__((packed))
{
    const char* text;
    unsigned short length;
} ClName;

#define CL_LARGE "abcdefghijklmno123456789abcdefghijklmno123456789abcdefghijklmno1" "23456789"
#define CL_LONG "abcdefghijklmno123456789abcdefghijklmno123456789abcdefghijklmno123456789"
#define CL_LIT(s) { (ClByte*)(s), sizeof(s) - 1, }
#define CL_NAMES                                                                                  \
    CL_LIT("a"), CL_LIT("two"), CL_LIT("n\0ul"), CL_LIT(CL_LONG), CL_LIT("line\n\"end"),          \
    CL_LIT("a"), CL_LIT(""), CL_LIT("eight"), CL_LIT("next")

static _Thread_local ClName cl_names[] = {
    CL_NAMES, CL_NAMES, { (ClByte*)("same"), sizeof("different") - 1, }, CL_LIT("a"), CL_LIT(u8"hello"),
    CL_NAMES, { (ClOther*)("other"), sizeof("escape\n") - 1, }, CL_LIT(CL_LARGE), CL_NAMES, [49] = CL_LIT("gap"),
    CL_NAMES, [4].text = "new", [4].length = 3, [0] = CL_LIT("replace")
};

#define CL_POINTERS "one", "two", "three", "four", "", "a\tb", "abc", CL_LONG, "e\n"
static const char* cl_pointers[] = {
    CL_POINTERS, CL_POINTERS, 0, "offset" + 2, CL_POINTERS, [40] = "last", CL_POINTERS,
    [2] = "two", [10] = 0, [25] = "keep"
};

enum
{
    CL_A = 3,
    CL_B = 16,
    CL_C = 1024,
    CL_NEG = -7
};
typedef struct
{
    unsigned long flags;
    int id;
    ClName tag;
} ClMode;
typedef struct
{
    ClName name;
    ClName type;
    ClName tail;
    unsigned short kind;
    ClMode mode;
} ClEntry;

// Two expressions with the same operators can have different integer operands or different enumerators.
// The last member crosses the first 64 bytes. Alternate runs with exactly the same kinds.
#define CL_ROW(s, flag, x, y)                                                                           \
    { CL_LIT(s), CL_LIT("data"), CL_LIT("tag\n"), (CL_A * x) | (CL_B * y),                              \
      { (CL_A * x) | (CL_C * y) | (CL_B * 2) | (flag * 3) | (CL_C * 2) | (CL_A * 5), flag, CL_LIT(s) } }
#define CL_GROUP                                                                                         \
    CL_ROW("a", CL_A, 1, 0), CL_ROW("foo", CL_A, 1, 0), CL_ROW("b", CL_NEG, 1, 0), CL_ROW("c", CL_B, 1, 0), \
    CL_ROW("d", CL_C, 0, 1), CL_ROW("t\0g", CL_C, 0, 1), CL_ROW(CL_LONG, CL_C, 0, 1), CL_ROW("h", CL_A, 1, 0)
#define CL_FOUR CL_GROUP, CL_GROUP, CL_GROUP, CL_GROUP

static const ClEntry cl_rows[] = {
    CL_FOUR, CL_FOUR, CL_FOUR, { CL_LIT("short"), CL_LIT("x") }, CL_GROUP,
    CL_ROW("last", CL_C, 7, 9), [7].mode.tag = CL_LIT("override")
};

// Two relocations per record, both behind an integer. Grow the thread-local
// relocation array, then remove and replace entries on both sides of a group.
typedef struct __attribute__((packed))
{
    unsigned short event;
    ClName name;
    const char* tag;
} ClEvent;

#define CL_EVENT(i, s, t) { i, CL_LIT(s), t }
#define CL_EIGHT                                                                                    \
    CL_EVENT(3, "a", "label"), CL_EVENT(6, "aa", ""), CL_EVENT(7, "a", "b"), CL_EVENT(9, "a", "a"), \
    CL_EVENT(1, "b", "b"), CL_EVENT(0, "aa", "c"), CL_EVENT(5, "tab\t", "d"), CL_EVENT(4, "a", "e")
#define CL_BLOCK CL_EIGHT, CL_EIGHT, CL_EIGHT, CL_EIGHT, CL_EIGHT, CL_EIGHT, CL_EIGHT, CL_EIGHT
static _Thread_local ClEvent cl_events[] = {
    CL_BLOCK, CL_BLOCK, CL_EVENT(7, "end", 0), CL_BLOCK, CL_BLOCK, CL_EIGHT, CL_EVENT(2, CL_LONG, "tail"),
    [7].tag = "previous", [8].name.text = "next", [63].tag = 0, [64].tag = "new", [255].name = CL_LIT("later"),
    [256].tag = "last", [7].tag = "again", [63].tag = "back"
};

#define CL_COUNT(a) (sizeof(a) / sizeof((a)[0]))
static unsigned long long cl_hash(unsigned long long h, const char* s)
{
    while (s != 0 && *s != 0)
    {
        h = h * 131u + (unsigned char)*s;
        s += 1;
    }
    return h;
}

unsigned long long cl_check(void)
{
    unsigned long long h = 0u;
    for (unsigned i = 0u; i < CL_COUNT(cl_names); i += 1u)
    {
        h = cl_hash(h * 31u + cl_names[i].length, cl_names[i].text);
    }
    h += (unsigned char)cl_names[2].text[3];
    for (unsigned i = 0u; i < CL_COUNT(cl_pointers); i += 1u)
    {
        h = cl_hash(h * 17u, cl_pointers[i]);
    }
    for (unsigned i = 0u; i < CL_COUNT(cl_rows); i += 1u)
    {
        const ClEntry* const r = &cl_rows[i];
        h = cl_hash(h * 71u + r->name.length, r->name.text);
        h = cl_hash(h + r->type.length, r->type.text);
        h = cl_hash(h + r->tail.length, r->tail.text);
        h = cl_hash(h + r->mode.tag.length, r->mode.tag.text);
        h = h * 29u + r->mode.flags;
        h = h * 43u + r->mode.id + r->kind;
    }
    for (unsigned i = 0u; i < CL_COUNT(cl_events); i += 1u)
    {
        const ClEvent* const e = &cl_events[i];
        h = cl_hash(h * 31u + e->name.length, e->name.text);
        h = cl_hash(h * 17u + e->event, e->tag);
    }
    return h;
}
