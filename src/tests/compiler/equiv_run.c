// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs two codes of one C function on the same unknown inputs, for wf_equiv (#6249), which includes this file.
//
// clang's code comes first. eq_compare takes it along one path after another (eq_walk_on), and at the end of each it takes ours
// along every path that is possible under the same conditions. Our calls are compared as they come, the rest at the end
// (eq_compare_ends).
//
//   Frame    The stack pointer is a constant at entry, so the addresses of locals are constants, and each side has a table of
//            its frame's bytes. A local whose address goes anywhere else (eq_give_away) moves to memory, to an address that is
//            the same for both sides: the first one given away is the same local in both, and so on. clang's report of its
//            frame says how large it is.
//   Memory   Any two addresses may be the same unless their distance is a constant, or one is a local that the other can't know.
//   Calls    Both must make the same ones, with the same arguments and the same memory. After one, its result and all memory
//            are new unknowns, the same for both. A function of the unit that our code inlined is run on clang's side too.
//   Objects  A name is one address on both sides. Constants without a name are known by their bytes, and static locals of ours
//            without a name by their first value and the order in which the path comes to them (eq_pair_static).
//   Labels   A label's address is a number of its own, the same for both sides if a table of both has it in one place, or if it
//            is found where clang's code has the other (eq_pair_labels). A jump through an unknown address takes each label in
//            turn, and a load from a table of labels, or from a jump table, each entry (eq_choose_entry).
//   Order    Where C leaves open whether something is read before or after a call or a store, ours may do it at another time than
//            clang's. Functions that differ are compared again (eq_judge_here) with a value of its own for each read of clang's
//            that C lets come at several times (eq_read_of_clangs), which ours gets when it reads there at one of them
//            (eq_take_read).
//   Undefined behaviour  clang's code has its sanitizers' traps. A path that ends in one is not compared.
#pragma once

// Addresses are numbers that no program is likely to use for anything else.
#define BUSTER_EQ_ENTRY UINT64_C(0x6D3B5A170FF8) // the stack pointer at entry, where the return address is, if nothing depends on it
#define BUSTER_EQ_PAGE 4096u                      // a multiple of this is above that
#define BUSTER_EQ_LOWEST (BUSTER_EQ_ENTRY + BUSTER_EQ_FRAME_ABOVE - BUSTER_EQ_FRAME_BYTES)
#define BUSTER_EQ_THINGS UINT64_C(0x1B64E0000000) // a multiple of a thing's size
#define BUSTER_EQ_THING_SHIFT 28u
#define BUSTER_EQ_THING_CAP 512u
#define BUSTER_EQ_EVENT_CAP 256u
#define BUSTER_EQ_PATH_CALLS 256u
#define BUSTER_EQ_INLINED 48u
#define BUSTER_EQ_EXACT_CAP 64u
#define BUSTER_EQ_WAITING 256u
#define BUSTER_EQ_TOTAL_STEPS UINT64_C(6000000) // for a function and a way to compare, unless --steps says something else
#define BUSTER_EQ_STEPS_PER_PATH 500u           // so many steps allow a path of clang's code
#define BUSTER_EQ_BRANCH_STEPS UINT64_C(2000)
#define BUSTER_EQ_PATHS 4000u
#define BUSTER_EQ_STEPS 20000u
#define BUSTER_EQ_TURNS 3u
#define BUSTER_EQ_MOST_TURNS 12u // of loops with a fixed number of turns that are different ones
#define BUSTER_EQ_TRAP_TURNS 40u // and of those that are all alike but for a trap
#define BUSTER_EQ_PAIR_TURNS 64u // that --turns may ask for: one for each bit of a mask
#define BUSTER_EQ_ROUNDS 40u
#define BUSTER_EQ_OUR_FORKS 14u
#define BUSTER_EQ_STATICS 96u
#define BUSTER_EQ_COPY_BYTES 4096u
#define BUSTER_EQ_LABEL_CAP 512u
#define BUSTER_EQ_ENTRIES 256u // of a table
#define BUSTER_EQ_OWN_LOCAL 128u // the first number of the locals that only our code gives away
#define BUSTER_EQ_CAS "atomic compare and exchange"
#define BUSTER_EQ_REORDERS 12u
#define BUSTER_EQ_GUESSES 12u // of the local that one of ours is, where the addresses don't tell
#define BUSTER_EQ_TABLE_AT (UINT64_C(1) << 27) // where a jump table is in its thing, since the code around it is, too

typedef struct EqRel EqRel;
struct EqRel
{
    uint64_t offset;
    int64_t addend;
    int64_t at; // where it leads: from the start of COVER, or of the section INTO if that is 0
    uint32_t section;
    uint32_t sym;
    uint32_t type;
    uint32_t cover; // the named symbol that it leads into
    uint32_t into;
    bool got; // it leads to a place that holds the address
};

typedef struct EqFunction EqFunction;
struct EqFunction
{
    const char* name;
    uint64_t start;
    uint64_t end;
    uint32_t first; // its instructions
    uint32_t count;
    uint32_t indirect_jumps;
    bool local; // static
};

// The bytes of an object of data, by its symbol.
typedef struct EqExtent EqExtent;
struct EqExtent
{
    uint64_t start;
    uint64_t end;
    uint32_t section;
    bool sized; // if not, END is where the next one starts
};

typedef struct EqObject EqObject;
struct EqObject
{
    WfObj o;
    EqInsn* insns;
    EqRel* rels;           // by section and offset
    EqFunction* functions; // by address
    uint32_t* by_name;     // the functions' numbers
    uint32_t* data;        // the symbols of data, by section and address
    uint32_t* by_short;    // and by eq_short_name
    EqExtent* extents;     // of all data, labels of the compiler's own (.L) included, by section and address
    uint8_t* settled;      // of our symbols: 1 or 2 if nothing can change its first value (eq_settle)
    uint32_t* labels;      // the instructions whose address the code or data have, by address
    uint32_t* signatures;  // of the call at each instruction of clang's: 1 more than its number, UINT32_MAX if there is none
    uint32_t label_count;
    uint32_t insn_count;
    uint32_t rel_count;
    uint32_t function_count;
    uint32_t data_count;
    uint32_t extent_count;
    uint32_t outside; // functions that aren't in .text
};

typedef struct EqThing EqThing;
struct EqThing
{
    const char* key;
    uint64_t bytes;      // of a static object of clang's
    uint64_t size;       // as either object has it, or 0
    uint64_t at[2];      // where each side's object has it
    uint32_t section[2]; // 0 if its bytes there aren't known
    uint32_t sym;        // of a static local of clang's
    uint32_t length;
    char kind; // 'n' a name, 's' a static object of clang's, 'l' a constant's bytes, 'c' one of ours whose size isn't known, 'u' a place in one object
};

typedef struct EqEvent EqEvent;
struct EqEvent
{
    EqTerm values[BUSTER_EQ_ARGS];
    const EqSignature* sig;
    const char* name; // of the function called, or "*"
    uint32_t before;  // the event before it on its path
    uint32_t function; // where clang's code does it
    uint32_t at;
    EqTerm callee;
    EqTerm memory;
    EqBit fp_invalid;
};

// A static local. Of a path of clang's code: what it came to, in this order. Of a pair: where ours is, which has no name.
typedef struct EqStatic EqStatic;
struct EqStatic
{
    uint64_t first; // the offset where the path first touched it, or where ours starts in its section
    uint32_t thing;
    uint32_t section;
};

// A label whose address is taken: its instruction in clang's object and in ours, or UINT32_MAX.
typedef struct EqLabel EqLabel;
struct EqLabel
{
    uint32_t at[2];
};

// Something that a path did. Of clang's the place in the source counts, too, to tell what C leaves open when.
typedef struct EqAct EqAct;
struct EqAct
{
    uint32_t before;  // the one before it on its path, or 0
    uint32_t caller;  // the act that called the function it is in, or 0 for the one that is compared
    uint32_t moment;  // the evaluation of a full expression that it belongs to
    uint32_t full;    // where that expression starts, and
    uint32_t place;   // where the act is in the text, or NOWHERE
    uint32_t insn;    // the instruction of the object
    uint32_t version; // the calls made before
    uint32_t taken;   // of our read: the one of clang's that it counts as
    uint32_t time;    // of clang's read: the act at whose time it comes, itself or an earlier read that found its value
    EqTerm addr;
    EqTerm value;     // what a read found
    uint8_t bytes;
    bool own;         // of clang's read: its value is its own, and not what memory has when clang's code reads
    char kind;        // 'r' a read, 'w' a write, 'c' a call, 'f' a call of a function that is followed
};

static char* eq_read_text(const char* path); // in tests/compiler/equiv.c

// The text that clang compiled, and the place of each of its instructions there. Read when it is needed first.
typedef struct EqSource EqSource;
struct EqSource
{
    char path[PATH_MAX];
    EqText text;
    uint32_t* places;
    uint32_t* free_reads; // for each of clang's instructions: STAMP of the run if C lets its read come at several times
    bool tried;
};

enum EqEnd
{
    EQ_RUNNING,
    EQ_RETURNS,
    EQ_IS_UNDEFINED,
    EQ_IS_CUT, // it has gone round a loop often enough
    EQ_TRAPS,
    EQ_NEVER_RETURNS,
};

enum EqVerdict
{
    EQ_PROVED,
    EQ_PROVED_TURNS, // for the paths of up to BUSTER_EQ_TURNS turns of each loop
    EQ_PROVED_PART,  // for fewer turns, or some code is on no such path
    EQ_WIDE,         // equal, but it also reads or writes back the rest of a bit-field's unit (#6255)
    EQ_ORDER,        // equal if the calls or stores around what is read leave it alone
    EQ_UNDEFINED,    // every path of clang's code ends in undefined behaviour
    EQ_DIFFERS,
    EQ_UNDECIDED,
    EQ_UNREADABLE, // an object, or what clang says of it, can't be read: never expected
    EQ_VERDICTS,
};

static const char* const eq_verdict_names[EQ_VERDICTS] = { "proved", "proved to 3 turns", "proved in part", "wide", "order", "undefined", "differs", "undecided", "unreadable" };

// Instructions of clang's one after another, FIRST to END, that a path went through without a jump, a call or a fork.
typedef struct EqSpan EqSpan;
struct EqSpan
{
    uint32_t before; // the path's one before it and 1 more, or 0
    uint32_t first;
    uint32_t end;
    bool compared; // on a path that was compared up to there
    bool cut;      // on one that is cut later
};

typedef struct EqWalk EqWalk;
struct EqWalk
{
    EqState now;
    EqState* waiting;
    EqStatic statics[BUSTER_EQ_STATICS]; // of the path of clang's code that is being walked
    uint32_t count;
    uint32_t paths;
};

struct EqRun
{
    uint64_t entry; // the stack pointer at entry
    uint64_t every; // what the functions do depends on where that is in this many bytes
    uint64_t spent; // the steps, in all
    Eq q;
    const EqObject* object[2];
    const EqFacts* facts;
    EqSource* source;
    EqAct* acts;    // with OPEN: what the paths did
    uint32_t* line; // the acts of clang's path in their order
    uint32_t act_count;
    WfCorpusVec spans[2]; // of clang's paths, and of a kernel's second version
    WfCorpusVec cuts[2];  // the instructions of the function at which its paths were cut
    WfCorpusVec seen;     // for each of them what eq_count_missing knows
    bool span_open;    // the path that is walked may go on with its last one
    uint32_t line_count;
    uint32_t moments;
    uint32_t stamp; // a number for the function that is compared
    uint32_t looked[BUSTER_EQ_ROUNDS]; // how eq_find_free_reads has gone through it: the functions followed, and the turns
    uint32_t looked_count;
    EqThing things[BUSTER_EQ_THING_CAP];
    EqEvent* events;
    EqExact exact[BUSTER_EQ_EXACT_CAP]; // of clang's path
    EqWalk* walk[2];
    const char* inlined[BUSTER_EQ_INLINED];
    uint32_t ref_events[BUSTER_EQ_PATH_CALLS];
    uint32_t ref_calls[BUSTER_EQ_PATH_CALLS]; // where in LINE each is
    EqLabel labels[BUSTER_EQ_LABEL_CAP]; // the pairs that are known
    uint8_t order[BUSTER_EQ_LOCAL_CAP];  // which of clang's locals each is that our code gives away
    char why[320];
    uint32_t thing_count;
    uint32_t event_count;
    uint32_t inlined_count;
    uint32_t label_count;
    uint32_t reorders;
    uint32_t guesses;
    uint8_t sure[BUSTER_EQ_LOCAL_CAP]; // the order before the first guess
    uint32_t ref_event_count;
    uint32_t function[2];
    uint32_t turns;   // of a loop, for clang's paths
    uint32_t most;  // and how many it goes on to, if fewer are equal
    uint32_t statics; // whether there are static locals (eq_has_statics): 1 no, 2 yes, 0 not known yet
    EqStatic pairs[BUSTER_EQ_STATICS]; // clang's static locals and ours without a name (eq_pair_static)
    uint32_t pair_count;
    const char* suspects[2]; // the functions called where the difference is
    const char* lacks;       // what it would have taken to look closer at the difference, which may go away then, or NULL
    bool doubts;      // the difference may go away once a function is followed (eq_inline_suspects)
    uint64_t limit;          // of the steps for one way to compare
    bool paired;      // the difference is two labels or locals that may be one, and are taken as one from now on
    bool moves;       // clang's code calls memmove for a copy of known size
    bool explain;     // print the values that differ
    bool relaxed;     // memory is as if calls changed nothing
    bool open;        // our code may read in another order that C leaves open
    bool in_order;    // and its reads are clang's in their order, where more than one fits (eq_take_read)
    bool one_read;    // and one of them may be several of clang's (eq_read_of_clangs)
    bool last_first;  // and it is the last one that fits
    bool looks;       // clang's code is run only to find such reads
    bool reordered;   // the proof needs that
    bool pair;        // two versions of a kernel are compared (eq_same_pages_touched)
    bool quiet;       // reads don't count as such
    EqBit when;       // reads and writes are only done if this holds, or 0 for always
    bool differs;
    bool at_cut;      // on a path that is cut
    bool unsure;      // the path of the difference may be impossible, but that took too many steps to find out
    bool full;        // some path of clang's returned
    bool full_second; // and some of a kernel's second version
    bool cut;         // and some was cut
    bool too_long;    // one of these for its length, and not after its turns
    bool fixed;       // one of these may be in a loop with a fixed number of turns
    bool agrees;      // nothing differs on any path, as far as they were compared
    bool wide;        // our code touched the rest of a unit that clang's touched a part of
};

static Eq* eq_of(EqRun* run)
{
    return &run->q;
}

static void eq_undecided(EqState* s, const char* why)
{
    s->undecided = s->undecided == NULL ? why : s->undecided;
}

static void eq_differ(EqRun* run, const char* format, ...)
{
    if (!run->differs)
    {
        va_list args;
        va_start(args, format);
        (void)vsnprintf(run->why, sizeof(run->why), format, args);
        va_end(args);
        run->differs = true;
        run->at_cut = run->walk[0]->now.end == EQ_IS_CUT;
    }
}

// ---------------------------------------------------------------------------
// Names and constants
// ---------------------------------------------------------------------------

// The part of a symbol's name that both compilers use: clang calls a static local FUNCTION.NAME, and ours has NAME or NAME.2.
static const char* eq_short_name(const char* name, uint32_t* length)
{
    size_t end = strlen(name);
    size_t at = end;
    while (at != 0u && name[at - 1u] >= '0' && name[at - 1u] <= '9')
    {
        at -= 1u;
    }
    end = at != 0u && at != end && at > 1u && name[at - 1u] == '.' ? at - 1u : end;
    size_t start = end;
    while (start != 0u && name[start - 1u] != '.')
    {
        start -= 1u;
    }
    *length = (uint32_t)(end - start);
    return name + start;
}

static uint32_t eq_thing(EqRun* run, char kind, const char* key, uint32_t length)
{
    uint32_t i = 0u;
    bool found = false;
    while (i < run->thing_count && !found)
    {
        const EqThing* const t = &run->things[i];
        found = t->kind == kind && t->length == length && (t->key == key || (kind != 'u' && kind != 'c' && memcmp(t->key, key, length) == 0));
        i += found ? 0u : 1u;
    }
    if (i == BUSTER_EQ_THING_CAP)
    {
        run->q.stop = run->q.stop == EQ_GO_ON ? EQ_STOP_TERMS : run->q.stop;
        i = 0u;
    }
    else if (i == run->thing_count)
    {
        run->things[i] = (EqThing){ .key = key, .length = length, .kind = kind };
        run->thing_count += 1u;
    }
    return i;
}

static uint64_t eq_thing_address(uint32_t thing)
{
    return BUSTER_EQ_THINGS + ((uint64_t)thing << BUSTER_EQ_THING_SHIFT);
}

static const char* eq_symbol_name(const EqObject* ob, uint32_t sym)
{
    return ob->o.sym_names + ob->o.syms[sym].st_name;
}

static bool eq_is_constant_section(const EqObject* ob, uint32_t section)
{
    const Elf64_Shdr* const sh = &ob->o.sections[section];
    return section != 0u && section < ob->o.section_count && sh->sh_type == SHT_PROGBITS && (sh->sh_flags & (SHF_WRITE | SHF_EXECINSTR)) == 0u;
}

// clang puts constants with addresses in them into .data.rel.ro.
static bool eq_is_constant(const EqObject* ob, uint32_t section)
{
    return eq_is_constant_section(ob, section) || (section != 0u && section < ob->o.section_count && strncmp(wf_obj_section_name(&ob->o, section), ".data.rel.ro", 12u) == 0);
}

static const uint8_t* eq_section_data(const EqObject* ob, uint32_t section, uint64_t at, uint64_t bytes)
{
    const Elf64_Shdr* const sh = &ob->o.sections[section];
    return at <= sh->sh_size && bytes <= sh->sh_size - at && sh->sh_type != SHT_NOBITS ? ob->o.file + sh->sh_offset + at : NULL;
}

static uint32_t eq_function_by_name(const EqObject* ob, const char* name)
{
    uint32_t lo = 0u;
    uint32_t hi = ob->function_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        const bool below = strcmp(ob->functions[ob->by_name[mid]].name, name) < 0;
        lo = below ? mid + 1u : lo;
        hi = below ? hi : mid;
    }
    return lo < ob->function_count && strcmp(ob->functions[ob->by_name[lo]].name, name) == 0 ? ob->by_name[lo] : UINT32_MAX;
}

static uint32_t eq_function_at(const EqObject* ob, uint64_t start)
{
    uint32_t lo = 0u;
    uint32_t hi = ob->function_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        lo = ob->functions[mid].start < start ? mid + 1u : lo;
        hi = ob->functions[mid].start < start ? hi : mid;
    }
    return lo < ob->function_count && ob->functions[lo].start == start ? lo : UINT32_MAX;
}

// The named object of data at AT of a section, or 0. One of no size counts where it starts.
static uint32_t eq_covering(const EqObject* ob, uint32_t section, int64_t at)
{
    uint32_t lo = 0u;
    uint32_t hi = ob->data_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        const Elf64_Sym* const y = &ob->o.syms[ob->data[mid]];
        const bool before = y->st_shndx < section || (y->st_shndx == section && (int64_t)y->st_value <= at);
        lo = before ? mid + 1u : lo;
        hi = before ? hi : mid;
    }
    const uint32_t sym = lo != 0u ? ob->data[lo - 1u] : 0u;
    const Elf64_Sym* const y = &ob->o.syms[sym];
    return sym != 0u && y->st_shndx == section && at >= (int64_t)y->st_value && at < (int64_t)(y->st_value + (y->st_size != 0u ? y->st_size : 1u)) ? sym : 0u;
}

static int eq_compare_names(const char* a, uint32_t la, const char* b, uint32_t lb)
{
    const int c = memcmp(a, b, la < lb ? la : lb);
    return c != 0 ? c : (la > lb) - (la < lb);
}

#define BUSTER_EQ_NAMESAKES 64u // clang gives compound literals one name, and a unit may have tens of thousands

// The first of OB's data in BY_SHORT whose short name is NAME, or of what comes after it. COUNT gets how many have that name, up
// to BUSTER_EQ_NAMESAKES.
static uint32_t eq_find_short_name(const EqObject* ob, const char* name, uint32_t length, uint32_t* count)
{
    uint32_t lo = 0u;
    uint32_t hi = ob->data_count;
    uint32_t other = 0u;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        const char* const text = eq_short_name(eq_symbol_name(ob, ob->by_short[mid]), &other);
        const bool below = eq_compare_names(text, other, name, length) < 0;
        lo = below ? mid + 1u : lo;
        hi = below ? hi : mid;
    }
    *count = 0u;
    for (uint32_t i = lo; i < ob->data_count && i - lo < BUSTER_EQ_NAMESAKES && *count == i - lo; i += 1u)
    {
        const char* const text = eq_short_name(eq_symbol_name(ob, ob->by_short[i]), &other);
        *count += eq_same_text(text, other, name, length) ? 1u : 0u;
    }
    return lo;
}

// The symbol of OB's data whose short name is NAME, or 0 if there isn't exactly one.
static uint32_t eq_data_by_short_name(const EqObject* ob, const char* name, uint32_t length)
{
    uint32_t count = 0u;
    const uint32_t at = eq_find_short_name(ob, name, length, &count);
    return count == 1u ? ob->by_short[at] : 0u;
}

// How many bytes a constant without a name has from AT of its SECTION on, or 0 if nothing says so. Then it may not be taken for one with the
// same first bytes: a zero ends a string literal only where the section has nothing but strings. What does say so are a symbol with a size, as
// clang's object has them for all constants but its pools (-Wa,-L), an entry of a section whose entries the linker may fold, a string's zero,
// which is as wide as its characters, and for a pool the label behind it.
static uint32_t eq_literal_length(const EqObject* ob, uint32_t section, uint64_t at)
{
    const Elf64_Shdr* const sh = &ob->o.sections[section];
    const uint64_t left = sh->sh_size - at;
    const uint64_t unit = (sh->sh_flags & SHF_MERGE) != 0u ? sh->sh_entsize : 0u;
    uint32_t lo = 0u;
    uint32_t hi = ob->extent_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        const EqExtent* const e = &ob->extents[mid];
        const bool before = e->section < section || (e->section == section && e->start <= at);
        lo = before ? mid + 1u : lo;
        hi = before ? hi : mid;
    }
    const EqExtent* const e = lo != 0u ? &ob->extents[lo - 1u] : NULL;
    const bool covered = e != NULL && e->section == section && at < e->end;
    uint64_t length = 0u;
    if (covered && e->sized)
    {
        length = e->end - at;
    }
    else if (unit != 0u && (sh->sh_flags & SHF_STRINGS) == 0u)
    {
        length = unit - at % unit;
    }
    else if (unit != 0u)
    {
        static const uint8_t zeros[4];
        const uint8_t* const from = ob->o.file + sh->sh_offset + at;
        for (uint64_t end = unit; end <= left && unit <= sizeof(zeros) && length == 0u; end += unit)
        {
            length = memcmp(from + end - unit, zeros, unit) == 0 ? end : 0u;
        }
    }
    else if (covered)
    {
        length = e->end - at;
    }
    return length <= left ? (uint32_t)length : 0u;
}

static uint32_t eq_rel_at(const EqObject* ob, uint32_t section, uint64_t offset)
{
    uint32_t lo = 0u;
    uint32_t hi = ob->rel_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        const bool below = ob->rels[mid].section < section || (ob->rels[mid].section == section && ob->rels[mid].offset < offset);
        lo = below ? mid + 1u : lo;
        hi = below ? hi : mid;
    }
    return lo;
}

// An object that static data leads to and that isn't compared by its name: clang's symbol, and where ours is.
typedef struct EqLed EqLed;
struct EqLed
{
    uint64_t start;
    uint64_t end;
    uint32_t section;
    uint32_t sym;
};

// All that one object leads to. Each is compared once.
typedef struct EqWeb EqWeb;
struct EqWeb
{
    EqLed* led;
    uint32_t* where; // by clang's symbols: the place in LED
    uint32_t* stamp; // which is from the comparison with this number
    uint32_t cap;    // of all three
    uint32_t count;
    uint32_t number;
};

static void eq_web_open(EqWeb* web, const EqObject* a)
{
    if (web->cap < a->o.sym_count + 1u)
    {
        free(web->led);
        free(web->where);
        free(web->stamp);
        web->cap = a->o.sym_count + 1u;
        web->led = (EqLed*)calloc(web->cap, sizeof(EqLed));
        web->where = (uint32_t*)calloc(web->cap, sizeof(uint32_t));
        web->stamp = (uint32_t*)calloc(web->cap, sizeof(uint32_t));
        web->number = 0u;
        if (web->led == NULL || web->where == NULL || web->stamp == NULL)
        {
            fprintf(stderr, "wf_equiv: out of memory\n");
            exit(2);
        }
    }
    web->count = 0u;
    web->number += 1u;
}

// Notes that clang's object SYM is at START of our SECTION. Returns whether it is nowhere else.
static bool eq_web_add(EqWeb* web, const EqObject* a, uint32_t sym, uint32_t section, uint64_t start)
{
    const bool known = web->stamp[sym] == web->number;
    if (!known)
    {
        web->led[web->count] = (EqLed){ .start = start, .end = start + a->o.syms[sym].st_size, .section = section, .sym = sym };
        web->where[sym] = web->count;
        web->stamp[sym] = web->number;
        web->count += 1u;
    }
    const EqLed* const l = &web->led[web->where[sym]];
    return l->section == section && l->start == start;
}

// The name of the function that starts where R leads, or NULL.
static const char* eq_function_target(const EqObject* ob, const EqRel* r)
{
    const Elf64_Sym* const y = &ob->o.syms[r->cover];
    const bool named = r->cover != 0u && ELF64_ST_TYPE(y->st_info) == STT_FUNC && r->at == 0;
    const uint32_t f = r->cover == 0u && r->into != 0u && r->into == ob->o.text_section ? eq_function_at(ob, (uint64_t)r->at) : UINT32_MAX;
    return named ? eq_symbol_name(ob, r->cover) : f != UINT32_MAX ? ob->functions[f].name : NULL;
}

// Where R leads in its section.
static uint64_t eq_target_place(const EqObject* ob, const EqRel* r)
{
    return (uint64_t)r->at + (r->cover != 0u ? ob->o.syms[r->cover].st_value : 0u);
}

// Whether the relocations A of clang's object and B of ours lead to the same place, as they are read. What has no name of its
// own on both sides goes to WEB, to be compared.
static bool eq_is_same_target(const EqObject* a, const EqRel* ra, const EqObject* b, const EqRel* rb, EqWeb* web)
{
    const char* const fa = eq_function_target(a, ra);
    const char* const fb = eq_function_target(b, rb);
    const bool data = ra->into != a->o.text_section && rb->into != 0u && rb->into != b->o.text_section;
    uint32_t la = 0u;
    uint32_t lb = 0u;
    const char* const na = ra->cover != 0u ? eq_short_name(eq_symbol_name(a, ra->cover), &la) : "";
    const char* const nb = rb->cover != 0u ? eq_short_name(eq_symbol_name(b, rb->cover), &lb) : "";
    const bool named = ra->cover != 0u && rb->cover != 0u && eq_same_text(na, la, nb, lb) && ra->at == rb->at;
    bool same;
    if (fa != NULL || fb != NULL)
    {
        same = fa != NULL && fb != NULL && strcmp(fa, fb) == 0;
    }
    else if (ra->into == 0u || ELF64_ST_BIND(a->o.syms[ra->cover].st_info) != STB_LOCAL)
    {
        same = named;
    }
    else if (!data)
    {
        same = ra->into == a->o.text_section && rb->into == b->o.text_section; // labels, which eq_find_label_pairs pairs
    }
    else if (ra->cover != 0u)
    {
        const bool apart = named && eq_data_by_short_name(a, na, la) != 0u && eq_data_by_short_name(b, nb, lb) != 0u;
        const uint64_t at = eq_target_place(b, rb);
        same = apart || ((rb->cover == 0u || named) && at >= (uint64_t)ra->at && eq_web_add(web, a, ra->cover, rb->into, at - (uint64_t)ra->at));
    }
    else
    {
        // A string, or another constant without a name. Ours may have it in any section, and with a name, such as __func__.
        const uint32_t length = eq_literal_length(a, ra->into, (uint64_t)ra->at);
        const uint32_t known = eq_literal_length(b, rb->into, eq_target_place(b, rb)); // of ours, as in eq_match_constant
        const uint8_t* const x = eq_section_data(a, ra->into, (uint64_t)ra->at, length);
        const uint8_t* const y = eq_section_data(b, rb->into, eq_target_place(b, rb), length);
        uint32_t others = 0u; // of clang's objects by the name that ours has here
        (void)(rb->cover != 0u ? eq_find_short_name(a, nb, lb, &others) : 0u);
        same = others == 0u && length != 0u && (known == 0u || length <= known) && eq_is_constant_section(a, ra->into) && x != NULL && y != NULL && memcmp(x, y, length) == 0;
    }
    return same;
}

// R read as the end of an object, if one ends where it leads. A relocation that has only a section and a number doesn't say
// whether that or what comes next is meant.
static EqRel eq_as_end(const EqObject* ob, const EqRel* r)
{
    const uint64_t at = eq_target_place(ob, r);
    const bool open = ELF64_ST_TYPE(ob->o.syms[r->sym].st_info) == STT_SECTION && r->into != ob->o.text_section && at != 0u;
    const uint32_t before = open ? eq_covering(ob, r->into, (int64_t)at - 1) : 0u;
    const Elf64_Sym* const y = &ob->o.syms[before];
    EqRel result = *r;
    if (before != 0u && y->st_value + y->st_size == at)
    {
        result.cover = before;
        result.at = (int64_t)y->st_size;
    }
    return result;
}

static bool eq_same_target(const EqObject* a, const EqRel* ra, const EqObject* b, const EqRel* rb, EqWeb* web)
{
    const EqRel end_a = eq_as_end(a, ra);
    const EqRel end_b = eq_as_end(b, rb);
    return eq_is_same_target(a, ra, b, rb, web) || eq_is_same_target(a, &end_a, b, rb, web) || eq_is_same_target(a, ra, b, &end_b, web) || eq_is_same_target(a, &end_a, b, &end_b, web);
}

// Whether BYTES bytes from AT on in both objects' sections are the same at first, but for what the addresses in them lead to.
static bool eq_same_piece(const EqObject* a, uint32_t section_a, uint64_t at_a, const EqObject* b, uint32_t section_b, uint64_t at_b, uint64_t bytes, EqWeb* web, char* why, size_t cap)
{
    const bool inside = at_a <= a->o.sections[section_a].sh_size && bytes <= a->o.sections[section_a].sh_size - at_a && at_b <= b->o.sections[section_b].sh_size && bytes <= b->o.sections[section_b].sh_size - at_b;
    const uint8_t* const p = eq_section_data(a, section_a, at_a, bytes);
    const uint8_t* const q = eq_section_data(b, section_b, at_b, bytes);
    uint32_t ra = eq_rel_at(a, section_a, at_a);
    uint32_t rb = eq_rel_at(b, section_b, at_b);
    bool same = inside;
    for (uint64_t i = 0u; i < bytes && same; i += 1u)
    {
        const bool la = ra < a->rel_count && a->rels[ra].section == section_a && a->rels[ra].offset == at_a + i;
        const bool lb = rb < b->rel_count && b->rels[rb].section == section_b && b->rels[rb].offset == at_b + i;
        // A section without bytes in the file is zero.
        const uint8_t x = p != NULL ? p[i] : 0u;
        const uint8_t y = q != NULL ? q[i] : 0u;
        if (la != lb || (la && !eq_same_target(a, &a->rels[ra], b, &b->rels[rb], web)))
        {
            same = false;
            snprintf(why, cap, "%s at byte %llu", la && lb ? "another address" : la ? "no address" : "an address", (unsigned long long)i);
        }
        else if (!la && x != y)
        {
            same = false;
            snprintf(why, cap, "byte %llu is %#x and clang's %#x", (unsigned long long)i, y, x);
        }
        i += la ? 7u : 0u;
        ra += la ? 1u : 0u;
        rb += lb ? 1u : 0u;
    }
    return same;
}

static int eq_by_led(const void* a, const void* b)
{
    const EqLed* const x = (const EqLed*)a;
    const EqLed* const y = (const EqLed*)b;
    return x->section != y->section ? (x->section < y->section ? -1 : 1) : (x->start > y->start) - (x->start < y->start);
}

// Whether BYTES bytes from AT on in both objects' sections are the same at first, and all that the addresses in them lead to.
// WHY gets what differs.
static bool eq_same_bytes(const EqObject* a, uint32_t section_a, uint64_t at_a, const EqObject* b, uint32_t section_b, uint64_t at_b, uint64_t bytes, char* why, size_t cap)
{
    static EqWeb web;
    eq_web_open(&web, a);
    bool same = eq_same_piece(a, section_a, at_a, b, section_b, at_b, bytes, &web, why, cap);
    for (uint32_t i = 0u; i < web.count && same; i += 1u)
    {
        const EqLed l = web.led[i];
        const Elf64_Sym* const y = &a->o.syms[l.sym];
        char inner[64];
        same = eq_same_piece(a, y->st_shndx, y->st_value, b, l.section, l.start, y->st_size, &web, inner, sizeof(inner));
        if (!same)
        {
            snprintf(why, cap, "where it points, %.50s", inner);
        }
    }
    // Objects that may change don't share bytes with any other. One of them may be the first one itself.
    const uint32_t self = eq_covering(a, section_a, (int64_t)at_a);
    const EqLed* last = NULL;
    qsort(web.led, web.count, sizeof(EqLed), eq_by_led);
    for (uint32_t i = 0u; i < web.count && same; i += 1u)
    {
        const EqLed* const l = &web.led[i];
        const bool changes = !eq_is_constant_section(a, a->o.syms[l->sym].st_shndx);
        const bool apart = l->section != section_b || l->end <= at_b || l->start >= at_b + bytes || l->sym == self;
        same = !changes || (apart && (last == NULL || last->section != l->section || last->end <= l->start));
        last = changes ? l : last;
        if (!same)
        {
            snprintf(why, cap, "two objects that it points to share bytes");
        }
    }
    return same;
}

static bool eq_pair_static(EqRun* run, uint32_t section, uint64_t at, uint64_t* out);
static bool eq_first_values_differ(EqRun* run, uint32_t section, uint64_t at, uint64_t* out);

// The address of AT of our SECTION if it is inside a constant that is known to be there, or 0.
static uint64_t eq_inside_constant(const EqRun* run, uint32_t section, uint64_t at)
{
    uint64_t result = 0u;
    for (uint32_t i = 0u; i < run->thing_count && result == 0u; i += 1u)
    {
        const EqThing* const t = &run->things[i];
        const uint64_t bytes = t->kind == 'l' ? t->length : t->bytes;
        const bool inside = t->section[1] == section && section != run->object[1]->o.text_section && at - t->at[1] < bytes;
        result = inside ? eq_thing_address(i) + (at - t->at[1]) : 0u;
    }
    return result;
}

// Whether the addresses A in clang's code and B in ours are of constants with the same bytes up to the end of the string there: C doesn't say
// whether equal string literals are one object. If the size of ours isn't known, clang's counts for both. Nothing is equal to one of clang's
// that has no known size.
static bool eq_same_literal(const EqRun* run, uint64_t a, uint64_t b)
{
    const uint64_t c[2] = { a, b };
    const EqThing* things[2] = { NULL, NULL };
    uint64_t at[2] = { 0u, 0u };
    uint64_t left[2] = { 0u, 0u }; // 0 if that isn't known
    bool constants = true;
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        const uint64_t thing = (c[i] - BUSTER_EQ_THINGS) >> BUSTER_EQ_THING_SHIFT;
        const EqThing* const t = &run->things[c[i] >= BUSTER_EQ_THINGS && thing < run->thing_count ? thing : 0u];
        at[i] = c[i] & ((UINT64_C(1) << BUSTER_EQ_THING_SHIFT) - 1u);
        things[i] = t;
        left[i] = t->kind == 'l' && at[i] < t->length ? t->length - at[i] : 0u;
        constants = constants && c[i] >= BUSTER_EQ_THINGS && thing < run->thing_count && (left[i] != 0u || t->kind == 'c');
    }
    const uint64_t bytes = left[0];
    bool same = constants && bytes != 0u && (left[1] == 0u || left[1] == bytes);
    if (same)
    {
        const uint32_t side[2] = { things[0]->section[0] != 0u ? 0u : 1u, things[1]->section[0] != 0u ? 0u : 1u };
        const uint8_t* const x = eq_section_data(run->object[side[0]], things[0]->section[side[0]], things[0]->at[side[0]] + at[0], bytes);
        const uint8_t* const y = eq_section_data(run->object[side[1]], things[1]->section[side[1]], things[1]->at[side[1]] + at[1], bytes);
        same = x != NULL && y != NULL && x[bytes - 1u] == 0u && memcmp(x, y, bytes) == 0;
    }
    return same;
}

// The number of the instruction at AT of .text, or UINT32_MAX.
static uint32_t eq_insn_at(const EqObject* ob, uint64_t at)
{
    uint32_t lo = 0u;
    uint32_t hi = ob->insn_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        lo = ob->insns[mid].addr < at ? mid + 1u : lo;
        hi = ob->insns[mid].addr < at ? hi : mid;
    }
    return lo < ob->insn_count && ob->insns[lo].addr == at ? lo : UINT32_MAX;
}

// The pair that the label INSN of SIDE's object is in, or LABEL_COUNT.
static uint32_t eq_label_pair(const EqRun* run, uint32_t side, uint32_t insn)
{
    uint32_t i = 0u;
    while (i < run->label_count && run->labels[i].at[side] != insn)
    {
        i += 1u;
    }
    return i;
}

// The address of the label INSN of SIDE's object. That of a pair is clang's.
static uint64_t eq_label_address(EqRun* run, uint32_t side, uint32_t insn)
{
    const uint32_t pair = side == 1u ? eq_label_pair(run, 1u, insn) : run->label_count;
    const EqInsn* const key = pair < run->label_count ? &run->object[0]->insns[run->labels[pair].at[0]] : &run->object[side]->insns[insn];
    return eq_thing_address(eq_thing(run, 'u', (const char*)key, 1u));
}

// The label of SIDE's object that has the address C, or UINT32_MAX.
static uint32_t eq_label_of(const EqRun* run, uint32_t side, uint64_t c)
{
    const uint64_t thing = (c - BUSTER_EQ_THINGS) >> BUSTER_EQ_THING_SHIFT;
    const bool known = c >= BUSTER_EQ_THINGS && thing < run->thing_count && run->things[thing].kind == 'u' && eq_thing_address((uint32_t)thing) == c;
    const uintptr_t key = known ? (uintptr_t)run->things[thing].key : 0u;
    uint32_t found = UINT32_MAX;
    for (uint32_t k = 0u; k < 2u && known; k += 1u)
    {
        const uintptr_t first = (uintptr_t)run->object[k]->insns;
        const uint64_t at = (key - first) / sizeof(EqInsn);
        const bool inside = key >= first && at < run->object[k]->insn_count;
        const uint32_t pair = inside && k == 0u ? eq_label_pair(run, 0u, (uint32_t)at) : run->label_count;
        found = !inside ? found : k == side ? (uint32_t)at : side == 1u && pair < run->label_count ? run->labels[pair].at[1] : found;
    }
    return found;
}

// The address of a place inside .text: of a jump table of ours, or of a label.
static uint64_t eq_link_code(EqRun* run, EqState* s, uint64_t at)
{
    const EqObject* const ob = run->object[s->side];
    const WfObjTable* const tables = (const WfObjTable*)ob->o.tables.data;
    uint64_t result = 0u;
    for (uint32_t i = 0u; i < ob->o.tables.count && result == 0u && s->side == 1u; i += 1u)
    {
        if (at >= tables[i].start && at - tables[i].start <= (uint64_t)tables[i].entries * 4u)
        {
            const uint32_t t = eq_thing(run, 'u', (const char*)(ob->o.file + ob->o.sections[ob->o.text_section].sh_offset + tables[i].start), 1u);
            run->things[t].section[1] = ob->o.text_section;
            run->things[t].at[1] = tables[i].start - BUSTER_EQ_TABLE_AT;
            run->things[t].bytes = 0u; // it isn't a constant that another name may stand for
            result = eq_thing_address(t) + BUSTER_EQ_TABLE_AT + (at - tables[i].start);
        }
    }
    const uint32_t insn = result == 0u ? eq_insn_at(ob, at) : UINT32_MAX;
    if (insn != UINT32_MAX)
    {
        result = eq_label_address(run, s->side, insn);
    }
    else if (result == 0u)
    {
        eq_undecided(s, "an address inside code");
    }
    return result;
}

// A constant of ours without a name: the thing of clang's with the same bytes, the longest if there are several, and of those the first that
// stands for no place of ours yet. Not one that other files can use, since our object has its name. Nor one with more bytes than ours is known
// to have: what is behind an entry that the linker may fold or move is another constant. Ours may well have more, since nothing reads them.
static uint32_t eq_match_constant(const EqRun* run, uint32_t section, uint64_t at)
{
    const uint32_t known = eq_literal_length(run->object[1], section, at); // 0 if it isn't
    uint32_t best = UINT32_MAX;
    uint64_t length = 0u;
    bool free = false;
    for (uint32_t i = 0u; i < run->thing_count; i += 1u)
    {
        const EqThing* const t = &run->things[i];
        const uint64_t bytes = t->kind == 'l' ? t->length : t->bytes;
        const bool shared = t->kind == 'n' && ELF64_ST_BIND(run->object[0]->o.syms[t->sym].st_info) != STB_LOCAL;
        const bool better = (known == 0u || bytes <= known) && (bytes > length || (bytes == length && bytes != 0u && !free && t->section[1] == 0u));
        char why[64];
        if (t->section[0] != 0u && !shared && better && eq_same_bytes(run->object[0], t->section[0], t->at[0], run->object[1], section, at, bytes, why, sizeof(why)))
        {
            best = i;
            length = bytes;
            free = t->section[1] == 0u;
        }
    }
    return best;
}

// Whether the symbol SYM of clang's object is a static local of the function, or of one that is run with it.
static bool eq_is_own_static(const EqRun* run, uint32_t sym)
{
    const char* const name = eq_symbol_name(run->object[0], sym);
    const char* const dot = strchr(name, '.');
    const size_t length = dot != NULL ? (size_t)(dot - name) : 0u;
    const char* const own = run->object[0]->functions[run->function[0]].name;
    bool here = length != 0u && strlen(own) == length && memcmp(own, name, length) == 0;
    for (uint32_t k = 0u; k < run->inlined_count && length != 0u && !here; k += 1u)
    {
        here = strlen(run->inlined[k]) == length && memcmp(run->inlined[k], name, length) == 0;
    }
    return here;
}

// Whether clang has static locals here that can change. If not, all of ours without a name keep their first value.
static bool eq_has_statics(EqRun* run)
{
    if (run->statics == 0u)
    {
        const EqObject* const a = run->object[0];
        run->statics = 1u;
        for (uint32_t i = 0u; i < a->data_count && run->statics == 1u; i += 1u)
        {
            run->statics = !eq_is_constant(a, a->o.syms[a->data[i]].st_shndx) && eq_is_own_static(run, a->data[i]) ? 2u : 1u;
        }
    }
    return run->statics == 2u;
}

// The thing that the symbol SYM of clang's data is. A static LOCAL has a name that only this object gives it.
static uint32_t eq_clang_thing(EqRun* run, uint32_t sym, bool local)
{
    const EqObject* const a = run->object[0];
    const Elf64_Sym* const y = &a->o.syms[sym];
    const char* const name = eq_symbol_name(a, sym);
    const uint32_t t = eq_thing(run, local ? 's' : 'n', name, (uint32_t)strlen(name));
    EqThing* const thing = &run->things[t];
    const bool constant = y->st_shndx != SHN_UNDEF && y->st_shndx < a->o.section_count && eq_is_constant(a, y->st_shndx);
    // Of one of another file, clang's IR has the type.
    const EqIrObject* const object = y->st_shndx == SHN_UNDEF ? eq_find_object(run->facts, name, (uint32_t)strlen(name)) : NULL;
    thing->bytes = y->st_size;
    thing->size = object != NULL ? object->bytes : y->st_size;
    thing->sym = sym;
    thing->section[0] = constant ? y->st_shndx : 0u;
    thing->at[0] = y->st_value;
    return t;
}

// The pair that the static local SYM of clang's object is in, or PAIR_COUNT.
static uint32_t eq_static_pair(const EqRun* run, uint32_t sym)
{
    uint32_t i = 0u;
    while (i < run->pair_count && run->things[run->pairs[i].thing].sym != sym)
    {
        i += 1u;
    }
    return i;
}

// The static local of clang's that has its place OFF at AT of our SECTION: the longest that has the same first value there and
// no pair yet. Our object has no name for it, and clang's code may not have come to it, or knows a constant's value without
// loading it. UINT32_MAX if there is none.
static uint32_t eq_match_static(EqRun* run, uint32_t section, uint64_t at, uint64_t* off)
{
    const EqObject* const a = run->object[0];
    uint32_t best = 0u;
    uint64_t length = 0u;
    for (uint32_t i = 0u; i < a->data_count; i += 1u)
    {
        const Elf64_Sym* const y = &a->o.syms[a->data[i]];
        const bool own = y->st_size > length && eq_is_own_static(run, a->data[i]) && eq_static_pair(run, a->data[i]) == run->pair_count;
        char why[80];
        for (uint64_t k = 0u; own && k < y->st_size && k <= at && k < BUSTER_EQ_COPY_BYTES && length < y->st_size; k += 1u)
        {
            if (eq_same_bytes(a, y->st_shndx, y->st_value, run->object[1], section, at - k, y->st_size, why, sizeof(why)))
            {
                best = a->data[i];
                length = y->st_size;
                *off = k;
            }
        }
    }
    return best != 0u ? eq_clang_thing(run, best, true) : UINT32_MAX;
}

// Notes that our static object at AT of SECTION is clang's T, on all paths.
static void eq_add_pair(EqRun* run, EqState* s, uint32_t t, uint32_t section, uint64_t at)
{
    if (run->pair_count < BUSTER_EQ_STATICS)
    {
        run->pairs[run->pair_count] = (EqStatic){ .thing = t, .first = at, .section = section };
        run->pair_count += 1u;
    }
    else
    {
        eq_undecided(s, "more static objects than there is room for");
    }
}

static bool eq_stands(EqRun* run, EqState* s, EqBit apart);
static bool eq_is_in_object(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes);

// The address of what a relocation leads to: SYM's place AT bytes on, or the section INTO's if SYM is 0. The same for both
// sides.
static uint64_t eq_link(EqRun* run, EqState* s, uint32_t sym, uint32_t into, int64_t at)
{
    const uint32_t side = s->side;
    const EqObject* const ob = run->object[side];
    // Our thread-local objects of a block have names that say nothing.
    const bool nameless = side == 1u && sym != 0u && strncmp(eq_symbol_name(ob, sym), "__wf_sloc_", 10u) == 0;
    at += nameless ? (int64_t)ob->o.syms[sym].st_value : 0;
    sym = nameless ? 0u : sym;
    const Elf64_Sym* const y = &ob->o.syms[sym];
    const char* const name = sym != 0u ? eq_symbol_name(ob, sym) : "";
    const bool code = into < ob->o.section_count && (ob->o.sections[into].sh_flags & SHF_EXECINSTR) != 0u;
    const bool inside = into != 0u && into < ob->o.section_count && !code;
    uint32_t short_length = 0u;
    const char* const own = eq_short_name(name, &short_length);
    uint64_t result = 0u;
    if (code && sym == 0u)
    {
        const uint32_t f = eq_function_at(ob, (uint64_t)at);
        result = f != UINT32_MAX ? eq_thing_address(eq_thing(run, 'n', ob->functions[f].name, (uint32_t)strlen(ob->functions[f].name))) : eq_link_code(run, s, (uint64_t)at);
    }
    else if (sym != 0u && side == 0u)
    {
        const bool local = inside && own != name;
        const uint32_t t = eq_clang_thing(run, sym, local);
        if (local && run->things[t].section[0] == 0u)
        {
            EqWalk* const w = run->walk[0];
            uint32_t i = 0u;
            while (i < s->static_count && w->statics[i].thing != t)
            {
                i += 1u;
            }
            if (i == s->static_count && i < BUSTER_EQ_STATICS)
            {
                w->statics[i] = (EqStatic){ .thing = t, .first = (uint64_t)at };
                s->static_count += 1u;
            }
        }
        result = eq_thing_address(t) + (uint64_t)at;
    }
    else if (sym != 0u)
    {
        // One of clang's static locals with this name, if the path has come to it. Of several, the first with the same first value that no other one of
        // ours stands for. A pair is one on all paths.
        uint32_t t = UINT32_MAX;
        bool alike = false;
        bool free = false;
        uint32_t pair = 0u;
        while (pair < run->pair_count && (run->pairs[pair].section != into || run->pairs[pair].first != y->st_value))
        {
            pair += 1u;
        }
        for (uint32_t i = 0u; i < run->thing_count && inside; i += 1u)
        {
            const EqThing* const thing = &run->things[i];
            uint32_t length = 0u;
            const char* const theirs = thing->kind == 's' ? eq_short_name(thing->key, &length) : "";
            const bool named = length == short_length && length != 0u && memcmp(theirs, own, length) == 0 && thing->bytes == y->st_size;
            const Elf64_Sym* const x = &run->object[0]->o.syms[thing->sym];
            char why[80];
            const bool same = named && !free && eq_same_bytes(run->object[0], x->st_shndx, x->st_value, ob, into, y->st_value, y->st_size, why, sizeof(why));
            const bool other = pair < run->pair_count ? run->pairs[pair].thing != i : named && eq_static_pair(run, thing->sym) != run->pair_count;
            const bool better = (same && (!alike || !other)) || (named && t == UINT32_MAX);
            t = better ? i : t;
            alike = alike || same;
            free = free || (same && !other);
        }
        if (alike && !free)
        {
            // Each of clang's stands for another one of ours, so nothing in clang's code is this object.
            t = eq_thing(run, 'u', (const char*)y, 1u);
        }
        if (free && pair == run->pair_count)
        {
            eq_add_pair(run, s, t, into, y->st_value);
        }
        // The first values are compared by themselves (eq_judge_one), but not where several objects have the name. Distances
        // between labels are each compiler's own.
        const EqIrObject* const facts = t != UINT32_MAX && !alike ? eq_find_object(run->facts, run->things[t].key, (uint32_t)strlen(run->things[t].key)) : NULL;
        const bool several = eq_data_by_short_name(run->object[0], own, short_length) == 0u || eq_data_by_short_name(ob, own, short_length) == 0u;
        if (t != UINT32_MAX && !alike && several && (facts == NULL || !facts->distances) && eq_stands(run, s, BUSTER_EQ_TRUE))
        {
            eq_differ(run, "the first value of the static object '%.*s'", (int)short_length, own);
        }
        if (t == UINT32_MAX && inside && ob->settled[sym] == 2u)
        {
            // clang may have one of the same content under another name, or none.
            t = eq_match_constant(run, into, y->st_value);
            t = t != UINT32_MAX ? t : eq_thing(run, 'u', (const char*)y, 1u);
        }
        t = t != UINT32_MAX ? t : eq_thing(run, 'n', own, inside ? short_length : (uint32_t)strlen(own));
        EqThing* const thing = &run->things[t];
        const bool constant = inside && ((!run->pair && thing->section[0] != 0u) || ob->settled[sym] != 0u || eq_is_constant(ob, into));
        thing->section[1] = constant ? into : 0u;
        thing->size = inside && thing->size == 0u ? y->st_size : thing->size;
        thing->at[1] = y->st_value;
        result = eq_thing_address(t) + (uint64_t)at;
    }
    else if (inside && side == 1u && eq_inside_constant(run, into, (uint64_t)at) != 0u)
    {
        result = eq_inside_constant(run, into, (uint64_t)at);
    }
    else if (inside && eq_is_constant_section(ob, into) && (uint64_t)at < ob->o.sections[into].sh_size)
    {
        uint32_t t = side == 1u ? eq_match_constant(run, into, (uint64_t)at) : UINT32_MAX;
        if (t == UINT32_MAX)
        {
            // Ours that isn't any of clang's stands for itself, if its size isn't known.
            const uint32_t length = eq_literal_length(ob, into, (uint64_t)at);
            t = eq_thing(run, length != 0u ? 'l' : 'c', (const char*)eq_section_data(ob, into, (uint64_t)at, 1u), length != 0u ? length : 1u);
            if (length == 0u && side == 0u)
            {
                eq_undecided(s, "a constant whose size isn't known");
            }
        }
        run->things[t].section[side] = into;
        run->things[t].at[side] = (uint64_t)at;
        result = eq_thing_address(t);
    }
    else if (inside && side == 0u && eq_is_constant(ob, into) && (uint64_t)at < ob->o.sections[into].sh_size)
    {
        // A constant with addresses in it.
        const uint32_t t = eq_thing(run, 'u', (const char*)(ob->o.file + ob->o.sections[into].sh_offset + at), 1u);
        run->things[t].section[0] = into;
        run->things[t].at[0] = (uint64_t)at;
        result = eq_thing_address(t);
    }
    else if (!inside || side == 0u || run->pair)
    {
        eq_undecided(s, "a static object without a name");
    }
    else
    {
        // One of ours in a writable section: a constant of clang's, or a static local. Zeros may be either.
        uint32_t t = eq_match_constant(run, into, (uint64_t)at);
        const uint8_t* const bytes = t != UINT32_MAX ? eq_section_data(ob, into, (uint64_t)at, 1u) : NULL;
        const uint32_t rel = eq_rel_at(ob, into, (uint64_t)at);
        const uint64_t size = t != UINT32_MAX ? run->things[t].bytes : 0u;
        bool constant = !eq_has_statics(run) || (rel < ob->rel_count && ob->rels[rel].section == into && ob->rels[rel].offset < (uint64_t)at + size);
        for (uint64_t i = 0u; bytes != NULL && i < size && !constant; i += 1u)
        {
            constant = bytes[i] != 0u;
        }
        if (constant || !eq_pair_static(run, into, (uint64_t)at, &result))
        {
            uint64_t off = 0u;
            t = constant && t != UINT32_MAX ? t : eq_match_static(run, into, (uint64_t)at, &off);
            if (t == UINT32_MAX && constant)
            {
                // A place in the file, or in a section without any there, is a key of its own.
                off = 0u;
                t = eq_thing(run, 'u', (const char*)(ob->o.file + ob->o.sections[into].sh_offset + at), 1u);
            }
            const bool changes = t != UINT32_MAX && run->things[t].kind == 's' && run->things[t].section[0] == 0u;
            if (changes)
            {
                eq_add_pair(run, s, t, into, (uint64_t)at - off);
            }
            if (t != UINT32_MAX)
            {
                run->things[t].section[1] = changes ? 0u : into;
                run->things[t].at[1] = (uint64_t)at - off;
                result = eq_thing_address(t) + off;
            }
            else if (!eq_first_values_differ(run, into, (uint64_t)at, &result))
            {
                eq_undecided(s, "a static object without a name");
            }
        }
    }
    return result;
}

// Whether clang's static object T, whose place OFF is at AT of our SECTION, has the same first value there. WHY gets what differs.
static bool eq_same_first_value(const EqRun* run, uint32_t t, uint64_t off, uint32_t section, uint64_t at, char* why, size_t cap)
{
    const EqObject* const a = run->object[0];
    const Elf64_Sym* const y = &a->o.syms[run->things[t].sym];
    return off <= at && eq_same_bytes(a, y->st_shndx, y->st_value, run->object[1], section, at - off, y->st_size, why, cap);
}

// Our static object at AT of SECTION has no name. It is one of those that clang's code came to on this path: the first with the
// same first value at the place that clang's code touched first, or else at any other. A pair is one on all paths. Returns
// whether there is one.
static bool eq_pair_static(EqRun* run, uint32_t section, uint64_t at, uint64_t* out)
{
    const EqWalk* const ref = run->walk[0];
    char why[80];
    bool found = false;
    for (uint32_t i = 0u; i < run->pair_count && !found; i += 1u)
    {
        const EqStatic* const p = &run->pairs[i];
        const uint64_t bytes = run->things[p->thing].bytes;
        found = p->section == section && at >= p->first && at - p->first < (bytes != 0u ? bytes : 1u);
        *out = found ? eq_thing_address(p->thing) + at - p->first : *out;
    }
    for (uint32_t k = 0u; k < 2u * ref->now.static_count && !found && run->pair_count < BUSTER_EQ_STATICS; k += 1u)
    {
        const EqStatic* const theirs = &ref->statics[k % ref->now.static_count];
        const bool anywhere = k >= ref->now.static_count;
        const bool free = eq_static_pair(run, run->things[theirs->thing].sym) == run->pair_count;
        const uint64_t bytes = run->things[theirs->thing].bytes;
        const uint64_t end = !anywhere ? theirs->first + 1u : bytes < BUSTER_EQ_COPY_BYTES ? bytes : 0u;
        for (uint64_t off = anywhere ? 0u : theirs->first; free && !found && off < end; off += 1u)
        {
            found = eq_same_first_value(run, theirs->thing, off, section, at, why, sizeof(why));
            if (found)
            {
                run->pairs[run->pair_count] = (EqStatic){ .thing = theirs->thing, .first = at - off, .section = section };
                run->pair_count += 1u;
                *out = eq_thing_address(theirs->thing) + off;
            }
        }
    }
    return found;
}

// The same, where none has the same first value: the first of clang's that has no pair differs from ours. False if all have one.
static bool eq_first_values_differ(EqRun* run, uint32_t section, uint64_t at, uint64_t* out)
{
    const EqWalk* const ref = run->walk[0];
    uint32_t i = 0u;
    while (i < ref->now.static_count && eq_static_pair(run, run->things[ref->statics[i].thing].sym) != run->pair_count)
    {
        i += 1u;
    }
    const bool found = i < ref->now.static_count && eq_stands(run, &run->walk[1]->now, BUSTER_EQ_TRUE);
    if (found)
    {
        const uint32_t t = ref->statics[i].thing;
        uint32_t length = 0u;
        const char* const name = eq_short_name(run->things[t].key, &length);
        char why[80] = "it is elsewhere";
        (void)eq_same_first_value(run, t, ref->statics[i].first, section, at, why, sizeof(why));
        eq_differ(run, "the first value of the static object '%.*s': %s", (int)length, name, why);
        *out = eq_thing_address(t);
    }
    return found;
}

// Finds the objects of OURS that keep their first value, whatever section they are in: 1 is what clang has in a constant
// section, and 2 a static one that clang left out because no code mentions it. Of several with one name, the first value tells.
// That is so because both compile the same source. Of two VERSIONS, the second may have any variable that the first doesn't, so there
// only constant sections count.
static void eq_settle(const EqObject* clang, EqObject* ours, bool versions)
{
    ours->settled = (uint8_t*)calloc((size_t)ours->o.sym_count + 1u, 1u);
    for (uint32_t i = 0u; i < ours->data_count && ours->settled != NULL; i += 1u)
    {
        const uint32_t sym = ours->data[i];
        const Elf64_Sym* const y = &ours->o.syms[sym];
        uint32_t length = 0u;
        const char* const name = eq_short_name(eq_symbol_name(ours, sym), &length);
        uint32_t same = 0u;
        uint32_t constant = 0u;
        uint32_t alike = 0u;
        uint32_t alike_constant = 0u;
        const uint32_t first = eq_find_short_name(clang, name, length, &same);
        for (uint32_t k = 0u; k < same; k += 1u)
        {
            const Elf64_Sym* const x = &clang->o.syms[clang->by_short[first + k]];
            const uint32_t is = x->st_size == y->st_size && eq_is_constant(clang, x->st_shndx) ? 1u : 0u;
            char why[80];
            const bool both = x->st_shndx < clang->o.section_count && y->st_shndx < ours->o.section_count && x->st_size == y->st_size;
            const uint32_t like = both && eq_same_bytes(clang, x->st_shndx, x->st_value, ours, y->st_shndx, y->st_value, y->st_size, why, sizeof(why)) ? 1u : 0u;
            constant += is;
            alike += like;
            alike_constant += is & like;
        }
        const bool settles = same != 0u && (same == constant || (alike != 0u && alike == alike_constant));
        const bool can = !versions || eq_is_constant(ours, y->st_shndx);
        ours->settled[sym] = !can ? 0u : same == 0u && ELF64_ST_BIND(y->st_info) == STB_LOCAL ? 2u : settles ? 1u : 0u;
    }
}

// BYTES bytes, at most 8, of a section whose content is constant, or 0 if that isn't one value.
static EqTerm eq_constant_value(EqRun* run, EqState* s, uint32_t section, uint64_t at, uint32_t bytes)
{
    const EqObject* const ob = run->object[s->side];
    static const uint8_t zeros[8];
    const Elf64_Shdr* const sh = &ob->o.sections[section];
    const bool empty = sh->sh_type == SHT_NOBITS && at <= sh->sh_size && bytes <= sh->sh_size - at;
    const uint8_t* const data = empty ? zeros : eq_section_data(ob, section, at, bytes);
    const uint32_t r = eq_rel_at(ob, section, at >= 7u ? at - 7u : 0u);
    EqTerm result = 0u;
    uint32_t inside = r;
    while (inside < ob->rel_count && ob->rels[inside].section == section && ob->rels[inside].offset + 8u <= at)
    {
        inside += 1u;
    }
    const EqRel* const rel = &ob->rels[inside];
    const bool linked = inside < ob->rel_count && rel->section == section && rel->offset < at + bytes;
    if (data != NULL && linked && rel->offset == at && bytes == 8u && rel->type == R_X86_64_64)
    {
        result = eq_const(&run->q, eq_link(run, s, rel->cover, rel->into, rel->at), 64u);
    }
    else if (data != NULL && !linked)
    {
        uint64_t v = 0u;
        memcpy(&v, data, bytes);
        result = eq_const(&run->q, v, 8u * bytes);
    }
    return result;
}

// Whether ADDR is in an object whose bytes don't change, for the worlds of eq_show: OUT gets the one there. An address in the
// object isn't known here.
static bool eq_constant_byte(const void* of, uint64_t addr, uint8_t* out)
{
    const EqRun* const run = (const EqRun*)of;
    const uint64_t thing = (addr - BUSTER_EQ_THINGS) >> BUSTER_EQ_THING_SHIFT;
    const EqThing* const t = &run->things[thing < run->thing_count ? thing : 0u];
    const uint32_t side = t->section[0] != 0u ? 0u : 1u;
    const EqObject* const ob = run->object[side];
    const uint64_t at = t->at[side] + (addr & ((UINT64_C(1) << BUSTER_EQ_THING_SHIFT) - 1u));
    bool constant = addr >= BUSTER_EQ_THINGS && thing < run->thing_count && t->section[side] != 0u && at < ob->o.sections[t->section[side]].sh_size;
    if (constant)
    {
        const uint8_t* const byte = eq_section_data(ob, t->section[side], at, 1u);
        const uint32_t r = eq_rel_at(ob, t->section[side], at >= 7u ? at - 7u : 0u);
        constant = !(r < ob->rel_count && ob->rels[r].section == t->section[side] && ob->rels[r].offset <= at);
        *out = byte != NULL ? *byte : 0u;
    }
    return constant;
}

// ---------------------------------------------------------------------------
// The frame
// ---------------------------------------------------------------------------

static bool eq_in_frame(uint64_t addr)
{
    return addr - BUSTER_EQ_LOWEST < BUSTER_EQ_FRAME_BYTES;
}

static bool eq_is_frame_term(const Eq* q, EqTerm t)
{
    return eq_is_const(q, t) && eq_at(q, t)->width == 64u && eq_in_frame(eq_at(q, t)->imm);
}

static EqTerm eq_frame_read(EqRun* run, EqState* s, uint64_t addr, uint32_t bytes)
{
    Eq* const q = &run->q;
    const uint32_t from = (uint32_t)(addr - BUSTER_EQ_LOWEST);
    EqTerm result = 0u;
    for (uint32_t i = from; i < from + bytes && i < BUSTER_EQ_FRAME_BYTES; i += 1u)
    {
        if (s->frame[i] == 0u)
        {
            // Unset bytes are those of an 8-byte word, so that every access to one finds the same.
            const uint64_t at = BUSTER_EQ_LOWEST + i;
            const uint32_t start = i - (uint32_t)(at & 7u);
            const bool argument = at >= run->entry + 8u;
            const bool back = !argument && at >= run->entry;
            const uint8_t flags = argument ? 0u : back ? 0u : s->side == 0u ? BUSTER_EQ_CLANG_GARBAGE : BUSTER_EQ_OUR_GARBAGE;
            const EqTerm word = eq_word(q, 64u, argument ? EQ_W_IN : back ? EQ_W_RETURN : EQ_W_UNINIT, start, argument || back ? 0u : s->side + 1u, flags);
            s->low = start < s->low ? start : s->low;
            for (uint32_t k = 0u; k < 8u && start + k < BUSTER_EQ_FRAME_BYTES; k += 1u)
            {
                s->part[start + k] = s->frame[start + k] == 0u ? (uint8_t)k : s->part[start + k];
                s->frame[start + k] = s->frame[start + k] == 0u ? word : s->frame[start + k];
            }
        }
    }
    for (uint32_t i = 0u; i < bytes;)
    {
        const EqTerm t = s->frame[from + i];
        const uint32_t part = s->part[from + i];
        uint32_t n = 1u;
        while (i + n < bytes && s->frame[from + i + n] == t && s->part[from + i + n] == part + n)
        {
            n += 1u;
        }
        const EqTerm piece = eq_ext(q, t, 8u * part, 8u * n);
        result = result == 0u ? piece : eq_cat(q, piece, result);
        i += n;
    }
    return result;
}

static void eq_frame_write(EqRun* run, EqState* s, uint64_t addr, EqTerm v)
{
    const uint32_t from = (uint32_t)(addr - BUSTER_EQ_LOWEST);
    const uint32_t bytes = eq_at(&run->q, v)->width / 8u;
    s->low = from < s->low ? from : s->low;
    for (uint32_t i = 0u; i < bytes && from + i < BUSTER_EQ_FRAME_BYTES; i += 1u)
    {
        s->frame[from + i] = v;
        s->part[from + i] = (uint8_t)i;
    }
}

static void eq_store_pieces(EqRun* run, EqState* s, EqTerm addr, EqTerm v)
{
    Eq* const q = &run->q;
    // Eight bytes that aren't aligned are two times four, so that copies of a structure in other pieces are the same stores.
    if (eq_at(q, v)->width == 64u && (eq_constant_part(q, addr) & 7u) != 0u)
    {
        s->memory = eq_store(q, s->memory, addr, eq_ext(q, v, 0u, 32u));
        s->memory = eq_store(q, s->memory, eq_offset(q, addr, 4u), eq_ext(q, v, 32u, 32u));
    }
    else
    {
        s->memory = eq_store(q, s->memory, addr, v);
    }
}

// Whether the constant part of ADDR is in a local that only our code gave away.
static bool eq_is_own_local(const Eq* q, EqTerm addr)
{
    const uint64_t at = eq_constant_part(q, addr);
    return at >= BUSTER_EQ_LOCALS && at < BUSTER_EQ_LOCALS_END && ((at >> 24) & 255u) >= BUSTER_EQ_OWN_LOCAL;
}

static uint64_t eq_local_address(const EqState* s, uint32_t local, uint64_t at)
{
    // Offset by half a slot so negative displacements folded into a local's base (such as p + n * 64 - 8) stay in the same local and version.
    return BUSTER_EQ_LOCALS + ((uint64_t)s->locals[local].version << 32) + ((uint64_t)s->locals[local].number << 24) + UINT64_C(0x800000) + at;
}

// An instruction traps if the bit TRAPS holds. On a path that goes on, clang's code didn't, so ours may not either, as WHY says.
// Mostly the path knows it, since clang's code has checked it.
static void eq_check_trap(EqRun* run, EqState* s, EqBit traps, const char* why)
{
    Eq* const q = &run->q;
    const uint32_t known = eq_known(&s->path, traps);
    if (s->side == 0u && known == 1u)
    {
        s->end = EQ_IS_UNDEFINED;
    }
    else if (known == 2u && (s->side == 0u || run->walk[0]->now.end == EQ_IS_CUT))
    {
        // What clang's code would have checked after the cut isn't known either.
        eq_learn(q, &s->path, eq_not(traps));
    }
    else if (s->side == 1u && known != 0u && eq_meet(q, &s->path, traps, BUSTER_EQ_BRANCH_STEPS, NULL) != BUSTER_EQ_FALSE && eq_stands(run, s, traps))
    {
        eq_differ(run, "%s", why);
    }
}

// An access of 16 bytes at ADDR, which is the operand O, traps unless that is aligned. clang's code shows which addresses are,
// but for the frame's, which are known, and for those of static objects, whose place in our object counts.
static void eq_check_alignment(EqRun* run, EqState* s, const EqOperand* o, EqTerm addr)
{
    Eq* const q = &run->q;
    const EqObject* const ob = run->object[s->side];
    const EqRel* const rel = o->rel != 0u ? &ob->rels[o->rel - 1u] : NULL;
    const bool placed = rel != NULL && rel->into != 0u && eq_is_const(q, addr);
    const bool right = placed && ob->o.sections[rel->into].sh_addralign >= 16u && (eq_target_place(ob, rel) & 15u) == 0u;
    // A local that was given away is at a round address in memory, but not so in the frame.
    const uint64_t base = eq_constant_part(q, addr);
    uint64_t skew = 0u;
    for (uint32_t i = 0u; i < s->local_count && base >= BUSTER_EQ_LOCALS && base < BUSTER_EQ_LOCALS_END; i += 1u)
    {
        skew = (base >> 24) == (eq_local_address(s, i, 0u) >> 24) ? s->locals[i].lo & 15u : skew;
    }
    const EqBit off = placed ? (right ? BUSTER_EQ_FALSE : BUSTER_EQ_TRUE) : eq_not(eq_is_zero(q, eq_ext(q, eq_offset(q, addr, skew), 0u, 4u)));
    if (s->side == 0u && off == BUSTER_EQ_TRUE)
    {
        eq_undecided(s, "a vector of clang's that isn't aligned");
    }
    else
    {
        eq_check_trap(run, s, off, "it traps: an aligned access of 16 bytes at an address that may not be");
    }
}

// The same for a vector of BYTES bytes that isn't one of SSE's.
static void eq_check_wide_alignment(EqRun* run, EqState* s, const EqOperand* o, EqTerm addr, uint32_t bytes)
{
    Eq* const q = &run->q;
    const EqObject* const ob = run->object[s->side];
    const EqRel* const rel = o != NULL && o->rel != 0u ? &ob->rels[o->rel - 1u] : NULL;
    const uint32_t bits = (uint32_t)__builtin_ctz(bytes);
    const uint64_t mask = (uint64_t)bytes - 1u;
    const bool placed = rel != NULL && rel->into != 0u && eq_is_const(q, addr);
    const bool right = placed && ob->o.sections[rel->into].sh_addralign >= bytes && (eq_target_place(ob, rel) & mask) == 0u;
    const uint64_t base = eq_constant_part(q, addr);
    uint64_t skew = 0u;
    for (uint32_t i = 0u; i < s->local_count && base >= BUSTER_EQ_LOCALS && base < BUSTER_EQ_LOCALS_END; i += 1u)
    {
        skew = (base >> 24) == (eq_local_address(s, i, 0u) >> 24) ? s->locals[i].lo & mask : skew;
    }
    const EqBit off = placed ? (right ? BUSTER_EQ_FALSE : BUSTER_EQ_TRUE) : eq_not(eq_is_zero(q, eq_ext(q, eq_offset(q, addr, skew), 0u, bits)));
    if (s->side == 0u && off == BUSTER_EQ_TRUE)
    {
        eq_undecided(s, "a vector of clang's that isn't aligned");
    }
    else if (s->side == 0u && off != BUSTER_EQ_FALSE)
    {
        // The first version's code is right, so this can't happen.
        eq_learn(q, &s->path, eq_not(off));
    }
    else
    {
        eq_check_trap(run, s, off, "it traps: an aligned access at an address that may not be");
    }
}

// A division of HI and LO by BY traps if BY is zero or the quotient doesn't fit.
static void eq_check_division(EqRun* run, EqState* s, EqTerm lo, EqTerm hi, EqTerm by, bool is_signed)
{
    Eq* const q = &run->q;
    const uint32_t width = eq_at(q, by)->width;
    const bool plain = !is_signed || hi == eq_sext(q, eq_ext(q, lo, width - 1u, 1u), width);
    const EqBit over = is_signed ? eq_and(q, eq_test(q, EQ_IS_EQUAL, by, eq_const(q, UINT64_MAX, width)), eq_test(q, EQ_IS_EQUAL, lo, eq_const(q, UINT64_C(1) << (width - 1u), width))) : BUSTER_EQ_FALSE;
    const EqBit traps = is_signed ? eq_or(q, eq_is_zero(q, by), over) : eq_not(eq_test(q, EQ_IS_BELOW, hi, by));
    if (!plain)
    {
        eq_undecided(s, "a signed division of two registers");
    }
    else
    {
        eq_check_trap(run, s, traps, "it traps: it divides by zero, or the quotient doesn't fit");
    }
}

// The address in memory of the frame address C, if its local was given away. 0 if not. With PAST, C may be the end of one
// that was, if it is in no other.
static uint64_t eq_given(const EqState* s, uint64_t c, bool past)
{
    uint64_t inside = 0u;
    uint64_t end = 0u;
    for (uint32_t i = 0u; i < s->local_count && inside == 0u; i += 1u)
    {
        const EqLocal* const l = &s->locals[i];
        inside = !l->gone && c >= l->lo && c < l->hi ? eq_local_address(s, i, c - l->lo) : 0u;
        end = !l->gone && c == l->hi && past ? eq_local_address(s, i, c - l->lo) : end;
    }
    return inside != 0u ? inside : end;
}

// What the IR says of the function, which may have it under another of its names.
static const EqIrFunction* eq_facts_of(const EqRun* run, uint32_t function)
{
    const EqFunction* const all = run->object[0]->functions;
    uint32_t i = function;
    while (i != 0u && all[i - 1u].start == all[function].start)
    {
        i -= 1u;
    }
    const EqIrFunction* found = eq_find_function(run->facts, all[function].name, (uint32_t)strlen(all[function].name));
    for (; i < run->object[0]->function_count && all[i].start == all[function].start && found == NULL; i += 1u)
    {
        found = eq_find_function(run->facts, all[i].name, (uint32_t)strlen(all[i].name));
    }
    return found;
}

// Where the stack pointer was when the function of call NEST began, 0 being the one that is compared.
static uint64_t eq_entry_of(const EqRun* run, const EqState* s, uint32_t nest)
{
    return nest == 0u ? run->entry : s->calls[nest - 1u].rsp - 8u;
}

// The code takes MASK's bits of the address AT. If that is in the frame, what comes of it depends on where the frame is, and
// eq_judge compares the functions at every such place. If it is how clang's code aligns its FRAME, then clang's report has the
// locals at distances from another place than the stack pointer at entry, which is noted here. (Its code finds them from the
// frame's low end, whose distance to them is rounded up to the alignment.)
static void eq_round_address(EqRun* run, EqState* s, uint64_t at, uint64_t mask, bool frame)
{
    const uint64_t low = (int64_t)mask < 0 ? ~mask : mask;
    const uint64_t every = low != 0u ? UINT64_C(2) << (63u - (uint32_t)__builtin_clzll(low)) : 1u; // from here on up, all bits or none
    if (eq_in_frame(at) || (uint32_t)(at - BUSTER_EQ_LOWEST) < BUSTER_EQ_FRAME_BYTES)
    {
        // A kernel's stack pointer is rounded for its vectors, and all of its frame is as far from that as before.
        run->every = every > run->every && !(run->pair && frame) ? every : run->every;
        s->slots_from[s->nest] = frame ? (at & mask) - 8u + every * ((eq_entry_of(run, s, s->nest) + 8u - at) / every) : s->slots_from[s->nest];
    }
}

// Finds the local that the frame address C is in: clang's report has its size, and ours is the one that clang's code gave away
// at this point.
static bool eq_find_local(EqRun* run, EqState* s, uint64_t c, EqLocal* out)
{
    bool found = false;
    if (s->side == 0u)
    {
        const EqSlot* const slots = (const EqSlot*)run->facts->slots.data;
        for (uint32_t k = s->nest + 1u; k-- != 0u && !found;)
        {
            const uint32_t f = k == s->nest ? s->function : s->calls[k].function;
            const uint64_t entry = eq_entry_of(run, s, k);
            const EqIrFunction* const fn = eq_facts_of(run, f);
            for (uint32_t i = 0u; fn != NULL && i < fn->slot_count && !found; i += 1u)
            {
                const EqSlot* const slot = &slots[fn->slot_first + i];
                const uint64_t lo = (slot->at < 0 && s->slots_from[k] != 0u ? s->slots_from[k] : entry) + (uint64_t)slot->at;
                found = c - lo < slot->bytes;
                *out = (EqLocal){ .lo = lo, .hi = lo + slot->bytes, .align = slot->align, .most = slot->most, .version = s->version, .nest = (uint8_t)k, .argument = slot->at >= 0 };
            }
        }
    }
    else if (s->shared_count < run->walk[0]->now.local_count)
    {
        const uint32_t number = run->order[s->shared_count] < run->walk[0]->now.local_count ? run->order[s->shared_count] : s->shared_count;
        const EqLocal* const theirs = &run->walk[0]->now.locals[number];
        out->number = (uint8_t)number;
        // Its extent is in FIRST's terms, since clang's frame may be gone.
        out->lo = c - (theirs->first - theirs->lo);
        out->hi = out->lo + (theirs->hi - theirs->lo);
        out->version = theirs->version;
        out->nest = (uint8_t)s->nest;
        out->argument = theirs->argument;
        found = true;
        if (theirs->most != 0u && (out->lo & (theirs->most - 1u)) != 0u && eq_stands(run, s, BUSTER_EQ_TRUE))
        {
            if ((out->lo & (theirs->align - 1u)) != 0u)
            {
                eq_differ(run, "a local that isn't aligned to %u bytes", theirs->align);
            }
            else
            {
                eq_undecided(s, "how far a local has to be aligned");
            }
        }
        for (uint32_t i = 0u; i < s->local_count; i += 1u)
        {
            found = found && !(!s->locals[i].gone && out->lo < s->locals[i].hi && s->locals[i].lo < out->hi);
        }
    }
    else
    {
        // Our code alone gives one away, to index a table of its own, or by mistake. It is as large as what was set there.
        const uint32_t from = (uint32_t)(c - BUSTER_EQ_LOWEST);
        uint32_t end = from + 1u;
        while (end < BUSTER_EQ_FRAME_BYTES && s->frame[end] != 0u && eq_given(s, c + (end - from), false) == 0u)
        {
            end += 1u;
        }
        out->lo = c;
        out->hi = c + (end - from);
        out->version = s->version;
        out->number = (uint8_t)(BUSTER_EQ_OWN_LOCAL + s->local_count);
        found = true;
    }
    return found;
}

// Gives away the local that the frame address C is in, if that hasn't happened, and returns its address in memory.
static uint64_t eq_give_away(EqRun* run, EqState* s, uint64_t c)
{
    static uint64_t todo[BUSTER_EQ_LOCAL_CAP * 4u];
    uint32_t count = 1u;
    todo[0] = c;
    // A local may hold the addresses of others, which go with it.
    while (count != 0u && s->undecided == NULL)
    {
        count -= 1u;
        const uint64_t at = todo[count];
        EqLocal l = { 0 };
        // The end of one is no other, unless clang's code has one more.
        const bool end = s->side == 1u && s->shared_count == run->walk[0]->now.local_count && eq_given(s, at, true) != 0u;
        if (eq_given(s, at, false) == 0u && !end && eq_find_local(run, s, at, &l))
        {
            if (s->local_count == BUSTER_EQ_LOCAL_CAP)
            {
                eq_undecided(s, "many locals' addresses used");
            }
            else
            {
                l.first = at;
                l.number = s->side == 0u ? (uint8_t)s->shared_count : l.number;
                s->shared_count += l.number < BUSTER_EQ_OWN_LOCAL ? 1u : 0u;
                s->locals[s->local_count] = l;
                s->local_count += 1u;
                for (uint64_t x = l.lo; x + 8u <= l.hi && eq_in_frame(x) && eq_in_frame(x + 7u); x += 8u)
                {
                    const uint32_t i = (uint32_t)(x - BUSTER_EQ_LOWEST);
                    const EqTerm t = s->frame[i];
                    const bool whole = t != 0u && s->part[i] == 0u && s->frame[i + 7u] == t && s->part[i + 7u] == 7u;
                    if (whole && eq_is_frame_term(&run->q, t) && count < sizeof(todo) / sizeof(todo[0]))
                    {
                        todo[count] = eq_at(&run->q, t)->imm;
                        count += 1u;
                    }
                }
            }
        }
        else if (eq_given(s, at, true) == 0u)
        {
            eq_undecided(s, s->side == 0u ? "a frame address outside any local" : "locals' addresses used in another order");
        }
    }
    // Their bytes move once all of them have their addresses.
    for (uint32_t k = 0u; k < s->local_count && s->undecided == NULL; k += 1u)
    {
        EqLocal* const l = &s->locals[k];
        for (uint64_t x = l->lo; x < l->hi && eq_in_frame(x) && !l->gone;)
        {
            const uint32_t i = (uint32_t)(x - BUSTER_EQ_LOWEST);
            uint32_t n = 8u;
            bool set = false;
            while (n != 0u && !set)
            {
                set = (x - l->lo) % n == 0u && x + n <= l->hi && i + n <= BUSTER_EQ_FRAME_BYTES;
                for (uint32_t b = 0u; b < n && set; b += 1u)
                {
                    set = s->frame[i + b] != 0u;
                }
                n = set ? n : n / 2u;
            }
            if (set)
            {
                EqTerm v = eq_frame_read(run, s, x, n);
                const uint64_t moved = n == 8u && eq_is_frame_term(&run->q, v) ? eq_given(s, eq_at(&run->q, v)->imm, true) : 0u;
                v = moved != 0u ? eq_const(&run->q, moved, 64u) : v;
                memset(&s->frame[i], 0, n * sizeof(s->frame[0]));
                eq_store_pieces(run, s, eq_const(&run->q, eq_local_address(s, k, x - l->lo), 64u), v);
            }
            x += set ? n : 1u;
        }
    }
    return eq_given(s, c, true);
}

// Whether the function of clang's local NUMBER had returned when VERSION calls were made.
static bool eq_is_over(const EqRun* run, uint32_t number, uint32_t version)
{
    const EqState* const theirs = &run->walk[0]->now;
    return number < theirs->local_count && theirs->locals[number].gone && theirs->locals[number].until <= version;
}

// The local of S, which our code gave away, that the constant part of ADDR is in, or BUSTER_EQ_LOCAL_CAP.
static uint32_t eq_given_local(const Eq* q, const EqState* s, EqTerm addr)
{
    const uint64_t at = eq_constant_part(q, addr);
    const uint32_t number = at >= BUSTER_EQ_LOCALS && at < BUSTER_EQ_LOCALS_END ? (uint32_t)(at >> 24) & 255u : UINT32_MAX;
    uint32_t found = BUSTER_EQ_LOCAL_CAP;
    for (uint32_t i = 0u; i < s->local_count && number != UINT32_MAX; i += 1u)
    {
        found = s->locals[i].number == number ? i : found;
    }
    return found;
}

// Has our path know what clang's path, which A is the end of, says about addresses.
static void eq_learn_elsewhere(EqRun* run, const EqState* a)
{
    Eq* const q = &run->q;
    eq_forget_elsewhere(q);
    for (EqTerm t = a->touched; t != 0u; t = eq_at(q, t)->b)
    {
        const EqTermNode n = *eq_at(q, t);
        if (n.imm >> 16 != 0u)
        {
            eq_note_elsewhere(q, n.a, (uint32_t)n.imm & 255u, n.imm >> 16);
        }
    }
}

// The locals of S that are gone, a bit for each.
static uint64_t eq_gone_locals(const EqState* s)
{
    uint64_t gone = 0u;
    for (uint32_t i = 0u; i < s->local_count; i += 1u)
    {
        gone |= s->locals[i].gone ? UINT64_C(1) << i : 0u;
    }
    return gone;
}

// Whether only the function itself knows the frame address C. That is so again once its local is over.
static bool eq_is_private(const EqRun* run, const EqState* s, uint64_t c)
{
    bool known = false;
    for (uint32_t i = 0u; i < s->local_count; i += 1u)
    {
        const EqLocal* const l = &s->locals[i];
        known = known || (!l->gone && c >= l->lo && c < l->hi && !eq_is_over(run, l->number, s->version));
    }
    return !known;
}

// V, or the place in the frame that it is the address of if that is in one of our locals OVER.
static EqTerm eq_in_frame_again(EqRun* run, const EqState* s, uint64_t over, EqTerm v)
{
    const uint32_t i = eq_at(&run->q, v)->width == 64u ? eq_given_local(&run->q, s, v) : BUSTER_EQ_LOCAL_CAP;
    const bool back = i < BUSTER_EQ_LOCAL_CAP && ((over >> i) & 1u) != 0u;
    return back ? eq_offset(&run->q, v, s->locals[i].lo - eq_local_address(s, i, 0u)) : v;
}

// The body of a function that clang's code calls may be a part of ours. Its locals keep their places in our frame, but once the
// function has returned in clang's code, nobody may use their addresses any more. So at the next call that both codes have they
// are no longer given away: the places may serve another call of the function, or anything else. Of what they hold, only what our
// code has stored since the last call counts.
static void eq_take_back(EqRun* run, EqState* s)
{
    _Static_assert(BUSTER_EQ_LOCAL_CAP <= 64u, "a bit for each local");
    Eq* const q = &run->q;
    uint64_t over = 0u;
    for (uint32_t i = 0u; i < s->local_count; i += 1u)
    {
        over |= !s->locals[i].gone && eq_is_over(run, s->locals[i].number, s->version) ? UINT64_C(1) << i : 0u;
    }
    uint64_t unsure = 0u; // of them, those that a store may have changed whose place isn't known
    for (EqTerm m = s->memory; over != 0u && eq_at(q, m)->op == EQ_STORE; m = eq_at(q, m)->c)
    {
        const EqTerm addr = eq_at(q, m)->a;
        const uint32_t i = eq_is_const(q, addr) ? eq_given_local(q, s, addr) : BUSTER_EQ_LOCAL_CAP;
        for (uint32_t k = 0u; k < s->local_count && !eq_is_const(q, addr); k += 1u)
        {
            const EqTerm local = eq_const(q, eq_local_address(s, k, 0u), 64u);
            const bool may = ((over >> k) & 1u) != 0u && !eq_apart(q, addr, eq_at(q, eq_at(q, m)->b)->width / 8u, local, 1u);
            unsure |= may ? UINT64_C(1) << k : 0u;
        }
        if (i < BUSTER_EQ_LOCAL_CAP && ((unsure >> i) & 1u) != 0u)
        {
            eq_undecided(s, "a store that may be to a local's place that serves again");
        }
        else if (i < BUSTER_EQ_LOCAL_CAP && ((over >> i) & 1u) != 0u)
        {
            // The last store to a byte comes first.
            const EqTerm v = eq_in_frame_again(run, s, over, eq_at(q, m)->b);
            const uint64_t from = s->locals[i].lo + (eq_at(q, addr)->imm - eq_local_address(s, i, 0u)) - BUSTER_EQ_LOWEST;
            for (uint32_t k = 0u; k < eq_at(q, v)->width / 8u && from + k < BUSTER_EQ_FRAME_BYTES; k += 1u)
            {
                s->part[from + k] = s->frame[from + k] == 0u ? (uint8_t)k : s->part[from + k];
                s->frame[from + k] = s->frame[from + k] == 0u ? v : s->frame[from + k];
                s->low = from < s->low ? (uint32_t)from : s->low;
            }
        }
    }
    for (uint32_t i = 0u; i < 16u && over != 0u; i += 1u)
    {
        s->r[i] = eq_in_frame_again(run, s, over, s->r[i]);
    }
    for (uint32_t i = 0u; i < s->local_count; i += 1u)
    {
        const bool ends = ((over >> i) & 1u) != 0u;
        s->locals[i].until = ends ? s->version : s->locals[i].until;
        s->locals[i].gone = s->locals[i].gone || ends;
    }
}

// A value that leaves the frame: the address of a local becomes the one that both sides have for it.
static EqTerm eq_leaving(EqRun* run, EqState* s, EqTerm v)
{
    return eq_is_frame_term(&run->q, v) ? eq_const(&run->q, eq_give_away(run, s, eq_at(&run->q, v)->imm), 64u) : v;
}

// Our code may not use a local by the address that it had before it was gone.
static void eq_check_gone(EqRun* run, EqState* s, EqTerm addr)
{
    const uint32_t i = s->side == 1u ? eq_given_local(&run->q, s, addr) : BUSTER_EQ_LOCAL_CAP;
    if (i < BUSTER_EQ_LOCAL_CAP && s->locals[i].gone)
    {
        eq_undecided(s, "our code uses a local whose function has returned");
    }
}

// ---------------------------------------------------------------------------
// Memory
// ---------------------------------------------------------------------------

static void eq_touch(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes, bool writes)
{
    if (!eq_is_local(&run->q, addr) && !run->quiet)
    {
        s->touched = eq_term(&run->q, EQ_TOUCH, 1u, addr, s->touched, run->when, bytes | (writes ? 256u : 0u) | run->q.over << 16, 0u);
    }
}

// Notes a load of BYTES bytes from AT on in the constant object T, whose address is ADDR, if it goes on after the object's end. What comes
// there is nobody's to read.
static void eq_touch_past_end(EqRun* run, EqState* s, const EqThing* t, uint64_t at, EqTerm addr, uint32_t bytes)
{
    if (t->size != 0u && at < t->size + BUSTER_EQ_PAGE && at + bytes > t->size)
    {
        eq_touch(run, s, addr, bytes, false);
    }
}

// What is read and written from now on only is if WHEN holds. Returns what was so before.
static EqBit eq_only_if(EqRun* run, EqBit when)
{
    const EqBit before = run->when;
    run->when = when == BUSTER_EQ_TRUE ? 0u : when;
    return before;
}

#define BUSTER_EQ_ACT_CAP (UINT32_C(1) << 18)
#define BUSTER_EQ_WRITES 64u // of our code since its last call, for a read that changes places

// Goes on at AT. After a jump back, an expression is evaluated anew.
static void eq_go_to(EqState* s, uint32_t at)
{
    s->full = at <= s->at ? BUSTER_EQ_NOWHERE : s->full;
    s->at = at;
}

// The instruction that S is at, as one of its object.
static uint32_t eq_insn_of(const EqRun* run, const EqState* s)
{
    return run->object[s->side]->functions[s->function].first + s->at;
}

// Notes what the path does, on clang's side with its place in the source.
static void eq_note_act(EqRun* run, EqState* s, char kind, EqTerm addr, EqTerm value, uint32_t bytes)
{
    if (run->open && run->act_count == BUSTER_EQ_ACT_CAP)
    {
        eq_undecided(s, "many reads and writes");
    }
    else if (run->open)
    {
        const uint32_t place = s->side == 0u ? run->source->places[eq_insn_of(run, s)] : BUSTER_EQ_NOWHERE;
        const uint32_t full = place != BUSTER_EQ_NOWHERE ? eq_full_expression(&run->source->text, place) : BUSTER_EQ_NOWHERE;
        const bool fresh = full != s->full || full == BUSTER_EQ_NOWHERE;
        run->moments += fresh ? 1u : 0u;
        s->moment = fresh ? run->moments : s->moment;
        s->full = full;
        run->acts[run->act_count] = (EqAct){ .before = s->acts, .caller = s->caller, .moment = s->moment, .full = full, .place = place, .insn = eq_insn_of(run, s), .version = s->version, .time = run->act_count, .addr = addr, .value = value, .bytes = (uint8_t)bytes, .kind = kind };
        s->acts = run->act_count;
        run->act_count += 1u;
    }
}

// Lists the acts of clang's path A in their order.
static void eq_line_up(EqRun* run, const EqState* a)
{
    uint32_t count = 0u;
    uint32_t calls = a->version;
    run->line_count = 0u;
    for (uint32_t i = run->open ? a->acts : 0u; i != 0u; i = run->acts[i].before)
    {
        count += 1u;
    }
    run->line_count = count;
    for (uint32_t i = run->open ? a->acts : 0u; i != 0u; i = run->acts[i].before)
    {
        count -= 1u;
        run->line[count] = i;
        if (run->acts[i].kind == 'c')
        {
            calls -= 1u;
            run->ref_calls[calls] = count;
        }
    }
}

// Whether the write W is a piece of a structure that is copied: it stores what was read at the same place of the text. C reads all of
// a structure before it writes, and forbids that the two overlap in part (C17 6.5.16.1p3).
static bool eq_is_copy(const EqRun* run, const EqAct* w)
{
    bool copies = false;
    for (uint32_t i = w->before; w->kind == 'w' && i != 0u && !copies && run->acts[i].place == w->place && run->acts[i].moment == w->moment; i = run->acts[i].before)
    {
        copies = run->acts[i].kind == 'r' && run->acts[i].bytes == w->bytes && run->acts[i].value == w->value;
    }
    return copies;
}

// OTHER, or if the function that READ is in called what did it, that call. If neither, the outermost call.
static const EqAct* eq_act_beside(const EqRun* run, const EqAct* read, const EqAct* other)
{
    const EqAct* a = other;
    while (a->caller != read->caller && a->caller != 0u)
    {
        a = &run->acts[a->caller];
    }
    return a;
}

// Whether C leaves open which comes first, clang's read READ or its act OTHER, which clang's code does before it unless LATER.
static bool eq_may_swap(const EqRun* run, const EqAct* read, const EqAct* other, bool later)
{
    const EqAct* const there = eq_act_beside(run, read, other);
    const bool here = there->moment == read->moment && read->place != BUSTER_EQ_NOWHERE && there->place != BUSTER_EQ_NOWHERE;
    return here && (read->place == there->place ? eq_is_copy(run, there) : eq_is_unordered(&run->source->text, read->place, there->place, there->kind != 'w', !later));
}

// The last act of clang's path, S, is new. Notes which reads could change places with a call or a write: those have a value of
// their own from now on.
static void eq_find_free_reads(EqRun* run, const EqState* s)
{
    const EqAct* const last = &run->acts[s->acts];
    const EqAct* outer = last;
    while (outer->caller != 0u)
    {
        outer = &run->acts[outer->caller];
    }
    bool here = true; // still in the outermost full expression
    for (uint32_t i = last->before; i != 0u && here; i = run->acts[i].before)
    {
        const EqAct* const a = &run->acts[i];
        const bool changes = last->kind == 'w' || last->kind == 'c';
        here = a->caller != 0u || a->moment == outer->moment;
        if (here && changes && a->kind == 'r' && eq_may_swap(run, a, last, true))
        {
            run->source->free_reads[a->insn] = run->stamp;
        }
        else if (here && last->kind == 'r' && (a->kind == 'w' || a->kind == 'c') && eq_may_swap(run, last, a, false))
        {
            run->source->free_reads[last->insn] = run->stamp;
        }
    }
}

// Clang's code has FOUND something in the BYTES bytes at ADDR. If C lets that read come at several times, it gets a value of its
// own, which ours gets when it reads there at one of them. With ONE_READ, a read that could come at the time of an earlier one
// at the same address has the same value as that, since our code may read once for both.
static EqTerm eq_read_of_clangs(EqRun* run, EqState* s, EqTerm addr, EqTerm found, uint32_t bytes)
{
    eq_note_act(run, s, 'r', addr, found, bytes);
    EqAct* const read = &run->acts[s->acts];
    if (run->looks)
    {
        eq_find_free_reads(run, s);
    }
    else if (s->undecided == NULL)
    {
        bool goes_on = run->one_read;
        bool same = false;
        bool held = false; // C orders a read before this one that comes after what follows on the way back
        for (uint32_t i = read->before; i != 0u && goes_on; i = run->acts[i].before)
        {
            const EqAct* const a = &run->acts[i];
            const bool changes = a->kind == 'w' || a->kind == 'c';
            same = a->kind == 'r' && a->addr == addr && a->bytes == bytes && a->time == i && a->caller == read->caller;
            read->value = same ? a->value : read->value;
            read->time = same ? i : read->time;
            goes_on = !same && (!changes || (!held && eq_may_swap(run, read, a, false)));
            held = held || (a->kind == 'r' && !same && goes_on && !eq_may_swap(run, read, a, false));
        }
        read->own = !same && run->source->free_reads[read->insn] == run->stamp;
        read->value = read->own ? eq_word(&run->q, 8u * bytes, EQ_W_READ, s->acts, 0u, 0u) : read->value;
    }
    return read->value;
}

// Whether the function, or one that is run with it, accesses bit-fields.
static bool eq_has_bit_fields(const EqRun* run)
{
    bool has = eq_facts_of(run, run->function[0])->bit_fields;
    for (uint32_t i = 0u; i < run->inlined_count && !has; i += 1u)
    {
        const EqIrFunction* const fn = eq_find_function(run->facts, run->inlined[i], (uint32_t)strlen(run->inlined[i]));
        has = fn != NULL && fn->bit_fields;
    }
    return has;
}

// Whether the write W has the byte AT of what starts at ADDR.
static bool eq_writes_byte(Eq* q, const EqAct* w, EqTerm addr, uint32_t at)
{
    int64_t away = 0;
    return w->kind == 'w' && (w->addr == addr || eq_distance(q, addr, w->addr, &away)) && away + (int64_t)at >= 0 && away + (int64_t)at < (int64_t)w->bytes;
}

// Which acts of clang's path our path has done when it reads now: what clang's did up to the last call, and some of the writes after
// that.
typedef struct EqNow EqNow;
struct EqNow
{
    uint32_t from;                   // of clang's path: after the last call that ours has done, and
    uint32_t to;                     // the next one, or the end
    const EqPath* path;
    uint32_t count;                  // of our writes since the call
    uint32_t ours[BUSTER_EQ_WRITES];
};

// What the write W stores into the byte AT of what starts at ADDR, or 0 if it doesn't write that.
static EqTerm eq_written(Eq* q, const EqAct* w, EqTerm addr, uint32_t at)
{
    int64_t away = 0;
    const bool in = eq_writes_byte(q, w, addr, at) && (w->addr == addr || eq_distance(q, addr, w->addr, &away));
    return in ? eq_ext(q, w->value, 8u * (uint32_t)(away + (int64_t)at), 8u) : 0u;
}

// Whether our path has done the call or the write at INDEX of clang's. Our code may have left out a write that another one follows.
// So of several writes of clang's to one byte, those are done up to the one that wrote what is there now. SURE becomes false if none
// of them did.
static bool eq_is_done(Eq* q, const EqRun* run, const EqNow* now, uint32_t index, bool* sure)
{
    const EqAct* const e = &run->acts[run->line[index]];
    bool done = index < now->from;
    for (uint32_t at = 0u; at < e->bytes && e->kind == 'w' && index >= now->from && index < now->to && !done && *sure; at += 1u)
    {
        EqTerm last = 0u;
        uint32_t ours = 0u;
        for (uint32_t k = 0u; k < now->count; k += 1u)
        {
            const EqTerm v = eq_written(q, &run->acts[now->ours[k]], e->addr, at);
            last = last != 0u ? last : v; // the list goes back in time
            ours += v != 0u ? 1u : 0u;
        }
        uint32_t theirs = 0u;
        bool found = ours == 0u;
        for (uint32_t k = now->from; k < now->to && !found; k += 1u)
        {
            const EqTerm v = eq_written(q, &run->acts[run->line[k]], e->addr, at);
            theirs += v != 0u ? 1u : 0u;
            found = v != 0u && theirs >= ours && (v == last || eq_known(now->path, eq_test(q, EQ_IS_EQUAL, v, last)) == 1u);
            done = found && k >= index;
        }
        *sure = found;
    }
    return done;
}

// Whether our path has done all of what is done for the call that the act at INDEX of clang's path is a part of, or none of it, as
// the acts beside that one show. Nothing else may come in between (C17 6.5.2.2p10).
static bool eq_is_whole(Eq* q, const EqRun* run, const EqNow* now, const EqAct* read, uint32_t index, bool* sure)
{
    const EqAct* const body = eq_act_beside(run, read, &run->acts[run->line[index]]);
    const bool done = eq_is_done(q, run, now, index, sure);
    bool whole = true;
    for (uint32_t side = 0u; side < 2u && whole; side += 1u)
    {
        uint32_t i = index;
        bool found = false;
        while (!found && (side == 0u ? i != 0u : i + 1u < run->line_count))
        {
            i = side == 0u ? i - 1u : i + 1u;
            found = run->acts[run->line[i]].kind == 'c' || run->acts[run->line[i]].kind == 'w';
        }
        whole = !found || eq_act_beside(run, read, &run->acts[run->line[i]]) != body || eq_is_done(q, run, now, i, sure) == done;
    }
    return whole;
}

// Notes in NOW what our path has done. Returns false if it has written something that clang's code doesn't write there.
static bool eq_look_at_now(EqRun* run, const EqState* s, EqNow* now)
{
    Eq* const q = &run->q;
    now->path = &s->path;
    now->from = s->version != 0u ? run->ref_calls[s->version - 1u] + 1u : 0u;
    now->to = s->version < run->ref_event_count ? run->ref_calls[s->version] : run->line_count;
    now->count = 0u;
    bool fine = true;
    for (uint32_t i = s->acts; i != 0u && run->acts[i].kind != 'c' && fine; i = run->acts[i].before)
    {
        const EqAct* const w = &run->acts[i];
        const bool counts = w->kind == 'w' && !eq_is_own_local(q, w->addr);
        uint32_t theirs = 0u; // its bytes that clang's code writes as well
        for (uint32_t at = 0u; at < w->bytes && counts; at += 1u)
        {
            bool found = false;
            for (uint32_t k = now->from; k < now->to && !found; k += 1u)
            {
                found = eq_writes_byte(q, &run->acts[run->line[k]], w->addr, at);
            }
            theirs += found ? 1u : 0u;
        }
        // One of a bit-field may write back what is beside it (#6255).
        fine = !counts || theirs == w->bytes || (theirs != 0u && w->bytes >= 4u && eq_has_bit_fields(run));
        fine = fine && (!counts || now->count < BUSTER_EQ_WRITES);
        if (fine && counts)
        {
            now->ours[now->count] = i;
            now->count += 1u;
        }
    }
    return fine;
}

// Whether clang's read A has a value of its own, or shares that of an earlier read.
static bool eq_has_own_value(const EqRun* run, const EqAct* a)
{
    return run->acts[a->time].own;
}

// Whether clang's reads A and B are one evaluation: parts of a structure.
static bool eq_are_parts(Eq* q, const EqAct* a, const EqAct* b)
{
    int64_t away = 0;
    return a->place == b->place && a->moment == b->moment && eq_distance(q, a->addr, b->addr, &away);
}

// Whether our path has got the value of clang's read A already, and has called something since.
static bool eq_is_past(const EqRun* run, const EqState* s, const EqAct* a)
{
    bool past = false;
    for (uint32_t i = s->acts; i != 0u && !past; i = run->acts[i].before)
    {
        const EqAct* const b = &run->acts[i];
        past = b->kind == 'r' && b->taken != 0u && run->acts[b->taken].time == a->time && b->version != s->version;
    }
    return past;
}

// Whether clang's read at INDEX of its path may just as well come where our path is NOW. C must leave open whether it comes before
// or after each call and each write that it changes places with. And of the reads that C orders before or after it, none may be on
// the wrong side of a call. Writes don't matter there: one that C doesn't order with a read of the same bytes is undefined.
// WHY gets the act in the way.
static bool eq_may_come_here(EqRun* run, const EqState* s, const EqNow* now, uint32_t index, uint32_t* why)
{
    Eq* const q = &run->q;
    const EqAct* const read = &run->acts[run->line[index]];
    const uint32_t called = now->from != 0u ? run->line[now->from - 1u] : 0u;
    const uint32_t next = now->to < run->line_count ? run->line[now->to] : UINT32_MAX;
    bool fine = true;
    for (uint32_t i = now->from < index ? now->from : index; i < (index > now->to ? index : now->to) && fine; i += 1u)
    {
        const EqAct* const other = &run->acts[run->line[i]];
        const bool changes = other->kind == 'c' || other->kind == 'w';
        bool sure = true;
        fine = !changes || eq_is_done(q, run, now, i, &sure) == (i < index) || (eq_may_swap(run, read, other, i > index) && eq_is_whole(q, run, now, read, i, &sure));
        fine = fine && sure;
        *why = fine ? *why : run->line[i];
        q->steps += 1u;
    }
    for (uint32_t i = 0u; i < run->line_count && fine; i += 1u)
    {
        // Of what a function did that this read's expression calls, that call counts. A read of another expression, or of the function
        // that called this one's, keeps its side anyway: this one changes places only with what its own expression does.
        const EqAct* const other = &run->acts[run->line[i]];
        const EqAct* const there = eq_act_beside(run, read, other);
        if (other->kind == 'r' && i != index)
        {
            const bool wrong = eq_has_own_value(run, other) ? i > index && eq_is_past(run, s, other) : i > index ? called > other->time : next < other->time;
            fine = !wrong || eq_is_unordered(&run->source->text, read->place, there->place, true, i < index);
            *why = fine ? *why : run->line[i];
        }
    }
    return fine;
}

// The text at the place of ACT, up to the end of its line.
static void eq_print_place(const EqRun* run, const EqAct* act)
{
    const char* const text = act->place != BUSTER_EQ_NOWHERE ? &run->source->text.bytes[act->place] : "(unknown)";
    const size_t length = strcspn(text, "\n");
    printf("%.*s", (int)(length < 60u ? length : 60u), text);
}

// What the read A found in the BYTES bytes at ADDR, or 0 if it didn't read all of them.
static EqTerm eq_found_at(Eq* q, const EqAct* a, EqTerm addr, uint32_t bytes)
{
    int64_t away = 0;
    const bool in = a->kind == 'r' && (a->addr == addr || (a->bytes > bytes && eq_distance(q, addr, a->addr, &away))) && away >= 0 && away + (int64_t)bytes <= (int64_t)a->bytes;
    return !in ? 0u : a->bytes == bytes ? a->value : eq_ext(q, a->value, (uint32_t)away * 8u, bytes * 8u);
}

// Whether our read that comes now may count as clang's read ACT, whose value is its own. All reads with that value must be free
// to come now. No call may be between it and those that count as another part of the same structure or number.
static bool eq_may_be_read(EqRun* run, const EqState* s, uint32_t act, uint32_t* why)
{
    const EqAct* const a = &run->acts[act];
    EqNow now;
    bool fine = eq_look_at_now(run, s, &now);
    *why = fine ? act : 0u;
    for (uint32_t i = 0u; i < run->line_count && fine; i += 1u)
    {
        fine = run->acts[run->line[i]].kind != 'r' || run->acts[run->line[i]].time != a->time || eq_may_come_here(run, s, &now, i, why);
    }
    for (uint32_t i = s->acts; i != 0u && fine; i = run->acts[i].before)
    {
        const uint32_t taken = run->acts[i].kind == 'r' ? run->acts[i].taken : 0u;
        fine = taken == 0u || !eq_has_own_value(run, &run->acts[taken]) || !(taken == act || eq_are_parts(&run->q, &run->acts[taken], a)) || run->acts[i].version == s->version;
    }
    return fine;
}

// Says which of clang's reads ours could be, and what keeps it from that.
static void eq_explain_read(const EqRun* run, uint32_t read, uint32_t why, bool taken)
{
    printf("our code reads what C lets come at several times%s: ", taken ? "" : ", but not now");
    eq_print_place(run, &run->acts[read]);
    printf("\n");
    if (!taken && why == read)
    {
        printf("    but it has read that before\n");
    }
    else if (!taken && why == 0u)
    {
        printf("    but after a write that clang's code hasn't there\n");
    }
    else if (!taken)
    {
        printf("    but on the other side of the %s ", run->acts[why].kind == 'c' ? "call" : run->acts[why].kind == 'w' ? "write" : "read");
        eq_print_place(run, &run->acts[why]);
        printf("\n");
    }
}

// Our code has FOUND something in the BYTES bytes at ADDR. Returns what that counts as: the value of one of clang's reads there
// that C lets come now, or else what it is. Every read of clang's has one value in our code, so whatever our code does with these
// values, it does with what it really finds, and that is what C's order of evaluation finds that has those reads at our times.
//
// Which read it counts as is a guess, and a wrong one proves nothing. Clang's code may also read there at a time that C fixes, and
// find the same as ours. Then it is that read, or, if IN_ORDER, the first one that our code hasn't read yet, or with LAST_FIRST the
// last one.
static EqTerm eq_take_read(EqRun* run, EqState* s, EqTerm addr, EqTerm found, uint32_t bytes)
{
    uint32_t taken = 0u;   // the read that this counts as
    uint32_t again = 0u;   // the one that an earlier read of ours counts as, which found the same
    uint32_t alike = 0u;   // one that found the same
    uint32_t stopped = 0u; // one that can't come now, and
    uint32_t why = 0u;     // what is in the way
    for (uint32_t i = s->acts; i != 0u && again == 0u; i = run->acts[i].before)
    {
        const EqAct* const a = &run->acts[i];
        again = a->kind == 'r' && a->addr == addr && a->bytes == bytes && a->value == found ? a->taken : 0u;
    }
    for (uint32_t i = 0u; i < run->line_count && (taken == 0u || (!run->in_order && alike == 0u)) && s->version <= run->ref_event_count; i += 1u)
    {
        const uint32_t act = run->line[run->last_first ? run->line_count - 1u - i : i];
        const EqAct* const a = &run->acts[act];
        const EqTerm there = eq_found_at(&run->q, a, addr, bytes);
        alike = there == found && alike == 0u ? act : alike;
        if (there != 0u && taken == 0u && (run->in_order || (again == 0u && alike == 0u)))
        {
            bool fresh = true; // our path hasn't read it
            for (uint32_t k = s->acts; k != 0u && fresh; k = run->acts[k].before)
            {
                const EqAct* const b = &run->acts[k];
                fresh = b->kind != 'r' || b->addr != addr || b->bytes != bytes || b->taken == 0u || (b->taken != act && (run->acts[b->taken].time != a->time || !eq_has_own_value(run, a)));
            }
            uint32_t stops = act;
            const bool fits = fresh && (there == found || (eq_has_own_value(run, a) && eq_may_be_read(run, s, act, &stops)));
            taken = fits ? act : taken;
            stopped = !fits && there != found ? act : stopped;
            why = !fits && there != found ? stops : why;
        }
        run->q.steps += 1u;
    }
    taken = !run->in_order && alike != 0u ? alike : taken != 0u ? taken : again != 0u ? again : alike;
    eq_note_act(run, s, 'r', addr, found, bytes);
    EqTerm result = found;
    if (s->undecided == NULL && taken != 0u)
    {
        run->acts[s->acts].taken = taken;
        result = eq_found_at(&run->q, &run->acts[taken], addr, bytes);
    }
    if (run->explain && again == 0u && (result != found || (taken == 0u && stopped != 0u)))
    {
        eq_explain_read(run, result != found ? taken : stopped, why, result != found);
    }
    return result;
}

// The size of clang's largest read at ADDR of up to BYTES bytes, or BYTES if there is none.
static uint32_t eq_read_size(const EqRun* run, EqTerm addr, uint32_t bytes)
{
    uint32_t size = 0u;
    for (uint32_t i = 0u; i < run->line_count; i += 1u)
    {
        const EqAct* const a = &run->acts[run->line[i]];
        size = a->kind == 'r' && a->addr == addr && a->bytes <= bytes && a->bytes > size ? a->bytes : size;
    }
    return size != 0u && bytes % size == 0u ? size : bytes;
}

// The address where a frame address is now, if it is one. Says in FRAME whether that is still the frame.
static EqTerm eq_where(EqRun* run, EqState* s, EqTerm addr, bool* frame)
{
    const uint64_t c = eq_at(&run->q, addr)->imm;
    const uint64_t moved = eq_is_frame_term(&run->q, addr) ? eq_given(s, c, false) : 0u;
    *frame = moved == 0u && eq_is_frame_term(&run->q, addr);
    if (eq_is_const(&run->q, addr) && c >= BUSTER_EQ_ENTRY - (UINT64_C(1) << 26) && c < BUSTER_EQ_LOWEST)
    {
        eq_undecided(s, "a large frame");
    }
    return moved != 0u ? eq_const(&run->q, moved, 64u) : addr;
}

// The largest pieces that BYTES bytes at the frame address C must be split into, so that none is partly in a local that was given
// away.
static uint32_t eq_piece_size(const EqState* s, uint64_t c, uint32_t bytes)
{
    uint32_t size = bytes;
    for (uint32_t i = 0u; i < s->local_count; i += 1u)
    {
        const EqLocal* const l = &s->locals[i];
        while (size > 1u && !l->gone && ((l->lo > c && l->lo < c + bytes && (l->lo - c) % size != 0u) || (l->hi > c && l->hi < c + bytes && (l->hi - c) % size != 0u)))
        {
            size /= 2u;
        }
        const bool cut = !l->gone && ((l->lo > c && l->lo < c + bytes) || (l->hi > c && l->hi < c + bytes));
        size = cut && size == bytes ? bytes / 2u : size;
    }
    return size != 0u ? size : 1u;
}

// A signal's handler may write to all below the red zone, which is the 128 bytes below the stack pointer.
static void eq_check_red_zone(EqRun* run, EqState* s, EqTerm addr)
{
    const EqTerm rsp = s->r[EQ_RSP];
    const bool below = eq_is_frame_term(&run->q, addr) && eq_is_frame_term(&run->q, rsp) && eq_at(&run->q, addr)->imm + 128u < eq_at(&run->q, rsp)->imm;
    if (below && s->side == 0u)
    {
        eq_undecided(s, "clang's code uses the stack below its red zone");
    }
    else if (below && eq_stands(run, s, BUSTER_EQ_TRUE))
    {
        eq_differ(run, "it uses the stack below its red zone");
    }
}

#define BUSTER_EQ_TABLE_BYTES 4096u // the largest table, a power of two

// BYTES bytes at ADDR, an index away from the start of a constant object: one of its entries, bit by bit of the index. Returns 0 if ADDR
// isn't in such an object. The first version of a kernel may have no table where the second has one, so what is in it counts. Nothing is said
// of a function that reads a larger table this way.
static EqTerm eq_table_value(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes)
{
    static EqTerm left[BUSTER_EQ_TABLE_BYTES];
    _Static_assert((BUSTER_EQ_TABLE_BYTES & (BUSTER_EQ_TABLE_BYTES - 1u)) == 0u, "an index has a whole number of bits");
    Eq* const q = &run->q;
    const uint64_t c = eq_is_const(q, addr) ? 0u : eq_constant_part(q, addr);
    const uint64_t thing = c >= BUSTER_EQ_THINGS ? (c - BUSTER_EQ_THINGS) >> BUSTER_EQ_THING_SHIFT : UINT64_MAX;
    const EqThing* const t = &run->things[thing < run->thing_count ? thing : 0u];
    const bool table = thing < run->thing_count && t->section[s->side] != 0u && t->size >= bytes;
    const bool inside = table && eq_is_in_object(run, s, addr, bytes);
    EqTerm result = 0u;
    if (inside && t->size > BUSTER_EQ_TABLE_BYTES)
    {
        eq_undecided(s, "a table of more than 4096 bytes");
    }
    else if (inside)
    {
        // The least power of two that has a place for each byte. LEFT has room for it.
        const uint32_t digits = 32u - (uint32_t)__builtin_clz(((uint32_t)t->size - 1u) | 1u);
        uint32_t count = 1u << digits;
        EqBit at[64];
        memcpy(at, eq_bits(q, eq_offset(q, addr, 0u - eq_thing_address((uint32_t)thing))), sizeof(at));
        bool known = q->stop == EQ_GO_ON && count <= BUSTER_EQ_TABLE_BYTES;
        for (uint32_t i = 0u; i < count && known; i += 1u)
        {
            const bool whole = i + bytes <= t->size;
            left[i] = whole ? eq_constant_value(run, s, t->section[s->side], t->at[s->side] + i, bytes) : eq_const(q, 0u, 8u * bytes);
            known = left[i] != 0u;
        }
        for (uint32_t i = 0u; count != 1u && known; i += 1u)
        {
            count /= 2u;
            eq_mark_control(q, at[i]);
            for (uint32_t k = 0u; k < count; k += 1u)
            {
                left[k] = eq_choose(q, at[i], left[2u * k + 1u], left[2u * k]);
            }
        }
        result = known ? left[0] : 0u;
    }
    return result;
}

static EqTerm eq_read_piece(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes)
{
    Eq* const q = &run->q;
    bool frame = false;
    eq_check_red_zone(run, s, addr);
    addr = eq_where(run, s, addr, &frame);
    const uint64_t c = eq_at(q, addr)->imm;
    const uint64_t thing = eq_is_const(q, addr) && c >= BUSTER_EQ_THINGS ? (c - BUSTER_EQ_THINGS) >> BUSTER_EQ_THING_SHIFT : UINT64_MAX;
    EqTerm result = 0u;
    if (frame)
    {
        result = eq_frame_read(run, s, c, bytes);
    }
    else if (thing < run->thing_count && run->things[thing].section[s->side] != 0u)
    {
        const EqThing* const t = &run->things[thing];
        const uint64_t at = c & ((UINT64_C(1) << BUSTER_EQ_THING_SHIFT) - 1u);
        eq_touch_past_end(run, s, t, at, addr, bytes);
        result = eq_constant_value(run, s, t->section[s->side], t->at[s->side] + at, bytes);
        if (result == 0u)
        {
            eq_undecided(s, "a constant that isn't one value");
        }
    }
    else if (run->pair)
    {
        result = eq_table_value(run, s, addr, bytes);
    }
    if (result == 0u)
    {
        eq_check_gone(run, s, addr);
        eq_touch(run, s, addr, bytes, false);
        result = eq_load(q, s->memory, addr, bytes);
        if (run->open && s->side == 0u)
        {
            result = eq_read_of_clangs(run, s, addr, result, bytes);
        }
        else if (run->open)
        {
            // Clang's code may read less, such as a member where ours reads it with the padding after it.
            const uint32_t size = eq_read_size(run, addr, bytes);
            result = eq_take_read(run, s, addr, size == bytes ? result : eq_ext(q, result, 0u, 8u * size), size);
            for (uint32_t at = size; at < bytes; at += size)
            {
                const EqTerm next = eq_offset(q, addr, at);
                result = eq_cat(q, eq_take_read(run, s, next, eq_load(q, s->memory, next, size), size), result);
            }
        }
    }
    return result;
}

#define BUSTER_EQ_PLACES 72u // that an address may be one of: 0 to 64 bytes from a start, and a few more
#define BUSTER_EQ_PLACE_BITS 7u

// Of a kernel's address that is a small number away from a start, as an element of a small array is: the places AT that it can be, and
// when it IS each. Returns how many, or 0 if it is one place or these are too many.
static uint32_t eq_find_places(EqRun* run, EqTerm addr, EqTerm* at, EqBit* is)
{
    Eq* const q = &run->q;
    EqTerm start = eq_const(q, 0u, 64u);
    EqTerm away = start;
    uint32_t count = 0u;
    for (bool more = run->pair && !eq_is_const(q, addr); more;)
    {
        const EqTermNode n = *eq_at(q, addr);
        more = n.op == EQ_LIN;
        const EqTerm part = more ? eq_lin(q, n.a, n.imm, eq_const(q, 0u, 64u), 0u, 0u) : addr;
        const bool small = !eq_is_const(q, part) && eq_is_small_sum(q, part, BUSTER_EQ_PAGE);
        start = small ? start : eq_add(q, start, part);
        away = small ? eq_add(q, away, part) : away;
        addr = n.b;
    }
    if (!eq_is_const(q, away))
    {
        EqBit bits[64];
        uint32_t vary[BUSTER_EQ_PLACE_BITS];
        uint64_t always = 0u;
        uint32_t digits = 0u;
        memcpy(bits, eq_bits(q, away), sizeof(bits));
        for (uint32_t i = 0u; i < 64u; i += 1u)
        {
            always |= bits[i] == BUSTER_EQ_TRUE ? UINT64_C(1) << i : 0u;
            if (bits[i] > BUSTER_EQ_TRUE)
            {
                vary[digits < BUSTER_EQ_PLACE_BITS ? digits : 0u] = i;
                digits += 1u;
                eq_mark_control(q, bits[i]);
            }
        }
        const uint32_t all = digits <= BUSTER_EQ_PLACE_BITS ? 1u << digits : 0u;
        for (uint32_t v = 0u; v < all && count <= BUSTER_EQ_PLACES; v += 1u)
        {
            EqBit here = BUSTER_EQ_TRUE;
            uint64_t value = always;
            for (uint32_t i = digits; i-- != 0u && here != BUSTER_EQ_FALSE;)
            {
                const bool one = (v >> i & 1u) != 0u;
                value |= one ? UINT64_C(1) << vary[i] : 0u;
                here = eq_and(q, here, one ? bits[vary[i]] : eq_not(bits[vary[i]]));
            }
            if (here != BUSTER_EQ_FALSE && count < BUSTER_EQ_PLACES)
            {
                at[count] = eq_offset(q, start, value);
                is[count] = here;
            }
            count += here != BUSTER_EQ_FALSE ? 1u : 0u;
        }
    }
    return count <= BUSTER_EQ_PLACES ? count : 0u;
}

// What is done from now on is only done if IS holds as well.
static EqBit eq_also_if(EqRun* run, EqBit is)
{
    return eq_only_if(run, run->when != 0u ? eq_and(&run->q, run->when, is) : is);
}

static EqTerm eq_read_there(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes);

static EqTerm eq_read_memory(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes)
{
    Eq* const q = &run->q;
    EqTerm at[BUSTER_EQ_PLACES];
    EqBit is[BUSTER_EQ_PLACES];
    const uint32_t places = eq_find_places(run, addr, at, is);
    EqTerm result = places == 0u ? eq_read_there(run, s, addr, bytes) : 0u;
    for (uint32_t i = 0u; i < places; i += 1u)
    {
        const EqBit before = eq_also_if(run, is[i]);
        const EqTerm there = eq_read_there(run, s, at[i], bytes);
        (void)eq_only_if(run, before != 0u ? before : BUSTER_EQ_TRUE);
        result = i == 0u ? there : eq_choose(q, is[i], there, result);
    }
    return result;
}

static EqTerm eq_read_there(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes)
{
    Eq* const q = &run->q;
    const uint32_t size = s->local_count != 0u && eq_is_frame_term(q, addr) ? eq_piece_size(s, eq_at(q, addr)->imm, bytes) : bytes;
    const EqTermNode n = *eq_at(q, addr);
    EqTerm result = 0u;
    if (n.op == EQ_ITE && eq_const_arms(q, addr))
    {
        // One of two objects, such as two strings.
        const EqTerm yes = eq_read_piece(run, s, n.a, bytes);
        result = eq_choose(q, n.c, yes, eq_read_piece(run, s, n.b, bytes));
    }
    else
    {
        result = eq_read_piece(run, s, addr, size);
        for (uint32_t at = size; at < bytes; at += size)
        {
            result = eq_cat(q, eq_read_piece(run, s, eq_offset(q, addr, at), size), result);
        }
    }
    return result;
}

// What the BYTES bytes at ADDR are, though the code doesn't read them.
static EqTerm eq_peek_memory(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes)
{
    run->quiet = true;
    const EqTerm v = eq_read_memory(run, s, addr, bytes);
    run->quiet = false;
    return v;
}

static void eq_write_piece(EqRun* run, EqState* s, EqTerm addr, EqTerm value)
{
    Eq* const q = &run->q;
    bool frame = false;
    eq_check_red_zone(run, s, addr);
    addr = eq_where(run, s, addr, &frame);
    if (frame)
    {
        eq_frame_write(run, s, eq_at(q, addr)->imm, value);
    }
    else
    {
        value = eq_leaving(run, s, value);
        eq_check_gone(run, s, addr);
        eq_touch(run, s, addr, eq_at(q, value)->width / 8u, true);
        eq_note_act(run, s, 'w', addr, value, eq_at(q, value)->width / 8u);
        if (run->looks)
        {
            eq_find_free_reads(run, s);
        }
        eq_store_pieces(run, s, addr, value);
    }
}

static void eq_write_there(EqRun* run, EqState* s, EqTerm addr, EqTerm value);

static void eq_write_memory(EqRun* run, EqState* s, EqTerm addr, EqTerm value)
{
    EqTerm at[BUSTER_EQ_PLACES];
    EqBit is[BUSTER_EQ_PLACES];
    const uint32_t places = eq_find_places(run, addr, at, is);
    if (places == 0u)
    {
        eq_write_there(run, s, addr, value);
    }
    for (uint32_t i = 0u; i < places; i += 1u)
    {
        // All but one of the places get back what they have.
        const EqTerm old = eq_peek_memory(run, s, at[i], eq_at(&run->q, value)->width / 8u);
        const EqBit before = eq_also_if(run, is[i]);
        eq_write_there(run, s, at[i], eq_choose(&run->q, is[i], value, old));
        (void)eq_only_if(run, before != 0u ? before : BUSTER_EQ_TRUE);
    }
}

static void eq_write_there(EqRun* run, EqState* s, EqTerm addr, EqTerm value)
{
    Eq* const q = &run->q;
    const uint32_t bytes = eq_at(q, value)->width / 8u;
    const uint32_t size = s->local_count != 0u && eq_is_frame_term(q, addr) ? eq_piece_size(s, eq_at(q, addr)->imm, bytes) : bytes;
    for (uint32_t at = 0u; at < bytes; at += size)
    {
        eq_write_piece(run, s, eq_offset(q, addr, at), eq_ext(q, value, 8u * at, 8u * size));
    }
}

static EqTerm eq_thread_pointer(EqRun* run)
{
    return eq_word(&run->q, 64u, EQ_W_REG, 32u, 0u, 0u);
}

// What the instruction's relocated field stands for, as an address.
static EqTerm eq_linked(EqRun* run, EqState* s, const EqOperand* o)
{
    const EqRel* const r = &run->object[s->side]->rels[o->rel - 1u];
    return eq_const(&run->q, eq_link(run, s, r->cover, r->into, r->at), 64u);
}

static EqTerm eq_linked_value(EqRun* run, EqState* s, const EqInsn* in, const EqOperand* o)
{
    (void)in;
    return eq_linked(run, s, o);
}

// T, or the number that the path has fixed it to.
static EqTerm eq_fixed(const EqState* s, EqTerm t)
{
    EqTerm result = t;
    for (uint32_t i = 0u; i < s->path.fixed_count; i += 1u)
    {
        result = s->path.fixed[i].term == t ? s->path.fixed[i].value : result;
    }
    return result;
}

static EqTerm eq_operand_address(EqRun* run, EqState* s, const EqInsn* in, const EqOperand* o)
{
    Eq* const q = &run->q;
    EqTerm t = o->rel != 0u ? eq_linked(run, s, o) : eq_const(q, (uint64_t)o->value, 64u);
    if (o->base == BUSTER_EQ_RIP && o->rel == 0u)
    {
        // The assembler knew the distance: something in .text.
        const EqObject* const ob = run->object[s->side];
        t = eq_const(q, eq_link(run, s, 0u, ob->o.text_section, (int64_t)(in->addr + in->size) + o->value), 64u);
    }
    if (o->fs)
    {
        t = eq_add(q, t, eq_thread_pointer(run));
    }
    if (o->base < BUSTER_EQ_NO_REG)
    {
        t = eq_add(q, eq_fixed(s, s->r[o->base]), t);
    }
    if (o->index < BUSTER_EQ_NO_REG)
    {
        EqTerm index = eq_fixed(s, s->r[o->index]);
        // An element of a local array by a variable index: the array is in memory from now on. A pointer to it is in the base
        // register, and the displacement alone may lead out of it. %rbp and %rsp are no such pointers.
        const bool stays = run->pair && eq_is_small_sum(q, eq_lin(q, index, UINT64_C(1) << o->scale, eq_const(q, 0u, 64u), 0u, 0u), BUSTER_EQ_PAGE); // eq_find_places
        if (eq_is_frame_term(q, t) && !eq_is_const(q, index) && !stays)
        {
            const bool pointer = o->base < BUSTER_EQ_NO_REG && o->base != EQ_RSP && o->base != EQ_RBP && eq_is_frame_term(q, s->r[o->base]);
            const bool given = eq_given(s, eq_at(q, t)->imm, false) != 0u && (!pointer || eq_given(s, eq_at(q, s->r[o->base])->imm, false) == 0u);
            t = pointer && !given ? eq_offset(q, eq_leaving(run, s, s->r[o->base]), (uint64_t)o->value) : eq_leaving(run, s, t);
        }
        else if (o->scale == 0u && eq_is_frame_term(q, index) && !eq_is_const(q, t))
        {
            index = eq_leaving(run, s, index);
        }
        t = eq_lin(q, t, 1u, index, UINT64_C(1) << o->scale, 0u);
    }
    return t;
}

// Loads that need no memory: of the thread pointer, of an address from the global offset table, and of a constant that the
// instruction names. OUT gets one value, or two halves of 16 bytes.
static bool eq_is_linked_load(EqRun* run, EqState* s, const EqInsn* in, const EqOperand* o, uint32_t bytes, EqTerm* out)
{
    Eq* const q = &run->q;
    const EqObject* const ob = run->object[s->side];
    const EqRel* const r = o->rel != 0u ? &ob->rels[o->rel - 1u] : NULL;
    bool done = false;
    (void)in;
    if (r == NULL)
    {
        done = o->fs && o->value == 0 && o->base == BUSTER_EQ_NO_REG && o->index == BUSTER_EQ_NO_REG && bytes == 8u;
        out[0] = done ? eq_thread_pointer(run) : out[0];
    }
    else if (r->got)
    {
        done = bytes == 8u;
        out[0] = done ? eq_linked(run, s, o) : out[0];
    }
    else if (o->base == BUSTER_EQ_RIP && !o->fs && r->into != 0u)
    {
        const EqTerm addr = eq_linked(run, s, o);
        const uint64_t place = eq_at(q, addr)->imm - BUSTER_EQ_THINGS;
        const uint64_t thing = place >> BUSTER_EQ_THING_SHIFT;
        const uint64_t at = (uint64_t)r->at + (r->cover != 0u ? ob->o.syms[r->cover].st_value : 0u);
        const bool constant = thing < run->thing_count && run->things[thing].section[s->side] != 0u;
        if (constant && run->pair) // an object of ours without a name may have been taken for a shorter one of clang's
        {
            eq_touch_past_end(run, s, &run->things[thing], place & ((UINT64_C(1) << BUSTER_EQ_THING_SHIFT) - 1u), addr, bytes);
        }
        for (uint32_t half = 0u; half < bytes; half += 8u)
        {
            const EqTerm v = constant ? eq_constant_value(run, s, r->into, at + half, bytes < 8u ? bytes : 8u) : 0u;
            out[half / 8u] = v != 0u ? v : out[half / 8u];
            done = v != 0u && (half == 0u || done);
        }
    }
    return done;
}

// Whether the path says that the conditional move IN moves (1), that it doesn't (0), or neither (2). The path's facts are asked together, as at a branch: clang's code
// branches there, and has gone one way.
static uint32_t eq_way_of(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = &run->q;
    const EqBit c = eq_condition_bit(run, s, in->cc);
    uint32_t known = eq_known(&s->path, c);
    if (known == 2 && s->side == 1 && !run->pair)
    {
        known = eq_meet(q, &s->path, c, BUSTER_EQ_BRANCH_STEPS, NULL) == BUSTER_EQ_FALSE             ? 0
                : eq_meet(q, &s->path, eq_not(c), BUSTER_EQ_BRANCH_STEPS, NULL) == BUSTER_EQ_FALSE ? 1
                                                                                                  : 2;
        if (known != 2)
        {
            eq_learn(q, &s->path, known == 1 ? c : eq_not(c));
        }
    }
    return known;
}

// Arithmetic between a frame address and an unknown makes a pointer into a local, which the local's own address must be part
// of. A constant distance leaves it in the frame. So does a conditional move whose way the path knows, as a branch would.
static void eq_prepare_pointers(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = &run->q;
    const bool sums = in->op == EQ_X_ADD || in->op == EQ_X_SUB || in->op == EQ_X_CMP || in->op == EQ_X_XOR || in->op == EQ_X_AND || in->op == EQ_X_OR || in->op == EQ_X_TEST || in->op == EQ_X_CMOV;
    if (sums && in->width == 64u && in->count == 2u && (in->op != EQ_X_CMOV || eq_way_of(run, s, in) == 2))
    {
        const EqTerm v[2] = { eq_value(run, s, in, &in->v[0], 64u), eq_value(run, s, in, &in->v[1], 64u) };
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            const EqTerm other = v[1u - k];
            const bool big = !eq_is_const(q, other) || eq_at(q, other)->imm - BUSTER_EQ_THINGS < BUSTER_EQ_ENTRY;
            if (eq_is_frame_term(q, v[k]) && (in->op == EQ_X_CMOV || (!eq_is_frame_term(q, other) && big)))
            {
                // Where clang's IR has an array of unknown size, the address may be the stack pointer's.
                const EqIrFunction* const fn = eq_facts_of(run, s->side == 0u ? s->function : run->function[0]);
                if ((fn != NULL && fn->grows) || (in->v[k].kind == 'r' && (in->v[k].reg == EQ_RSP || in->v[k].reg == EQ_RBP)))
                {
                    eq_undecided(s, "a frame of variable size");
                }
                else
                {
                    eq_put(run, s, in, &in->v[k], eq_leaving(run, s, v[k]));
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Divisions that leave no rest
// ---------------------------------------------------------------------------

static void eq_note_exact(EqRun* run, EqState* s, EqTerm x, uint64_t by)
{
    if (s->exact_count < BUSTER_EQ_EXACT_CAP && by != 0u)
    {
        const uint32_t zeros = (uint32_t)__builtin_ctzll(by);
        const uint32_t width = eq_at(&run->q, x)->width;
        const EqTerm shifted = zeros != 0u && zeros < width ? eq_sext(&run->q, eq_ext(&run->q, x, zeros, width - zeros), width) : x;
        run->exact[s->exact_count] = (EqExact){ .x = shifted, .odd = by >> zeros };
        s->exact_count += 1u;
    }
}

// Whether clang says that BY divides X here. In our code: whether it said so of the same division. If clang's function also has
// a division by the same number that it says nothing of, their order tells which one this is, as long as it has all of them.
static bool eq_is_exact(EqRun* run, EqState* s, const EqInsn* in, EqTerm x, uint64_t by)
{
    bool exact = false;
    if (s->side == 0u)
    {
        const EqIrFunction* const fn = eq_facts_of(run, s->function);
        const EqFunction* const f = &run->object[0]->functions[s->function];
        const EqInsn* const first = &run->object[0]->insns[f->first];
        uint32_t nth = 0u;
        uint32_t written = 0u;
        for (uint32_t i = 0u; i < f->count; i += 1u)
        {
            written += first[i].op == EQ_X_IDIV ? 1u : 0u;
            nth += first[i].op == EQ_X_IDIV && &first[i] < in ? 1u : 0u;
        }
        const EqIrDivision* const all = (const EqIrDivision*)run->facts->divisions.data;
        uint32_t seen = 0u;
        uint32_t others = 0u;
        bool this = false;
        for (uint32_t i = 0u; fn != NULL && i < fn->division_count; i += 1u)
        {
            const EqIrDivision* const d = &all[fn->division_first + i];
            this = !d->shifts && seen == nth ? d->exact && d->by == by : this;
            seen += d->shifts ? 0u : 1u;
            exact = exact || (d->exact && d->by == by);
            others += !d->exact && (d->by == by || d->by == 0u) ? 1u : 0u;
        }
        exact = exact && (others == 0u || (this && seen == written));
        if (exact)
        {
            eq_note_exact(run, s, x, by);
        }
    }
    else
    {
        const uint32_t zeros = (uint32_t)__builtin_ctzll(by);
        const uint32_t width = eq_at(&run->q, x)->width;
        const EqTerm shifted = zeros != 0u && zeros < width ? eq_sext(&run->q, eq_ext(&run->q, x, zeros, width - zeros), width) : x;
        for (uint32_t i = 0u; i < s->exact_count; i += 1u)
        {
            exact = exact || (run->exact[i].x == shifted && run->exact[i].odd == by >> zeros);
        }
    }
    return exact;
}

// The lowest COUNT bits of X are zero on S's path.
static void eq_learn_zeros(EqRun* run, EqState* s, EqTerm x, uint32_t count)
{
    Eq* const q = &run->q;
    const EqBit* const bits = eq_bits(q, eq_ext(q, x, 0u, count));
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        eq_learn(q, &s->path, eq_not(bits[i]));
    }
}

// Notes one of clang's exact divisions that it writes as a multiplication by the inverse of ODD, after a shift if it was by an
// even number. X is what it multiplies. Returns whether it is one.
static bool eq_note_product(EqRun* run, EqState* s, EqTerm x, uint64_t odd)
{
    Eq* const q = &run->q;
    const EqIrFunction* const fn = eq_facts_of(run, s->function);
    const EqIrDivision* const all = (const EqIrDivision*)run->facts->divisions.data;
    const EqTermNode shifted = *eq_at(q, x);
    const EqTermNode part = shifted.op == EQ_SEXT ? *eq_at(q, shifted.a) : shifted;
    bool found = false;
    for (uint32_t i = 0u; fn != NULL && i < fn->division_count && !found; i += 1u)
    {
        const EqIrDivision* const d = &all[fn->division_first + i];
        const uint32_t zeros = d->exact && d->by != 0u ? (uint32_t)__builtin_ctzll(d->by) : 0u;
        const bool whole = shifted.op == EQ_SEXT && part.op == EQ_EXT && part.imm == zeros && part.width + zeros == 64u;
        found = d->exact && odd != 1u && d->by >> zeros == odd && (zeros == 0u || whole);
        if (found)
        {
            eq_note_exact(run, s, zeros != 0u ? part.a : x, d->by);
            eq_learn_zeros(run, s, zeros != 0u ? part.a : x, zeros);
        }
    }
    return found;
}

// clang shifts where a power of two divides exactly, and the bits that fall out are then zero. Both codes may multiply by the
// inverse of the odd part instead of dividing by it.
static void eq_exact_forms(EqRun* run, EqState* s, const EqInsn* in)
{
    if (s->side == 0u && in->op == EQ_X_SAR && in->width == 64u && in->count == 2u && in->v[0].kind == 'i')
    {
        const uint32_t by = (uint32_t)in->v[0].value & 63u;
        const EqIrFunction* const fn = eq_facts_of(run, s->function);
        const EqIrDivision* const all = (const EqIrDivision*)run->facts->divisions.data;
        bool shifts = false;
        for (uint32_t i = 0u; fn != NULL && i < fn->division_count; i += 1u)
        {
            shifts = shifts || (all[fn->division_first + i].shifts && all[fn->division_first + i].by == UINT64_C(1) << by);
        }
        if (shifts)
        {
            const EqTerm x = eq_value(run, s, in, &in->v[1], 64u);
            eq_learn_zeros(run, s, x, by);
            eq_note_exact(run, s, x, UINT64_C(1) << by);
        }
    }
}

static bool eq_is_inverse_product(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = &run->q;
    bool done = false;
    if (in->op == EQ_X_IMUL && in->width == 64u && in->count >= 2u)
    {
        const EqTerm a = eq_value(run, s, in, &in->v[0], 64u);
        const EqTerm b = eq_value(run, s, in, &in->v[1], 64u);
        const EqTerm k = eq_is_const(q, a) ? a : b;
        const EqTerm x = k == a ? b : a;
        const uint64_t v = eq_at(q, k)->imm;
        uint64_t inverse = v;
        for (uint32_t i = 0u; i < 6u; i += 1u)
        {
            inverse *= 2u - v * inverse;
        }
        done = s->side == 0u && eq_is_const(q, k) && (v & 1u) != 0u && eq_note_product(run, s, x, inverse);
        for (uint32_t i = 0u; i < s->exact_count && s->side == 1u && !done && eq_is_const(q, k) && (v & 1u) != 0u; i += 1u)
        {
            done = run->exact[i].x == x && run->exact[i].odd == inverse && inverse != 1u;
        }
        if (done)
        {
            eq_put(run, s, in, &in->v[in->count - 1u], eq_exact_quotient(q, x, inverse));
            eq_clear_flags(s);
        }
    }
    return done;
}

// ---------------------------------------------------------------------------
// Comparing
// ---------------------------------------------------------------------------

// Takes the label A of clang's object and B of ours as the same from now on, if neither has another partner. Returns whether
// that is new.
static bool eq_pair_labels(EqRun* run, uint32_t a, uint32_t b)
{
    const bool fresh = a != UINT32_MAX && b != UINT32_MAX && run->label_count < BUSTER_EQ_LABEL_CAP && eq_label_pair(run, 0u, a) == run->label_count && eq_label_pair(run, 1u, b) == run->label_count;
    if (fresh)
    {
        run->labels[run->label_count] = (EqLabel){ .at = { a, b } };
        run->label_count += 1u;
    }
    return fresh;
}

// If THEIRS and OURS are the addresses of two locals that both codes gave away, our code may do that in another order: next time
// ours is the one that clang's is. Returns whether that is new.
static bool eq_reorder_locals(EqRun* run, EqTerm theirs, EqTerm ours)
{
    const Eq* const q = &run->q;
    const bool both = eq_is_local(q, theirs) && eq_is_local(q, ours);
    const uint32_t a = both ? (uint32_t)(eq_at(q, theirs)->imm >> 24) & 255u : 0u;
    const uint32_t b = both ? (uint32_t)(eq_at(q, ours)->imm >> 24) & 255u : 0u;
    const bool swap = both && a != b && a < BUSTER_EQ_LOCAL_CAP && b < BUSTER_EQ_LOCAL_CAP && run->reorders < BUSTER_EQ_REORDERS;
    for (uint32_t i = 0u; i < BUSTER_EQ_LOCAL_CAP && swap; i += 1u)
    {
        run->order[i] = run->order[i] == a ? (uint8_t)b : run->order[i] == b ? (uint8_t)a : run->order[i];
    }
    run->reorders += swap ? 1u : 0u;
    return swap;
}

// Our code uses the local that ADDR is in otherwise than clang's code does. Clang's may have one here that our code does
// without: next time ours is the one after it, and so on for those that follow. That is a guess. Returns whether there is one.
static bool eq_guess_next_local(EqRun* run, EqTerm addr)
{
    const uint64_t at = eq_constant_part(&run->q, addr);
    const uint32_t count = run->walk[0]->now.local_count;
    const uint32_t local = at >= BUSTER_EQ_LOCALS && at < BUSTER_EQ_LOCALS_END ? (uint32_t)(at >> 24) & 255u : BUSTER_EQ_LOCAL_CAP;
    uint32_t k = 0u;
    while (k < count && run->order[k] != local)
    {
        k += 1u;
    }
    const bool other = k + 1u < count && run->guesses < BUSTER_EQ_GUESSES;
    if (run->guesses == 0u)
    {
        memcpy(run->sure, run->order, sizeof(run->sure));
    }
    for (uint32_t i = k; i < count && other; i += 1u)
    {
        run->order[i] = i + 1u < count ? run->order[i + 1u] : (uint8_t)local;
    }
    run->guesses += other ? 1u : 0u;
    return other;
}

// The guesses didn't help. Returns whether to compare once more without them, for the report.
static bool eq_forget_guesses(EqRun* run)
{
    const bool some = run->guesses != 0u && run->guesses <= BUSTER_EQ_GUESSES;
    if (some)
    {
        memcpy(run->order, run->sure, sizeof(run->sure));
        run->guesses = BUSTER_EQ_GUESSES + 1u;
    }
    return some;
}

// Prints THEIRS and OURS and the terms that they are made of.
static void eq_explain(const EqRun* run, const EqState* at, EqTerm theirs, EqTerm ours)
{
    static const char* const names[] = { "none", "const", "word", "lin", "and", "or", "xor", "ext", "zext", "sext", "cat", "ite", "shl", "shr", "sar", "func", "load", "memory", "store", "low", "test", "touch" };
    static const char* const words[] = { "register", "xmm half", "argument", "return address", "result", "xmm result", "clobbered", "uninitialized", "cut", "function", "byte", "read", "test" };
    const Eq* const q = &run->q;
    EqTerm list[48] = { theirs, ours };
    uint32_t count = 2u;
    const uint32_t shown = at->version > 12u ? at->version - 12u : 0u;
    const EqEvent* const e = at->version < run->ref_event_count ? &run->events[run->ref_events[at->version]] : NULL;
    printf(", at the instruction %u of %s", at->at, run->object[1]->functions[at->function].name);
    if (e != NULL)
    {
        printf(" and clang's %u of %s", e->at, run->object[0]->functions[e->function].name);
    }
    printf(", on the path after %u calls%s", at->version, at->version == 0u ? "" : shown != 0u ? ", the last of them" : "");
    for (uint32_t i = shown; i < at->version && i < run->ref_event_count; i += 1u)
    {
        printf(" %s", run->events[run->ref_events[i]].name);
    }
    printf(":\n");
    for (uint32_t side = 0u; side < 2u; side += 1u)
    {
        const EqState* const s = &run->walk[side]->now;
        for (uint32_t i = 0u; i < s->local_count; i += 1u)
        {
            const EqLocal* const l = &s->locals[i];
            printf("  %s: local %u is %lld to %lld from the return address, given away after %u calls%s\n", side == 0u ? "clang" : "ours", i, (long long)(l->lo - run->entry), (long long)(l->hi - run->entry), l->version, l->gone ? ", gone" : "");
        }
    }
    printf("  clang has t%u, and ours t%u\n", theirs, ours);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const EqTermNode n = *eq_at(q, list[i]);
        const uint64_t thing = n.op == EQ_CONST && n.imm >= BUSTER_EQ_THINGS ? (n.imm - BUSTER_EQ_THINGS) >> BUSTER_EQ_THING_SHIFT : UINT64_MAX;
        const bool leaf = n.op == EQ_CONST || n.op == EQ_WORD || n.op == EQ_MEM;
        printf("    t%u = %s/%u", list[i], names[n.op], n.width);
        if (n.op == EQ_WORD)
        {
            printf(" %s %u %u", words[n.a], n.b, n.c);
        }
        else if (thing < run->thing_count && run->things[thing].kind != 'u')
        {
            printf(" %.*s+%llu", (int)(run->things[thing].length < 40u ? run->things[thing].length : 40u), run->things[thing].key, (unsigned long long)(n.imm & ((UINT64_C(1) << BUSTER_EQ_THING_SHIFT) - 1u)));
        }
        else
        {
            printf(" %#llx", (unsigned long long)n.imm);
        }
        for (uint32_t k = 0u; k < 3u && !leaf; k += 1u)
        {
            const EqTerm part = k == 0u ? n.a : k == 1u ? n.b : n.c;
            const bool bit = k == 2u && n.op == EQ_ITE;
            uint32_t at = 0u;
            while (at < count && list[at] != part)
            {
                at += 1u;
            }
            if (part != 0u)
            {
                printf(bit ? " if b%u" : " t%u", part);
            }
            if (at == count && count < sizeof(list) / sizeof(list[0]) && part != 0u && !bit)
            {
                list[count] = part;
                count += 1u;
            }
        }
        printf("\n");
    }
}

// Examples on S's path must also be ones where clang's exact divisions are exact.
static void eq_set_exact(const EqRun* run, const EqState* s)
{
    eq_example.exact = run->exact;
    eq_example.exact_count = s->exact_count;
}

// Whether APART can hold on S's path, as eq_can_hold says.
static enum EqAnswer eq_may_hold(EqRun* run, EqState* s, EqPath* unequal, EqBit apart, EqTerm theirs, EqTerm ours)
{
    eq_set_exact(run, s);
    return eq_can_hold(&run->q, &s->path, unequal, apart, theirs, ours);
}

// Both sides differ on S's path if APART holds there, which is TRUE if it is just the path that decides. Returns whether that
// can be. A path that turns out to be impossible ends here. Behind something that can't be decided, nothing is a difference.
static bool eq_stands(EqRun* run, EqState* s, EqBit apart)
{
    bool stands = false;
    if (s->undecided == NULL)
    {
        const enum EqAnswer can = eq_may_hold(run, s, NULL, apart, 0u, 0u);
        run->unsure = can == EQ_MAY;
        s->end = can == EQ_CAN_NOT && apart == BUSTER_EQ_TRUE ? EQ_IS_UNDEFINED : s->end;
        stands = can != EQ_CAN_NOT;
    }
    return stands;
}

// Whether A and B are what 0.0 / 0.0 is, with either sign: C doesn't say which one.
static bool eq_same_nan(uint32_t width, uint64_t a, uint64_t b)
{
    const uint64_t nan = width == 32u ? 0x7FC00000u : UINT64_C(0x7FF8000000000000);
    const uint64_t rest = eq_mask(width) >> 1;
    return (a & rest) == nan && (b & rest) == nan;
}

#define BUSTER_EQ_VALUE_STEPS UINT64_C(5000)

// Whether THEIRS and OURS are equal on the path, but for bits that clang's code leaves undefined. WHAT and OF name them in a
// report.
static bool eq_same_value(EqRun* run, EqState* s, EqTerm theirs, EqTerm ours, const char* what, const char* of)
{
    static EqPath unequal;
    Eq* const q = &run->q;
    const uint32_t width = eq_at(q, theirs)->width;
    const bool constants = eq_is_const(q, theirs) && eq_is_const(q, ours);
    const uint64_t a = eq_at(q, theirs)->imm;
    const uint64_t b = eq_at(q, ours)->imm;
    bool same = theirs == ours || run->differs || s->undecided != NULL || (constants && (width == 64u ? eq_same_literal(run, a, b) || eq_same_nan(64u, a, b) : width == 32u && eq_same_nan(32u, a, b)));
    unequal.count = 0u;
    if (!same)
    {
        if (eq_flags(q, theirs, ours) == 0u)
        {
            eq_cancel(q, &theirs, &ours);
        }
        (void)eq_bits(q, theirs);
        (void)eq_bits(q, ours);
        EqBit apart = BUSTER_EQ_FALSE;
        same = true;
        for (uint32_t i = 0u; i < width && same && q->stop == EQ_GO_ON; i += 1u)
        {
            apart = eq_xor(q, q->bits[eq_at(q, theirs)->bits + i], q->bits[eq_at(q, ours)->bits + i]);
            if (apart != BUSTER_EQ_FALSE)
            {
                const bool undefined = (eq_flags(q, theirs, theirs) & BUSTER_EQ_CLANG_GARBAGE) != 0u;
                apart = undefined && eq_fact(q, apart).plain ? eq_surely(q, apart) : apart;
                same = apart == BUSTER_EQ_FALSE || eq_meet(q, &s->path, apart, BUSTER_EQ_VALUE_STEPS, NULL) == BUSTER_EQ_FALSE;
            }
            if (!same)
            {
                const enum EqAnswer can = eq_may_hold(run, s, &unequal, apart, theirs, ours);
                run->unsure = can == EQ_MAY;
                same = can == EQ_CAN_NOT;
            }
        }
        // Where that wasn't decided, plain numbers may still show a difference.
        eq_set_exact(run, s);
        if ((q->stop != EQ_GO_ON || (!same && run->unsure)) && eq_show_values(q, &s->path, theirs, ours))
        {
            q->stop = EQ_GO_ON;
            run->unsure = false;
            same = false;
        }
        if (!same)
        {
            const bool garbage = (eq_fact(q, apart).flags & BUSTER_EQ_OUR_GARBAGE) != 0u;
            const uint32_t la = eq_is_const(q, theirs) ? eq_label_of(run, 0u, eq_at(q, theirs)->imm) : UINT32_MAX;
            const uint32_t lb = eq_is_const(q, ours) ? eq_label_of(run, 1u, eq_at(q, ours)->imm) : UINT32_MAX;
            run->paired = run->paired || eq_pair_labels(run, la, lb) || eq_reorder_locals(run, theirs, ours);
            eq_differ(run, "%s%s%s", what, of, garbage ? ", which comes from uninitialized memory or a leftover register" : "");
            if (run->explain)
            {
                printf("%s%s", what, of);
                eq_explain(run, s, theirs, ours);
            }
        }
    }
    return same;
}

// Whether V, what a load of a local's byte at ADDR found, is only what was there before the function gave the local away. A
// byte that was copied from other memory is a load as well, but of another address.
static bool eq_is_unset(const EqRun* run, EqTerm v, EqTerm addr)
{
    const EqTermNode* const n = eq_at(&run->q, v);
    return n->op == EQ_LOAD && n->a == addr && eq_at(&run->q, n->b)->op == EQ_MEM;
}

// Whether AT is in a local that our code, whose state S is, hasn't given away. Then no other function knows it: if clang's code had
// told one, ours would have had to.
static bool eq_is_not_ours(const EqState* s, uint64_t at)
{
    const uint32_t number = (uint32_t)(at >> 24) & 255u;
    bool result = at >= BUSTER_EQ_LOCALS && at < BUSTER_EQ_LOCALS_END;
    for (uint32_t i = 0u; i < s->local_count && result; i += 1u)
    {
        result = s->locals[i].number != number;
    }
    return result;
}

// Whether the stores that THEIRS and OURS have made since the last call leave the same memory. That is always asked strictly: a
// load may have come before or after a store in the same expression, but two stores that may be to one place keep their order.
// At the END of the function its locals are gone, and those of a function that has returned were before. What they held doesn't
// count, so a pointer that may lead there may as well lead elsewhere.
static void eq_same_memory(EqRun* run, EqState* s, EqTerm theirs, EqTerm ours, bool end, const char* what, const char* of)
{
    Eq* const q = &run->q;
    const EqState* const ref = &run->walk[0]->now;
    const EqTerm both[2] = { theirs, ours };
    const bool loose = q->loose;
    uint64_t over = end ? UINT64_MAX : 0u;
    for (uint32_t i = 0u; i < ref->local_count; i += 1u)
    {
        over |= eq_is_over(run, i, s->version) ? UINT64_C(1) << i : 0u;
    }
    q->loose = false;
    for (uint32_t k = 0u; k < 2u && theirs != ours; k += 1u)
    {
        for (EqTerm m = both[k]; eq_at(q, m)->op == EQ_STORE && !run->differs && q->stop == EQ_GO_ON; m = eq_at(q, m)->c)
        {
            const EqTerm addr = eq_at(q, m)->a;
            const uint32_t bytes = eq_at(q, eq_at(q, m)->b)->width / 8u;
            // What only one code has is its own business, as long as the address doesn't get out.
            const uint64_t base = eq_constant_part(q, addr);
            const uint32_t number = base >= BUSTER_EQ_LOCALS && base < BUSTER_EQ_LOCALS_END ? eq_local_number(base) : UINT32_MAX;
            const bool own = eq_is_own_local(q, addr) || eq_is_not_ours(s, base) || (number < 64u && ((over >> number) & 1u) != 0u);
            q->over = over;
            const EqTerm x = own ? 0u : eq_load(q, theirs, addr, bytes);
            const EqTerm y = own ? 0u : eq_load(q, ours, addr, bytes);
            q->over = 0u;
            // A local's byte that clang's code never set is undefined until a call may have set it.
            const uint64_t local = eq_is_local(q, addr) ? (eq_at(q, addr)->imm >> 24) & 255u : UINT64_MAX;
            const bool fresh = local < ref->local_count && ref->locals[local].version == s->version;
            for (uint32_t i = 0u; i < bytes && fresh && x != y && !run->differs; i += 1u)
            {
                const EqTerm place = eq_offset(q, addr, i);
                const EqTerm byte = eq_load(q, theirs, place, 1u);
                if (!eq_is_unset(run, byte, place))
                {
                    (void)eq_same_value(run, s, byte, eq_load(q, ours, place, 1u), what, of);
                }
            }
            if (!fresh && !own)
            {
                (void)eq_same_value(run, s, x, y, what, of);
            }
            run->paired = run->paired || (run->differs && eq_guess_next_local(run, addr));
        }
    }
    q->loose = loose;
}

// The memory after a call: AFTER, which is the same for both codes, and the locals that only our code gave away, which the call
// can't know.
static EqTerm eq_memory_after(EqRun* run, const EqState* s, EqTerm after)
{
    Eq* const q = &run->q;
    EqTerm own[256];
    uint32_t count = 0u;
    for (EqTerm m = s->memory; s->local_count != s->shared_count && eq_at(q, m)->op == EQ_STORE && count < 256u; m = eq_at(q, m)->c)
    {
        own[count] = m;
        count += eq_is_own_local(q, eq_at(q, m)->a) ? 1u : 0u;
    }
    EqTerm memory = after;
    while (count != 0u)
    {
        count -= 1u;
        memory = eq_store(q, memory, eq_at(q, own[count])->a, eq_at(q, own[count])->b);
    }
    return memory;
}

#define BUSTER_EQ_TOUCH_SLOTS 1024u

// Finds BYTES bytes at ADDR among those that clang's path touched, by the address's form. Returns those it didn't find.
static uint32_t eq_untouched(Eq* q, EqTerm theirs, EqTerm addr, uint32_t bytes, bool writes)
{
    uint32_t left = (1u << bytes) - 1u;
    for (EqTerm r = theirs; r != 0u && left != 0u; r = eq_at(q, r)->b)
    {
        const EqTermNode m = *eq_at(q, r);
        const int64_t size = (int64_t)(m.imm & 255u);
        int64_t away = 0;
        if ((!writes || (m.imm & 256u) != 0u) && (m.a == addr || eq_distance(q, m.a, addr, &away)))
        {
            for (int64_t i = 0; i < (int64_t)bytes; i += 1)
            {
                left &= i >= away && i < away + size ? ~(1u << i) : left;
            }
        }
    }
    return left;
}

// Whether BYTES bytes at ADDR are inside a static object on the path, which can be read at any time.
static bool eq_is_in_object(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes)
{
    Eq* const q = &run->q;
    int64_t away = 0;
    const bool local = !eq_is_const(q, addr) && eq_distance(q, addr, eq_thread_pointer(run), &away);
    const uint64_t c = local ? (uint64_t)away : eq_constant_part(q, addr);
    const uint64_t thing = (c - BUSTER_EQ_THINGS) >> BUSTER_EQ_THING_SHIFT;
    const uint64_t size = c >= BUSTER_EQ_THINGS && thing < run->thing_count ? run->things[thing].size : 0u;
    bool inside = size >= bytes;
    if (inside)
    {
        // The rest of the address may be an index, which the path must keep in the object.
        const EqTerm from = eq_offset(q, local ? eq_const(q, c, 64u) : addr, 0u - eq_thing_address((uint32_t)thing));
        const EqBit fits = eq_test(q, EQ_IS_BELOW, from, eq_const(q, size - bytes + 1u, 64u));
        inside = eq_known(&s->path, fits) == 1u || eq_can_hold(q, &s->path, NULL, eq_not(fits), 0u, 0u) == EQ_CAN_NOT;
    }
    return inside;
}

// Whether our path touched only bytes that clang's touched as well. With bit-fields around, the rest of 4 or 8 bytes that
// clang's code touches a part of is WIDE; that our code writes back what was there is for eq_same_memory to say.
static void eq_same_bytes_touched(EqRun* run, EqState* s)
{
    static EqTerm slots[BUSTER_EQ_TOUCH_SLOTS];
    Eq* const q = &run->q;
    const EqTerm theirs = run->walk[0]->now.touched;
    // Most are the same accesses, which have one number.
    memset(slots, 0, sizeof(slots));
    for (EqTerm t = theirs; t != 0u; t = eq_at(q, t)->b)
    {
        const EqTermNode n = *eq_at(q, t);
        slots[(n.a * 2654435761u + (uint32_t)n.imm) >> 22] = t;
    }
    for (EqTerm t = s->touched; t != 0u && !run->differs && s->end != EQ_IS_UNDEFINED && q->stop == EQ_GO_ON; t = eq_at(q, t)->b)
    {
        const EqTermNode n = *eq_at(q, t);
        const EqTermNode same = *eq_at(q, slots[(n.a * 2654435761u + (uint32_t)n.imm) >> 22]);
        const uint32_t bytes = (uint32_t)n.imm & 255u;
        const uint32_t all = (1u << bytes) - 1u;
        const bool writes = (n.imm & 256u) != 0u;
        uint32_t left = same.op == EQ_TOUCH && same.a == n.a && same.imm == n.imm ? 0u : eq_untouched(q, theirs, n.a, bytes, writes);
        left = left != 0u && !writes && eq_is_in_object(run, s, n.a, bytes) ? 0u : left;
        // The address may be another form of the same one.
        EqBit apart = BUSTER_EQ_TRUE;
        for (EqTerm r = theirs; r != 0u && left == all; r = eq_at(q, r)->b)
        {
            const EqTermNode m = *eq_at(q, r);
            const uint32_t size = (uint32_t)m.imm & 255u;
            for (uint32_t k = 0u; k + bytes <= size && (!writes || (m.imm & 256u) != 0u); k += bytes)
            {
                apart = eq_and(q, apart, eq_not(eq_ask(q, EQ_IS_EQUAL, n.a, eq_offset(q, m.a, k))));
            }
        }
        const bool unit = left != 0u && left != all && bytes >= 4u && eq_has_bit_fields(run);
        run->wide = run->wide || unit;
        if (left != 0u && !unit && eq_stands(run, s, apart))
        {
            run->paired = run->paired || eq_guess_next_local(run, n.a);
            eq_differ(run, "it %s %u bytes that clang's code doesn't", writes ? "writes" : "reads", (uint32_t)__builtin_popcount(left));
            if (run->explain)
            {
                printf("%s %u bytes", writes ? "writes" : "reads", bytes);
                eq_explain(run, s, 0u, n.a);
            }
        }
    }
}

// When the byte at X is one of the SIZE bytes at A, or with PAGES in a page that one of them is in.
static EqBit eq_is_at(EqRun* run, EqTerm x, EqTerm a, uint32_t size, bool pages)
{
    Eq* const q = &run->q;
    const EqTerm last = eq_offset(q, a, size - 1u);
    int64_t away = 0;
    EqBit result = BUSTER_EQ_FALSE;
    if (!eq_distance(q, x, a, &away))
    {
        const EqTerm page = eq_ext(q, x, 12u, 52u);
        result = !pages ? eq_test(q, EQ_IS_BELOW, eq_sub(q, x, a), eq_const(q, size, 64u))
                        : eq_or(q, eq_test(q, EQ_IS_EQUAL, page, eq_ext(q, a, 12u, 52u)), eq_test(q, EQ_IS_EQUAL, page, eq_ext(q, last, 12u, 52u)));
    }
    else if (away >= 0 && away < (int64_t)size)
    {
        result = BUSTER_EQ_TRUE;
    }
    else if (pages)
    {
        // From the lower one of X and the byte next to it on, the page must go on until the other.
        const int64_t apart = away < 0 ? -away : away - (int64_t)size + 1;
        const EqTerm in_page = eq_zext(q, eq_ext(q, away < 0 ? x : last, 0u, 12u), 64u);
        result = apart < (int64_t)BUSTER_EQ_PAGE ? eq_test(q, EQ_IS_BELOW, in_page, eq_const(q, BUSTER_EQ_PAGE - (uint64_t)apart, 64u)) : BUSTER_EQ_FALSE;
    }
    return result;
}

// Whether the second version of a kernel writes only bytes that the first one writes, too, and reads only from pages that the first one
// uses. So it can't fault where that doesn't. A read inside a constant of its own isn't among these (eq_read_piece). This is about ordinary
// memory, where reading has no effect: the values that were read count where the results do. A page that the first version only writes can be
// read as well.
static void eq_same_pages_touched(EqRun* run, EqState* s)
{
    Eq* const q = &run->q;
    const EqTerm theirs = run->walk[0]->now.touched;
    for (EqTerm t = s->touched; t != 0u && !run->differs && s->end != EQ_IS_UNDEFINED && q->stop == EQ_GO_ON; t = eq_at(q, t)->b)
    {
        const EqTermNode n = *eq_at(q, t);
        const uint32_t bytes = (uint32_t)n.imm & 255u;
        const bool writes = (n.imm & 256u) != 0u;
        // The first and the last byte say which pages these are.
        for (uint32_t at = 0u; at < bytes && !run->differs; at += writes || bytes == 1u ? 1u : bytes - 1u)
        {
            const EqTerm x = eq_offset(q, n.a, at);
            EqBit missing = n.c != 0u ? n.c : BUSTER_EQ_TRUE;
            // First those that use the same byte, then the pages of all that are at a known distance, and only then the others.
            for (uint32_t pass = 0u; pass < 3u && missing != BUSTER_EQ_FALSE; pass += 1u)
            {
                for (EqTerm r = theirs; r != 0u && missing != BUSTER_EQ_FALSE && q->stop == EQ_GO_ON; r = eq_at(q, r)->b)
                {
                    const EqTermNode m = *eq_at(q, r);
                    int64_t away = 0;
                    const bool now = eq_distance(q, x, m.a, &away) == (pass != 2u) && (!writes || (m.imm & 256u) != 0u);
                    const EqBit there = now ? eq_is_at(run, x, m.a, (uint32_t)m.imm & 255u, !writes && pass != 0u) : BUSTER_EQ_FALSE;
                    missing = there != BUSTER_EQ_FALSE ? eq_and(q, missing, eq_not(eq_and(q, there, m.c != 0u ? m.c : BUSTER_EQ_TRUE))) : missing;
                }
                const bool possible = missing != BUSTER_EQ_FALSE && eq_stands(run, s, missing);
                missing = possible ? missing : BUSTER_EQ_FALSE;
            }
            if (missing != BUSTER_EQ_FALSE && q->stop == EQ_GO_ON)
            {
                eq_differ(run, writes ? "it writes a byte that the first version doesn't" : "it reads from a page that the first version doesn't use");
                if (run->explain)
                {
                    printf("byte %u of the %u bytes that it %s", at, bytes, writes ? "writes" : "reads");
                    eq_explain(run, s, 0u, n.a);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Calls
// ---------------------------------------------------------------------------

// The functions that a compiler calls on its own, whose calls aren't in the IR, and some of the C library that it may write out.
typedef struct EqLibrary EqLibrary;
struct EqLibrary
{
    const char* name;
    const char* args; // 'i' 128 bits, 'l' 64, 'w' 32, 'd' double, 'f' float, 'q' binary128
    char result;      // and 'c' two doubles, 'v' two floats, 'n' none
    uint8_t function; // what it computes, if that is all it does
};

static const EqLibrary eq_library[] = {
    { "__divti3", "ii", 'i', EQ_N_TI_SDIV },
    { "__modti3", "ii", 'i', EQ_N_TI_SREM },
    { "__udivti3", "ii", 'i', EQ_N_TI_UDIV },
    { "__umodti3", "ii", 'i', EQ_N_TI_UREM },
    { "__multi3", "ii", 'i', EQ_N_TI_MUL },
    { "__floattidf", "i", 'd', EQ_N_TI_D },
    { "__floatuntidf", "i", 'd', EQ_N_UTI_D },
    { "__floattisf", "i", 'f', EQ_N_TI_F },
    { "__floatuntisf", "i", 'f', EQ_N_UTI_F },
    { "__fixdfti", "d", 'i', EQ_N_D_TI },
    { "__fixunsdfti", "d", 'i', EQ_N_D_UTI },
    { "__fixsfti", "f", 'i', EQ_N_F_TI },
    { "__fixunssfti", "f", 'i', EQ_N_F_UTI },
    { "__addtf3", "qq", 'q', EQ_N_TF_ADD },
    { "__subtf3", "qq", 'q', EQ_N_TF_SUB },
    { "__multf3", "qq", 'q', EQ_N_TF_MUL },
    { "__divtf3", "qq", 'q', EQ_N_TF_DIV },
    { "__negtf2", "q", 'q', EQ_N_TF_NEG },
    { "__eqtf2", "qq", 'w', EQ_N_TF_EQ },
    { "__netf2", "qq", 'w', EQ_N_TF_NE },
    { "__lttf2", "qq", 'w', EQ_N_TF_LT },
    { "__letf2", "qq", 'w', EQ_N_TF_LE },
    { "__gttf2", "qq", 'w', EQ_N_TF_GT },
    { "__getf2", "qq", 'w', EQ_N_TF_GE },
    { "__unordtf2", "qq", 'w', EQ_N_TF_UNORD },
    { "__extendsftf2", "f", 'q', EQ_N_F_TF },
    { "__extenddftf2", "d", 'q', EQ_N_D_TF },
    { "__trunctfsf2", "q", 'f', EQ_N_TF_F },
    { "__trunctfdf2", "q", 'd', EQ_N_TF_D },
    { "__floatsitf", "w", 'q', EQ_N_SI_TF },
    { "__floatditf", "l", 'q', EQ_N_DI_TF },
    { "__floattitf", "i", 'q', EQ_N_TI_TF },
    { "__floatunsitf", "w", 'q', EQ_N_USI_TF },
    { "__floatunditf", "l", 'q', EQ_N_UDI_TF },
    { "__floatuntitf", "i", 'q', EQ_N_UTI_TF },
    { "__fixtfsi", "q", 'w', EQ_N_TF_SI },
    { "__fixtfdi", "q", 'l', EQ_N_TF_DI },
    { "__fixtfti", "q", 'i', EQ_N_TF_TI },
    { "__fixunstfsi", "q", 'w', EQ_N_TF_USI },
    { "__fixunstfdi", "q", 'l', EQ_N_TF_UDI },
    { "__fixunstfti", "q", 'i', EQ_N_TF_UTI },
    { "__muldc3", "dddd", 'c', EQ_N_MULDC },
    { "__divdc3", "dddd", 'c', EQ_N_DIVDC },
    { "__mulsc3", "ffff", 'v', EQ_N_MULSC },
    { "__divsc3", "ffff", 'v', EQ_N_DIVSC },
    { "ceil", "d", 'd', EQ_N_CEIL },
    { "floor", "d", 'd', EQ_N_FLOOR },
    { "trunc", "d", 'd', EQ_N_TRUNC },
    { "round", "d", 'd', EQ_N_ROUND },
    { "rint", "d", 'd', EQ_N_RINT },
    { "nearbyint", "d", 'd', EQ_N_RINT },
    { "sqrt", "d", 'd', EQ_N_FSQRT },
    { "fmin", "dd", 'd', EQ_N_FMIN },
    { "fmax", "dd", 'd', EQ_N_FMAX },
    { "memcpy", "lll", 'l', 0u },
    { "memmove", "lll", 'l', 0u },
    { "memset", "lwl", 'l', 0u },
};

#define BUSTER_EQ_LIBRARY (sizeof(eq_library) / sizeof(eq_library[0]))

static uint32_t eq_library_entry(const char* name)
{
    uint32_t i = 0u;
    while (i < BUSTER_EQ_LIBRARY && strcmp(eq_library[i].name, name) != 0)
    {
        i += 1u;
    }
    return i;
}

static const EqSignature* eq_library_signature(const char* name)
{
    static EqSignature signatures[BUSTER_EQ_LIBRARY]; // an event keeps the address of its own
    static const uint8_t general[6] = { 7u, 6u, 2u, 1u, 8u, 9u };
    const uint32_t i = eq_library_entry(name);
    const EqSignature* result = NULL;
    if (i < BUSTER_EQ_LIBRARY)
    {
        uint32_t g = 0u;
        uint8_t vectors = 0u;
        EqSignature found = { 0 };
        for (const char* a = eq_library[i].args; *a != '\0'; a += 1)
        {
            const bool vector = *a == 'd' || *a == 'f' || *a == 'q';
            const uint32_t parts = *a == 'i' || *a == 'q' ? 2u : 1u;
            for (uint32_t k = 0u; k < parts; k += 1u)
            {
                found.args[found.arg_count] = (EqPlace){ .kind = *a == 'q' && k == 1u ? 'y' : vector ? 'x' : 'r', .reg = vector ? vectors : general[g], .width = *a == 'w' || *a == 'f' ? 32u : 64u };
                found.arg_count += 1u;
                g += vector ? 0u : 1u;
            }
            vectors += vector ? 1u : 0u;
        }
        const char r = eq_library[i].result;
        const bool vector = r != 'i' && r != 'l' && r != 'w';
        found.results[0] = (EqPlace){ .kind = vector ? 'x' : 'r', .width = r == 'f' || r == 'w' ? 32u : 64u };
        found.results[1] = (EqPlace){ .kind = r == 'q' ? 'y' : vector ? 'x' : 'r', .reg = r == 'q' ? 0u : vector ? 1u : 2u, .width = 64u };
        found.result_count = r == 'i' || r == 'c' || r == 'q' ? 2u : 1u;
        signatures[i] = found;
        result = &signatures[i];
    }
    return result;
}

// The name of the function that IN calls, or NULL if that is unknown.
static const char* eq_callee(const EqObject* ob, const EqInsn* in)
{
    const char* name = NULL;
    uint32_t f = UINT32_MAX;
    if (in->rel != 0u)
    {
        const EqRel* const r = &ob->rels[in->rel - 1u];
        const bool section = r->cover == 0u && r->into == ob->o.text_section;
        f = section ? eq_function_at(ob, (uint64_t)r->at) : UINT32_MAX;
        name = r->cover != 0u ? eq_symbol_name(ob, r->cover) : NULL;
    }
    else
    {
        f = eq_function_at(ob, (uint64_t)in->v[0].value);
    }
    return f != UINT32_MAX ? ob->functions[f].name : name;
}

static bool eq_is_indirect(const EqInsn* in)
{
    return in->count == 1u;
}

// A call in clang's code or in its IR: the ORDER-th of those of NAME in its function.
typedef struct EqSite EqSite;
struct EqSite
{
    const char* name;
    uint32_t length;
    uint32_t order;
    uint32_t what; // the instruction, or the signature
};

static int eq_by_site(const void* a, const void* b)
{
    const EqSite* const x = (const EqSite*)a;
    const EqSite* const y = (const EqSite*)b;
    const int c = eq_compare_names(x->name, x->length, y->name, y->length);
    return c != 0 ? c : (x->order > y->order) - (x->order < y->order);
}

// Finds the signatures of the calls in FUNCTION of clang's object: its code and its IR have those of one name in the same order.
static void eq_find_signatures(EqRun* run, uint32_t function)
{
    const EqObject* const ob = run->object[0];
    const EqFunction* const f = &ob->functions[function];
    const EqIrFunction* const fn = eq_facts_of(run, function);
    const EqIrCall* const calls = (const EqIrCall*)run->facts->calls.data;
    const uint32_t in_ir = fn != NULL ? fn->call_count : 0u;
    EqSite* const sites = (EqSite*)calloc((size_t)f->count + in_ir + 1u, sizeof(EqSite));
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < f->count && sites != NULL; i += 1u)
    {
        const EqInsn* const in = &ob->insns[f->first + i];
        const char* const name = in->op == EQ_X_CALL ? (eq_is_indirect(in) ? "*" : eq_callee(ob, in)) : in->op == EQ_X_SYSCALL ? "syscall" : NULL;
        sites[count] = (EqSite){ .name = name, .length = name != NULL ? (uint32_t)strlen(name) : 0u, .order = i, .what = f->first + i };
        count += name != NULL ? 1u : 0u;
        ob->signatures[f->first + i] = UINT32_MAX;
    }
    EqSite* const theirs = &sites[count];
    for (uint32_t i = 0u; i < in_ir && sites != NULL; i += 1u)
    {
        const EqIrCall* const c = &calls[fn->call_first + i];
        theirs[i] = (EqSite){ .name = c->callee, .length = c->length, .order = i, .what = c->signature };
    }
    if (sites != NULL)
    {
        qsort(sites, count, sizeof(EqSite), eq_by_site);
        qsort(theirs, in_ir, sizeof(EqSite), eq_by_site);
        uint32_t first = 0u; // of the name's in the IR
        uint32_t nth = 0u;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const bool again = i != 0u && eq_same_text(sites[i].name, sites[i].length, sites[i - 1u].name, sites[i - 1u].length);
            nth = again ? nth + 1u : 0u;
            while (first < in_ir && eq_compare_names(theirs[first].name, theirs[first].length, sites[i].name, sites[i].length) < 0)
            {
                first += 1u;
            }
            const uint32_t k = first + nth;
            const bool same = k < in_ir && eq_same_text(theirs[k].name, theirs[k].length, sites[i].name, sites[i].length);
            ob->signatures[sites[i].what] = same ? theirs[k].what + 1u : UINT32_MAX;
        }
    }
    free(sites);
}

// What clang's IR says of the call IN of its code.
static const EqSignature* eq_call_signature(EqRun* run, uint32_t function, const EqInsn* in, const char* name)
{
    const uint32_t at = (uint32_t)(in - run->object[0]->insns);
    if (run->object[0]->signatures[at] == 0u)
    {
        eq_find_signatures(run, function);
    }
    const uint32_t found = run->object[0]->signatures[at];
    return found != UINT32_MAX && found != 0u ? &((const EqSignature*)run->facts->signatures.data)[found - 1u] : eq_library_signature(name);
}

static bool eq_is_inlined(const EqRun* run, const char* name)
{
    bool found = false;
    for (uint32_t i = 0u; i < run->inlined_count && !found; i += 1u)
    {
        found = strcmp(run->inlined[i], name) == 0;
    }
    return found;
}

// The value at a place of an argument, with the address of a local as both sides have it.
static EqTerm eq_place_value(EqRun* run, EqState* s, const EqPlace* p)
{
    Eq* const q = &run->q;
    EqTerm v;
    if (p->kind == 'r')
    {
        s->r[p->reg] = p->width == 64u ? eq_leaving(run, s, s->r[p->reg]) : s->r[p->reg];
        v = eq_ext(q, s->r[p->reg], 0u, p->extends ? 32u : p->width);
    }
    else if (p->kind == 's')
    {
        const EqTerm t = eq_read_memory(run, s, eq_offset(q, s->r[EQ_RSP], p->at), p->width / 8u);
        v = p->width == 64u ? eq_leaving(run, s, t) : t;
    }
    else
    {
        const uint32_t lane = p->kind == 'y' ? 1u : p->lane;
        const EqTerm reg = eq_wide_register(run, s, &s->x[p->reg][lane], 8u * p->reg + lane);
        v = eq_ext(q, reg, 0u, p->width);
    }
    return v;
}

// The registers after a call: its results are the same for both sides, and nothing is known of the others, nor of the stack below
// the caller's frame.
static void eq_after_call(EqRun* run, EqState* s, const EqSignature* sig, uint32_t number)
{
    Eq* const q = &run->q;
    const uint32_t top = eq_is_frame_term(q, s->r[EQ_RSP]) ? (uint32_t)(eq_at(q, s->r[EQ_RSP])->imm - BUSTER_EQ_LOWEST) : s->low;
    memset(&s->frame[s->low], 0, s->low < top ? (top - s->low) * sizeof(s->frame[0]) : 0u);
    s->low = s->low < top ? top : s->low;
    static const uint8_t lost[9] = { EQ_RAX, EQ_RCX, EQ_RDX, EQ_RSI, EQ_RDI, 8u, 9u, 10u, 11u };
    const uint8_t garbage = s->side == 0u ? BUSTER_EQ_CLANG_GARBAGE : BUSTER_EQ_OUR_GARBAGE;
    for (uint32_t i = 0u; i < 9u; i += 1u)
    {
        s->r[lost[i]] = eq_word(q, 64u, EQ_W_CLOBBER, number * 64u + lost[i], s->side, garbage);
    }
    for (uint32_t i = 0u; i < 32u; i += 1u)
    {
        s->x[i / 2u][i % 2u] = eq_word(q, 64u, EQ_W_CLOBBER, number * 64u + 16u + i, s->side, garbage);
    }
    for (uint32_t i = 0u; i < 256u; i += 1u)
    {
        s->x[i / 8u][i % 8u] = i < 128u && i % 8u < 2u ? s->x[i / 8u][i % 8u] : 0u;
    }
    memset(s->k, 0, sizeof(s->k));
    s->wrote_rax = 0u;
    for (uint32_t i = 0u; i < sig->result_count; i += 1u)
    {
        const EqPlace* const p = &sig->results[i];
        const uint32_t lane = p->kind == 'y' ? 1u : p->lane;
        const EqTerm word = eq_word(q, 64u, p->kind == 'r' ? EQ_W_RESULT : EQ_W_VRESULT, number, lane * 16u + p->reg, 0u);
        // The bits above a narrow result are nobody's, and a _Bool is 0 or 1.
        const EqTerm low = p->truth ? eq_zext(q, eq_ext(q, word, 0u, 1u), 8u) : eq_ext(q, word, 0u, p->width);
        const uint32_t width = eq_at(q, low)->width;
        EqTerm* const to = p->kind == 'r' ? &s->r[p->reg] : &s->x[p->reg][lane];
        *to = width == 64u ? low : eq_cat(q, eq_ext(q, *to, width, 64u - width), low);
    }
    eq_clear_flags(s);
}

#define BUSTER_EQ_RETURNED 32u // the number of the first 8 bytes of a returned structure among a call's results

// A call has returned a structure of BYTES bytes in the memory at TO, whose address is also in %rax. It is one result for both
// codes, wherever they want it.
static void eq_after_return(EqRun* run, EqState* s, EqTerm to, uint32_t bytes)
{
    Eq* const q = &run->q;
    for (uint32_t at = 0u; at < bytes;)
    {
        const uint32_t n = bytes - at >= 8u ? 8u : bytes - at >= 4u ? 4u : bytes - at >= 2u ? 2u : 1u;
        const EqTerm word = eq_word(q, 64u, EQ_W_RESULT, s->version, BUSTER_EQ_RETURNED + at / 8u, 0u);
        eq_write_memory(run, s, eq_offset(q, to, at), eq_ext(q, word, 8u * (at % 8u), 8u * n));
        at += n;
    }
    s->r[EQ_RAX] = to;
}

// Copies BYTES bytes, at most 4096, from FROM, or fills them with BYTE if that is 0. All are read before any is written.
static void eq_copy(EqRun* run, EqState* s, EqTerm to, EqTerm from, EqTerm byte, uint32_t bytes)
{
    static EqTerm values[4096u / 8u + 4u];
    Eq* const q = &run->q;
    for (uint32_t pass = 0u; pass < 2u; pass += 1u)
    {
        uint32_t count = 0u;
        for (uint32_t at = 0u; at < bytes && s->undecided == NULL;)
        {
            const uint32_t n = bytes - at >= 8u ? 8u : bytes - at >= 4u ? 4u : bytes - at >= 2u ? 2u : 1u;
            if (pass == 0u && from != 0u)
            {
                values[count] = eq_read_memory(run, s, eq_offset(q, from, at), n);
            }
            else if (pass == 0u)
            {
                EqTerm v = byte;
                for (uint32_t wide = 1u; wide < n; wide *= 2u)
                {
                    v = eq_cat(q, v, v);
                }
                values[count] = v;
            }
            else
            {
                eq_write_memory(run, s, eq_offset(q, to, at), values[count]);
            }
            count += 1u;
            at += n;
        }
    }
}

// Library functions that only compute a number: the registers get it, and nothing else happens. Of a product of complex numbers
// it is known when that needs more than four products.
static bool eq_arithmetic_call(EqRun* run, EqState* s, const char* name)
{
    Eq* const q = &run->q;
    const uint32_t i = eq_library_entry(name);
    const bool done = i < BUSTER_EQ_LIBRARY && eq_library[i].function != 0u && eq_function_by_name(run->object[s->side], name) == UINT32_MAX;
    if (done)
    {
        const EqSignature* const sig = eq_library_signature(name);
        const uint32_t function = eq_library[i].function;
        EqTerm v[4] = { 0u, 0u, 0u, 0u };
        EqTerm r[2] = { 0u, 0u };
        for (uint32_t k = 0u; k < sig->arg_count; k += 1u)
        {
            v[k] = eq_place_value(run, s, &sig->args[k]);
        }
        uint32_t op = function;
        // All binary128 NaNs count as one canonical value (eq_from_f128), which the rewrites a - b -> a + (-b), 2 * a -> a + a, and a / 2 -> a * 0.5 rely on.
        if (op == EQ_N_TF_SUB)
        {
            op = EQ_N_TF_ADD;
            v[3] = eq_logic(q, EQ_XOR, v[3], eq_const(q, UINT64_C(1) << 63, 64u));
        }
        else if (op == EQ_N_TF_MUL)
        {
            const bool a_two = eq_is_value(q, v[0], 0u) && eq_is_value(q, v[1], UINT64_C(0x4000000000000000));
            const bool b_two = eq_is_value(q, v[2], 0u) && eq_is_value(q, v[3], UINT64_C(0x4000000000000000));
            if (a_two || b_two)
            {
                op = EQ_N_TF_ADD;
                v[0] = a_two ? v[2] : v[0];
                v[1] = a_two ? v[3] : v[1];
                v[2] = v[0];
                v[3] = v[1];
            }
        }
        else if (op == EQ_N_TF_DIV && eq_is_value(q, v[2], 0u) && eq_is_value(q, v[3], UINT64_C(0x4000000000000000)))
        {
            op = EQ_N_TF_MUL;
            v[3] = eq_const(q, UINT64_C(0x3FFE000000000000), 64u);
        }
        if ((op == EQ_N_TF_ADD || op == EQ_N_TF_MUL) && (v[2] < v[0] || (v[2] == v[0] && v[3] < v[1])))
        {
            const EqTerm t0 = v[0];
            const EqTerm t1 = v[1];
            v[0] = v[2];
            v[1] = v[3];
            v[2] = t0;
            v[3] = t1;
        }
        const bool pairs = sig->arg_count == 4u;
        const EqTerm c = pairs ? eq_func(q, 64u, EQ_N_PAIR, v[2], v[3], 0u) : 0u;
        for (uint32_t k = 0u; k < sig->result_count; k += 1u)
        {
            r[k] = eq_library_value(q, sig->results[k].width, op + (k != 0u ? BUSTER_EQ_SECOND : 0u), v[0], v[1], c);
        }
        if (op == EQ_N_TF_NEG)
        {
            r[0] = v[0];
            r[1] = eq_logic(q, EQ_XOR, v[1], eq_const(q, UINT64_C(1) << 63, 64u));
        }
        else if ((op == EQ_N_SI_TF || op == EQ_N_USI_TF) && eq_at(q, v[0])->op == EQ_ZEXT && eq_at(q, eq_at(q, v[0])->a)->width == 1u)
        {
            const EqBit one = eq_test(q, EQ_IS_EQUAL, eq_at(q, v[0])->a, eq_const(q, 1u, 1u));
            r[0] = eq_const(q, 0u, 64u);
            r[1] = eq_choose(q, one, eq_const(q, UINT64_C(0x3FFF000000000000), 64u), eq_const(q, 0u, 64u));
        }
        else if (op == EQ_N_TF_EQ || op == EQ_N_TF_NE)
        {
            const bool flip = v[2] < v[0] || (v[2] == v[0] && v[3] < v[1]);
            const EqTerm pc = eq_func(q, 64u, EQ_N_PAIR, flip ? v[0] : v[2], flip ? v[1] : v[3], 0u);
            const EqTerm same = eq_library_value(q, 1u, EQ_N_TF_IS_EQ, flip ? v[2] : v[0], flip ? v[3] : v[1], pc);
            const EqTerm nz = r[0];
            eq_learn(q, &s->path, eq_not(eq_is_zero(q, nz)));
            r[0] = eq_choose(q, eq_test(q, EQ_IS_EQUAL, same, eq_const(q, 1u, 1u)), eq_const(q, 0u, 32u), nz);
        }
        if (function == EQ_N_MULDC)
        {
            const EqTerm re = eq_float_op(q, EQ_N_FSUB, eq_float_op(q, EQ_N_FMUL, v[0], v[2]), eq_float_op(q, EQ_N_FMUL, v[1], v[3]));
            const EqTerm im = eq_float_op(q, EQ_N_FADD, eq_float_op(q, EQ_N_FMUL, v[0], v[3]), eq_float_op(q, EQ_N_FMUL, v[1], v[2]));
            const EqBit more = eq_and(q, eq_float_test(q, re, re, 0u), eq_float_test(q, im, im, 0u));
            r[0] = eq_choose(q, more, r[0], re);
            r[1] = eq_choose(q, more, r[1], im);
        }
        const EqSignature none = { 0 };
        s->steps += 1u;
        eq_after_call(run, s, &none, 0x100000u + s->steps);
        for (uint32_t k = 0u; k < sig->result_count; k += 1u)
        {
            const EqPlace* const p = &sig->results[k];
            const uint32_t width = p->width;
            EqTerm* const to = p->kind == 'r' ? &s->r[p->reg] : &s->x[p->reg][p->kind == 'y' ? 1u : 0u];
            *to = width == 64u ? r[k] : eq_cat(q, eq_ext(q, *to, width, 64u - width), r[k]);
        }
    }
    return done;
}

// Library functions that a compiler may write out: copies of a known size, and those that only move a number's sign.
static bool eq_known_library_call(EqRun* run, EqState* s, const char* name)
{
    Eq* const q = &run->q;
    const EqTerm size = s->r[EQ_RDX];
    const bool copy = strcmp(name, "memcpy") == 0 || strcmp(name, "memmove") == 0;
    const bool set = strcmp(name, "memset") == 0;
    const bool narrow = strcmp(name, "copysignf") == 0 || strcmp(name, "fabsf") == 0;
    const bool sign = narrow || strcmp(name, "copysign") == 0 || strcmp(name, "fabs") == 0;
    const bool small = eq_is_const(q, size) && eq_at(q, size)->imm <= BUSTER_EQ_COPY_BYTES;
    const bool done = eq_function_by_name(run->object[s->side], name) == UINT32_MAX && (((copy || set) && small) || sign);
    if (done && sign)
    {
        const uint32_t top = narrow ? 31u : 63u;
        const EqTerm x = s->x[0][0];
        const EqTerm bit = name[0] == 'c' ? eq_ext(q, s->x[1][0], top, 1u) : eq_const(q, 0u, 1u);
        const EqTerm v = eq_cat(q, bit, eq_ext(q, x, 0u, top));
        s->x[0][0] = narrow ? eq_cat(q, eq_ext(q, x, 32u, 32u), v) : v;
    }
    else if (done)
    {
        eq_copy(run, s, s->r[EQ_RDI], copy ? s->r[EQ_RSI] : 0u, eq_ext(q, s->r[EQ_RSI], 0u, 8u), (uint32_t)eq_at(q, size)->imm);
        run->moves = run->moves || (s->side == 0u && strcmp(name, "memmove") == 0);
        const EqTerm to = s->r[EQ_RDI];
        const EqSignature none = { 0 };
        s->steps += 1u;
        eq_after_call(run, s, &none, 0x100000u + s->steps);
        s->r[EQ_RAX] = to;
    }
    return done;
}

// What happens that others can see: a call, a system call, a fence or an atomic operation. VALUES are its arguments, or NULL if
// they are where the signature says.
typedef struct EqHappening EqHappening;
struct EqHappening
{
    const char* name;
    const EqSignature* sig; // known on clang's side
    const EqTerm* values;
    EqTerm callee;
    bool never; // it doesn't return
};

// What counts as the address where our call is to return a structure, if clang's is THEIRS. That may be another place, but one
// that the function called can't find otherwise, since it may still read what is there: a local whose address nobody has, or
// where our own caller wants a structure.
static EqTerm eq_result_place(EqRun* run, const EqState* s, EqTerm theirs)
{
    Eq* const q = &run->q;
    const EqTerm ours = s->r[EQ_RDI];
    const EqIrFunction* const fn = eq_facts_of(run, run->function[0]);
    const bool returns = ((const EqSignature*)run->facts->signatures.data)[fn->signature].returns_address;
    const bool hidden = eq_is_frame_term(q, ours) && eq_given(s, eq_at(q, ours)->imm, false) == 0u;
    return hidden || (returns && ours == eq_word(q, 64u, EQ_W_REG, EQ_RDI, 0u, 0u)) ? theirs : ours;
}

// The function NAME, if it could be run where it is called and isn't yet, or NULL. There may be no room for it in the list.
static const char* eq_to_follow(const EqRun* run, const char* name)
{
    const uint32_t f = name != NULL ? eq_function_by_name(run->object[0], name) : UINT32_MAX;
    const uint32_t own = name != NULL && f == UINT32_MAX ? eq_function_by_name(run->object[1], name) : UINT32_MAX;
    const EqIrFunction* const fn = f != UINT32_MAX ? eq_facts_of(run, f) : NULL;
    const bool plain = fn != NULL && !((const EqSignature*)run->facts->signatures.data)[fn->signature].variadic;
    // One that clang's object doesn't have is always_inline, and clang has written it out everywhere.
    const bool may = ((plain && f != run->function[0]) || own != UINT32_MAX) && !eq_is_inlined(run, name);
    return !may ? NULL : own != UINT32_MAX ? run->object[1]->functions[own].name : run->object[0]->functions[f].name;
}

// Whether a call of NAME observes FE_INVALID (x86-64 Linux bit 0 of the exception mask), and its effective mask bit.
static bool eq_fenv_observed(Eq* q, const EqEvent* e, EqBit* mask)
{
    bool reads = false;
    *mask = BUSTER_EQ_TRUE;
    if (strcmp(e->name, "fetestexcept") == 0)
    {
        reads = true;
        *mask = e->sig->arg_count >= 1u ? eq_bits(q, e->values[0])[0] : BUSTER_EQ_TRUE;
    }
    else if (strcmp(e->name, "fegetexceptflag") == 0)
    {
        reads = true;
        *mask = e->sig->arg_count >= 2u ? eq_bits(q, e->values[1])[0] : BUSTER_EQ_TRUE;
    }
    else if (strcmp(e->name, "fegetenv") == 0 || strcmp(e->name, "feholdexcept") == 0 || strcmp(e->name, "feupdateenv") == 0)
    {
        reads = true;
    }
    return reads;
}

// Updates S's FE_INVALID flag after a call of E.
static void eq_fenv_after_event(Eq* q, EqState* s, const EqEvent* e)
{
    if (strcmp(e->name, "feclearexcept") == 0)
    {
        const EqBit clear = e->sig->arg_count >= 1u ? eq_bits(q, e->values[0])[0] : BUSTER_EQ_TRUE;
        s->fp_invalid = eq_and(q, eq_fenv_bit(q, s->fp_invalid), eq_not(clear));
    }
    else if (strcmp(e->name, "feholdexcept") == 0)
    {
        s->fp_invalid = BUSTER_EQ_FALSE;
    }
    else if (strcmp(e->name, "fetestexcept") != 0 && strcmp(e->name, "fegetexceptflag") != 0 && strcmp(e->name, "fegetenv") != 0)
    {
        s->fp_invalid = UINT32_MAX - s->version;
    }
}

// Compares what our code does with what clang's code did at this point of the path.
static void eq_compare_event(EqRun* run, EqState* s, const EqEvent* e, const EqHappening* h)
{
    Eq* const q = &run->q;
    const EqIrFunction* const fn = eq_find_function(run->facts, e->name, (uint32_t)strlen(e->name));
    const bool counts = e->sig->variadic && !(fn != NULL && ((const EqSignature*)run->facts->signatures.data)[fn->signature].unprototyped);
    run->suspects[0] = e->name;
    run->suspects[1] = h->name;
    const bool room = run->inlined_count < BUSTER_EQ_INLINED;
    if (e->callee != h->callee && room && (eq_to_follow(run, e->name) != NULL || eq_to_follow(run, h->name) != NULL))
    {
        // That is no verdict, only the reason to compare again (eq_inline_suspects).
        eq_differ(run, "a call that the other code doesn't have");
        run->unsure = true;
    }
    else if (e->callee != h->callee && !(eq_is_const(q, e->callee) && eq_is_const(q, h->callee)))
    {
        (void)eq_same_value(run, s, e->callee, h->callee, "the function called", "");
    }
    else if (e->callee != h->callee && eq_stands(run, s, BUSTER_EQ_TRUE))
    {
        eq_differ(run, "it calls %s where clang's code calls %s", h->name, e->name);
    }
    for (uint32_t i = 0u; i < e->sig->arg_count && !run->differs && s->undecided == NULL && s->end == EQ_RUNNING; i += 1u)
    {
        char what[64];
        const bool hidden = i == 0u && e->sig->returns_address;
        const EqTerm v = h->values != NULL ? h->values[i] : hidden ? eq_result_place(run, s, e->values[0]) : eq_place_value(run, s, &e->sig->args[i]);
        snprintf(what, sizeof(what), "argument %u of ", i + 1u);
        if (eq_at(q, v)->width == eq_at(q, e->values[i])->width)
        {
            (void)eq_same_value(run, s, e->values[i], v, what, e->name);
        }
        else if (eq_stands(run, s, BUSTER_EQ_TRUE))
        {
            eq_differ(run, "the size of %s%s", what, e->name);
        }
    }
    if (counts && !run->differs && s->end == EQ_RUNNING)
    {
        // The low byte of an address may be such a number, too, but only here.
        const EqTerm al = s->wrote_rax;
        const bool fits = al != 0u && eq_is_const(q, al) && eq_at(q, al)->imm >= e->sig->vectors && eq_at(q, al)->imm <= 8u;
        if (!fits && eq_stands(run, s, BUSTER_EQ_TRUE))
        {
            eq_differ(run, "%%al, the vector registers with arguments, at the call of %s", e->name);
        }
    }
    if (s->end == EQ_RUNNING && !run->differs && s->undecided == NULL)
    {
        EqBit mask = BUSTER_EQ_FALSE;
        if (eq_fenv_observed(q, e, &mask))
        {
            const EqBit a_inv = eq_and(q, eq_fenv_bit(q, e->fp_invalid), mask);
            const EqBit b_inv = eq_and(q, eq_fenv_bit(q, s->fp_invalid), mask);
            const EqTerm theirs = eq_choose(q, a_inv, eq_const(q, 1u, 8u), eq_const(q, 0u, 8u));
            const EqTerm ours = eq_choose(q, b_inv, eq_const(q, 1u, 8u), eq_const(q, 0u, 8u));
            (void)eq_same_value(run, s, theirs, ours, "FE_INVALID at the call of ", e->name);
        }
    }
    if (s->end == EQ_RUNNING)
    {
        eq_same_memory(run, s, e->memory, s->memory, false, "memory at the call of ", e->name);
    }
}

// Notes H on clang's side, and compares it on ours. Memory is then a new unknown. Returns the event, or NULL if the path is over.
static const EqEvent* eq_do_event(EqRun* run, EqState* s, const EqHappening* h)
{
    Eq* const q = &run->q;
    EqEvent* e = NULL;
    bool never = h->never;
    if (s->side == 0u && (run->event_count == BUSTER_EQ_EVENT_CAP || s->version + 1u >= BUSTER_EQ_PATH_CALLS))
    {
        s->end = EQ_IS_CUT;
        run->too_long = true;
    }
    else if (s->side == 0u)
    {
        e = &run->events[run->event_count];
        e->sig = h->sig;
        e->name = h->name;
        e->before = s->events;
        e->function = s->function;
        e->at = s->at;
        e->callee = h->callee;
        for (uint32_t i = 0u; i < h->sig->arg_count && s->undecided == NULL; i += 1u)
        {
            const bool hidden = i == 0u && h->sig->returns_address;
            e->values[i] = h->values != NULL ? h->values[i] : hidden ? s->r[EQ_RDI] : eq_place_value(run, s, &h->sig->args[i]);
        }
        e->memory = s->memory;
        e->fp_invalid = s->fp_invalid;
        s->events = run->event_count;
        run->event_count += 1u;
    }
    else if (s->version >= run->ref_event_count)
    {
        run->suspects[0] = h->name;
        run->suspects[1] = NULL;
        if (eq_stands(run, s, BUSTER_EQ_TRUE))
        {
            eq_differ(run, "it calls %s, and clang's code calls nothing more", h->name);
        }
    }
    else
    {
        e = &run->events[run->ref_events[s->version]];
        eq_take_back(run, s);
        eq_compare_event(run, s, e, h);
        never = s->version + 1u == run->ref_event_count && run->walk[0]->now.end == EQ_NEVER_RETURNS;
    }
    const bool goes_on = e != NULL && s->undecided == NULL && !run->differs && s->end == EQ_RUNNING;
    if (goes_on)
    {
        eq_note_act(run, s, 'c', 0u, 0u, 0u);
        if (run->looks)
        {
            eq_find_free_reads(run, s);
        }
        s->version += 1u;
        s->memory = eq_memory_after(run, s, run->relaxed ? e->memory : eq_memory(q, s->version));
        eq_fenv_after_event(q, s, e);
        const bool last = s->side == 1u && s->version == run->ref_event_count && run->walk[0]->now.end == EQ_IS_CUT;
        s->end = never ? EQ_NEVER_RETURNS : last ? EQ_IS_CUT : s->end;
    }
    return goes_on ? e : NULL;
}

static EqTerm eq_name_address(EqRun* run, const char* name)
{
    return eq_const(&run->q, eq_thing_address(eq_thing(run, 'n', name, (uint32_t)strlen(name))), 64u);
}

// Other threads may see what a fence orders. One more than clang's code has does no harm. Returns whether the path goes on.
static bool eq_do_fence(EqRun* run, EqState* s)
{
    static const EqSignature nothing = { 0 };
    const EqHappening h = { .name = "mfence", .sig = &nothing, .callee = eq_name_address(run, "mfence") };
    const bool extra = s->side == 1u && !(s->version < run->ref_event_count && strcmp(run->events[run->ref_events[s->version]].name, h.name) == 0);
    return extra || eq_do_event(run, s, &h) != NULL;
}

// What the event before gives in %rax, WIDTH bits.
static EqTerm eq_event_result(EqRun* run, const EqState* s, uint32_t width)
{
    return eq_ext(&run->q, eq_word(&run->q, 64u, EQ_W_RESULT, s->version, EQ_RAX, 0u), 0u, width);
}

static void eq_do_syscall(EqRun* run, EqState* s, const EqInsn* in)
{
    const uint8_t garbage = s->side == 0u ? BUSTER_EQ_CLANG_GARBAGE : BUSTER_EQ_OUR_GARBAGE;
    const EqSignature* const sig = s->side == 0u ? eq_call_signature(run, s->function, in, "syscall") : NULL;
    const EqHappening h = { .name = "syscall", .sig = sig, .callee = eq_name_address(run, "syscall") };
    if (s->side == 0u && (sig == NULL || sig->problem != NULL))
    {
        eq_undecided(s, "a system call of another form");
    }
    else if (eq_do_event(run, s, &h) != NULL)
    {
        s->r[EQ_RAX] = eq_event_result(run, s, 64u);
        s->r[EQ_RCX] = eq_word(&run->q, 64u, EQ_W_CLOBBER, s->version * 64u + EQ_RCX, s->side, garbage);
        s->r[11] = eq_word(&run->q, 64u, EQ_W_CLOBBER, s->version * 64u + 11u, s->side, garbage);
        s->at += 1u;
    }
}

// Our code is about to try a compare and exchange with what it EXPECTED at ADDR. If one there has just failed, it may have read
// the value again, where clang's code tries with the one that it got. If another thread changed it in between, clang's code
// fails once more, and then tries with just what our code read. So that counts as what clang's code got. Read again for another
// use, it doesn't.
static void eq_try_again(EqRun* run, EqState* s, EqTerm addr, EqTerm expected)
{
    Eq* const q = &run->q;
    const EqEvent* const e = s->side == 1u && s->version != 0u && s->version <= run->ref_event_count ? &run->events[run->ref_events[s->version - 1u]] : NULL;
    const EqTermNode n = *eq_at(q, expected);
    const bool fresh = n.op == EQ_LOAD && n.a == addr && eq_at(q, n.b)->op == EQ_MEM && eq_at(q, n.b)->imm == s->version;
    if (e != NULL && fresh && strcmp(e->name, BUSTER_EQ_CAS) == 0 && e->values[0] == addr && eq_at(q, e->values[2])->width == n.width)
    {
        const EqTerm found = eq_event_result(run, s, n.width);
        if (eq_known(&s->path, eq_test(q, EQ_IS_EQUAL, e->values[2], found)) == 0u)
        {
            eq_learn(q, &s->path, eq_test(q, EQ_IS_EQUAL, expected, found));
        }
    }
}

static void eq_do_cpuid(EqRun* run, EqState* s)
{
    static const EqSignature two = { .arg_count = 2u };
    Eq* const q = &run->q;
    const EqTerm leaf = eq_ext(q, s->r[EQ_RAX], 0u, 32u);
    const uint64_t lv = eq_at(q, leaf)->imm;
    const bool ignores_ecx = eq_is_const(q, leaf) && (lv <= 3u || lv == 5u || lv == 6u || (lv >= 0x80000000u && lv <= 0x80000008u));
    const EqTerm values[2] = { leaf, ignores_ecx ? eq_const(q, 0u, 32u) : eq_ext(q, s->r[EQ_RCX], 0u, 32u) };
    const EqHappening h = { .name = "cpuid", .sig = &two, .values = values, .callee = eq_name_address(run, "cpuid") };
    if (eq_do_event(run, s, &h) != NULL)
    {
        static const uint8_t regs[4] = { EQ_RAX, EQ_RBX, EQ_RCX, EQ_RDX };
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            s->r[regs[i]] = eq_zext(q, eq_ext(q, eq_word(q, 64u, EQ_W_RESULT, s->version, regs[i], 0u), 0u, 32u), 64u);
        }
        s->at += 1u;
    }
}

static void eq_do_xgetbv(EqRun* run, EqState* s)
{
    static const EqSignature one = { .arg_count = 1u };
    Eq* const q = &run->q;
    const EqTerm values[1] = { eq_ext(q, s->r[EQ_RCX], 0u, 32u) };
    const EqHappening h = { .name = "xgetbv", .sig = &one, .values = values, .callee = eq_name_address(run, "xgetbv") };
    if (eq_do_event(run, s, &h) != NULL)
    {
        s->r[EQ_RAX] = eq_zext(q, eq_ext(q, eq_word(q, 64u, EQ_W_RESULT, s->version, EQ_RAX, 0u), 0u, 32u), 64u);
        s->r[EQ_RDX] = eq_zext(q, eq_ext(q, eq_word(q, 64u, EQ_W_RESULT, s->version, EQ_RDX, 0u), 0u, 32u), 64u);
        s->at += 1u;
    }
}

static void eq_do_cmpxchg16b(EqRun* run, EqState* s, const EqInsn* in)
{
    static const EqSignature five = { .arg_count = 5u };
    Eq* const q = &run->q;
    const EqTerm addr = eq_operand_address(run, s, in, &in->v[0]);
    eq_check_alignment(run, s, &in->v[0], addr);
    const EqTerm exp_lo = s->r[EQ_RAX];
    const EqTerm exp_hi = s->r[EQ_RDX];
    const EqTerm des_lo = s->r[EQ_RBX];
    const EqTerm des_hi = s->r[EQ_RCX];
    const bool own = (eq_is_frame_term(q, addr) && eq_is_private(run, s, eq_at(q, addr)->imm)) || !in->lock;
    EqTerm old_lo = 0u;
    EqTerm old_hi = 0u;
    bool goes_on = !run->differs && s->undecided == NULL && s->end == EQ_RUNNING;
    if (goes_on && own)
    {
        old_lo = eq_read_memory(run, s, addr, 8u);
        old_hi = eq_read_memory(run, s, eq_offset(q, addr, 8u), 8u);
    }
    else if (goes_on)
    {
        const EqTerm values[5] = { eq_leaving(run, s, addr), des_lo, des_hi, exp_lo, exp_hi };
        const EqHappening h = { .name = "atomic compare and exchange 16", .sig = &five, .values = values, .callee = eq_name_address(run, "atomic compare and exchange 16") };
        eq_touch(run, s, values[0], 16u, true);
        goes_on = eq_do_event(run, s, &h) != NULL;
        old_lo = eq_word(q, 64u, EQ_W_RESULT, s->version, EQ_RAX, 0u);
        old_hi = eq_word(q, 64u, EQ_W_RESULT, s->version, EQ_RDX, 0u);
    }
    if (goes_on)
    {
        const EqBit same = eq_and(q, eq_test(q, EQ_IS_EQUAL, exp_lo, old_lo), eq_test(q, EQ_IS_EQUAL, exp_hi, old_hi));
        if (own)
        {
            eq_write_memory(run, s, addr, eq_choose(q, same, des_lo, old_lo));
            eq_write_memory(run, s, eq_offset(q, addr, 8u), eq_choose(q, same, des_hi, old_hi));
        }
        s->r[EQ_RAX] = eq_choose(q, same, exp_lo, old_lo);
        s->r[EQ_RDX] = eq_choose(q, same, exp_hi, old_hi);
        const EqBit bits[5] = { BUSTER_EQ_FALSE, BUSTER_EQ_FALSE, same, BUSTER_EQ_FALSE, BUSTER_EQ_FALSE };
        eq_set_bits(s, EQ_F_ZERO, bits);
        s->at += 1u;
    }
}

// An operation that other threads see as one step. An exchange is a store with a fence, as some compilers write a store. Of the
// others the address and the operands count, and what was there before is an unknown that both codes get.
static void eq_do_atomic(EqRun* run, EqState* s, const EqInsn* in)
{
    static const EqSignature three = { .arg_count = 3u };
    Eq* const q = &run->q;
    const uint32_t width = in->width;
    const EqOperand* const place = in->v[0].kind == 'm' ? &in->v[0] : &in->v[1];
    const EqOperand* const other = in->v[0].kind == 'm' ? &in->v[1] : &in->v[0];
    const bool alone = in->count == 1u;
    const bool exchange = in->op == EQ_X_XCHG;
    const bool adds = in->op == EQ_X_ADD || in->op == EQ_X_SUB || in->op == EQ_X_INC || in->op == EQ_X_DEC || in->op == EQ_X_XADD;
    const bool minus = in->op == EQ_X_SUB || in->op == EQ_X_DEC;
    const char* const name = exchange ? "atomic exchange" : adds ? "atomic add" : in->op == EQ_X_AND ? "atomic and" : in->op == EQ_X_OR ? "atomic or" : in->op == EQ_X_XOR ? "atomic xor" : in->op == EQ_X_CMPXCHG ? BUSTER_EQ_CAS : NULL;
    if (name == NULL)
    {
        eq_undecided(s, "an atomic operation of another kind");
    }
    else
    {
        const EqTerm addr = eq_operand_address(run, s, in, place);
        const EqTerm v = alone ? eq_const(q, 1u, width) : eq_value(run, s, in, other, width);
        const EqTerm expected = in->op == EQ_X_CMPXCHG ? eq_ext(q, s->r[EQ_RAX], 0u, width) : eq_const(q, 0u, width);
        const EqTerm added = minus ? eq_sub(q, eq_const(q, 0u, width), v) : v;
        const bool own = eq_is_frame_term(q, addr) && eq_is_private(run, s, eq_at(q, addr)->imm);
        EqTerm old = 0u;
        bool goes_on = true;
        if (own)
        {
            old = eq_read_memory(run, s, addr, width / 8u); // nobody else can see it
            if (exchange)
            {
                // It is a fence for everything else all the same.
                eq_write_memory(run, s, addr, v);
                goes_on = eq_do_fence(run, s);
            }
        }
        else if (exchange)
        {
            eq_write_memory(run, s, addr, v);
            goes_on = eq_do_fence(run, s);
            old = eq_event_result(run, s, width);
        }
        else
        {
            const EqTerm values[3] = { eq_leaving(run, s, addr), added, expected };
            const EqHappening h = { .name = name, .sig = &three, .values = values, .callee = eq_name_address(run, name) };
            eq_touch(run, s, values[0], width / 8u, true);
            if (in->op == EQ_X_CMPXCHG)
            {
                eq_try_again(run, s, values[0], expected);
            }
            goes_on = eq_do_event(run, s, &h) != NULL;
            old = eq_event_result(run, s, width);
        }
        if (goes_on)
        {
            const uint8_t logic = in->op == EQ_X_AND ? EQ_AND : in->op == EQ_X_OR ? EQ_OR : EQ_XOR;
            const EqBit same = in->op == EQ_X_CMPXCHG ? eq_test(q, EQ_IS_EQUAL, expected, old) : BUSTER_EQ_FALSE;
            const EqTerm r = exchange ? v : adds ? eq_add(q, old, added) : in->op == EQ_X_CMPXCHG ? eq_choose(q, same, v, old) : eq_logic(q, logic, old, v);
            if (own)
            {
                eq_write_memory(run, s, addr, r);
            }
            if (in->op == EQ_X_CMPXCHG)
            {
                const EqTerm before = s->r[EQ_RAX];
                eq_set_register(q, s, EQ_RAX, old);
                s->r[EQ_RAX] = eq_choose(q, same, before, s->r[EQ_RAX]);
                eq_set_flags(s, EQ_FL_SUB, expected, old, eq_sub(q, expected, old), false);
            }
            else if (!exchange)
            {
                eq_set_flags(s, minus ? EQ_FL_SUB : adds ? EQ_FL_ADD : EQ_FL_LOGIC, old, v, r, in->op == EQ_X_INC || in->op == EQ_X_DEC);
            }
            if (exchange || in->op == EQ_X_XADD)
            {
                eq_put(run, s, in, other, old);
            }
            s->at += 1u;
        }
    }
}

// The name of the function that the address T is that of, or NULL if it isn't known to be one.
static const char* eq_function_of(const EqRun* run, EqTerm t)
{
    const uint64_t c = eq_at(&run->q, t)->imm;
    const uint64_t thing = (c - BUSTER_EQ_THINGS) >> BUSTER_EQ_THING_SHIFT;
    const bool named = eq_is_const(&run->q, t) && c >= BUSTER_EQ_THINGS && thing < run->thing_count && run->things[thing].kind == 'n' && eq_thing_address((uint32_t)thing) == c;
    const char* const key = named ? run->things[thing].key : NULL;
    return named && key[run->things[thing].length] == '\0' && eq_find_function(run->facts, key, run->things[thing].length) != NULL ? key : NULL;
}

// Clang's code has loaded this byte as a _Bool (eq_mark_bools).
static void eq_learn_bool(EqRun* run, EqState* s)
{
    Eq* const q = &run->q;
    const EqBit is = eq_test(q, EQ_IS_BELOW, eq_ext(q, s->r[EQ_RDI], 0u, 8u), eq_const(q, 2u, 8u));
    s->end = eq_known(&s->path, is) == 0u ? EQ_IS_UNDEFINED : s->end;
    eq_learn(q, &s->path, is);
    s->at += 1u;
}

static void eq_do_call(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = &run->q;
    const EqObject* const ob = run->object[s->side];
    const bool indirect = eq_is_indirect(in);
    const EqTerm pointer = indirect ? eq_leaving(run, s, eq_value(run, s, in, &in->v[0], 64u)) : 0u;
    const char* const pointed = indirect ? eq_function_of(run, pointer) : NULL;
    const char* const name = indirect ? (pointed != NULL ? pointed : "*") : eq_callee(ob, in);
    const uint32_t f = name != NULL ? eq_function_by_name(ob, name) : UINT32_MAX;
    const EqTerm rsp = s->r[EQ_RSP];
    // Where clang kept a static function of a kernel, it may have given it a convention of its own, so there is nothing to compare at the call.
    const bool own = run->pair && f != UINT32_MAX && ob->functions[f].local;
    if (name == NULL)
    {
        eq_undecided(s, "a call of something without a name");
    }
    else if (s->side == 0u && strcmp(name, BUSTER_EQ_IS_BOOL) == 0)
    {
        eq_learn_bool(run, s);
    }
    else if (!eq_is_frame_term(q, rsp))
    {
        eq_undecided(s, eq_is_const(q, rsp) ? "a large frame" : "a frame of variable size");
    }
    else if (s->side == 1u && (eq_at(q, rsp)->imm & 15u) != 0u && eq_stands(run, s, BUSTER_EQ_TRUE))
    {
        eq_differ(run, "the stack isn't aligned to 16 bytes at the call of %s", name);
    }
    else if (own && s->nest == BUSTER_EQ_NEST)
    {
        eq_undecided(s, "a static function that is called too deep");
    }
    else if (f != UINT32_MAX && (own || eq_is_inlined(run, name)) && s->nest < BUSTER_EQ_NEST)
    {
        s->calls[s->nest] = (EqCall){ .function = s->function, .at = s->at + 1u, .rsp = eq_at(q, rsp)->imm };
        eq_note_act(run, s, 'f', 0u, 0u, 0u);
        s->caller = s->acts;
        s->full = BUSTER_EQ_NOWHERE;
        s->nest += 1u;
        s->slots_from[s->nest] = 0u;
        s->r[EQ_RSP] = eq_offset(q, rsp, 0u - (uint64_t)8u);
        eq_write_memory(run, s, s->r[EQ_RSP], eq_word(q, 64u, EQ_W_RETURN, s->nest, 1u, 0u));
        s->function = f;
        s->at = 0u;
        eq_clear_flags(s);
    }
    else if (eq_known_library_call(run, s, name) || eq_arithmetic_call(run, s, name))
    {
        s->at += 1u;
    }
    else
    {
        const EqIrFunction* const fn = eq_find_function(run->facts, name, (uint32_t)strlen(name));
        const EqSignature* const sig = s->side == 0u ? eq_call_signature(run, s->function, in, indirect ? "*" : name) : NULL;
        const EqHappening h = { .name = name, .sig = sig, .callee = indirect ? pointer : eq_name_address(run, name), .never = (sig != NULL && sig->noreturn) || (fn != NULL && fn->noreturn) };
        if (s->side == 0u && (sig == NULL || sig->problem != NULL))
        {
            eq_undecided(s, sig == NULL ? "a run-time function that isn't modelled" : sig->problem);
        }
        else
        {
            const EqTerm to = s->r[EQ_RDI];
            const EqEvent* const e = eq_do_event(run, s, &h);
            if (e != NULL && s->side == 1u && e->sig->align != 0u && (eq_at(q, rsp)->imm & (e->sig->align - 1u)) != 0u && eq_stands(run, s, BUSTER_EQ_TRUE))
            {
                eq_differ(run, "the stack isn't aligned to %u bytes at the call of %s", e->sig->align, name);
            }
            if (e != NULL)
            {
                const bool returned = e->sig->returns_address;
                eq_undecided(s, returned && (e->sig->returned == 0u || e->sig->returned > BUSTER_EQ_COPY_BYTES) ? "a large structure returned" : NULL);
                eq_after_call(run, s, e->sig, s->version);
                if (returned && s->undecided == NULL)
                {
                    eq_after_return(run, s, to, e->sig->returned);
                }
                s->at += 1u;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Paths
// ---------------------------------------------------------------------------

static void eq_do_return(EqRun* run, EqState* s)
{
    Eq* const q = &run->q;
    const uint64_t wanted = eq_entry_of(run, s, s->nest);
    if (!eq_is_value(q, s->r[EQ_RSP], wanted))
    {
        if (eq_stands(run, s, BUSTER_EQ_TRUE))
        {
            eq_differ(run, "the stack pointer at a return");
        }
    }
    else if (s->nest == 0u)
    {
        s->end = EQ_RETURNS;
    }
    else
    {
        const EqCall* const c = &s->calls[s->nest - 1u];
        const EqAct* const call = run->open ? &run->acts[s->caller] : NULL;
        s->full = call != NULL ? call->full : s->full;
        s->moment = call != NULL ? call->moment : s->moment;
        s->caller = call != NULL ? call->caller : s->caller;
        for (uint32_t i = 0u; i < s->local_count; i += 1u)
        {
            // Its frame is gone and the locals in it, and its arguments, which are above it.
            EqLocal* const l = &s->locals[i];
            const bool ends = !l->gone && (l->hi <= c->rsp || (l->argument && l->nest == s->nest && l->lo >= c->rsp));
            l->until = ends ? s->version : l->until;
            l->gone = l->gone || ends;
        }
        q->over = s->side == 0u ? eq_gone_locals(s) : 0u;
        s->nest -= 1u;
        s->r[EQ_RSP] = eq_const(q, c->rsp, 64u);
        s->function = c->function;
        s->at = c->at;
        const uint32_t top = (uint32_t)(c->rsp - BUSTER_EQ_LOWEST);
        memset(&s->frame[s->low], 0, s->low < top ? (top - s->low) * sizeof(s->frame[0]) : 0u);
        s->low = s->low < top ? top : s->low;
        eq_clear_flags(s);
    }
}

// Whether the instruction AT is one of the traps in clang's code, or a jump to one. Our code has none.
static bool eq_is_trap(const EqRun* run, const EqState* s, uint32_t at)
{
    const EqObject* const ob = run->object[s->side];
    const EqFunction* const f = &ob->functions[s->function];
    const EqInsn* in = at < f->count ? &ob->insns[f->first + at] : NULL;
    in = in != NULL && in->op == EQ_X_JMP && in->target < f->count ? &ob->insns[f->first + in->target] : in;
    return s->side == 0u && in != NULL && in->op == EQ_X_UD1;
}

// Counts that the path has come to a branch that can go both ways, one of them to a trap if TRAP. Returns whether it may go on.
static bool eq_count_fork(EqRun* run, EqState* s, bool trap)
{
    uint32_t i = 0u;
    while (i < s->fork_count && !(s->forks[i].function == s->function && s->forks[i].at == s->at))
    {
        i += 1u;
    }
    if (i == s->fork_count && i < BUSTER_EQ_FORKS)
    {
        s->forks[i] = (EqFork){ .function = s->function, .at = s->at };
        s->fork_count += 1u;
    }
    // After so many turns of a loop, its condition was asked once more. A way to a trap isn't one out of the loop.
    // The second version of a kernel may have a loop where the first has an instruction.
    const bool cuts = s->side == 0u || run->pair;
    const uint32_t most = !cuts ? BUSTER_EQ_OUR_FORKS : trap ? BUSTER_EQ_TRAP_TURNS : run->turns + 1u;
    const bool room = i < BUSTER_EQ_FORKS;
    s->forks[room ? i : 0u].times += 1u;
    const bool on = room && s->forks[i].times <= most;
    run->too_long = run->too_long || (!room && cuts);
    run->fixed = run->fixed || (!on && cuts && s->decided >= run->turns);
    return on;
}

// Ends a path that has gone on for too long: clang's is cut there.
static void eq_end_long(EqRun* run, EqState* s, const char* why)
{
    if (s->side == 0u || run->pair)
    {
        s->end = EQ_IS_CUT;
        run->too_long = true;
    }
    else
    {
        eq_undecided(s, why);
    }
}

// Has a path of its own for C that goes on at AT and knows that TERM, if it isn't 0, is VALUE.
static void eq_add_choice(EqRun* run, EqWalk* w, EqState* s, EqBit c, uint32_t at, EqTerm term, EqTerm value)
{
    if (w->count == BUSTER_EQ_WAITING)
    {
        eq_undecided(s, "many paths");
    }
    else
    {
        EqState* const other = &w->waiting[w->count];
        EqPath* const path = &other->path;
        w->count += 1u;
        eq_copy_state(other, s);
        eq_go_to(other, at);
        eq_learn(&run->q, path, c);
        if (term != 0u && path->fixed_count < BUSTER_EQ_FIXED)
        {
            path->fixed[path->fixed_count] = (EqFixed){ .term = term, .value = value };
            path->fixed_count += 1u;
        }
    }
}

// The instruction of S's function that the code address C is at, as a place in it, or UINT32_MAX.
static uint32_t eq_place_of_code(const EqRun* run, const EqState* s, uint64_t c)
{
    const EqObject* const ob = run->object[s->side];
    const EqFunction* const f = &ob->functions[s->function];
    const uint64_t thing = (c - BUSTER_EQ_THINGS) >> BUSTER_EQ_THING_SHIFT;
    uint32_t insn = eq_label_of(run, s->side, c);
    if (insn == UINT32_MAX && c >= BUSTER_EQ_THINGS && thing < run->thing_count && run->things[thing].section[s->side] == ob->o.text_section && ob->o.text_section != 0u)
    {
        insn = eq_insn_at(ob, run->things[thing].at[s->side] + (c & ((UINT64_C(1) << BUSTER_EQ_THING_SHIFT) - 1u)));
    }
    return insn != UINT32_MAX && insn - f->first < f->count ? insn - f->first : UINT32_MAX;
}

// A jump through a register or memory: to a known place, or to each of the function's labels that the address may be.
static void eq_do_computed_jump(EqRun* run, EqWalk* w, EqState* s, const EqInsn* in)
{
    Eq* const q = &run->q;
    const EqObject* const ob = run->object[s->side];
    const EqFunction* const f = &ob->functions[s->function];
    const EqTerm to = eq_fixed(s, eq_value(run, s, in, &in->v[0], 64u));
    if (eq_is_const(q, to))
    {
        const uint32_t at = eq_place_of_code(run, s, eq_at(q, to)->imm);
        if (at == UINT32_MAX)
        {
            eq_undecided(s, "a jump to something that isn't a label of the function");
        }
        eq_go_to(s, at);
    }
    else if (!eq_count_fork(run, s, false))
    {
        s->end = s->side == 0u ? EQ_IS_CUT : s->end;
        if (s->side == 1u && eq_stands(run, s, BUSTER_EQ_TRUE))
        {
            eq_undecided(s, "a loop that ours goes round more often");
        }
    }
    else
    {
        EqBit rest = BUSTER_EQ_TRUE;
        uint32_t labels = 0u;
        for (uint32_t i = 0u; i < ob->label_count && s->undecided == NULL && q->stop == EQ_GO_ON; i += 1u)
        {
            const uint32_t at = ob->labels[i] - f->first;
            if (at < f->count)
            {
                const EqTerm label = eq_const(q, eq_label_address(run, s->side, ob->labels[i]), 64u);
                const EqBit c = eq_test(q, EQ_IS_EQUAL, to, label);
                labels += 1u;
                rest = eq_and(q, rest, eq_not(c));
                if (eq_known(&s->path, c) != 0u && eq_can_hold(q, &s->path, NULL, c, 0u, 0u) != EQ_CAN_NOT)
                {
                    eq_add_choice(run, w, s, c, at, to, label);
                }
            }
        }
        // With jump tables off, clang's sole indirect jump can use the sole indirectbr's list if nothing else could
        // have emitted that jump. This matters for a mutable table, whose contents are unknown. Otherwise the address
        // on this path must itself rule out every other destination, on either side.
        const EqIrFunction* const fn = s->side == 0u && f->indirect_jumps == 1u && labels != 0u ? eq_facts_of(run, s->function) : NULL;
        const bool local = fn != NULL && fn->jump_sites == 1u && fn->labels == labels;
        if (!local && eq_stands(run, s, rest))
        {
            eq_undecided(s, "an indirect jump may leave the function or reach an unknown label");
        }
        else if (s->undecided == NULL && q->stop == EQ_GO_ON)
        {
            s->end = EQ_IS_UNDEFINED; // only the paths queued for the labels remain
        }
    }
}

// The jump table that IN loads from: it comes after the jump that is two instructions on (wf_obj_find_tables).
static const WfObjTable* eq_jump_table(const EqObject* ob, const EqFunction* f, const EqInsn* in)
{
    const bool may = in->op == EQ_X_MOVSX && in->from == 32u && in + 2 < &ob->insns[f->first + f->count] && in[2].op == EQ_X_JMP && in[2].count == 1u;
    return may ? wf_obj_table_at(&ob->o, in[2].addr + in[2].size) : NULL;
}

// How many entries the constant thing T of side SIDE has if it is a table with labels of the function F, or 0.
static uint32_t eq_label_entries(const EqRun* run, uint32_t side, const EqFunction* f, uint32_t thing)
{
    const EqObject* const ob = run->object[side];
    const EqThing* const t = &run->things[thing];
    uint32_t entries = 0u;
    if (t->section[side] != 0u && t->section[side] != ob->o.text_section)
    {
        const uint32_t r = eq_rel_at(ob, t->section[side], t->at[side]);
        const EqRel* const rel = &ob->rels[r];
        const bool label = r < ob->rel_count && rel->section == t->section[side] && rel->offset < t->at[side] + (t->bytes != 0u ? t->bytes : 8u) && rel->cover == 0u && rel->into == ob->o.text_section && (uint64_t)rel->at > f->start && (uint64_t)rel->at < f->end;
        entries = label ? (uint32_t)(t->bytes / 8u) : 0u;
        // One without a size goes on as far as it has labels.
        while (label && t->bytes == 0u && r + entries < ob->rel_count && rel[entries].section == rel->section && rel[entries].offset == rel->offset + 8u * entries && entries < BUSTER_EQ_ENTRIES)
        {
            entries += 1u;
        }
    }
    return entries;
}

// If IN loads from a table of labels or from a jump table by an unknown index, or compares an entry in memory: a path for each entry,
// where the index is known. They come to this instruction again.
static bool eq_choose_entry(EqRun* run, EqWalk* w, EqState* s, const EqInsn* in)
{
    Eq* const q = &run->q;
    const EqObject* const ob = run->object[s->side];
    const bool compares = in->op == EQ_X_CMP && in->count == 2u && in->width == 64u;
    const EqOperand* const o = compares && in->v[1].kind == 'm' ? &in->v[1] : &in->v[0];
    const bool loads = (in->op == EQ_X_MOV || in->op == EQ_X_MOVSX || in->op == EQ_X_JMP || compares) && in->count != 0u && o->kind == 'm' && !o->fs && o->base != BUSTER_EQ_RIP;
    const bool based = loads && o->base < BUSTER_EQ_NO_REG;
    const bool indexed = loads && o->index < BUSTER_EQ_NO_REG;
    const EqTerm base = based ? s->r[o->base] : 0u;
    const EqTerm index = indexed ? s->r[o->index] : 0u;
    const bool by_index = indexed && !eq_is_const(q, index) && (!based || eq_is_const(q, base));
    const bool by_base = !indexed && based && !eq_is_const(q, base) && eq_at(q, base)->op == EQ_LIN && eq_is_const(q, eq_at(q, base)->b);
    bool chosen = false;
    if (by_index || by_base)
    {
        // The address is the UNKNOWN register, times BYTES if it is an index, and a constant.
        const uint8_t reg = by_index ? o->index : o->base;
        const EqTerm unknown = by_index ? index : base;
        const uint64_t times = by_index ? UINT64_C(1) << o->scale : eq_at(q, base)->imm;
        const uint64_t linked = o->rel != 0u ? eq_link(run, s, ob->rels[o->rel - 1u].cover, ob->rels[o->rel - 1u].into, ob->rels[o->rel - 1u].at) : (uint64_t)o->value;
        const uint64_t constant = linked + (by_index && based ? eq_at(q, base)->imm : 0u);
        const uint64_t inside = constant + (by_index ? 0u : eq_at(q, eq_at(q, base)->b)->imm);
        const uint64_t thing = (inside - BUSTER_EQ_THINGS) >> BUSTER_EQ_THING_SHIFT;
        const uint32_t bytes = in->op == EQ_X_MOVSX ? in->from / 8u : 8u;
        const EqFunction* const f = &ob->functions[s->function];
        const WfObjTable* const jumps = s->side == 1u && times == 4u ? eq_jump_table(ob, f, in) : NULL;
        const bool labels = jumps == NULL && bytes == 8u && times == 8u && inside >= BUSTER_EQ_THINGS && thing < run->thing_count;
        const uint32_t entries = jumps != NULL ? jumps->entries : labels ? eq_label_entries(run, s->side, f, (uint32_t)thing) : 0u;
        const uint64_t start = jumps != NULL ? eq_link_code(run, s, jumps->start) : eq_thing_address((uint32_t)thing);
        const EqTerm fixed = eq_fixed(s, unknown);
        if (entries != 0u && eq_is_const(q, fixed))
        {
            s->r[reg] = fixed;
        }
        else if (entries > BUSTER_EQ_ENTRIES)
        {
            eq_undecided(s, "a large table of labels");
        }
        else if (entries != 0u)
        {
            EqBit rest = BUSTER_EQ_TRUE;
            chosen = true;
            for (uint32_t i = 0u; i < entries && s->undecided == NULL && q->stop == EQ_GO_ON; i += 1u)
            {
                const uint64_t to = start + (uint64_t)i * bytes - constant;
                const EqTerm value = eq_const(q, by_index ? (uint64_t)((int64_t)to / (int64_t)bytes) : to, 64u);
                const EqBit c = eq_test(q, EQ_IS_EQUAL, unknown, value);
                rest = eq_and(q, rest, eq_not(c));
                if (eq_known(&s->path, c) != 0u && eq_meet(q, &s->path, c, BUSTER_EQ_BRANCH_STEPS, NULL) != BUSTER_EQ_FALSE)
                {
                    eq_add_choice(run, w, s, c, s->at, unknown, value);
                }
            }
            // Beyond the table clang's code is undefined, and ours must not get there.
            if (s->side == 1u && s->undecided == NULL && eq_stands(run, s, rest))
            {
                eq_differ(run, "a jump table is read beyond its end");
            }
            s->end = EQ_IS_UNDEFINED; // the paths that wait go on
        }
    }
    return chosen;
}

// If IN calls through a register that has one of two known addresses: a path for each. They come to this instruction again.
static bool eq_choose_callee(EqRun* run, EqWalk* w, EqState* s, const EqInsn* in)
{
    Eq* const q = &run->q;
    const bool may = eq_is_indirect(in) && in->v[0].kind == 'r';
    const EqTermNode n = *eq_at(q, may ? s->r[in->v[0].reg] : 0u);
    const bool two = may && n.op == EQ_ITE && eq_is_const(q, n.a) && eq_is_const(q, n.b);
    for (uint32_t i = 0u; i < 2u && two && s->undecided == NULL; i += 1u)
    {
        const EqBit c = i == 0u ? n.c : eq_not(n.c);
        if (eq_known(&s->path, c) != 0u && eq_meet(q, &s->path, c, BUSTER_EQ_BRANCH_STEPS, NULL) != BUSTER_EQ_FALSE)
        {
            const uint32_t next = w->count;
            eq_add_choice(run, w, s, c, s->at, 0u, 0u);
            if (w->count != next)
            {
                w->waiting[next].r[in->v[0].reg] = i == 0u ? n.a : n.b;
            }
        }
    }
    s->end = two ? EQ_IS_UNDEFINED : s->end; // the paths that wait go on
    return two;
}

static void eq_do_branch(EqRun* run, EqWalk* w, EqState* s, const EqInsn* in)
{
    Eq* const q = &run->q;
    if (in->target == UINT32_MAX && in->op == EQ_X_JMP && in->count == 1u)
    {
        eq_do_computed_jump(run, w, s, in);
    }
    else if (in->target == UINT32_MAX)
    {
        eq_undecided(s, "a jump out of the function");
    }
    else if (in->op == EQ_X_JMP)
    {
        eq_go_to(s, in->target);
    }
    else
    {
        const EqBit c = eq_condition_bit(run, s, in->cc);
        const uint32_t known = eq_known(&s->path, c);
        const bool trap = eq_is_trap(run, s, in->target) || eq_is_trap(run, s, s->at + 1u);
        s->decided += !trap && (c == BUSTER_EQ_TRUE || c == BUSTER_EQ_FALSE) ? 1u : 0u;
        const bool yes = known == 1u || (known == 2u && eq_meet(q, &s->path, c, BUSTER_EQ_BRANCH_STEPS, NULL) != BUSTER_EQ_FALSE);
        const bool no = known == 0u || (known == 2u && eq_meet(q, &s->path, eq_not(c), BUSTER_EQ_BRANCH_STEPS, NULL) != BUSTER_EQ_FALSE);
        if (yes && no)
        {
            if (!eq_count_fork(run, s, trap))
            {
                s->end = s->side == 0u || run->pair ? EQ_IS_CUT : s->end;
                if (s->side == 1u && !run->pair && eq_stands(run, s, BUSTER_EQ_TRUE))
                {
                    eq_undecided(s, "a loop that ours goes round more often");
                }
            }
            else if (w->count == BUSTER_EQ_WAITING)
            {
                eq_undecided(s, "many paths");
            }
            else
            {
                EqState* const other = &w->waiting[w->count];
                w->count += 1u;
                eq_copy_state(other, s);
                other->at = in->target;
                eq_learn(q, &other->path, c);
                eq_learn(q, &s->path, eq_not(c));
                s->at += 1u;
            }
        }
        else
        {
            // Neither way: the path itself is impossible, which only the facts together show.
            s->end = !yes && !no ? EQ_IS_UNDEFINED : s->end;
            eq_go_to(s, yes ? in->target : s->at + 1u);
        }
    }
}

// One instruction.
static void eq_advance(EqRun* run, EqWalk* w, EqState* s)
{
    const EqObject* const ob = run->object[s->side];
    const EqFunction* const f = &ob->functions[s->function];
    const EqInsn* const in = &ob->insns[f->first + (s->at < f->count ? s->at : 0u)];
    s->steps += 1u;
    if (s->at >= f->count)
    {
        eq_undecided(s, "code that runs past the function's end");
    }
    else if (s->steps > BUSTER_EQ_STEPS)
    {
        eq_end_long(run, s, "a long path");
    }
    else if (in->op == EQ_X_CMPXCHG16B)
    {
        eq_do_cmpxchg16b(run, s, in);
    }
    else if (in->lock || (in->op == EQ_X_XCHG && (in->v[0].kind == 'm' || in->v[1].kind == 'm')))
    {
        eq_do_atomic(run, s, in);
    }
    else if (!eq_choose_entry(run, w, s, in))
    {
        switch (in->op)
        {
            case EQ_X_J:
            case EQ_X_JMP: eq_do_branch(run, w, s, in); break;
            case EQ_X_CALL:
                if (!eq_choose_callee(run, w, s, in))
                {
                    eq_do_call(run, s, in);
                }
                break;
            case EQ_X_SYSCALL: eq_do_syscall(run, s, in); break;
            case EQ_X_CPUID: eq_do_cpuid(run, s); break;
            case EQ_X_XGETBV: eq_do_xgetbv(run, s); break;
            case EQ_X_FENCE: s->at += eq_do_fence(run, s) ? 1u : 0u; break;
            case EQ_X_RET: eq_do_return(run, s); break;
            // clang's sanitizers trap with ud1. Its ud2 is where the IR says that nothing comes, but for a __builtin_trap.
            case EQ_X_UD1: s->end = s->side == 0u ? EQ_IS_UNDEFINED : EQ_TRAPS; break;
            case EQ_X_UD2: s->end = s->side == 0u && !run->facts->traps ? EQ_IS_UNDEFINED : EQ_TRAPS; break;
            case EQ_X_HLT: s->end = EQ_TRAPS; break;
            default:
                eq_exact_forms(run, s, in);
                if (!eq_is_inverse_product(run, s, in))
                {
                    eq_step(run, s, in);
                }
                if (eq_is_const(&run->q, s->r[EQ_RSP]) && !eq_is_frame_term(&run->q, s->r[EQ_RSP]))
                {
                    eq_undecided(s, "a large frame");
                }
                s->at += 1u;
                break;
        }
    }
}

static bool eq_goes_on(const EqRun* run, const EqState* s)
{
    return run->q.stop == EQ_GO_ON && !run->differs && s->undecided == NULL;
}

// Notes that clang's path S is at an instruction.
static void eq_note_step(EqRun* run, EqState* s)
{
    const uint32_t insn = eq_insn_of(run, s);
    WfCorpusVec* const all = &run->spans[s->side];
    EqSpan* const spans = (EqSpan*)all->data;
    if (run->span_open && s->span != 0u && spans[s->span - 1u].end == insn)
    {
        spans[s->span - 1u].end += 1u;
    }
    else
    {
        EqSpan* const next = (EqSpan*)wf_corpus_vec_add(all, 1u, sizeof(EqSpan));
        if (next == NULL)
        {
            fprintf(stderr, "wf_equiv: out of memory\n");
            exit(2);
        }
        *next = (EqSpan){ .before = s->span, .first = insn, .end = insn + 1u };
        s->span = (uint32_t)all->count;
        run->span_open = true;
    }
}

// Follows the next path that waits to its end, which is in W->now. False when there is none, or when the comparison is over.
static bool eq_walk_on(EqRun* run, EqWalk* w)
{
    const bool any = w->count != 0u && w->paths < BUSTER_EQ_PATHS && w->paths < run->limit / BUSTER_EQ_STEPS_PER_PATH;
    if (any)
    {
        w->count -= 1u;
        w->paths += 1u;
        eq_copy_state(&w->now, &w->waiting[w->count]);
        run->q.side = (uint8_t)(w->now.side + 1u);
        run->q.over = w->now.side == 0u ? eq_gone_locals(&w->now) : 0u;
        run->event_count = w->now.side == 0u ? w->now.events + 1u : run->event_count; // the others are of paths that are over
        run->span_open = false;
        while (w->now.end == EQ_RUNNING && eq_goes_on(run, &w->now))
        {
            const uint32_t waiting = w->count;
            const uint32_t calls = w->now.version;
            if (w->now.side == 0u || run->pair)
            {
                eq_note_step(run, &w->now);
            }
            eq_advance(run, w, &w->now);
            run->span_open = run->span_open && w->count == waiting && w->now.version == calls;
            w->now.called = w->now.version != calls ? w->now.span : w->now.called;
        }
    }
    else if (w->count != 0u)
    {
        eq_undecided(&w->now, "many paths");
    }
    return any && eq_goes_on(run, &w->now);
}

// The narrow argument at P, whose low bits V has, as a caller from clang leaves it: extended to 32 bits. The ABI doesn't promise that, but
// clang's code relies on it, and both versions of a kernel are clang's.
static EqTerm eq_extended(Eq* q, const EqPlace* p, EqTerm v)
{
    const EqTerm low = eq_ext(q, v, 0u, p->truth ? 1u : p->width);
    return p->is_signed ? eq_sext(q, low, 32u) : eq_zext(q, low, 32u);
}

// The registers and the arguments in memory as a caller leaves them: the same unknowns for both sides where the ABI says so.
static void eq_enter(EqRun* run, EqWalk* w, uint32_t side, const EqSignature* sig, const EqPath* path)
{
    Eq* const q = &run->q;
    EqState* const s = &w->waiting[0];
    const uint8_t garbage = side == 0u ? BUSTER_EQ_CLANG_GARBAGE : BUSTER_EQ_OUR_GARBAGE;
    eq_clear_state(s);
    s->side = (uint8_t)side;
    s->function = run->function[side];
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        // rax holds the number of vector registers for a variadic function, and r10 and r11 nothing.
        const bool shared = i == EQ_RAX ? sig->variadic : i != 10u && i != 11u;
        s->r[i] = eq_word(q, 64u, EQ_W_REG, i, shared ? 0u : side + 1u, shared ? 0u : garbage);
        s->x[i][0] = eq_word(q, 64u, EQ_W_VREG, 2u * i, i < 8u ? 0u : side + 1u, i < 8u ? 0u : garbage);
        s->x[i][1] = eq_word(q, 64u, EQ_W_VREG, 2u * i + 1u, i < 8u ? 0u : side + 1u, i < 8u ? 0u : garbage);
    }
    s->r[EQ_RSP] = eq_const(q, run->entry, 64u);
    s->memory = eq_memory(q, 0u);
    s->fp_invalid = UINT32_MAX;
    for (uint32_t i = 0u; i < sig->arg_count; i += 1u)
    {
        const EqPlace* const p = &sig->args[i];
        const bool extended = run->pair && p->extends;
        if (p->kind == 'x' && p->lane >= 2u)
        {
            s->x[p->reg][p->lane] = eq_word(q, 64u, EQ_W_VREG, 32u + 8u * p->reg + p->lane, 0u, 0u);
        }
        if (extended && p->kind == 'r')
        {
            s->r[p->reg] = eq_cat(q, eq_ext(q, s->r[p->reg], 32u, 32u), eq_extended(q, p, s->r[p->reg]));
        }
        else if (extended && p->kind == 's')
        {
            const uint64_t at = run->entry + 8u + p->at;
            eq_frame_write(run, s, at, eq_extended(q, p, eq_frame_read(run, s, at, 4u)));
        }
        else if (p->truth && p->kind == 'r')
        {
            eq_set_register(q, s, p->reg, eq_zext(q, eq_ext(q, s->r[p->reg], 0u, 1u), 8u));
        }
        else if (p->truth && p->kind == 's')
        {
            const uint64_t at = run->entry + 8u + p->at;
            eq_frame_write(run, s, at, eq_zext(q, eq_ext(q, eq_frame_read(run, s, at, 1u), 0u, 1u), 8u));
        }
    }
    if (path != NULL)
    {
        s->moves = run->moves;
        memcpy(&s->path, path, offsetof(EqPath, facts) + path->count * sizeof(EqFact));
        s->exact_count = run->walk[0]->now.exact_count;
    }
    eq_clear_flags(s);
    s->events = UINT32_MAX;
    s->full = BUSTER_EQ_NOWHERE;
    w->count = 1u;
    w->paths = 0u;
    w->now.undecided = NULL;
}

// Compares the ends of two paths.
static void eq_compare_ends(EqRun* run, const EqSignature* sig)
{
    static const uint8_t kept[6] = { EQ_RBX, EQ_RBP, 12u, 13u, 14u, 15u };
    static const char* const kept_names[6] = { "%rbx", "%rbp", "%r12", "%r13", "%r14", "%r15" };
    EqState* const a = &run->walk[0]->now;
    EqState* const b = &run->walk[1]->now;
    run->suspects[0] = b->version < run->ref_event_count ? run->events[run->ref_events[b->version]].name : NULL;
    run->suspects[1] = NULL;
    const bool same = b->version == run->ref_event_count && a->end == b->end;
    if (!same && eq_stands(run, b, BUSTER_EQ_TRUE))
    {
        if (run->suspects[0] != NULL)
        {
            eq_differ(run, "it doesn't call %s", run->suspects[0]);
        }
        else
        {
            eq_differ(run, b->end == EQ_TRAPS ? "it traps" : a->end == EQ_TRAPS ? "it doesn't trap" : "it returns another way");
        }
    }
    if (same && run->pair)
    {
        eq_same_pages_touched(run, b);
    }
    else if (same)
    {
        eq_same_bytes_touched(run, b);
    }
    if (same && !run->differs && b->end == EQ_RETURNS)
    {
        // The results first, since they may give a local away. Keep checking later halves if an earlier half only
        // had an unshown difference (e.g. a 128-bit value that only differs in its high half).
        bool unsure_result = false;
        char unsure_why[sizeof(run->why)];
        for (uint32_t i = 0u; i < sig->result_count + (sig->returns_address ? 1u : 0u); i += 1u)
        {
            const EqPlace address = { .kind = 'r', .reg = EQ_RAX, .width = 64u };
            const EqPlace* const p = i < sig->result_count ? &sig->results[i] : &address;
            const EqTerm x = eq_place_value(run, a, p);
            const EqTerm y = eq_place_value(run, b, p);
            (void)eq_same_value(run, b, x, y, "the result", "");
            if (run->differs && run->unsure && !unsure_result && run->q.stop == EQ_GO_ON)
            {
                unsure_result = true;
                memcpy(unsure_why, run->why, sizeof(unsure_why));
                run->differs = false;
                run->unsure = false;
                run->q.unshown = false;
            }
        }
        if (!run->differs && unsure_result)
        {
            run->differs = true;
            run->unsure = true;
            run->q.unshown = true;
            memcpy(run->why, unsure_why, sizeof(run->why));
        }
        eq_same_memory(run, b, a->memory, b->memory, true, "memory at the end", "");
        for (uint32_t i = 0u; i < 6u; i += 1u)
        {
            (void)eq_same_value(run, b, a->r[kept[i]], b->r[kept[i]], kept_names[i], " at the return");
        }
    }
    else if (same && !run->differs && b->end == EQ_TRAPS)
    {
        eq_same_memory(run, b, a->memory, b->memory, true, "memory at the end", "");
    }
}

// ---------------------------------------------------------------------------
// One comparison
// ---------------------------------------------------------------------------

static uint32_t eq_count_calls(const EqObject* ob, uint32_t function, const char* name)
{
    const EqFunction* const f = &ob->functions[function];
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < f->count; i += 1u)
    {
        const EqInsn* const in = &ob->insns[f->first + i];
        const char* const other = in->op == EQ_X_CALL && !eq_is_indirect(in) ? eq_callee(ob, in) : NULL;
        count += other != NULL && strcmp(other, name) == 0 ? 1u : 0u;
    }
    return count;
}

// Whether our code calls NAME less often than FROM does in clang's: it has some call of it written out. Of a function that ours
// doesn't call either, the calls should be in ours.
static bool eq_calls_less(const EqRun* run, uint32_t from, const char* name)
{
    const EqObject* const a = run->object[0];
    const EqObject* const b = run->object[1];
    const char* const own = a->functions[from].name;
    const uint32_t same = from == run->function[0] ? run->function[1] : eq_function_by_name(b, own);
    const bool kept = from == run->function[0] || (same != UINT32_MAX && eq_count_calls(b, run->function[1], own) != 0u);
    return kept ? eq_count_calls(b, same, name) < eq_count_calls(a, from, name) : eq_count_calls(b, run->function[1], name) == 0u;
}

// Adds the functions of the unit that our code has written out, and those that they call in turn.
static void eq_find_inlined(EqRun* run)
{
    static uint32_t* asked; // for each function of clang's: the last scan in which it was looked at
    static uint32_t room;
    static uint32_t scan;
    const EqObject* const a = run->object[0];
    if (room < a->function_count)
    {
        free(asked);
        room = a->function_count;
        asked = (uint32_t*)calloc(room, sizeof(uint32_t));
        scan = 0u;
        if (asked == NULL)
        {
            fprintf(stderr, "wf_equiv: out of memory\n");
            exit(2);
        }
    }
    for (uint32_t k = 0u; k <= run->inlined_count; k += 1u)
    {
        scan += 1u;
        const uint32_t from = k == 0u ? run->function[0] : eq_function_by_name(a, run->inlined[k - 1u]);
        const EqFunction* const f = &a->functions[from != UINT32_MAX ? from : 0u];
        for (uint32_t i = 0u; from != UINT32_MAX && i < f->count && run->inlined_count < BUSTER_EQ_INLINED; i += 1u)
        {
            const EqInsn* const in = &a->insns[f->first + i];
            const char* const name = in->op == EQ_X_CALL && !eq_is_indirect(in) ? eq_callee(a, in) : NULL;
            const uint32_t callee = name != NULL ? eq_function_by_name(a, name) : UINT32_MAX;
            const bool first = callee != UINT32_MAX && asked[callee] != scan;
            asked[first ? callee : 0u] = first ? scan : asked[0];
            if (first && callee != run->function[0] && !eq_is_inlined(run, name) && eq_calls_less(run, from, name))
            {
                run->inlined[run->inlined_count] = name;
                run->inlined_count += 1u;
            }
        }
    }
}

// Whether our code has written out NAME somewhere, for clang's function or for one that is followed.
static bool eq_is_written_out(const EqRun* run, const char* name)
{
    const EqObject* const a = run->object[0];
    bool less = false;
    for (uint32_t k = 0u; k <= run->inlined_count && !less; k += 1u)
    {
        const uint32_t from = k == 0u ? run->function[0] : eq_function_by_name(a, run->inlined[k - 1u]);
        less = from != UINT32_MAX && eq_count_calls(a, from, name) != 0u && eq_calls_less(run, from, name);
    }
    return less;
}

// Has the functions run whose calls differ. Returns whether there are any that weren't and the list has room for. The run
// DOUBTS the difference if only one code has the call or ours has written one out, so that its next call may be another one than
// clang's. Where both codes have the call, following it only shows whether the difference matters to the function called.
static bool eq_inline_suspects(EqRun* run)
{
    const uint32_t before = run->inlined_count;
    const bool both = run->suspects[0] != NULL && run->suspects[1] != NULL && strcmp(run->suspects[0], run->suspects[1]) == 0;
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        const char* const name = eq_to_follow(run, run->suspects[i]);
        run->doubts = run->doubts || (name != NULL && (!both || eq_is_written_out(run, name)));
        if (name != NULL && run->inlined_count < BUSTER_EQ_INLINED)
        {
            run->inlined[run->inlined_count] = name;
            run->inlined_count += 1u;
        }
    }
    if (run->inlined_count != before)
    {
        eq_find_inlined(run);
    }
    return run->inlined_count != before;
}

// How much a comparison asks for.
enum EqStrictness
{
    EQ_STRICTLY,
    EQ_AS_C_ALLOWS,  // our code may read in another order that C leaves open. The next four are other guesses which reads are which
    EQ_IN_ORDER,
    EQ_ONE_READ,
    EQ_ONE_READ_IN_ORDER,
    EQ_LAST_FIRST, // as in a->b = a->c = d, which clang's code goes through from the end
    EQ_CALLS_APART,  // memory is as if calls changed nothing
    EQ_ALL_APART,    // and loads don't see stores that may be elsewhere
};

// Notes how far clang's path A was compared, or one of a kernel's second version: to its end, or to its last call if it is cut.
static void eq_note_compared(EqRun* run, const EqState* a)
{
    EqSpan* const spans = (EqSpan*)run->spans[a->side].data;
    const bool cut = a->end == EQ_IS_CUT;
    for (uint32_t i = cut ? a->called : a->span; i != 0u && !spans[i - 1u].compared; i = spans[i - 1u].before)
    {
        spans[i - 1u].compared = true;
    }
    for (uint32_t i = cut ? a->span : 0u; i != 0u && !spans[i - 1u].cut; i = spans[i - 1u].before)
    {
        spans[i - 1u].cut = true;
    }
    uint32_t* const at = cut ? (uint32_t*)wf_corpus_vec_add(&run->cuts[a->side], 1u, sizeof(uint32_t)) : NULL;
    if (at != NULL)
    {
        *at = a->nest == 0u ? a->at : a->calls[0].at;
    }
}

enum EqSeen
{
    EQ_SEEN_COMPARED = 1,
    EQ_SEEN_CUT = 2,
    EQ_SEEN_AFTER = 4, // a path that was cut could come there
};

// How many instructions of the function no path was compared on, though some that were cut went there or could have.
static uint32_t eq_count_missing(EqRun* run, uint32_t side)
{
    const EqObject* const ob = run->object[side];
    const EqFunction* const f = &ob->functions[run->function[side]];
    const EqSpan* const spans = (const EqSpan*)run->spans[side].data;
    WfCorpusVec* const cuts = &run->cuts[side];
    run->seen.count = 0u;
    uint8_t* const seen = (uint8_t*)wf_corpus_vec_add(&run->seen, f->count, sizeof(uint8_t));
    if (seen == NULL || cuts->failed)
    {
        fprintf(stderr, "wf_equiv: out of memory\n");
        exit(2);
    }
    memset(seen, 0, f->count);
    for (uint32_t i = 0u; i < run->spans[side].count; i += 1u)
    {
        for (uint32_t k = spans[i].first; k < spans[i].end && k - f->first < f->count; k += 1u)
        {
            seen[k - f->first] |= (uint8_t)((spans[i].compared ? EQ_SEEN_COMPARED : 0) | (spans[i].cut ? EQ_SEEN_CUT : 0));
        }
    }
    // What the paths that were cut could reach. CUTS is the list of places to go on from.
    while (cuts->count != 0u)
    {
        cuts->count -= 1u;
        const uint32_t at = ((const uint32_t*)cuts->data)[cuts->count];
        if (at < f->count && (seen[at] & EQ_SEEN_AFTER) == 0u)
        {
            const EqInsn* const in = &ob->insns[f->first + at];
            const bool computed = in->op == EQ_X_JMP && in->target == UINT32_MAX;
            const bool ends = in->op == EQ_X_JMP || in->op == EQ_X_RET || in->op == EQ_X_UD1 || in->op == EQ_X_UD2 || in->op == EQ_X_HLT;
            uint32_t* const next = (uint32_t*)wf_corpus_vec_add(cuts, 2u + (computed ? ob->label_count : 0u), sizeof(uint32_t));
            seen[at] |= EQ_SEEN_AFTER;
            if (next == NULL)
            {
                fprintf(stderr, "wf_equiv: out of memory\n");
                exit(2);
            }
            next[0] = ends ? UINT32_MAX : at + 1u;
            next[1] = in->target;
            for (uint32_t i = 0u; i < ob->label_count && computed; i += 1u)
            {
                next[2u + i] = ob->labels[i] - f->first;
            }
        }
    }
    uint32_t missing = 0u;
    for (uint32_t i = 0u; i < f->count; i += 1u)
    {
        const uint8_t op = ob->insns[f->first + i].op;
        const bool traps = op == EQ_X_UD1 || op == EQ_X_UD2;
        missing += (seen[i] & EQ_SEEN_COMPARED) == 0u && (seen[i] & (EQ_SEEN_CUT | EQ_SEEN_AFTER)) != 0u && !traps ? 1u : 0u;
    }
    return missing;
}

// Compares the functions FUNCTION[0] of clang's object and FUNCTION[1] of ours once. WHY has the reason of a verdict other
// than equality.
static enum EqVerdict eq_compare(EqRun* run, enum EqStrictness how, bool looks, uint64_t steps)
{
    Eq* const q = &run->q;
    enum EqVerdict verdict = EQ_UNDECIDED;
    const EqIrFunction* const fn = eq_facts_of(run, run->function[0]);
    const EqSignature* const sig = fn != NULL ? &((const EqSignature*)run->facts->signatures.data)[fn->signature] : NULL;
    const char* undecided = NULL;
    eq_reset(q, run->pair ? BUSTER_EQ_NODES : UINT32_C(1) << 21, steps);
    run->open = how >= EQ_AS_C_ALLOWS && how <= EQ_LAST_FIRST;
    run->last_first = how == EQ_LAST_FIRST;
    run->in_order = how == EQ_IN_ORDER || how == EQ_ONE_READ_IN_ORDER || how == EQ_LAST_FIRST;
    run->one_read = how == EQ_ONE_READ || how == EQ_ONE_READ_IN_ORDER;
    run->relaxed = how == EQ_CALLS_APART || how == EQ_ALL_APART;
    q->loose = how == EQ_ALL_APART;
    run->looks = looks;
    run->act_count = 1u;
    run->moments = 0u;
    run->thing_count = 0u;
    run->event_count = 0u;
    run->statics = 0u;
    run->pair_count = 0u;
    run->suspects[0] = NULL;
    run->suspects[1] = NULL;
    run->differs = false;
    run->unsure = false;
    run->moves = false;
    run->paired = false;
    run->full = false;
    run->cut = false;
    run->too_long = false;
    run->fixed = false;
    run->wide = false;
    run->full_second = !run->pair;
    for (uint32_t side = 0u; side < 2u; side += 1u)
    {
        run->spans[side].count = 0u;
        run->cuts[side].count = 0u;
    }
    run->why[0] = '\0';
    if (sig == NULL || sig->problem != NULL)
    {
        undecided = sig != NULL ? sig->problem : "clang's IR doesn't have it";
    }
    else
    {
        eq_enter(run, run->walk[0], 0u, sig, NULL);
        while (eq_walk_on(run, run->walk[0]))
        {
            const EqState* const a = &run->walk[0]->now;
            eq_note_compared(run, a);
            // Of a path that is cut, all up to its last call counts.
            const bool cut = a->end == EQ_IS_CUT;
            run->cut = run->cut || cut;
            if (a->end != EQ_IS_UNDEFINED && !looks && !(cut && a->version == 0u))
            {
                run->full = run->full || !cut;
                run->ref_event_count = a->version;
                uint32_t e = a->events;
                for (uint32_t i = a->version; i-- != 0u;)
                {
                    run->ref_events[i] = e;
                    e = run->events[e].before;
                }
                eq_line_up(run, a);
                eq_learn_elsewhere(run, a);
                eq_enter(run, run->walk[1], 1u, sig, &a->path);
                while (eq_walk_on(run, run->walk[1]))
                {
                    const uint8_t end = run->walk[1]->now.end;
                    if (end != EQ_IS_UNDEFINED && run->pair)
                    {
                        eq_note_compared(run, &run->walk[1]->now);
                        run->cut = run->cut || end == EQ_IS_CUT;
                        run->full_second = run->full_second || end != EQ_IS_CUT;
                    }
                    if (end != EQ_IS_UNDEFINED && end != EQ_IS_CUT)
                    {
                        eq_compare_ends(run, sig);
                    }
                }
                undecided = undecided == NULL ? run->walk[1]->now.undecided : undecided;
                if (undecided != NULL)
                {
                    eq_undecided(&run->walk[0]->now, undecided);
                    run->walk[0]->count = 0u;
                }
            }
        }
        undecided = undecided == NULL ? run->walk[0]->now.undecided : undecided;
    }
    run->agrees = q->stop == EQ_GO_ON && !run->differs && undecided == NULL;
    if (q->stop != EQ_GO_ON)
    {
        snprintf(run->why, sizeof(run->why), "%s", q->stop == EQ_STOP_STEPS ? "out of steps" : "out of space");
    }
    else if (run->differs && run->unsure)
    {
        snprintf(run->why, sizeof(run->why), q->unshown ? "a difference without an example" : "out of steps at a difference");
    }
    else if (run->differs)
    {
        verdict = EQ_DIFFERS;
    }
    else if (undecided != NULL)
    {
        snprintf(run->why, sizeof(run->why), "%s", undecided);
    }
    else if (run->full && run->full_second)
    {
        const uint32_t first = run->cut ? eq_count_missing(run, 0u) : 0u;
        const uint32_t side = first == 0u && run->cut && run->pair ? 1u : 0u; // whose instructions the reason counts
        const uint32_t missing = side == 1u ? eq_count_missing(run, 1u) : first;
        const bool fewer = run->cut && run->turns < run->most;
        const enum EqVerdict proof = !run->cut ? EQ_PROVED : fewer || run->too_long || missing != 0u ? EQ_PROVED_PART : EQ_PROVED_TURNS;
        verdict = run->wide ? EQ_WIDE : proof;
        if (proof == EQ_PROVED_TURNS && (run->wide || run->most != BUSTER_EQ_TURNS))
        {
            snprintf(run->why, sizeof(run->why), "for %u turns of each loop", run->most);
        }
        if (proof == EQ_PROVED_PART)
        {
            char part[80] = "";
            snprintf(part, sizeof(part), "without %u of %s %u instructions", missing, side == 1u ? "the second version's" : "its", run->object[side]->functions[run->function[side]].count);
            snprintf(run->why, sizeof(run->why), "for %u turn%s of each loop%s%s%s", run->turns, run->turns != 1u ? "s" : "", run->too_long ? ", without its longest paths" : "", missing != 0u ? ", " : "", missing != 0u ? part : "");
        }
    }
    else if (run->cut)
    {
        snprintf(run->why, sizeof(run->why), "no path returns within %u turn%s of a loop", run->turns, run->turns != 1u ? "s" : "");
    }
    else
    {
        verdict = EQ_UNDEFINED;
    }
    return verdict;
}

// Two versions of a kernel. The words that say which lane or entry something is, such as an index or a mask, have to come first in the
// order of the diagrams, and which ones these are only shows when the code runs. So it runs a few times, and each time those that were
// found before come first. A word is the same term in each run, as long as nothing before it changes.
#define BUSTER_EQ_PAIR_STEPS UINT64_C(120000000) // about ten seconds
#define BUSTER_EQ_LOOKS 8u
#define BUSTER_EQ_LOOK_STEPS UINT64_C(300000)

static uint32_t eq_keep_choosers(Eq* q)
{
    uint32_t more = 0u;
    for (uint32_t i = 0u; i < q->word_count && q->choose_count < BUSTER_EQ_WORDS; i += 1u)
    {
        if (q->word_chooses[i] != 0u && !eq_is_chooser(q, q->word_terms[i]))
        {
            q->chooses[q->choose_count] = q->word_terms[i];
            q->choose_count += 1u;
            more += 1u;
        }
    }
    return more;
}

static bool eq_is_proof(enum EqVerdict v)
{
    return v == EQ_PROVED || v == EQ_PROVED_TURNS || v == EQ_PROVED_PART || v == EQ_WIDE || v == EQ_UNDEFINED;
}

// The label that the relocation R of data leads to, if it is in the function F, or UINT32_MAX.
static uint32_t eq_label_in(const EqObject* ob, const EqRel* r, const EqFunction* f)
{
    const bool code = r->section != ob->o.text_section && r->into == ob->o.text_section && r->cover == 0u;
    return code && (uint64_t)r->at > f->start && (uint64_t)r->at < f->end ? eq_insn_at(ob, (uint64_t)r->at) : UINT32_MAX;
}

// Pairs the function's labels that objects of one name have in one place.
static void eq_find_label_pairs(EqRun* run)
{
    const EqObject* const a = run->object[0];
    const EqObject* const b = run->object[1];
    run->label_count = 0u;
    for (uint32_t i = 0u; i < a->rel_count && a->label_count != 0u && b->label_count != 0u; i += 1u)
    {
        const EqRel* const r = &a->rels[i];
        const uint32_t la = eq_label_in(a, r, &a->functions[run->function[0]]);
        const uint32_t holder = la != UINT32_MAX ? eq_covering(a, r->section, (int64_t)r->offset) : 0u;
        uint32_t length = 0u;
        const char* const name = holder != 0u ? eq_short_name(eq_symbol_name(a, holder), &length) : NULL;
        for (uint32_t k = 0u; k < b->data_count && name != NULL; k += 1u)
        {
            uint32_t other = 0u;
            const Elf64_Sym* const y = &b->o.syms[b->data[k]];
            const char* const ours = eq_short_name(eq_symbol_name(b, b->data[k]), &other);
            const uint64_t at = y->st_value + r->offset - a->o.syms[holder].st_value;
            const uint32_t n = eq_same_text(ours, other, name, length) ? eq_rel_at(b, y->st_shndx, at) : b->rel_count;
            const bool there = n < b->rel_count && b->rels[n].section == y->st_shndx && b->rels[n].offset == at;
            (void)eq_pair_labels(run, la, there ? eq_label_in(b, &b->rels[n], &b->functions[run->function[1]]) : UINT32_MAX);
        }
    }
}


// Whether the reads that may change places are known for the functions that are followed now. If not, they will be.
static bool eq_has_looked(EqRun* run)
{
    const uint32_t key = run->inlined_count * (BUSTER_EQ_PAIR_TURNS + 1u) + run->turns;
    bool has = false;
    for (uint32_t i = 0u; i < run->looked_count && !has; i += 1u)
    {
        has = run->looked[i] == key;
    }
    if (!has && run->looked_count < BUSTER_EQ_ROUNDS)
    {
        run->looked[run->looked_count] = key;
        run->looked_count += 1u;
    }
    return has;
}

// Compares two functions, again if there is a function to run whose calls differ. First with one turn of each loop, which is
// quick and shows most differences, and then with more. RUNS counts the comparisons.
static enum EqVerdict eq_look(EqRun* run, enum EqStrictness how, uint32_t* runs)
{
    enum EqVerdict result = EQ_UNDECIDED;
    char why[sizeof(run->why)] = "";
    uint64_t steps = 0u;
    uint32_t paths = 0u;
    bool more = true;
    const char* lacks = NULL;
    run->inlined_count = 0u;
    run->turns = 1u;
    run->reorders = 0u;
    run->guesses = 0u;
    for (uint32_t i = 0u; i < BUSTER_EQ_LOCAL_CAP; i += 1u)
    {
        run->order[i] = (uint8_t)i;
    }
    eq_find_inlined(run);
    eq_find_label_pairs(run);
    for (uint32_t round = 0u; round < BUSTER_EQ_ROUNDS && more; round += 1u)
    {
        if (how >= EQ_AS_C_ALLOWS && how <= EQ_LAST_FIRST && !eq_has_looked(run))
        {
            (void)eq_compare(run, how, true, run->limit - steps);
            steps += run->q.steps < run->limit - steps ? run->q.steps : run->limit - steps;
        }
        const enum EqVerdict v = eq_compare(run, how, false, run->limit - steps);
        steps += run->q.steps;
        run->spent += run->q.steps;
        paths += run->walk[0]->paths;
        *runs += 1u;
        if (run->explain)
        {
            printf("run %u, mode %u, %u turns: %s %s; %llu steps, %u terms, %u paths, %u functions inlined\n", *runs, (uint32_t)how, run->turns, eq_verdict_names[v], run->why, (unsigned long long)run->q.steps, run->q.term_count, run->walk[0]->paths, run->inlined_count);
        }
        const bool room = steps < run->limit && paths < run->limit / BUSTER_EQ_STEPS_PER_PATH;
        run->doubts = false;
        const bool look = run->differs && run->q.stop == EQ_GO_ON;
        const bool follows = look && !run->paired && eq_inline_suspects(run);
        const bool closer = look && (run->paired || follows || eq_forget_guesses(run));
        const bool proved = eq_is_proof(v);
        const bool before = eq_is_proof(result); // with fewer turns
        const bool open = run->doubts || (closer && !follows); // or with other pairs of locals or labels
        run->lacks = !open || (closer && room) ? NULL : closer ? "out of steps at a difference" : "many functions to follow";
        if (v == EQ_UNDECIDED && run->lacks != NULL)
        {
            snprintf(run->why, sizeof(run->why), "%s", run->lacks);
        }
        if (closer && room)
        {
            more = true;
        }
        else if (proved || v == EQ_DIFFERS || !before)
        {
            if (!proved || !before || v <= result)
            {
                result = v;
                lacks = run->lacks;
                snprintf(why, sizeof(why), "%s", run->why);
            }
            // More turns, if the paths that were cut may show more or, in a loop with a fixed number of them, all.
            more = run->cut && room && (proved || (run->agrees && !run->full)) && (run->turns == 1u || (run->turns == run->most && run->most < BUSTER_EQ_MOST_TURNS && run->fixed));
            run->turns = !more ? run->turns : run->turns == 1u ? run->most : BUSTER_EQ_MOST_TURNS;
        }
        else
        {
            more = run->turns == run->most && room;
            run->turns = run->most > BUSTER_EQ_TURNS ? BUSTER_EQ_TURNS : 2u;
        }
    }
    run->lacks = lacks;
    snprintf(run->why, sizeof(run->why), "%s", why);
    return result;
}

// Reads the text that clang compiled and where its instructions are in it. Returns whether they are there.
static bool eq_open_source(EqRun* run)
{
    EqSource* const source = run->source;
    if (!source->tried)
    {
        char* const text = eq_read_text(source->path);
        source->tried = true;
        if (text != NULL)
        {
            eq_mark_text(&source->text, text);
            source->places = eq_read_places(&run->object[0]->o, run->object[0]->insns, run->object[0]->insn_count, &source->text);
            source->free_reads = (uint32_t*)calloc((size_t)run->object[0]->insn_count + 1u, sizeof(uint32_t));
        }
    }
    if (run->acts == NULL)
    {
        run->acts = (EqAct*)malloc(BUSTER_EQ_ACT_CAP * sizeof(EqAct));
        run->line = (uint32_t*)malloc(BUSTER_EQ_ACT_CAP * sizeof(uint32_t));
    }
    return source->places != NULL && source->free_reads != NULL && source->text.mark_count != 0u && run->acts != NULL && run->line != NULL;
}

// Compares two functions. If they differ, then again with our reads in any order that C leaves open. What still differs may be
// equal as if calls, or calls and stores, left alone what is read around them. That proves nothing: only undefined behaviour may
// show it, or C may order the two. A difference where a function is still to be followed, but the list of them is full or the
// steps have run out, is none yet. WHY has what the strict comparison said, and HOW the number of runs.
static enum EqVerdict eq_judge_here(EqRun* run, uint32_t* how)
{
    char why[sizeof(run->why)];
    char open[sizeof(run->why)] = ""; // why there was no proof, for the first way without a difference
    uint8_t without = 0u;
    const uint64_t every = run->every;
    enum EqVerdict result = eq_look(run, EQ_STRICTLY, how);
    snprintf(why, sizeof(why), "%s", run->why);
    const char* lacks = run->lacks; // of the difference in WHY
    const uint32_t paths = run->walk[0]->paths; // the difference is on the last of them
    const bool at_cut = run->at_cut;
    bool unsettled = false;
    const bool source = result == EQ_DIFFERS && eq_open_source(run);
    char stopped[sizeof(run->why)] = ""; // why there was no verdict, though every difference on these paths was explained
    run->stamp += 1u;
    run->looked_count = 0u;
    for (uint32_t open = EQ_AS_C_ALLOWS; open <= EQ_LAST_FIRST && source && result == EQ_DIFFERS; open += 1u)
    {
        run->every = every;
        const enum EqVerdict v = eq_look(run, (enum EqStrictness)open, how);
        if (v == EQ_UNDECIDED && (run->agrees || run->walk[0]->paths > paths))
        {
            snprintf(stopped, sizeof(stopped), "%s", run->why);
        }
        else if (v != EQ_UNDECIDED)
        {
            // Of several differences, those that C allows are out of the way now.
            snprintf(why, sizeof(why), "%s", run->why);
            lacks = run->lacks;
        }
        run->reordered = run->reordered || eq_is_proof(v);
        result = eq_is_proof(v) ? v : result;
    }
    if (result == EQ_DIFFERS && stopped[0] != '\0')
    {
        result = EQ_UNDECIDED;
        snprintf(why, sizeof(why), "%s", stopped);
    }
    for (uint32_t relaxed = EQ_CALLS_APART; relaxed <= EQ_ALL_APART && result == EQ_DIFFERS; relaxed += 1u)
    {
        run->every = every;
        const enum EqVerdict v = eq_look(run, (enum EqStrictness)relaxed, how);
        const bool proved = eq_is_proof(v);
        unsettled = unsettled || v == EQ_UNDECIDED || (v == EQ_DIFFERS && run->lacks != NULL);
        if (proved || (v == EQ_UNDECIDED && without == 0u && !at_cut))
        {
            without = relaxed;
            snprintf(open, sizeof(open), "%s%.90s", proved ? "" : ", as far as it got: ", proved ? "" : run->why);
        }
        result = proved ? EQ_ORDER : result;
    }
    if (without != 0u)
    {
        result = EQ_ORDER;
        snprintf(run->why, sizeof(run->why), "%.150s, unless %s leave alone what is read around them%s", why, without == EQ_CALLS_APART ? "calls" : "calls and stores", open);
        snprintf(why, sizeof(why), "%s", run->why);
    }
    else if (result == EQ_DIFFERS && lacks != NULL)
    {
        result = EQ_UNDECIDED;
        snprintf(why, sizeof(why), "%s", lacks);
    }
    else if (result == EQ_DIFFERS && at_cut && unsettled)
    {
        // On such paths many functions have a first difference that C allows, and nothing says how it goes on.
        result = EQ_UNDECIDED;
        snprintf(run->why, sizeof(run->why), "%.150s, where its loops are cut", why);
        snprintf(why, sizeof(why), "%s", run->why);
    }
    snprintf(run->why, sizeof(run->why), "%s", why);
    return result;
}

// Compares two versions of a kernel, each time with the choosing words known that the last time has found, and in the end with all
// steps. A difference that may go away with more room or steps is none yet.
static enum EqVerdict eq_judge_pair(EqRun* run, uint32_t* how)
{
    const uint64_t limit = run->limit;
    enum EqVerdict result = EQ_UNDECIDED;
    uint32_t more = 1u;
    bool settled = false;
    run->q.marks = true;
    run->q.lanes = true;
    run->q.choose_count = 0u;
    for (uint32_t i = 0u; i <= BUSTER_EQ_LOOKS && !settled; i += 1u)
    {
        const bool last = i == BUSTER_EQ_LOOKS || more == 0u;
        run->limit = last || limit < BUSTER_EQ_LOOK_STEPS ? limit : BUSTER_EQ_LOOK_STEPS;
        result = eq_look(run, EQ_STRICTLY, how);
        if (result == EQ_DIFFERS && run->lacks != NULL)
        {
            result = EQ_UNDECIDED;
            snprintf(run->why, sizeof(run->why), "%s", run->lacks);
        }
        more = eq_keep_choosers(&run->q);
        settled = last || result == EQ_PROVED || result == EQ_PROVED_TURNS || result == EQ_DIFFERS;
    }
    run->limit = limit;
    run->q.marks = false;
    run->q.lanes = false;
    return result;
}

// Compares two functions, with the frame at each of the places that make a difference to an address that they round.
static enum EqVerdict eq_judge(EqRun* run, uint32_t* how)
{
    const EqIrFunction* const fn = eq_facts_of(run, run->function[0]);
    const uint32_t align = fn != NULL ? ((const EqSignature*)run->facts->signatures.data)[fn->signature].align : 0u;
    const uint32_t apart = align > 16u ? align : 16u; // what the ABI promises of the arguments' place
    *how = 0u;
    run->spent = 0u;
    run->reordered = false;
    run->every = apart;
    run->entry = BUSTER_EQ_ENTRY;
    enum EqVerdict result = run->pair ? eq_judge_pair(run, how) : eq_judge_here(run, how);
    for (uint32_t i = apart; eq_is_proof(result) && i < run->every && i < BUSTER_EQ_PAGE && run->spent < run->limit; i += apart)
    {
        char why[sizeof(run->why)];
        snprintf(why, sizeof(why), "%s", run->why);
        run->entry = BUSTER_EQ_ENTRY - i;
        const enum EqVerdict v = run->pair ? eq_judge_pair(run, how) : eq_judge_here(run, how);
        if (v == result || v == EQ_PROVED)
        {
            snprintf(run->why, sizeof(run->why), "%s", why);
        }
        else
        {
            result = v;
        }
    }
    if (eq_is_proof(result) && run->reordered && run->why[0] == '\0')
    {
        snprintf(run->why, sizeof(run->why), "with reads in another order that C leaves open");
    }
    if (eq_is_proof(result) && run->every > apart && (run->every > BUSTER_EQ_PAGE || run->spent >= run->limit))
    {
        result = EQ_UNDECIDED;
        snprintf(run->why, sizeof(run->why), "%s", run->every > BUSTER_EQ_PAGE ? "an address in the frame rounded to many bytes" : "out of steps");
    }
    return result;
}

static void eq_open_run(EqRun* run)
{
    memset(run, 0, sizeof(*run));
    run->limit = BUSTER_EQ_TOTAL_STEPS;
    run->most = BUSTER_EQ_TURNS;
    eq_open(&run->q);
    if (eq_example.values == NULL)
    {
        eq_open_world(&eq_example);
    }
    eq_example.constant = eq_constant_byte;
    eq_example.of = run;
    run->events = (EqEvent*)malloc(BUSTER_EQ_EVENT_CAP * sizeof(EqEvent));
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        run->walk[i] = (EqWalk*)calloc(1u, sizeof(EqWalk));
        if (run->walk[i] != NULL)
        {
            run->walk[i]->waiting = (EqState*)calloc(BUSTER_EQ_WAITING, sizeof(EqState));
        }
        if (run->events == NULL || run->walk[i] == NULL || run->walk[i]->waiting == NULL)
        {
            fprintf(stderr, "wf_equiv: out of memory\n");
            exit(2);
        }
    }
}
