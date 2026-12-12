// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's pipe (#3743): the front on a thread of its own, a few windows ahead of the generator, for a compile
// that may run on two hardware threads (a core's two, or two cores'). Asked for (CTapeRequest.tape_pipe); a compile
// that isn't asked, or may run on one CPU alone, has no pipe and is the one-thread path as it was.
//
// The unit's first windows (BUSTER_TAPE_PIPE_ALONE_WINDOWS) are filled on the generator's thread, at its refills, in
// the front's tape as one thread fills them, and the front's thread starts only where the unit goes on past them
// (tape_pipe_refill): a unit that ends in them starts no thread and pays nothing for asking but a check, and a longer
// one's thread starts while the generator has a window to compile. The front's thread fills the windows after, each
// from its first token (it keeps none), into a ring of BUSTER_TAPE_PIPE_WINDOWS buffers, and publishes each with the
// places of the tables its tokens index (TapePipeWindow). The generator's thread reads through a Tape of its own, the
// pipe's view: tape_pipe_refill, which it calls where the one-thread path calls tape_refill, makes the next published
// window the view's, in place where the generator keeps no token of the window before, after its kept tokens in the
// buffer's headroom where they fit there, and otherwise as a copy in the pipe's scratch arrays; then it gives the
// window before back to the front. So the generator reads each token where the front wrote it, and the tokens are the
// one-thread path's: an object doesn't depend on where its tokens fall in the windows (c_tape_test.c), and the pipe
// only changes where they fall. Where the thread can't be had (its memory, its creation), the generator fills the
// windows itself, through tape_refill, as on one thread.
//
// What the two threads share, and why each read is of settled bytes:
//   - A window's arrays, its descriptor and the tables its tokens index (numbers, strings): the front writes them
//     before it publishes the window (a release that the generator's wait acquires) and never after. A table that grows
//     moves to a new block of the front's heap, which frees nothing, so a published place stays good; the view takes
//     the tables' places with each window. The windows the generator filled itself are in the tape's arrays, which
//     the front's thread never writes: it fills the ring's buffers, or blocks of the heap where a window outgrows one.
//   - Identifiers: the front interns while the generator runs, and a growth of the table moves its slots. The
//     generator's names are interned before the front's thread starts (tape_cc_init's, and the vector builtins' by
//     tape_pipe_start), and it asks for a name's text through TapeIdents.name_of, which no growth moves and which is
//     made, with the names interned until then, when the thread starts.
//   - A buffer: the front's until it publishes the window in it, the generator's (its headroom too) until
//     tape_pipe_refill gives it back, which it does only after it has copied what it keeps.
//   - The driver's feature query (CTapeRequest.feature_query), which both threads may call: it reads the command's
//     options and static tables alone.
// The generator joins the front's thread when it takes the unit's last window, so everything after the unit's end
// (deferred bodies, debug information, the object) runs with the front's state at rest, as on one thread.
//
// A thread that waits reads the other's word a few times, then sleeps on a futex: asleep, it leaves a core's other
// hardware thread the whole core (the measurements at BUSTER_TAPE_PIPE_SPINS). Which stage is ahead changes through a
// unit, so the ring lets either run a few windows on.

#ifndef BUSTER_C_TAPE_PIPE_C
#define BUSTER_C_TAPE_PIPE_C

#include "buster/compiler/c_tape_front.c"

#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/syscall.h>
#include <x86intrin.h>

// The ring's windows, a power of two: one the generator reads, one the front fills, and two between them.
#define BUSTER_TAPE_PIPE_WINDOWS 4u
// Tokens' room before each window in its buffer, for the ones the generator keeps from the window before.
#define BUSTER_TAPE_PIPE_HEADROOM 2048u
// The most tokens the scratch arrays hold (kept ones and a window): the generator's own bound on a window.
#define BUSTER_TAPE_PIPE_SCRATCH_TOKENS (UINT32_C(1) << 24)
// The windows the generator fills itself, as on one thread, before it starts the front's thread for the rest of the
// unit: a unit that ends in them starts none.
#ifndef BUSTER_TAPE_PIPE_ALONE_WINDOWS
#define BUSTER_TAPE_PIPE_ALONE_WINDOWS 1u
#endif
// A test's: the tokens the scratch arrays hold, or 0 for the bound above. (The unit with debug information has no
// tests of its own to set it, as tape_huge_way_forced.)
#if BUSTER_TAPE_VARIANT
static const uint32_t tape_pipe_scratch_forced = 0;
#else
static uint32_t tape_pipe_scratch_forced;
#endif
// The ways the generator takes a window, counted for CTapeRequest.out_pipe_windows: in place, behind the tokens it
// kept in the room before the window, copied behind them into the scratch arrays; the windows among them that the
// front had grown out of their buffers; and the front's threads started, 0 for a unit that ended in its first window.
#define BUSTER_TAPE_PIPE_IN_PLACE 0u
#define BUSTER_TAPE_PIPE_ROOM 1u
#define BUSTER_TAPE_PIPE_COPIED 2u
#define BUSTER_TAPE_PIPE_GROWN 3u
#define BUSTER_TAPE_PIPE_STARTED 4u
#define BUSTER_TAPE_PIPE_WAYS 5u
_Static_assert(BUSTER_TAPE_PIPE_WAYS == BUSTER_C_TAPE_PIPE_COUNTS, "the request's counts are the pipe's ways");
// A wait's reads of the word, a pause between them, before its sleep on the futex. No mwaitx between the two, as
// lane.c's waits have: on the 9700X the compile of sqlite3.c on one core's two threads took 11.19 ms with the sleep
// alone, 11.25 with 20 us of mwaitx before it and 11.41 with a millisecond (8.94, 8.97 and 9.07 on two cores), and
// the two threads were on CPUs for 17.1, 17.7 and 20.4 ms: a thread asleep leaves its sibling the whole core.
#define BUSTER_TAPE_PIPE_SPINS 128u
#define BUSTER_TAPE_PIPE_STACK_BYTES (UINT64_C(32) << 20)

// A published window: its arrays (the tape's, as the front left them: a buffer of the ring, a block of the front's
// heap where a window outgrew its buffer, or for the first window, the generator's own, the tape's first arrays) and
// the front's tables as they were when it was published.
typedef struct TapePipeWindow TapePipeWindow;
struct TapePipeWindow
{
    uint8_t* kinds;
    uint32_t* data;
#if BUSTER_TAPE_DWARF
    uint32_t* lines;
    uint16_t* line_files;
#endif
    uint32_t count;
    uint32_t headroom;     // tokens' room before the arrays' starts: the buffer's, or none
    bool grown;            // the window outgrew its buffer: its arrays are a block of the front's heap
    TapeNumber* numbers;
    uint32_t number_count;
    TapeString* strings;
    uint8_t* string_bytes;
    uint32_t string_count;
    TapeRawBytes* raw_bytes;
    uint32_t raw_bytes_count;
    uint8_t* raw_byte_buf;
    uint32_t raw_byte_buf_used;
    TapeRawFunc* raw_funcs;
    TapeRawFuncSlot* raw_func_table;
    TapeSysTrans* sys_trans;   // the front's transitions as of this window (#4718): entries never change once written
    uint32_t sys_trans_count;
    uint64_t sys_base;
    const uint8_t* front_text;
    bool last;             // the unit's last window: the front's thread ends after it
    const char* bail;      // Tape.bail, as the front left it
};

typedef struct TapePipe TapePipe;
struct TapePipe
{
    // Twice the windows the front has published; bit 0 says the generator sleeps on the word. The front's to write.
    _Alignas(128) uint32_t published;
    // Twice the windows the front may have started: the ones the generator gave back and the ring's. Bit 0 says the
    // front sleeps on the word. The generator's to write, and `stop` (the generator left the unit) with it.
    _Alignas(128) uint32_t limit;
    uint32_t stop;
    _Alignas(128) TapePipeWindow windows[BUSTER_TAPE_PIPE_WINDOWS];
    // The front's thread's (the generator's until the thread starts).
    _Alignas(128) Tape* tape;
    uint32_t first;        // the window the thread starts at: 1, or 0 where a test forces the thread
    uint8_t* buffer_kinds[BUSTER_TAPE_PIPE_WINDOWS];
    uint32_t* buffer_data[BUSTER_TAPE_PIPE_WINDOWS];
#if BUSTER_TAPE_DWARF
    uint32_t* buffer_lines[BUSTER_TAPE_PIPE_WINDOWS];
    uint16_t* buffer_files[BUSTER_TAPE_PIPE_WINDOWS];
#endif
    uint32_t buffer_tokens;
    // The generator's thread's.
    _Alignas(128) Tape view;
    uint8_t* scratch_kinds;
    uint32_t* scratch_data;
#if BUSTER_TAPE_DWARF
    uint32_t* scratch_lines;
    uint16_t* scratch_files;
#endif
    uint32_t scratch_tokens;
    uint32_t taken;        // windows the generator has taken, those it filled itself among them
    uint32_t ahead;        // the windows it fills itself before it starts the front's thread: 0 where a test asks
                           // for the thread before the first (CTapeRequest.tape_pipe_thread),
                           // BUSTER_TAPE_PIPE_ALONE_WINDOWS otherwise
    bool threaded;         // the windows from `first` on come from the front's thread
    bool alone;            // the generator fills every window itself (the unit ended in its first, the compile may
                           // run on one CPU alone, or the thread couldn't be had)
    uint32_t ways[BUSTER_TAPE_PIPE_WAYS];
    // The names the generator would intern while the front's thread runs (the vector builtins' and setjmp's family's,
    // tape_cc_init's), interned into `late_ids` before the thread starts, so that the two threads never intern at once.
    const char* const* late_names;
    uint32_t* late_ids;
    uint32_t late_count;
    bool done;             // the last window is taken and the front's thread joined, where one started
    bool started;
    pthread_t thread;
    // Synchronous on-demand raw-function lex RPC: generator requests while front thread owns TapeFront (#3743).
    _Alignas(128) uint32_t raw_req_seq; // generator increments by 2 per request (bit 0 always 0)
    uint32_t raw_req_idx;
    uint8_t* raw_req_kinds;
    uint32_t* raw_req_data;
    uint32_t raw_req_max;
    uint32_t raw_req_count;
    bool raw_req_ok;
    uint32_t raw_req_served;
    TapeNumber* raw_req_numbers;
    uint32_t raw_req_number_count;
    TapeString* raw_req_strings;
    uint8_t* raw_req_string_bytes;
    uint32_t raw_req_string_count;
    _Alignas(128) uint32_t raw_ack_seq; // front publishes raw_req_seq on completion, or UINT32_MAX - 1u on exit; bit 0 = sleeper
};

// Waits while *word, but for its bit 0, is `value`, and returns its new value without bit 0.
static uint32_t tape_pipe_wait(uint32_t* word, uint32_t value)
{
    uint32_t current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    for (uint32_t spin = 0; (current & ~1u) == value && spin < BUSTER_TAPE_PIPE_SPINS; spin += 1)
    {
        _mm_pause();
        current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    }
    // The sleep: bit 0 set first, so that whoever changes the word wakes the sleeper.
    while ((current & ~1u) == value)
    {
        if ((current & 1u) == 0)
        {
            // If the word changed meanwhile, the exchange fails and loads its new value.
            if (__atomic_compare_exchange_n(word, &current, current | 1u, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE))
            {
                current |= 1u;
            }
        }
        else
        {
            (void)syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, current, 0, 0, 0);
            current = __atomic_load_n(word, __ATOMIC_ACQUIRE);
        }
    }
    return current & ~1u;
}

// Sets *word to `value`, whose bit 0 is clear, and wakes a thread asleep on it.
static void tape_pipe_publish(uint32_t* word, uint32_t value)
{
    const uint32_t previous = __atomic_exchange_n(word, value, __ATOMIC_RELEASE);
    if ((previous & 1u) != 0)
    {
        (void)syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, INT_MAX, 0, 0, 0);
    }
}

// Serves one pending raw-function lex request on the front's thread, snapshotting any grown tables for the generator.
static void tape_pipe_serve_raw(TapePipe* pipe, uint32_t* ack_io)
{
    const uint32_t req = __atomic_load_n(&pipe->raw_req_seq, __ATOMIC_ACQUIRE);
    if (req != *ack_io)
    {
        Tape* const tape = pipe->tape;
        pipe->raw_req_ok = tape_front_lex_raw_func(tape, pipe->raw_req_idx, pipe->raw_req_kinds, pipe->raw_req_data, pipe->raw_req_max, &pipe->raw_req_count);
        pipe->raw_req_numbers = tape->numbers;
        pipe->raw_req_number_count = tape->number_count;
        pipe->raw_req_strings = tape->strings;
        pipe->raw_req_string_bytes = tape->string_bytes;
        pipe->raw_req_string_count = tape->string_count;
        pipe->raw_req_served = req;
        *ack_io = req;
        tape_pipe_publish(&pipe->raw_ack_seq, req);
    }
}

// Front-thread wait on pipe->limit that also serves generator raw-function lex requests without lost wakeups.
static uint32_t tape_pipe_front_wait_limit(TapePipe* pipe, uint32_t value, uint32_t* ack_io)
{
    uint32_t current = __atomic_load_n(&pipe->limit, __ATOMIC_ACQUIRE);
    for (uint32_t spin = 0; (current & ~1u) == value && spin < BUSTER_TAPE_PIPE_SPINS; spin += 1)
    {
        tape_pipe_serve_raw(pipe, ack_io);
        _mm_pause();
        current = __atomic_load_n(&pipe->limit, __ATOMIC_ACQUIRE);
    }
    while ((current & ~1u) == value)
    {
        tape_pipe_serve_raw(pipe, ack_io);
        if ((current & 1u) == 0)
        {
            if (__atomic_compare_exchange_n(&pipe->limit, &current, current | 1u, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
            {
                current |= 1u;
            }
        }
        else if (__atomic_load_n(&pipe->raw_req_seq, __ATOMIC_SEQ_CST) == *ack_io)
        {
            (void)syscall(SYS_futex, &pipe->limit, FUTEX_WAIT_PRIVATE, current, 0, 0, 0);
            current = __atomic_load_n(&pipe->limit, __ATOMIC_ACQUIRE);
        }
    }
    return current & ~1u;
}

// Monotonically upgrades view's table pointers so a buffered window never regresses tables grown by raw-func lexing.
static void tape_pipe_sync_tables(Tape* view, TapeNumber* numbers, uint32_t number_count, TapeString* strings, uint8_t* string_bytes, uint32_t string_count,
                                  TapeRawBytes* raw_bytes, uint32_t raw_bytes_count, uint8_t* raw_byte_buf, uint32_t raw_byte_buf_used,
                                  TapeRawFunc* raw_funcs, TapeRawFuncSlot* raw_func_table, const uint8_t* front_text,
                                  TapeSysTrans* sys_trans, uint32_t sys_trans_count)
{
    if (number_count >= view->number_count)
    {
        view->numbers = numbers;
        view->number_count = number_count;
    }
    if (string_count >= view->string_count)
    {
        view->strings = strings;
        view->string_bytes = string_bytes;
        view->string_count = string_count;
    }
    if (raw_bytes_count >= view->raw_bytes_count)
    {
        view->raw_bytes = raw_bytes;
        view->raw_bytes_count = raw_bytes_count;
    }
    if (raw_byte_buf_used >= view->raw_byte_buf_used)
    {
        view->raw_byte_buf = raw_byte_buf;
        view->raw_byte_buf_used = raw_byte_buf_used;
    }
    if (raw_funcs != NULL)
    {
        view->raw_funcs = raw_funcs;
        view->raw_func_table = raw_func_table;
    }
    if (front_text != NULL)
    {
        view->front_text = front_text;
    }
    if (sys_trans_count >= view->sys_trans_count)
    {
        view->sys_trans = sys_trans;
        view->sys_trans_count = sys_trans_count;
    }
}

// The front's thread: a window into each buffer the generator has given back, from the pipe's first, until the
// unit's last or the generator says stop.
static void* tape_pipe_front(void* argument)
{
    TapePipe* const pipe = (TapePipe*)argument;
    Tape* const tape = pipe->tape;
    TapeFront* const F = tape_front_of(tape);
    uint32_t window = pipe->first;
    uint32_t limit = 0;
    uint32_t raw_ack = 0;
    bool running = true;
    while (running)
    {
        while (limit <= window * 2u)
        {
            limit = tape_pipe_front_wait_limit(pipe, limit, &raw_ack);
        }
        tape_pipe_serve_raw(pipe, &raw_ack);
        running = __atomic_load_n(&pipe->stop, __ATOMIC_ACQUIRE) == 0;
        if (running)
        {
            const uint32_t slot = window & (BUSTER_TAPE_PIPE_WINDOWS - 1u);
            tape->kinds = pipe->buffer_kinds[slot] + BUSTER_TAPE_PIPE_HEADROOM;
            tape->data = pipe->buffer_data[slot] + BUSTER_TAPE_PIPE_HEADROOM;
#if BUSTER_TAPE_DWARF
            tape->lines = pipe->buffer_lines[slot] + BUSTER_TAPE_PIPE_HEADROOM;
            tape->line_files = pipe->buffer_files[slot] + BUSTER_TAPE_PIPE_HEADROOM;
#endif
            tape->capacity = pipe->buffer_tokens;
            tape->count = 0;
            front_window_fill(F, 0);
            const bool last = F->unit_done || F->bailed;
            const bool grown = tape->kinds != pipe->buffer_kinds[slot] + BUSTER_TAPE_PIPE_HEADROOM;
            pipe->windows[slot] = (TapePipeWindow){
                .kinds = tape->kinds,
                .data = tape->data,
#if BUSTER_TAPE_DWARF
                .lines = tape->lines,
                .line_files = tape->line_files,
#endif
                .count = tape->count,
                .headroom = grown ? 0u : BUSTER_TAPE_PIPE_HEADROOM,
                .grown = grown,
                .numbers = tape->numbers,
                .number_count = tape->number_count,
                .strings = tape->strings,
                .string_bytes = tape->string_bytes,
                .string_count = tape->string_count,
                .raw_bytes = tape->raw_bytes,
                .raw_bytes_count = tape->raw_bytes_count,
                .raw_byte_buf = tape->raw_byte_buf,
                .raw_byte_buf_used = tape->raw_byte_buf_used,
                .raw_funcs = tape->raw_funcs,
                .raw_func_table = tape->raw_func_table,
                .sys_trans = tape->sys_trans,
                .sys_trans_count = tape->sys_trans_count,
                .sys_base = tape->sys_base,
                .front_text = tape->front_text,
                .last = last,
                .bail = tape->bail,
            };
            running = !last;
            window += 1;
            tape_pipe_publish(&pipe->published, window * 2u);
            tape_pipe_serve_raw(pipe, &raw_ack);
        }
    }
    tape_pipe_serve_raw(pipe, &raw_ack);
    tape_pipe_publish(&pipe->raw_ack_seq, UINT32_MAX - 1u);
    return NULL;
}

// Generator-side raw-function lex entry for a piped tape: RPC to the front thread while alive, local once idle/joined.
static __attribute__((noinline, cold)) bool tape_pipe_lex_raw_func(Tape* view, uint32_t rf_idx, uint8_t* out_kinds, uint32_t* out_data, uint32_t max_tokens, uint32_t* out_count)
{
    TapePipe* const pipe = view->pipe;
    bool ok = false;
    *out_count = 0;
    if (!pipe->started)
    {
        Tape* const tape = pipe->tape;
        ok = tape_front_lex_raw_func(tape, rf_idx, out_kinds, out_data, max_tokens, out_count);
        tape_pipe_sync_tables(view, tape->numbers, tape->number_count, tape->strings, tape->string_bytes, tape->string_count,
                              tape->raw_bytes, tape->raw_bytes_count, tape->raw_byte_buf, tape->raw_byte_buf_used,
                              tape->raw_funcs, tape->raw_func_table, tape->front_text, tape->sys_trans, tape->sys_trans_count);
    }
    else
    {
        const uint32_t seq = pipe->raw_req_seq + 2u;
        pipe->raw_req_idx = rf_idx;
        pipe->raw_req_kinds = out_kinds;
        pipe->raw_req_data = out_data;
        pipe->raw_req_max = max_tokens;
        pipe->raw_req_count = 0;
        pipe->raw_req_ok = false;
        __atomic_store_n(&pipe->raw_req_seq, seq, __ATOMIC_SEQ_CST);
        // A front asleep on the limit is woken by clearing its bit 0: the word changes, so a front between its check of
        // the request and its futex wait finds another value there and doesn't sleep. Only the front sets the bit.
        uint32_t limit = __atomic_load_n(&pipe->limit, __ATOMIC_SEQ_CST);
        bool sleeper = (limit & 1u) != 0;
        while (sleeper)
        {
            if (__atomic_compare_exchange_n(&pipe->limit, &limit, limit & ~1u, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
            {
                (void)syscall(SYS_futex, &pipe->limit, FUTEX_WAKE_PRIVATE, INT_MAX, 0, 0, 0);
                sleeper = false;
            }
            else
            {
                sleeper = (limit & 1u) != 0;
            }
        }
        uint32_t ack = __atomic_load_n(&pipe->raw_ack_seq, __ATOMIC_ACQUIRE) & ~1u;
        while (ack < seq)
        {
            ack = tape_pipe_wait(&pipe->raw_ack_seq, ack);
        }
        if (ack == UINT32_MAX - 1u)
        {
            (void)pthread_join(pipe->thread, NULL);
            pipe->started = false;
            Tape* const tape = pipe->tape;
            if (pipe->raw_req_served == seq)
            {
                *out_count = pipe->raw_req_count;
                ok = pipe->raw_req_ok;
            }
            else
            {
                ok = tape_front_lex_raw_func(tape, rf_idx, out_kinds, out_data, max_tokens, out_count);
            }
            tape_pipe_sync_tables(view, tape->numbers, tape->number_count, tape->strings, tape->string_bytes, tape->string_count,
                                  tape->raw_bytes, tape->raw_bytes_count, tape->raw_byte_buf, tape->raw_byte_buf_used,
                                  tape->raw_funcs, tape->raw_func_table, tape->front_text, tape->sys_trans, tape->sys_trans_count);
        }
        else
        {
            *out_count = pipe->raw_req_count;
            ok = pipe->raw_req_ok;
            tape_pipe_sync_tables(view, pipe->raw_req_numbers, pipe->raw_req_number_count, pipe->raw_req_strings, pipe->raw_req_string_bytes,
                                  pipe->raw_req_string_count, view->raw_bytes, view->raw_bytes_count, view->raw_byte_buf, view->raw_byte_buf_used,
                                  view->raw_funcs, view->raw_func_table, view->front_text, view->sys_trans, view->sys_trans_count);
        }
    }
    return ok;
}

// Whether the calling thread may run on two CPUs or more: a compile held to one stays on one thread.
static bool tape_pipe_two_cpus(void)
{
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    return sched_getaffinity(0, sizeof(cpus), &cpus) == 0 && CPU_COUNT(&cpus) >= 2;
}

// The pipe over the front's tape: the generator's view, an empty window whose first refill fills the unit's first
// (tape_pipe_refill). Nothing else is made, and the CPUs the compile may run on aren't asked, until the unit outlasts
// the windows the generator fills itself, or for a test that asks for the `thread` from the unit's start, until the
// first refill. NULL where the arena has no room: the caller compiles the tape itself then, on one thread.
static Tape* tape_pipe_open(Tape* tape, TapeArena* arena, bool thread)
{
    TapePipe* const pipe = (TapePipe*)tape_arena_span(arena, sizeof(TapePipe));
    if (pipe != NULL)
    {
        pipe->tape = tape;
        pipe->ahead = thread ? 0u : BUSTER_TAPE_PIPE_ALONE_WINDOWS;
        pipe->scratch_tokens = tape_pipe_scratch_forced != 0 ? tape_pipe_scratch_forced : BUSTER_TAPE_PIPE_SCRATCH_TOKENS;
        // The view's empty window is the tape's, which holds no token yet (its padding is TAPE_END's zeros).
        Tape* const view = &pipe->view;
        view->kinds = tape->kinds;
        view->data = tape->data;
#if BUSTER_TAPE_DWARF
        view->lines = tape->lines;
        view->line_files = tape->line_files;
#endif
        view->names = &tape->idents;
        view->arena = arena;
        view->pipe = pipe;
    }
    return pipe != NULL ? &pipe->view : NULL;
}

// The front's thread started at window `first`, the windows before it the generator's own, with the ring's buffers
// and the scratch arrays: whether it was. Made only once the unit outlasts those windows (tape_pipe_refill).
static bool tape_pipe_start(TapePipe* pipe, uint32_t first)
{
    Tape* const tape = pipe->tape;
    TapeFront* const F = tape_front_of(tape);
    TapeArena* const arena = pipe->view.arena;
    pipe->buffer_tokens = BUSTER_FRONT_WINDOW_TOKENS * 2u;
    const uint64_t tokens = (uint64_t)BUSTER_TAPE_PIPE_HEADROOM + pipe->buffer_tokens + BUSTER_FRONT_SLACK;
    const uint64_t heap_used = F->heap_used;
    // The names by id, which the generator reads from now on as the front's thread interns, and the generator's late
    // names interned, before the thread (tape_idents_name_table): a table that can't have them leaves the unit to one
    // thread, which answers as it would.
    bool ok = tape_idents_name_table(&tape->idents, arena);
    for (uint32_t i = 0; i < pipe->late_count && ok; i += 1)
    {
        pipe->late_ids[i] = tape_intern(&tape->idents, pipe->late_names[i], (uint32_t)strlen(pipe->late_names[i]));
        ok = pipe->late_ids[i] != 0;
    }
    // The buffers are the front's heap's (huge pages where the host gives them), if it has the room: a heap too small
    // for them says nothing about the unit, which then compiles on one thread.
    ok = ok && tokens * 11u * BUSTER_TAPE_PIPE_WINDOWS + 4096u <= F->heap_limit - F->heap_used;
    for (uint32_t i = 0; i < BUSTER_TAPE_PIPE_WINDOWS && ok; i += 1)
    {
        pipe->buffer_kinds[i] = (uint8_t*)front_heap(F, tokens, 64);
        pipe->buffer_data[i] = (uint32_t*)front_heap(F, tokens * 4u, 64);
        ok = pipe->buffer_kinds[i] != NULL && pipe->buffer_data[i] != NULL;
#if BUSTER_TAPE_DWARF
        pipe->buffer_lines[i] = (uint32_t*)front_heap(F, tokens * 4u, 64);
        pipe->buffer_files[i] = (uint16_t*)front_heap(F, tokens * 2u, 64);
        ok = ok && pipe->buffer_lines[i] != NULL && pipe->buffer_files[i] != NULL;
#endif
    }
    const uint64_t scratch = (uint64_t)pipe->scratch_tokens + 2u * BUSTER_TAPE_WINDOW_PAD;
    pipe->scratch_kinds = ok ? (uint8_t*)tape_arena_span(arena, scratch) : NULL;
    pipe->scratch_data = ok ? (uint32_t*)tape_arena_span(arena, scratch * 4u) : NULL;
    ok = pipe->scratch_kinds != NULL && pipe->scratch_data != NULL;
#if BUSTER_TAPE_DWARF
    pipe->scratch_lines = ok ? (uint32_t*)tape_arena_span(arena, scratch * 4u) : NULL;
    pipe->scratch_files = ok ? (uint16_t*)tape_arena_span(arena, scratch * 2u) : NULL;
    ok = pipe->scratch_lines != NULL && pipe->scratch_files != NULL;
#endif
    // Resolve the arena's huge-page mode before spawning the front thread so both threads read an immutable huge_way.
    (void)tape_arena_huge_way(arena);
    // What the thread reads first, before it is made (its creation orders them before its start): where it starts,
    // and the ring's windows it may fill, from there. The windows before are taken and published, as the generator's.
    pipe->first = first;
    pipe->limit = (first + BUSTER_TAPE_PIPE_WINDOWS) * 2u;
    pipe->published = first * 2u;
    pipe->taken = first;
    // The thread, with every asynchronous signal blocked, as the session's lanes are created (lane.c): a signal sent
    // to the process reaches the thread that called.
    sigset_t blocked;
    sigset_t previous;
    sigfillset(&blocked);
    const int synchronous[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGSYS };
    for (uint32_t i = 0; i < sizeof(synchronous) / sizeof(synchronous[0]); i += 1)
    {
        sigdelset(&blocked, synchronous[i]);
    }
    pthread_attr_t attributes;
    const bool attributed = ok && pthread_attr_init(&attributes) == 0;
    ok = attributed && pthread_attr_setstacksize(&attributes, BUSTER_TAPE_PIPE_STACK_BYTES) == 0;
    const bool masked = ok && pthread_sigmask(SIG_BLOCK, &blocked, &previous) == 0;
    ok = masked && pthread_create(&pipe->thread, &attributes, tape_pipe_front, pipe) == 0;
    if (masked)
    {
        (void)pthread_sigmask(SIG_SETMASK, &previous, NULL);
    }
    if (attributed)
    {
        (void)pthread_attr_destroy(&attributes);
    }
    pipe->started = ok;
    pipe->ways[BUSTER_TAPE_PIPE_STARTED] += ok;
    if (!ok)
    {
        // The heap as it was: the windows after are the one-thread compile's, made in the tape's arrays.
        F->heap_used = heap_used;
    }
    return ok;
}

// The front's thread ended: told to stop where it hasn't published the unit's last window (the generator left the
// unit), woken, and joined.
static void tape_pipe_join(TapePipe* pipe)
{
    if (pipe->started)
    {
        __atomic_store_n(&pipe->stop, 1u, __ATOMIC_RELEASE);
        tape_pipe_publish(&pipe->limit, UINT32_MAX - 1u);
        (void)pthread_join(pipe->thread, NULL);
        pipe->started = false;
    }
}

// The pipe closed after the generator: the front's thread joined, and the tape's bail made the view's, where the
// callers read it. The view's is the generator's reason, or that of a window it took: what the front met in a window
// after those, the compile on one thread wouldn't have reached. `ways` receives the pipe's counts, if it isn't NULL.
static void tape_pipe_close(Tape* view, uint32_t* ways)
{
    TapePipe* const pipe = view->pipe;
    tape_pipe_join(pipe);
    pipe->tape->bail = view->bail;
    if (ways != NULL)
    {
        memcpy(ways, pipe->ways, sizeof(pipe->ways));
    }
}

// The generator's view given the next window the front published (which the call waits for), after the tokens from
// `keep` on; at the unit's end, as tape_refill there.
static void tape_pipe_take(Tape* view, uint32_t keep)
{
    TapePipe* const pipe = view->pipe;
    const uint32_t from = keep < view->count ? keep : view->count;
    const uint32_t kept = view->count - from;
    const uint64_t base = view->sys_base + from;
    bool taken = false;
    if (!pipe->done)
    {
        const uint32_t index = pipe->taken;
        uint32_t published = __atomic_load_n(&pipe->published, __ATOMIC_ACQUIRE) & ~1u;
        while (published <= index * 2u)
        {
            published = tape_pipe_wait(&pipe->published, published);
        }
        const TapePipeWindow* const window = pipe->windows + (index & (BUSTER_TAPE_PIPE_WINDOWS - 1u));
        // The windows the front may have back: the ones before this one, once what is kept of them is copied, and
        // this one too where the view is a copy of it.
        uint32_t returned = index;
        taken = (uint64_t)kept + window->count <= pipe->scratch_tokens;
        if (!taken)
        {
            // More than the generator takes in a window (it would leave the unit at them): the unit ends here.
            tape_pipe_join(pipe);
            pipe->done = true;
            view->bail = "more tokens held than a window takes";
        }
        else if (kept == 0)
        {
            pipe->ways[BUSTER_TAPE_PIPE_IN_PLACE] += 1;
            view->kinds = window->kinds;
            view->data = window->data;
#if BUSTER_TAPE_DWARF
            view->lines = window->lines;
            view->line_files = window->line_files;
#endif
        }
        else if (kept <= window->headroom)
        {
            pipe->ways[BUSTER_TAPE_PIPE_ROOM] += 1;
            memcpy(window->kinds - kept, view->kinds + from, kept);
            memcpy(window->data - kept, view->data + from, (uint64_t)kept * 4u);
#if BUSTER_TAPE_DWARF
            memcpy(window->lines - kept, view->lines + from, (uint64_t)kept * 4u);
            memcpy(window->line_files - kept, view->line_files + from, (uint64_t)kept * 2u);
            view->lines = window->lines - kept;
            view->line_files = window->line_files - kept;
#endif
            view->kinds = window->kinds - kept;
            view->data = window->data - kept;
        }
        else
        {
            // The kept tokens to the scratch arrays' start (they may be there already, further on), the window after.
            pipe->ways[BUSTER_TAPE_PIPE_COPIED] += 1;
            memmove(pipe->scratch_kinds, view->kinds + from, kept);
            memmove(pipe->scratch_data, view->data + from, (uint64_t)kept * 4u);
            memcpy(pipe->scratch_kinds + kept, window->kinds, (uint64_t)window->count + BUSTER_TAPE_WINDOW_PAD);
            memcpy(pipe->scratch_data + kept, window->data, (uint64_t)window->count * 4u);
#if BUSTER_TAPE_DWARF
            memmove(pipe->scratch_lines, view->lines + from, (uint64_t)kept * 4u);
            memmove(pipe->scratch_files, view->line_files + from, (uint64_t)kept * 2u);
            memcpy(pipe->scratch_lines + kept, window->lines, (uint64_t)window->count * 4u);
            memcpy(pipe->scratch_files + kept, window->line_files, (uint64_t)window->count * 2u);
            view->lines = pipe->scratch_lines;
            view->line_files = pipe->scratch_files;
#endif
            view->kinds = pipe->scratch_kinds;
            view->data = pipe->scratch_data;
            returned = index + 1u;
        }
        if (taken)
        {
            view->sys_base = kept == 0 ? window->sys_base : base;
            view->count = kept + window->count;
            tape_pipe_sync_tables(view, window->numbers, window->number_count, window->strings, window->string_bytes, window->string_count,
                                  window->raw_bytes, window->raw_bytes_count, window->raw_byte_buf, window->raw_byte_buf_used,
                                  window->raw_funcs, window->raw_func_table, window->front_text, window->sys_trans, window->sys_trans_count);
            if (view->bail == NULL)
            {
                view->bail = window->bail;
            }
            pipe->ways[BUSTER_TAPE_PIPE_GROWN] += window->grown;
            pipe->taken = index + 1u;
            if (window->last)
            {
                // The front's thread has nothing after its last window: joined, its tables are the generator's.
                tape_pipe_join(pipe);
                pipe->done = true;
                Tape* const tape = pipe->tape;
                tape_pipe_sync_tables(view, tape->numbers, tape->number_count, tape->strings, tape->string_bytes, tape->string_count,
                                      tape->raw_bytes, tape->raw_bytes_count, tape->raw_byte_buf, tape->raw_byte_buf_used,
                                      tape->raw_funcs, tape->raw_func_table, tape->front_text, tape->sys_trans, tape->sys_trans_count);
#if BUSTER_TAPE_DWARF
                view->files = tape->files;
                view->file_count = tape->file_count;
                view->file_names = tape->file_names;
                view->file_names_used = tape->file_names_used;
#endif
            }
            else if (pipe->started)
            {
                tape_pipe_publish(&pipe->limit, (returned + BUSTER_TAPE_PIPE_WINDOWS) * 2u);
            }
        }
    }
    if (!taken)
    {
        // The unit's end is in the view, whose arrays are the generator's alone now: the kept tokens to their start,
        // and the end after them where it wasn't kept.
        if (from != 0 && kept != 0)
        {
            memmove(view->kinds, view->kinds + from, kept);
            memmove(view->data, view->data + from, (uint64_t)kept * 4u);
#if BUSTER_TAPE_DWARF
            memmove(view->lines, view->lines + from, (uint64_t)kept * 4u);
            memmove(view->line_files, view->line_files + from, (uint64_t)kept * 2u);
#endif
        }
        view->sys_base = base;
        view->count = kept;
        if (kept == 0 || view->kinds[kept - 1u] != TAPE_EOF)
        {
            view->kinds[kept] = TAPE_EOF;
            view->data[kept] = 0;
            view->count = kept + 1u;
        }
        memset(view->kinds + view->count, TAPE_END, BUSTER_TAPE_WINDOW_PAD);
    }
}

// tape_refill itself, for the generator's view where the front's thread couldn't be had: the view's window is the
// tape's, as it is on one thread.
static void tape_pipe_alone(Tape* view, uint32_t keep)
{
    Tape* const tape = view->pipe->tape;
    (void)tape_refill(tape, keep);
    view->kinds = tape->kinds;
    view->data = tape->data;
#if BUSTER_TAPE_DWARF
    view->lines = tape->lines;
    view->line_files = tape->line_files;
    view->files = tape->files;
    view->file_count = tape->file_count;
    view->file_names = tape->file_names;
    view->file_names_used = tape->file_names_used;
#endif
    view->count = tape->count;
    view->sys_base = tape->sys_base;
    tape_pipe_sync_tables(view, tape->numbers, tape->number_count, tape->strings, tape->string_bytes, tape->string_count,
                          tape->raw_bytes, tape->raw_bytes_count, tape->raw_byte_buf, tape->raw_byte_buf_used,
                          tape->raw_funcs, tape->raw_func_table, tape->front_text, tape->sys_trans, tape->sys_trans_count);
    if (view->bail == NULL)
    {
        view->bail = tape->bail;
    }
}

// tape_refill for the generator's view: the tokens from `keep` on, then the next window. The generator fills the first
// ones itself, as on one thread (tape_pipe_alone), and where the unit goes on past them starts the front's thread,
// which fills the rest while the generator compiles the last of its own; from then on the call waits for the thread's
// next published window (tape_pipe_take).
static void tape_pipe_refill(Tape* view, uint32_t keep)
{
    TapePipe* const pipe = view->pipe;
    if (!pipe->threaded && !pipe->alone && pipe->ahead == 0)
    {
        // A test's: the thread for the whole unit.
        pipe->threaded = tape_pipe_two_cpus() && tape_pipe_start(pipe, 0);
        pipe->alone = !pipe->threaded;
    }
    if (pipe->threaded)
    {
        tape_pipe_take(view, keep);
    }
    else
    {
        tape_pipe_alone(view, keep);
        pipe->taken += 1;
        const TapeFront* const F = tape_front_of(pipe->tape);
        if (!pipe->alone && pipe->taken == pipe->ahead)
        {
            // The thread for what is left of the unit, where something is, the compile may run on two CPUs and the
            // thread can be had. The view keeps the window the generator filled, in the tape's arrays, until its next
            // refill; the files of the debug information are the front's again, the view's at the unit's end.
            pipe->threaded = !(F->unit_done || F->bailed) && tape_pipe_two_cpus() && tape_pipe_start(pipe, pipe->taken);
            pipe->alone = !pipe->threaded;
#if BUSTER_TAPE_DWARF
            if (pipe->threaded)
            {
                view->files = NULL;
                view->file_count = 0;
                view->file_names = NULL;
                view->file_names_used = 0;
            }
#endif
        }
    }
}

#endif
