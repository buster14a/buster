# Rules for the workers of the 0C work after #6826

You work for the session that leads this (`claude/ecstatic-newton-c7koz0`). Your brief names your job, the files you own and the pass condition.

**The goal.** `buster-cc` compiles C on one thread, in a cold fresh process, to a standalone object. It should get as fast as it can: no daemon, no
cache or snapshot between invocations, no shortcut for one corpus, the same generated code. Base **B** is `b376142cdb7bb70342ae96e25be132e55cfb1c48`: main at `816ee566` (which has #6826) and one fix, the head of `claude/ecstatic-newton-c7koz0-fixes`. Your branch starts at the commit that your brief names,
which holds B and what is merged so far. `STATUS.md` beside this file has the state of the whole work, where the time goes, and what was rejected.

**Fixed rules**

- Objects stay B's, byte for byte, on all eight corpora: in batches and one process a file. Messages and exit codes stay the same, for invalid programs too.
- Read `AGENTS.md`, `docs/coding-style.md` and `docs/commands/wavefront.md`, then the guide of your area. One return per function, no scalar twin of a
  vector kernel, comments that say why in plain sentences.
- Work on the branch in your brief, `wf0c-next/<worker>-<topic>`. Push there only, as WIP checkpoints: after each step that works, and at
  least every 20 minutes. Open no pull request, write no comment or issue on GitHub, merge nothing, touch no other branch.
- **Time nothing on benchpress** and don't log in there. The lead runs every 9700X measurement. Say which builds you want timed and why.
- Don't start other agents or sessions.

**How to measure.** Take `research/wf0c-next/tools` from the lead's branch (`git fetch origin claude/ecstatic-newton-c7koz0 && git checkout FETCH_HEAD --
research/wf0c-next/tools`, and don't commit it). `tools/setup.sh DIR` prepares a container in a minute or two. Then `run.sh help`.

- Instruction counts are exact. Mispredictions, cache misses and cycles are a model. On the 9700X 0.19 cycles an instruction and 43 a misprediction fit all rows; `tools/top.py`, `fd.py`, `lsum.py` and `cats.py` use these.
  The kit's own model has 0.17, 26 and 8 an L1I miss. Zen 5
  loses 41 to 54% of its dispatch slots waiting for instructions, so added code costs more than its instructions say, and fewer instructions are not
  always less time. Wall time in a container only shows effects of 2% and more.
- `tools/batchfuzz.py` compares random batches with single compiles, `tools/deffuzz.py` random programs of `#define`, `#undef` and conditions with B (`MILD=1` for ones that are mostly valid). Run both for anything that touches
  preprocessing or what a batch keeps.
- Before you build something large, find the cheapest experiment that could kill it. A rejected idea is a result: say what you expected, what you
  measured and why it lost.
- `docs/measurements` in `buster14a/buster-performance` has what was tried before. Don't repeat it without a new mechanism.

**When you finish**, push, and end with a report: branch and SHA; what changed and why it is right; `run.sh objects` and `units` over all corpora;
instructions and modelled cycles against B for every corpus; the gates you ran with their results; what you rejected; and what you are not sure of.
Say plainly what you didn't check.
