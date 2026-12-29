# Names: what each part does, what it is worth, what was rejected

Turning names into numbers (`intern.c`) took 8 to 19% of the modelled user cycles of a single file or of a process of one small file. The aim was a third less of that, 1.5% off
each single file and 3% off each row with one process a file. The start was `e2cdd636`; the reference for objects is main at `36f4fd39`.

**Reached:** 24 to 28% less for names on the five single files (not a third), 26% on Lua, 43% on musl and 33% on c-testsuite with one process a
file. On the 9700X `3c02e04a` was 1.014 times as fast as its start (geometric mean of eleven rows, `h17`), and `6e20d50c` 1.009 times as fast as the
lead's head that it stands on (`h24`: musl 1.033, Lua 1.023 with one process a file, raddbg 1.013).

Modelled cycles (0.19 an instruction, 43 a misprediction) of `m4`, the state of `df18b6d6`, over the head it was merged with (`3de41f52`):

| shell | sqlite3 | raddbg | radbin | lnk | Lua batch | ctest batch | Lua, 12 files | musl, 24 | ctest, 44 |
|---|---|---|---|---|---|---|---|---|---|
| 0.983 | 0.982 | 0.965 | 0.966 | 0.971 | 0.992 | 0.994 | 0.965 | 0.915 | 0.972 |

## The steps

Modelled cycles over the start, with all steps before. The rows with one process a file are samples of the same files as above.

| step | what | shell | sqlite3 | raddbg | radbin | lnk | Lua | musl | ctest |
|---|---|---|---|---|---|---|---|---|---|
| `095c8a9e` | `strcmp` and `strncmp` in one pass, for the options | 1.000 | 1.001 | 1.000 | 1.000 | 1.000 | 0.998 | 0.982 | 0.994 |
| `77d58ef2` | up to 24 bytes: groups of names are looked up without a branch, a scan finds the misses | 0.987 | 0.988 | 0.981 | 0.981 | 0.984 | 0.986 | 0.974 | 0.988 |
| `467dcc99` | a missed name on one path without a branch; words by a perfect hash (`1a99191c`) | 0.981 | 0.982 | 0.976 | 0.974 | 0.976 | 0.959 | 0.890 | 0.938 |
| `63eede41` | a small process finds the predefined names in two dense tables | 0.981 | 0.982 | 0.976 | 0.974 | 0.976 | 0.956 | 0.884 | 0.938 |
| `16419ba0` | the scan of a block has no branch for longer numbers and names | 0.978 | 0.979 | 0.970 | 0.970 | 0.972 | 0.956 | 0.880 | 0.933 |
| `6b6f9851` | small processes keep the queues close together | 0.980 | 0.980 | 0.972 | 0.972 | 0.974 | 0.957 | 0.882 | 0.936 |
| `69c9b4b3` | full home sets, single names and long names on one path each | 0.977 | 0.976 | 0.961 | 0.961 | 0.965 | 0.951 | 0.876 | 0.932 |
| `3c02e04a` | what time asked for: 64 names are hashed before the look-up, long names' sets are fetched, whole sets are written | 0.979 | 0.978 | 0.964 | 0.967 | 0.970 | 0.954 | 0.883 | 0.938 |

The last step costs 0.2 to 0.7% in the model and is right all the same: `69c9b4b3` was 1.5 to 7% **slower** than the start in a container's wall time. The model
has no price for a load that isn't there yet. `6b6f9851` and `df18b6d6` are for page faults, which the model doesn't see either: a process of one small
file takes no more of them than before.

### How a name goes

1. `wf_intern_block_scan` sorts a block's tokens into queues by kind and length. All queues are written, and a mask says how much of each counts.
2. `wf_intern_t1s_batch` (up to 8 bytes) and `wf_intern_t1m_batch` (up to 24) take 64 names: first all hashes, so that the loads of many sets
   overlap, then the look-ups. A name that its home set has gets number and kind; any other keeps its place in the text and gets kind 0.
3. `wf_intern_missed` collects the tokens of kind 0 with a vector. `wf_intern_short_misses` and `wf_intern_medium_misses` find or make each: the
   next identifier is always written and counted only if the name is new, so that "new or in the predefined tables or here" is no branch.
4. A name that needs more (full home set, a macro with a `__LINE__`, a `#define` that waits, a table that has to grow) goes to a function of its own.
5. Names of more than 24 bytes have `wf_intern_batch_t1l`, then `wf_intern_l2`.

The predefined names have fixed numbers, the twelve words with a kind of their own as the last. `wf_baked_candidate` says by a perfect hash which of them alone
a name can be. The tables are in `predefs.h`, made by `buster-wf --dump-baked-predefs`.

## Rejected

| idea | result |
|---|---|
| read the next set, too, for each missed name of 9 to 24 bytes (`579cda92`) | the model liked it; one more line that no cache has for each new name, part of the 1.5 to 7% above. Out in `8fd51c4d` |
| hash and look-up in one loop | the same: fewer loads overlap |
| store only the key and the entry of a set | the next look-up of the set waits for the narrower store; the whole set is written now |
| a list of misses for each 64 names, instead of a scan behind the block | slower |
| blocks of 512 or 1,024 tokens for all | 0.1 to 0.9% slower; small processes have 512, for their pages |
| explicit prefetches in the hash loops of short and medium names | within the noise; radbin +0.6% for medium only |
| offsets by compress, results by expand | more operations than it saves, by calculation |
| 256-bit instead of 512-bit multiplications | no difference |
| the predefined tables for single names | 0.1% at most, for 50 lines |
| a set of short names read whole, as 512 bits | llvm-mca for Zen 5: 20 instead of 24 cycles for 8 names, a third slower on the Intel model. Not timed; 0.1% of a row at best |
| a new name in two loops (64 names prepared, then placed; found or new chosen by a compress; the slow ways outside the loop) | see "The first meeting of a name" |
| number and kind through a general register | 16 more instructions for 8 names, 28 instead of 24 cycles |

llvm-mca's limit of the short look-up is the port pair for stores and moves out of vectors: 3 cycles a name. So the hot loop for short names gained nothing
in that model (4.3 cycles a name, 4.2 before), the one for medium names nearly half (10.5 to 5.7). What was won is in the branches and misses.

## What a reviewer should look at first

1. **What is written before it is known to be needed.** The next identifier's offset, length and text are written for names that turn out to be known. Nobody else may own
   that place. In the pipe two threads did. Now the front end's engine alone has the tables, and the lowering asks it under a lock (`wf_lower_name_cold`, `wf_dr_pipe_names`).
2. **The lists of sets in use** (`wf_note_set`). The reset clears only these, so whoever fills a set's first place has to note it, by this
   one rule. Two rules made a batch give a file the names of an earlier one (`4a3b3674`, `wf_test_noted_name_sets`). `t1s_dirty_count` is at most 2,047, or 2,049 for "all".
3. **Kind 0 means "missed"** between the look-ups and `wf_intern_missed`, in the block's tokens only.
4. **The filters.** Each way to make an identifier calls `wf_note_named` or, in the lists, ORs the bits itself: a name that is missing there can get a `#define` that waits
   although it is an identifier. `notes` and `by_table` in the lists say when the macros' filter is asked and when the predefined table stands in for it.
5. **`BUSTER_WF_FIRST_WORD_ID`** moves when main adds a predefined name. A wrong number fails the build (`BUSTER_WF_IDENT_KINDS`) or the generator ("a word is not at its
   fixed identifier id"), and `wf_test_baked_names` looks up all of them.
6. **The end of each list** is filled up with its last token, as whole groups are read. With the first token instead, a name that is done was taken for an offset.

`research/wf0c-next/tools/strictnames.py` changes a scratch tree so that one name in eight goes a slow way, a batch resets its names after 1,200, and a set that the reset forgets ends the process.
With `research/wf0c-next/tools/bignames.py` it finds fault 2 in one of 200 batches. That is rare, so the test in `--test` is what guards it.

## What could be simpler

- **The slow ways are copies.** `wf_t1s_intern_8_slow_cold`, `wf_t1_intern_24_slow_cold` and `wf_intern_l2_slow_cold` (4.8 KB) do all that the fast ones do, and more. If they only made room, took the waiting
  `#define` or placed a macro with a `__LINE__`, and then asked the fast way again, faults like 2 couldn't happen. I'd do this first.
- `wf_define_intern_impl` looks names up in both tables with code of its own, a third version.
- The lists of misses exist three times for each length: one file with waiting names, one file without, a batch (8 KB together). The second could go
  if a large file can pay for the questions of the first. Not measured.
- An entry's length (`len << 40`) is written by the slow ways and `wf_t1s_update_kind`, not by the fast ones. I found nobody who reads it.
- Done since: the two loops over a tile's blocks are one, and the two lists of sets in use have one rule (`1fffc961`, by the declarations worker and me; 96 lines less).

## Not sure

- Where the difference between the model and the 9700X comes from: 2 to 3.5% on the single files in the model, 1.0 to 2.2% measured.
- Whether short names' look-up gains from the 512-bit set on Zen 5. It would take a run of its own, for 0.1%.
- One thing where main is wrong and this is right: after a file with `#define __float128 int`, main refuses `__float128` as a type in the batch's next file.

## The first meeting of a name in a small process

`#include <stdio.h>` alone: 1.153 M instructions, 177,000 of them (15%) for names, 78,000 in the two lists of missed names (271 short ones at 125, 304 medium ones at 146). Of the
131 on a medium name's common path 31 move values to and from the stack. By hand I count some 66 that a short name needs, 16 before and 50 at its set. If both lists got there, the
process would have 3% fewer instructions, 1.8% of its user cycles at the prices of `h24` and later (0.235 an instruction, 29 a misprediction, 10.5 an L1I miss).

It doesn't get there. Three versions for the short names, each with the one before:

| version | instructions a list of 271 names | the process, new prices |
|---|---|---|
| now | 34,032 | 445,847 |
| 64 names prepared before the first is placed | 33,746 | 448,917 |
| and the entry chosen by a compress | 34,085 | 448,965 |
| and the slow ways outside the loop | 31,042 | 448,321 |

The groups aren't full (six of eight names), and preparing them costs 30 instructions a name. What the last one saves, 0.2 to 0.3% of the instructions with one process a file, it loses in L1I misses,
and in large files its loop takes 14% more. So a third isn't in sight, and this stays as it is. The misses were counted without a new layout for each version.

## `--wf-pipe`

The two threads shared the tables of names, and the lowering makes names, too: library functions', and those in attributes' strings. So a number or a place went to two
names, in main as well (seven of Lua's files at some tile sizes). Now the front end's engine alone has the tables, and the lowering asks it under a lock (`32b47d29`).
Making the fixed names before the threads start, and refusing the others, would have refused each `alias` or `visibility` behind the first tile.
Binary128 literals behind the first tile were 0. A list of all fields that the front end's thread changes, over 823 files, shows no other that the lowering reads.
Left as it is in main: six samples with pragmas or a splice inside a body are refused at tiles of 16 or 40 tokens, which only tests set.
