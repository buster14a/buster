// SPDX-License-Identifier: MIT
// Copyright (c) Epic Games Tools. Local modifications Copyright (c) 2026 David Gonzalez Martin.
// This file, including local changes, uses MIT. Retain LICENSES/RAD-Debugger.txt; see THIRD_PARTY_NOTICES.md.
//
// What `exit_helper`'s tests look at.
#pragma once

#include "exit_helper.h"
#include <elf.h>
#include <sys/types.h>

// ---------------------------------------------------------------------------------------------------------------------
// A terminal command's exit (#1444)
//
// A process tears its address space down in its exit (exit_mmap) before its parent's wait4 returns, unless another task
// still holds it: on the 9700X 90 µs of a one-line -c's 1.1 ms, 130 µs of a #include <stdio.h> file's. Linux 6.18 leaves
// it to a kworker when the process has 6 threads or more (measured, not documented), which a command whose session
// started its lanes has, but not one that runs on lane 0 alone. lane_exit_helper_start gives such a process's teardown to
// a helper: a process (CLONE_VM without CLONE_THREAD) that shares the address space and nothing else, started as the
// command exits so that only a process that would tear down in its exit pays for its start. The helper ends with the
// caller (PR_SET_PDEATHSIG's SIGKILL, or at once if the caller has already gone), and its exit tears the address space
// down while the caller's parent goes on. Its CPU time moves rather than disappears: it is the helper's, an orphan's
// that the nearest subreaper or init reaps, outside the caller's resource use.
//
// The caller flushes the C library's streams and closes every descriptor first, so that the helper holds none: a
// reader of the caller's output, or a jobserver, sees its end as the caller exits, not as the helper does. The helper
// runs on a stack of its own, its signal handlers cleared (CLONE_CLEAR_SIGHAND) and every signal blocked, and makes only
// raw system calls: the C library's state, the caller's stack and its heap are the caller's. A kernel without clone3,
// CLONE_CLEAR_SIGHAND or close_range leaves the caller to exit as before.
//
// An orphan stays a zombie, a process ID, until its new parent waits for it: a PID 1 that never does (a container's or
// a virtual machine's agent run as init) would keep one per compile, and a build of tens of thousands of compiles would
// run out of process IDs. So by default the helper starts only where PID 1 handles SIGCHLD (lane_exit_reaped): about
// 3 µs, a read of /proc/1/stat. Without a helper, everything happens as before it.

// clone3's arguments, its first version (CLONE_ARGS_SIZE_VER0), and the flags the helper takes: CLONE_VM and
// CLONE_CLEAR_SIGHAND (Linux 5.5), no exit signal.
typedef struct LaneExitCloneArguments LaneExitCloneArguments;
struct LaneExitCloneArguments
{
    uint64_t flags;
    uint64_t pidfd;
    uint64_t child_tid;
    uint64_t parent_tid;
    uint64_t exit_signal;
    uint64_t stack;
    uint64_t stack_size;
    uint64_t tls;
};
#define BUSTER_LANE_EXIT_CLONE_VM UINT64_C(0x100)
#define BUSTER_LANE_EXIT_CLONE_CLEAR_SIGHAND (UINT64_C(1) << 32)
#define BUSTER_LANE_EXIT_SYS_CLONE3 435
#define BUSTER_LANE_EXIT_SYS_CLOSE_RANGE 436

// The helper's stack, which only it touches, and its caller's process ID, which the caller writes before it starts it.
extern _Alignas(64) uint8_t lane_exit_stack[4096];
extern pid_t lane_exit_caller;

long lane_exit_syscall(long number, long first, long second, long third, long fourth);

// The executable's own pages in huge pages (#2873)
//
// A process maps its executable's code and read-only data from the page cache as it first runs or reads them, 16 pages
// of 4 KB a fault (the kernel's fault-around), and its exit unmaps each page again. On the 9700X that was 0.67 M of the
// 3.86 M kernel cycles of a unit of musl's compiled by a process of its own, and 3.4% of its user cycles for the
// instruction TLB's misses. Where the page cache holds a 2 MB range of the file as one huge page, and the link placed
// the segment so that the range starts on a 2 MB boundary in memory as in the file (CMakeLists.txt's -z max-page-size,
// cmake/BusterStartOrder.cmake), one fault maps all of it and the exit unmaps it at once.
//
// The kernel makes such a page of a file's own accord only for a process that lives long enough for khugepaged to reach
// it, which a compile doesn't, or when asked (MADV_COLLAPSE, Linux 6.1, of a kernel with CONFIG_READ_ONLY_THP_FOR_FS).
// So the exit helper asks, after its command has gone, which no compile waits for. The huge pages stay in the page
// cache, for every later process of the executable, until the kernel reclaims them or the file is written: an
// executable's first run asks, and the later ones find them.
//
// - The probe, the caller's as it exits (lane_exit_probe): the start order's link script leaves the first 128 KB of the
//   code it places empty (buster_start_probe), two windows of the kernel's fault-around that no fault of the process's
//   own maps. So a page of them is mapped only where a huge page maps the whole 2 MB range. The caller reads a byte of
//   the first window between two readings of the time-stamp counter (lane_exit_touch): a read that returns in fewer
//   ticks than a page fault can (BUSTER_LANE_EXIT_FAULT_TICKS) found its page mapped, and that read is all that a
//   process of an executable in huge pages adds: no system call, and the helper it would have had without this. A
//   slower read was a fault, which mapped that window, or was interrupted; then the kernel says whether a page of the
//   second window, which nothing reads, is mapped (lane_exit_mapped: move_pages, as a query).
// - The look, the helper's once the caller has gone (lane_exit_look): where the probe's page isn't mapped (a new
//   executable, or one the kernel reclaimed), the helper first asks the kernel to collapse the code the start order
//   places past the probe's range (to buster_start_end), whatever this process ran of it: the next command may be a
//   larger one, and a kernel that makes no huge page of a file's pages refuses here, at one call's cost. Then it reads
//   how the process mapped each read-only segment of the executable (PAGEMAP_SCAN of /proc/self/pagemap, Linux 6.7)
//   and asks for each whole 2 MB range with BUSTER_LANE_EXIT_HOT_PAGES or more mapped by 4 KB pages. A range the
//   process touched little stays as it is: a huge page would hold 2 MB of the file in memory for a few pages' use. The
//   probe's range is asked for last, so that its huge page says the others were made.
// - Now and then: one process in 64 (lane_exit_sampled) looks whatever its probe says, by the pages it mapped alone,
//   for the ranges another kind of command uses and those the kernel reclaimed apart from the probe's. An executable
//   another linker placed has no probe (its segments are as far from their bytes in the file, but its code starts
//   wherever .text does): those processes of it look, and no other.
//
// A refusal ends the helper's asking, so that a kernel that can't make a huge page now isn't asked for each range in
// turn; the next process's probe has it asked again. But a segment other than the code's that the kernel refuses
// outright (EINVAL: one it makes no huge page of) is passed over, and the code's ranges, the probe's last, are still
// asked for: otherwise every process would look. A process with transparent huge pages off or on a kernel before 6.7
// (arena_executable_huge_pages) neither probes nor looks, nor does one started with BUSTER_EXECUTABLE_HUGE_PAGES=0.
//
// - A refusal for want of memory holds the looks after it off (#4388): MADV_COLLAPSE takes its huge page as a fault
//   in a region that asked for one does (GFP_TRANSHUGE: direct reclaim and compaction, whatever the host's defrag
//   setting says), and where memory is in pieces the kernel does that work and still has no huge page to give
//   (ENOMEM). Then every process's look paid a compaction that made nothing, on the caller's CPU (the helper has its
//   affinity), beside the next process. So such a refusal is noted in a file of the user's on /dev/shm, a boot's alone
//   (lane_exit_refusal_note), and a look within BUSTER_LANE_EXIT_REFUSAL_SECONDS of the file's last change asks for
//   nothing (lane_exit_refusal_recent); the first look after that asks again. A refusal of another kind (a file just
//   written, which the kernel collapses once written back; a page another process held) is the executable's or the
//   moment's, cheap, and noted nowhere.

// MADV_COLLAPSE and PAGEMAP_SCAN, which the C library's headers may not name: the ioctl of /proc/PID/pagemap, its
// argument (struct pm_scan_arg) and its answer's regions (struct page_region), and the categories asked of it: a page
// that is mapped, and one mapped by a huge page.
#define BUSTER_LANE_EXIT_MADV_COLLAPSE 25
#define BUSTER_LANE_EXIT_PAGEMAP_SCAN UINT64_C(0xc0606610)
#define BUSTER_LANE_EXIT_PAGE_PRESENT (UINT64_C(1) << 3)
#define BUSTER_LANE_EXIT_PAGE_HUGE (UINT64_C(1) << 6)
typedef struct LaneExitScan LaneExitScan;
struct LaneExitScan
{
    uint64_t size;
    uint64_t flags;
    uint64_t start;
    uint64_t end;
    uint64_t walk_end;
    uint64_t vector;
    uint64_t vector_length;
    uint64_t max_pages;
    uint64_t category_inverted;
    uint64_t category_mask;
    uint64_t category_anyof_mask;
    uint64_t return_mask;
};
typedef struct LaneExitRegion LaneExitRegion;
struct LaneExitRegion
{
    uint64_t start;
    uint64_t end;
    uint64_t categories;
};
_Static_assert(sizeof(LaneExitScan) == 96 && sizeof(LaneExitRegion) == 24, "PAGEMAP_SCAN's argument and region are the kernel's");

// The whole 2 MB ranges of a read-only segment of the executable, from `begin` to `end`.
typedef struct LaneExitSegment LaneExitSegment;
struct LaneExitSegment
{
    uint64_t begin;
    uint64_t end;
};
// The segments the helper looks at (an executable has two, its read-only data and its code), the ranges of each it counts (128 MB, a bit a
// range in a word), the regions a scan answers at once (they and the ranges' counts are on the helper's stack, a page),
// the pages of 4 KB mapped in a range from which it is worth a huge page (four of the kernel's fault-around windows,
// three faults saved a process), and how many processes go by for one that looks whatever its probe says, as a power of
// two.
#define BUSTER_LANE_EXIT_SEGMENTS 4
#define BUSTER_LANE_EXIT_RANGES 64
#define BUSTER_LANE_EXIT_REGIONS 64
#define BUSTER_LANE_EXIT_HOT_PAGES 64
#define BUSTER_LANE_EXIT_SAMPLE_BITS 6
// The file whose last change says when the kernel last refused a look of this user's for want of memory (on a tmpfs,
// so a boot's alone; the user's number follows), the bytes of its name at most, and how long a refusal holds the looks
// after it off.
#define BUSTER_LANE_EXIT_REFUSALS "/dev/shm/buster-huge-pages-refused."
#define BUSTER_LANE_EXIT_REFUSALS_BYTES 64
#define BUSTER_LANE_EXIT_REFUSAL_SECONDS 60
// A window of the kernel's fault-around (fault_around_bytes, 64 KB), the most a fault on a file's page maps: the size of
// each of the probe's two, which cmake/BusterStartOrder.cmake leaves empty.
#define BUSTER_LANE_EXIT_WINDOW_BYTES UINT64_C(0x10000)
// Ticks of the time-stamp counter that no page fault returns in. A fault on a file's page takes the kernel's entry, its
// mapping of the page and its return: about 3,000 ticks on the 9700X for one page (test-lanes says). The counter ticks
// at a processor's base rate, no less than a quarter of its fastest cycles'. A read of a mapped page takes the two
// readings' own time, 1 tick on the 9700X: the second reading doesn't wait for the read.
#define BUSTER_LANE_EXIT_FAULT_TICKS 128
// The signal that tells a helper with segments to look at that its caller has gone: blocked, and waited for.
#define BUSTER_LANE_EXIT_GONE SIGUSR1

// The executable for the helper, which the caller writes before it starts it (lane_exit_probe): its segments, 0 of them
// for a helper that only tears the address space down; and, where the probe's page wasn't mapped, the probe's first
// byte and the end of the code placed after it, which the helper then asks for whole (0 otherwise).
typedef struct LaneExitExecutable LaneExitExecutable;
struct LaneExitExecutable
{
    LaneExitSegment segments[BUSTER_LANE_EXIT_SEGMENTS];
    uint32_t count;
    uint64_t probe;
    uint64_t placed_end;
};
extern LaneExitExecutable lane_exit_executable;

uint32_t lane_exit_segments(const Elf64_Phdr* headers, uint64_t count, uint64_t bias, LaneExitSegment* segments);

uint32_t lane_exit_executable_segments(LaneExitSegment* segments);

uint64_t lane_exit_touch(const char* page);

bool lane_exit_mapped(const char* page);

bool lane_exit_sampled(uint64_t process);

void lane_exit_probe(LaneExitExecutable* executable, pid_t process);

void lane_exit_count(const LaneExitRegion* regions, uint64_t count, LaneExitSegment segment, uint16_t* pages, uint64_t* huge);

uint64_t lane_exit_asked(const uint16_t* pages, uint64_t ranges);

LaneExitSegment lane_exit_placed(LaneExitSegment segment, uint64_t probe, uint64_t placed_end);

long lane_exit_collapse_placed(const LaneExitExecutable* executable);

long lane_exit_collapse_segment(long file, LaneExitSegment segment, uint64_t probe);

void lane_exit_refusal_path(char* path, uint32_t user);

bool lane_exit_refusal_recent(const char* path, int64_t now);

void lane_exit_refusal_note(const char* path);

void lane_exit_look_at(const LaneExitExecutable* executable, const char* refusals, int64_t now);

__attribute__((noinline)) void lane_exit_look(void);

__attribute__((noreturn)) void lane_exit_helper_main(void);

long lane_exit_clone(const LaneExitCloneArguments* arguments, void (*entry)(void));
