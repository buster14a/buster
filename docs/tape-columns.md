# Compiling by columns (#3743): the design, its measurements, and why it is not built

Status: measured, **not built**. [The tape path's document](tape-path.md) ends on the reading that several GB/s on
one core needs a compiler that does not decide token by token, and names one: class a window's statements by shape
with vectors, compile each shape's statements together, put the code back in order. This page is that design taken
as far as the measurements that decide it ([#3743](https://github.com/buster14a/buster/issues/3743)). For
`sqlite3.c` they say no:

- **Stamping** (code for a shape, here a template learned from the generator's own output) reaches the statements
  whose exact like has been seen: 16.5% of the generator's cycles. Looking every statement up costs as much.
- **Ordering** (the unchanged generator, statements sorted so that like follows like) is the part that works: 30
  to 36% fewer cycles on the statements that are 56% of the generator's work, half their mispredictions gone. The
  passes that sort and put back cost about what that saves.
- Neither is near the factor of two the test asked for. Two findings outlast the design: a misprediction in the
  generator is worth **46 to 52 cycles**, not 18, so mispredictions are about 20 M of its 32 M cycles; and the
  dispatch experiment's 0.27 to 0.30 mispredictions a token is a floor for statements **in source order** only.

Every figure is the 9700X's, under the lock, on the frozen `sqlite3.c` (9,507,037 bytes, 716,157 tokens after
preprocessing) unless a line says otherwise; [the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-columns-3743-2026-11-29)
has the harnesses, the scripts and every reading.

## The design

A compile by columns, not rows:

1. **Resolve.** A pass over what C orders: declarations, scopes, typedef visibility, frame slots. It leaves every
   identifier token its binding, so that a statement no longer depends on the statements around it.
2. **Classify.** A vector pass over a window: a statement's end is a `;`, `{` or `}` at parenthesis depth zero (a
   prefix sum over the parentheses), and its shape is a key made of its tokens.
3. **Group.** The statements' indices, shape by shape.
4. **Stamp.** For each shape, one loop over that shape's statements, in which every branch repeats.
5. **Gather.** The code in source order, and what depends on a statement's place filled in: jump links, calls of
   functions already written, the relocations' offsets.

The tape generator keeps no register state from one statement to the next, which is what makes a statement a unit.
The test the brief set: project the whole compile from the stages' measured costs, and build the path only if the
generator comes out about twice as fast, since [the budget](tape-path.md#what-several-gbs-means) gives the
generator 12 M of a compile's 28 M cycles and it takes 32 M today.

## What the measurements say

| | measured | what it means |
| --- | --- | --- |
| today's generator, by statement | 31.9 M cycles alone on the stream: file scope 13.7%, function entries and exits 1.7%, statements 79.7%, what follows a statement (`else`, a loop's end) 4.8% | the map everything below is weighed against |
| statements whose exact key repeats | 19,308 later instances of 5,522 templates with code: 5.27 M cycles, **16.5%** of the generator | all a statement's template can replace |
| statements whose key is seen once | 23,712 statements, 285 K tokens: 15.47 M cycles, **48.6%**, 9.4 mispredictions each | what no table of shapes reaches |
| 1. classify | ends 0.24 to 0.27 cycles a token; a shape's key and lookup 11 cycles a statement; a semantic key 2.4 to 3.3 cycles a token for its words and 14 to 18 a statement for its hash and lookup; a sort by the first eight kinds 56 a statement | 1.2 M cycles to class by kinds, 3.5 to 4.8 M for keys a template can be trusted on, 5.0 M to sort |
| 2. stamp | grouped: 24 to 40 cycles and 0.01 to 0.44 mispredictions a statement; in source order 135 to 143 and 1.6 to 1.7; the generator on the same statements 139 to 441 and 1.5 to 5.3 | grouping does what was hoped, on statements that cost little |
| 2. order alone | the generator on `sqlite3.c`'s own 34,804 expression statements and conditions: 17.96 M cycles where they stand, 16.44 M side by side in source order, **11.56 M sorted by shape**, 19.69 M shuffled; the same instructions | like after like is worth 30 to 36% with no code written for any shape |
| 3. resolve | declarations, scopes and parameters are 9.3 M cycles of today's generator (29%); a column of bindings is 1.8 cycles a token more | the ordered part is a third of the work and stays |
| 4. gather | 46 to 77 cycles and 1.1 to 1.7 mispredictions a statement from fragments; a template can go straight to its place (36 to 60 cycles), general code cannot | the fragments' way gives back mispredictions that grouping took |
| 5. projection | stamping as built: 32.3 to 33.4 M for 31.9; ordering as built: 34.8 M; each with its passes as lean as they could be made: 30.2 and 27.8 to 29.4 M | 0.92 to 1.15 times, against the 2 the brief asked for |

So the recommendation is **not to build it**. The rest of this page is the evidence, then what the same
measurements say about batching below the statement and about the goal.

## Today's generator, statement by statement

The instrument: the tape generator of #3749 (`c3a8f41e`) with a mark at every turn of its file-scope loop and of
its statement loop, built into the generator's own harness (preprocessed text through the scalar test front, the
unit in one window). In a capture run a mark records the token, the code's offset, the frame's depth, the binding
of every identifier token passed and the code just written as it then is; in a timed run it reads one hardware
counter with `rdpmc` and does nothing else. 193,746 marks; a read costs 29 cycles and 25 instructions, taken out of
every interval so that the sum is the unmarked run's. 31 compiles in a process, twice; one compile a process, 15
processes, has 423 K mispredictions for 411 K and the same shares, so the predictor learns little of the stream
between repeats.

The generator alone: 31.5 to 32.0 M cycles, 68.7 M instructions, 419 to 429 K mispredicted branches (in a whole
compile it has about 516 K, with the front between its turns).

| | tokens | cycles | of the generator | mispredicted |
| --- | ---: | ---: | ---: | ---: |
| file scope | 147,516 | 4.38 M | 13.7% | 40.0 K |
| of it: 2,674 function definitions' heads | 37,803 | 1.42 M | | |
| 3,727 prototypes (2,237 of them never mentioned again: 0.77 M) | 62,386 | 1.37 M | | |
| 246 record and enum definitions | 17,761 | 0.94 M | | |
| 98 objects with an initializer | 26,004 | 0.47 M | | |
| a function's entry (prologue, parameters) and exit | 2,674 | 0.56 M | 1.7% | 7.6 K |
| the statement loop's turns (90,549) | 562,198 | 25.38 M | 79.7% | 344.2 K |
| what follows a statement (`else`, a loop's end, a `do`'s condition) | 3,769 | 1.54 M | 4.8% | 19.1 K |

A turn of the statement loop is the unit below: `if ( x )` is one and the `{` after it another, so there are more of
them than the tape path's document's 77,407 pieces. By their kinds alone they have 9,740 shapes:

| shapes, ranked by tokens | statements | tokens | cycles | mispredicted a statement | cycles a token |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 to 16 | 49,231 | 149,050 | 4.26 M (13.4%) | 1.13 | 28.6 |
| 17 to 64 | 15,463 | 82,483 | 3.30 M (10.4%) | 2.35 | 40.0 |
| 65 to 256 | 7,799 | 66,955 | 3.02 M (9.5%) | 4.58 | 45.2 |
| 257 to 1,024 | 5,977 | 74,409 | 3.48 M (10.9%) | 7.42 | 46.7 |
| 1,025 to 4,096 | 5,959 | 104,376 | 5.80 M (18.2%) | 14.3 | 55.6 |
| the other 5,644 | 6,120 | 84,925 | 5.52 M (17.3%) | 14.2 | 64.9 |

The 6,873 statements whose shape occurs once are 8.44 M cycles, 26.5% of the generator, with 18.8 mispredictions
each; the 60,428 whose shape occurs 256 times or more are 5.84 M, with 1.24. **The cycles are in the statements
that have no like**, at twice the cycles a token and two and a half times the mispredictions a token of the common
ones. That is the tape path's own finding (a tier of 25 shapes moved no misprediction) seen from the other side.

What a table of shapes can take is what repeats, by the generator's cycles:

| a statement's key | cycles in a key's first instance | in its repeats |
| --- | ---: | ---: |
| its kinds alone (code written for a shape would have to handle every type itself) | 10.79 M, 33.9% | 14.58 M, 45.8% |
| kinds, constants' values, each name's binding kind and type's class, members' classes and offsets | 15.84 M, 49.7% | 9.54 M, 29.9% |
| kinds, constants' values, each name's binding kind and type, members' names (what a template needs) | 17.67 M, 55.5% | 7.71 M, 24.2% |

The repeats include `}`, `{`, `;`, the asserts and plain declarations, which make no code (42,566 statements,
2.29 M cycles) and are resolve's work whichever way statements are compiled. Without them, at the third key: 4,963
first instances (2.34 M) and 19,308 later ones, **5.27 M cycles, 16.5% of the generator**.

## 1. Classify

`classify.c`, over the whole stream, each pass checked against a scalar reference first:

| pass | cycles | a token | a statement | instructions a token | mispredicted |
| --- | ---: | ---: | ---: | ---: | ---: |
| ends: 64 kinds a step, five compares, the depth by shifted adds inside the vector, the positions by `vpcompressb` | 175 to 192 K | 0.24 to 0.27 | 2.0 | 0.77 | 153 in all |
| a shape's key by kinds: 64 kinds under a mask, three AES rounds, a bucket of four, the 64 kinds compared | 1.00 M | 1.40 | 11.3 | 4.5 | 5 |
| a token's word for a semantic key, from its binding (four tokens a step) | 1.74 to 2.34 M | 2.4 to 3.3 | | 8.0 to 9.3 | 5 |
| a semantic key: kinds and words hashed, a bucket of four | 1.23 to 1.64 M | | 13.6 to 18.5 | | 5 to 5.9 K |
| group: a counting sort of the ids | 0.37 to 0.60 M | | 4.2 to 6.6 | | 7 to 25 |
| sort: the statements by their first eight kinds (16-byte items, a byte a pass) | 4.97 M | | 56 | | 19 to 53 |

Classing by vectors costs what was hoped: a quarter of a cycle a token for the ends, no mispredictions. The keys
are the dearer part, and the key a template needs dearer still, because it has to read every token's binding: 3.5
to 4.8 M cycles for ends, words, key and group, over every statement, whether or not it has a like. (The tape path's
own statement tier looked a piece up in 42 instructions; this one takes 36 for the kinds' key.) The sort as written
moves 1.4 MB eight times, outside the second-level cache; one that sorted windows, or fewer and wider digits, would
be a few times cheaper, and was not written.

## 2. Stamp

**The templates.** No code was written for any shape. `learn.py` groups the capture's statements by the third key
above (with a `return`'s function's result type, and whether a named function is already code) and compares the
bytes the generator wrote for a key's instances: where they differ, it looks for a field that is, in every instance,
a parameter plus a constant. 5,522 keys with two instances or more pass: 24,710 one-byte displacements of a named
local, 1,427 four-byte ones, 4,160 calls of a function already written, 188 links to an earlier jump of the same
statement, 45 slots of a temporary, and 2,062 relocations and fixups that name a token's symbol or a string. 152
keys fail, all for what the enclosing statement decides: `break` and `goto` (a chain's link), `continue` (two
lengths), `switch`. **Every instance of a passing key is the first instance's bytes with those fields filled**:
`stamp.c` stamps the 24,259 statements with code that its lookup finds (174 K tokens, 321,738 bytes, a third of
`.text`) and compares each with the generator's own bytes, in source order, grouped through fragments, and grouped
straight to its place.

**The costs**, a statement, by how many instances its template has (four builds, three runs each; the generator's
column is the timed marks' for the same statements; each cell cycles, then mispredictions):

| a template's instances | statements | the generator | stamped grouped | gathered from fragments | stamped grouped, straight to its place |
| --- | ---: | ---: | ---: | ---: | ---: |
| 256 or more | 3,596 | 139, 1.45 | 24 to 39, 0.01 | 46 to 48, 1.1 | 36, 0.01 |
| 64 to 255 | 1,644 | 198, 1.86 | 30 to 38, 0.04 | 51 to 53, 1.1 | 37, 0.06 |
| 16 to 63 | 3,766 | 254, 2.46 | 28 to 35, 0.10 | 60 to 62, 1.4 | 37, 0.16 |
| 4 to 15 | 7,082 | 314, 3.33 | 34 to 38, 0.37 | 65 to 67, 1.6 | 46, 0.60 |
| 2 to 3 | 8,171 | 441, 5.34 | 37 to 40, 0.42 | 73 to 77, 1.7 | 58 to 60, 1.09 |
| all | 24,259 | 314, 3.49 | 29 to 31, 0.22 | 59 to 61, 1.5 | 43 to 44, 0.50 |

Stamped in source order, a lookup and a stamp at each statement's turn, the same statements take 135 to 143 cycles
and 1.6 to 1.7 mispredictions each, over a lookup of 14 to 17 cycles for every statement of the unit.

- **Grouping does what the design says.** A loop over one template's statements mispredicts almost never and takes
  30 cycles a statement; the same stamping in source order takes 140 and mispredicts 1.6 times, on which template
  and how many fields.
- **It pays least where statements are commonest.** The generator already compiles the commonest templates'
  statements in 139 cycles with 1.45 mispredictions; the rarer a template, the larger its statements and the more
  the generator spends on them (441 cycles for a template with two or three instances), while a stamp costs about
  the same whatever it stamps. Batching does not stop paying as shapes get rarer: it stops having anything to batch.
- **Gathering gives the mispredictions back.** Copying fragments to their places in source order is again one
  decision a statement on data that follows no pattern: 1.1 to 1.7 mispredictions and 46 to 77 cycles, twice the
  stamp. Stamping straight to the final place, under a mask of the template's length, avoids it (a template's
  length is known at the lookup, so a statement's place is known before any code is written); it then writes
  `.text` in scattered order and is 36 to 60 cycles.

## Order without stamps

What a batch gives the processor is order: after one statement, another whose branches go the same way. That can
be had without code for any shape, by the generator as it is, and measured so.

**The same statements, grouped and shuffled.** 24 statement forms (assignments, members, calls, conditions), 500
copies of each in one function, in two orders (`gen_order.py`), through the instrumented generator, one compile a
process:

| | cycles a statement | instructions | mispredicted |
| --- | ---: | ---: | ---: |
| each form's copies together | 155.9 | 847 | 0.05 |
| shuffled | 244.9 | 847 | 1.87 |

1.57 times, form by form between 1.29 and 1.95, with not an instruction of difference: 49 cycles a misprediction.

**Dispatch alone, on `sqlite3.c`'s statements.** The first round's dispatch program (a handler a token kind, a
jump at each handler's end), over the kinds of the 90,549 statements' 562,198 tokens, each token seen once a
process, mispredictions a token:

| statements | source order | sorted by kinds | by their first eight kinds | sorted inside runs of 2,048 | shuffled |
| --- | ---: | ---: | ---: | ---: | ---: |
| all | 0.464 | 0.107 | 0.124 | 0.198 | 0.595 |
| those whose key is seen once | 0.484 | 0.197 | 0.219 | 0.283 | 0.576 |
| the others | 0.426 | 0.032 | 0.037 | 0.096 | 0.566 |

Sorted, a statement follows the one most like it at its start, and the predictor has just seen where that one
went. **The floor of 0.27 to 0.30 mispredictions a token that the tape path's document gives any token-by-token
decider is source order's**; the same decider on the same tokens sorted has 0.107, and 0.197 on the statements
that occur once. (Source order is itself worth something: shuffled has 0.595.)

**The generator, on `sqlite3.c`'s own statements.** `reorder.py` makes a unit of `sqlite3.c` followed by its own
expression statements and `if` heads again, 1,000 to a function, each function declaring the locals its statements
name (a local renamed by its binding, its declaration spelled from the generator's type table). 34,804 of 35,189
such statements can stand outside their functions that way: 355,020 tokens, 63% of the statement loop's, and where
they stand in `sqlite3.c` they are 17.96 M of the generator's cycles, 56%. The unchanged generator, the statements'
own turns of the statement loop by the marks, one compile a process:

| the same 34,804 statements | cycles | instructions | mispredicted | cycles a token |
| --- | ---: | ---: | ---: | ---: |
| where they stand in `sqlite3.c` | 17.96 M | 36.83 M | 255.3 K | 50.6 |
| side by side, source order | 16.44 M | 36.81 M | 222.3 K | 46.3 |
| shuffled | 19.69 M | 36.76 M | 286.4 K | 55.5 |
| sorted inside runs of 2,048 | 12.75 M | 36.64 M | 150.8 K | 35.9 |
| sorted by kinds | 11.56 M | 36.69 M | 115.4 K | 32.6 |
| sorted by kinds, then by each name's binding kind and class | 11.39 M | 36.69 M | 111.4 K | 32.1 |

(The last row's run read source order and sorted by kinds again beside it: 16.39 M and 11.59 M.)

- **Sorted, the generator is 30% cheaper than side by side in source order and 36% cheaper than where the
  statements stand**, on the same instructions: 107 K to 140 K mispredictions fewer.
- **It reaches the tail.** The 17,122 of these statements whose key is seen once: 12.12 M where they stand, 11.13 M
  side by side, 8.38 M sorted, their mispredictions from 185 K to 100 K. The others: 5.84 M, 5.32 M, 3.18 M, and
  70 K to 15 K.
- **A misprediction is 46 to 52 cycles.** Sorted against source order, 4.88 M cycles for 106.9 K mispredictions:
  45.7 each; in runs of 2,048, 51.7; shuffled, 50.6 the other way; the 24 forms, 49. The generator's round put one
  at 18, from changes that took instructions and mispredictions out together. Where only the order changes, it is
  two and a half times that, and the instructions come out at 0.17 cycles each. At those prices the generator's
  420 K mispredictions are 20 M of its 32 M cycles and its 68.7 M instructions the other 12 M: **the generator at
  its budget is the generator without its mispredictions.**

## 3. Resolve

By the timed marks, what resolve would have to do is in today's generator already: file scope 4.38 M, a function's
parameters 0.51 M, the declarations inside bodies 3.21 M (their initializers' code with them), the scopes' `{` and
`}` 1.08 M, labels and cases 0.17 M: **9.3 M cycles, 29% of the generator**, ordered work that no batch touches.
What the design adds is the column: a binding (16 bytes) copied beside every identifier token, so that a statement
can be compiled when its turn in another order comes. Three ways over the stream (`stamp.c`): a test a token ("is
it a name?") 7.1 cycles a token with 0.24 mispredictions a token, which is the price of asking a token what it is;
the test as a mask on the index 1.8 cycles a token, 1.28 M cycles; sixteen tokens a step with the bindings' halves
by gathers 3.1.

Two things were looked for that resolve could drop outright. Static functions nothing kept refers to: 6 of 2,674
(glibc's byte-swap helpers), 0.02 M cycles. Prototypes no later token mentions: 2,237 of 3,727, 41,791 tokens,
0.77 M cycles, which a resolve that kept a prototype's tokens until its first use would save, less what finding its
end costs.

## 4. Gather, and what the object needs in order

The copies and the patches are in the stamping table. What `c_tape_elf.c` and the generator take from the order
code is made in:

- **`.rela.text`** is written in the order the relocations were made. A linker takes any order; the tape path's
  bytes need them sorted by offset again (4,654 records).
- **Strings and other data.** A string literal gets its place in `.rodata.str1.1` when its statement is compiled, and
  a relocation's addend is that place: out of order, the section is laid out differently. Resolve has to place
  them, in source order. The same holds for a function's static objects and compound literals.
- **Jump chains.** A forward jump's field holds the offset in `.text` of the chain's next jump until the target is
  known, and a label, a case and a loop's top are offsets in `.text`: all of it needs the statements' final
  places. A template's length is known before its code is written; general code's is not, so an ordered general
  path writes fragments and gathers.
- **Symbols** are numbered where they are declared or first named, by resolve, in order; whether one is written
  depends on flags that no order changes. **Fixups** (a static function called before its definition) are filled at
  the unit's end, and every call of a static function could be one. **`.eh_frame`** has one entry a function, from
  its start and its length. A function's **frame** is a maximum over its statements. None of these needs code made
  in order.

So nothing in the object forbids making code out of order; it moves three things to resolve (strings, static data,
symbol numbers, which it has anyway) and one sort to the end.

## 5. The projection

Against the generator alone, 31.9 M cycles (in a whole compile it is half of the 64.6 to 65.2 M user cycles, with
4.8 M the kernel's):

| | M cycles | the generator |
| --- | ---: | ---: |
| today | 31.9 | 1.00 |
| **stamping, as measured**: the ends 0.18, the bindings' column 1.28, the words 1.75 to 2.3, the key and its lookup 1.25 to 1.6, the group 0.37 to 0.6, 19,308 statements stamped to their places at 44 cycles 0.85; less the 5.27 the generator spends on them | 32.3 to 33.4 | 0.95 to 0.99 |
| stamping, lean: the word kept in the binding (no pass for it), the lookup at 10 cycles | 30.2 | 1.06 |
| stamping's ceilings, nothing added: every statement with a template free | 26.6 | 1.20 |
| every repeat of a key by classes free (templates that take any type of a class) | 22.3 to 24.6 | 1.30 to 1.43 |
| every repeat of a shape by kinds free (code written for each of 2,867 shapes) | 17.3 to 19.6 | 1.63 to 1.84 |
| **ordering, as measured**: the ends 0.18, the sort 4.97, the bindings' column 1.28, the 47,509 statements with code gathered from fragments at 61 cycles 2.9; less the 6.40 that sorted order takes off the expression statements and conditions | 34.8 | 0.92 |
| ordering, lean: a sort at a quarter of that, a gather without its test at 25 cycles | 29.4 | 1.09 |
| the same, if the returns, the initializers and the loops' heads (4.4 M) gain as the expression statements do | 27.8 | 1.15 |
| ordering's ceiling, nothing added | 23.9 to 25.5 | 1.25 to 1.33 |

(The ranges of the fifth and sixth rows: with and without the 2.29 M of the statements that make no code, which are
among the repeats and are resolve's. The last row's: with and without the 4.4 M.) Against the compile: 69.7 M
cycles today, 0.75 GB/s; the best lean row is 65.6 M, 0.80 GB/s; the budget is 28 M. **No row reaches the factor of
two**, and the rows a compiler could be built to are 0.92 to 1.15.

## Below the statement

The brief's open problem was the tail, and it is the whole problem: half the generator's cycles are in statements
that occur once. Cut smaller, more repeats. `census3.py` cuts a statement into its operand phrases (a name or a
constant with the prefix operators before it and the members and constant subscripts after it: `x`, `0`,
`p->a`, `&p->a.b`, `*p`) and its skeleton (the rest, with a mark where a phrase was that carries the phrase's
form and its result's class): 138,269 phrases of 108 forms hold 38% of the statements' tokens. With a statement's
cycles shared evenly among its tokens, the generator's cycles in what is new:

| key | whole statements | skeleton and phrases | single tokens |
| --- | ---: | ---: | ---: |
| kinds alone | 33.9% | 19.3% | 0.0% |
| by classes | 50.0% | 24.3% | 0.3% |
| by types (a template's) | 55.5% | 28.2% | 1.2% |

Phrases halve what is new, and a single token is never new: that last column is the compiler that exists. Between
them the units get smaller, so a lookup pays for less each time: a phrase is 1.5 tokens, and the lookups measured
above cost 11 to 18 cycles, a third of the tape generator's whole price for those tokens. With every repeated
phrase and skeleton free and nothing added, the generator is at 17.7 M (file scope, entries, ends and the
statements without code as they are, 8.97 M of what is new): 1.8 times; with 180 K lookups at 14 cycles, the words
and a stamp each, 25 to 27 M, 1.2 to 1.3 times. And those templates would have to compose, a phrase's code set into
a skeleton's, which the tape generator's code does not do today: the register an operand is loaded into depends on
what the statement has loaded before it.

Sorting is the cheaper way to the same place: it needs no unit to repeat whole, only a neighbour that starts the
same way, which is why it reaches the statements that occur once.

What a statement's cost is made of says the same from the other side (`features.py`: every statement with code as
counts of its names, members, calls, arguments, operators, a least-squares fit a counter; it explains 95% of the
instructions' variance, 77% of the cycles', 61% of the mispredictions'). No construct carries more than a fifth:
arguments 20% of those statements' cycles, binary operators 20%, assignments 16%, members 13%, a statement's own
turn 11%, names of globals and functions 11%. There is no column in that to take out.

## What this says about several GB/s on one core

- **Compiling by columns is not the compiler the tape path's document was pointing at.** Its mechanisms work: a
  quarter of a cycle a token to find statements, 30 cycles to stamp one with the tape generator's bytes exactly,
  a generator a third cheaper where like follows like. `sqlite3.c` does not have the shape for the first (a
  statement with an exact like is a short one that the generator already compiles for 140 to 310 cycles), and the
  second costs in sorting, in the column and in gathering what it saves in mispredictions.
- **The generator's cycles are its mispredictions.** About 20 M of 32 M at what an avoided one measures, and its
  instructions about 12 M, which is its budget. The rounds that cut instructions at 2 to 5% a table were cutting
  the smaller part. Each test of the generator that follows no pattern is worth some 50 cycles a misprediction
  where it was priced at 18, if a conditional test's costs what a dispatch jump's does (the orders above move
  mostly the latter): the member table's compare and growth (27 K a compile by the tape path's branch records),
  `tape_cc_load_into`'s test of the operand's kind (23 K), the reduction's switch (19 K), the statement end's
  (14 K) would be about 4 M cycles between them, with no reordering of anything.
- **Source order is not a law.** The 0.27 to 0.30 floor came from one order of the tokens; the same dispatch over
  the same statements sorted has a quarter of source order's mispredictions. A compiler that could take its statements in the order it liked, cheaply,
  would have the generator at 24 to 26 M. The cost here is that C binds names in source order and code has a
  place: the column, the sort and the gather are 4 to 9 M. Whoever finds an order that is nearly free to produce
  (the front already sees every statement's tokens before the generator does) has the largest thing left in the
  generator; this page does not have it.
- **The goal.** With the generator at this page's best row and the front at the tape path's document's listed
  4 to 7 M less, a compile stays near 58 to 62 M cycles, 0.85 to 0.90 GB/s. The reading of
  [the tape path's document](tape-path.md#what-is-left-to-take-out), about 1 GB/s on one core for this file,
  stands. Several GB/s needs the generator near 12 M and the front near 12 M; this page shows what the first would
  take (no mispredictions) and finds no design that gets there.
