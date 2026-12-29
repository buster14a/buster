# Headers on demand: where the cycles go, and what didn't make them fewer

For the brief `briefs/demand.md`. All cycles here are the model's, at 0.235 an instruction, 29.4 a misprediction and 10.5 an L1I miss; nothing was timed. "It" is all
`wf_dm_*` and `wf_hdr_*`. For all of musl in one batch the model gives it 16.0 M cycles, and the 9700X measured 15.9 M.

## Where they go

| | Lua, 33 files | musl, 1,336 | c-testsuite, 220 |
|---|---|---|---|
| all of it, of the batch | 4.01 M, 15.5% | 16.04 M, 17.1% | 1.09 M, 11.1% |
| walking through headers | 5.4% | 8.6% | 2.5% |
| following a unit's names | 2.1% | 3.6% | 1.4% |
| making the index | 4.6% | 3.0% | 3.2% |
| recording | 2.8% | 1.5% | 3.6% |
| filling macros in | 0.6% | 0.4% | 0.3% |

The code is flat: its hottest blocks have 10 to 70 instructions and run some 10,000 to 30,000 times in musl's batch. Compiling the index for speed and not for size changes the batches by -0.4 to
+0.2% (musl: a quarter of its files). So half of it can only go with fewer visits.

## How often a walk is a repetition

A walk visits a header's segments one by one: 8,916 visits in Lua, 33,168 in musl. 17% of Lua's and 40% of musl's visits are to a segment with tokens; the others have two or three
words of tests and macros, or nothing.

- Lua's batch keeps no include and takes none (`includes_kept=0`), since the state's number covers what the unit itself defined, and every file of Lua starts with its own
  `#define lapi_c`. musl keeps 293 and takes them 1,320 times.
- A header with all that it includes is often walked as before, whatever the unit had: 7,300 of Lua's visits and 27,300 of musl's lie in such a part.

## What was built and dropped

**Parts** (`experiments/header-parts.patch.xz`, on f6304bb3; right for all three batches, no other check). A header with all that it includes, walked the same way for the third
time, becomes one step: one merged test, one merged effect on macros, the list of its segments with tokens and their contexts. It took the place of the kept includes. In musl 432
parts are taken 3,341 times, the walks fall from 1,778 to 1,282, and segments are taken 17,082 times and not 33,362.

| cycles of it | before | with parts |
|---|---|---|
| Lua | 4.01 M | 4.02 M |
| musl | 16.04 M | 17.04 M |
| c-testsuite | 1.09 M | 1.21 M |

It executes 1.0 M (Lua) and 1.5 M (musl) instructions less and mispredicts 5,400 and 23,600 branches more. Each part has another number of needs, of words and of segments, and a header has
up to 19 parts to ask. Making one costs 2,800 cycles. When they were made at the second walk, 260 of musl's 478 were taken once or never. A layout made for this source changes nothing.

**One test of eight words for each segment**, with gathers, on needs that the index has merged by word. The test takes half the cycles, but the conditional header's function, which has it
inside, takes twice as many: Lua -0.5% of it, musl +0.2%, c-testsuite +0.5%.

**One flat plan for each header**, with a bit for each inner header whose guard is there already: not built. It needs an inner header to take the same segments of its own each time. In Lua
that holds for 88 of 266 walks with 6% of the visits, since glibc's headers go other ways after `__need_size_t` and the like. In musl it holds for 1,036 of 1,623 with 58%, and
with the same contexts for 45%.

## What stayed

In the strict modes a macro that is there already was compared with each segment's text for it. One that waits has the only text that the index knows, unless there are two (`texts_of`).
musl -0.5% of the batch. `macros/redefbatch.py` makes batches of files with such headers: 12,566 are refused or compiled as alone, and with a planted fault 26 are not.

**Plain items by masks.** 75% of Lua's items, 87% of c-testsuite's and 83% of musl's are a prototype, an `extern` object or a typedef of 64 tokens or less with one type. For these a
few masks over one vector of kinds show the end, the name and the attributes (`wf_dm_plain_item`); the others are read token by token as before. Of the batch: Lua -0.58%, c-testsuite
-0.83%, musl -0.55%. Both versions read 32,757 items alike, end, names, attributes and all, in the three batches and in 780 headers of the system. `macros/itemfuzz.py` makes headers of
random declarations: 7,733 batches give each file's object as it is alone, and with a planted fault 375 of 1,095 don't. A wrong name doesn't show there, since a unit that fails is compiled again in full.

## What is left

Recording costs 17 cycles a token in c-testsuite and 23 in Lua, with some 12 instructions a name in `wf_hdr_rec_plain_cold`, so there isn't much to take. Of what is recorded, the
following part is never taken again:

| | recordings | tokens |
|---|---|---|
| Lua | 13 of 188 | 5% |
| c-testsuite | 23 of 95 | 56% |
| musl | 56 of 372 | 22% |

Which header comes back isn't known when it is read. Recording it at its second reading only would mean one more reading as text for each that does come back.

The rest of the index costs 32 cycles a token in Lua. A segment's names are gathered to relate it to others, and those of an item once more when it is first taken, but the first list has each
name once a segment and can't serve for the second. Nothing here has a bound of 1% of a batch any more.

At 4 cycles an L1I miss, as the 9700X suggests, Lua's batch has 22.7 M cycles, and of those splitting and reading the items takes 1.53%, relating them 1.32%, an item's names 0.66% and
recording 2.32%. The reader at file scope could note the plain items when the header is read for the first time. That would take away their masks and the marks of the brackets, 113 K
cycles or 0.5% in Lua, before what the noting costs. Entering their names, relating them and reading the odd items stays. Not built.
