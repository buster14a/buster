// Loads that no single store can forward to, for one process under Intel Pin: some of their bytes were written less than -window
// instructions ago, and the last store that did so doesn't cover the whole load. Such a load waits until the stores are in the cache.
//   pin -t stlf.so -window 160 -o OUT -- PROGRAM ARGS
// OUT has one line a load: its address, how often it ran, how often it had to wait, and the address of the store it last waited for.
// A model: it knows no cycles, and a fixed window makes it count some loads up to eight times too often (tools/stlf.py).
#include "pin.H"
#include <cstdio>
#include <string>
#include <vector>
#include <stdint.h>
KNOB<std::string> KnobOut(KNOB_MODE_WRITEONCE, "pintool", "o", "stlf.out", "output");
KNOB<UINT32> KnobWindow(KNOB_MODE_WRITEONCE, "pintool", "window", "160", "instructions that a store takes to the cache");
struct Load { ADDRINT pc; UINT64 n, waits; ADDRINT from; };
struct Store { ADDRINT a, pc; UINT32 n; UINT64 t; };
#define STORES 4096u
#define BYTES (1u << 20)
static std::vector<Load*> loads; static Store ring[STORES]; static UINT64 stores, now, window;
static struct { ADDRINT a; UINT64 s; } last[BYTES]; // by byte: the number of the store that wrote it, + 1
static VOID PIN_FAST_ANALYSIS_CALL Tick(UINT32 n) { now += n; }
static VOID PIN_FAST_ANALYSIS_CALL Wrote(ADDRINT pc, ADDRINT a, UINT32 n) { Store* s = &ring[stores % STORES]; s->a = a; s->pc = pc; s->n = n; s->t = now; stores++; for (UINT32 i = 0; i < n; i++) { UINT32 k = (a + i) & (BYTES - 1); last[k].a = a + i; last[k].s = stores; } }
static VOID PIN_FAST_ANALYSIS_CALL Read(Load* l, ADDRINT a, UINT32 n) {
    l->n++; UINT64 s = 0;
    for (UINT32 i = 0; i < n; i++) { UINT32 k = (a + i) & (BYTES - 1); if (last[k].a == a + i && last[k].s > s) s = last[k].s; }
    if (s && stores - s < STORES) { Store* w = &ring[(s - 1) % STORES]; if (now - w->t < window && !(w->a <= a && a + n <= w->a + w->n)) { l->waits++; l->from = w->pc; } }
}
static VOID Trace(TRACE tr, VOID*) {
    for (BBL q = TRACE_BblHead(tr); BBL_Valid(q); q = BBL_Next(q)) {
        BBL_InsertCall(q, IPOINT_BEFORE, (AFUNPTR)Tick, IARG_FAST_ANALYSIS_CALL, IARG_UINT32, BBL_NumIns(q), IARG_END);
        for (INS i = BBL_InsHead(q); INS_Valid(i); i = INS_Next(i)) {
            if (!INS_IsStandardMemop(i)) continue;
            for (UINT32 m = 0; m < INS_MemoryOperandCount(i); m++) { UINT32 n = INS_MemoryOperandSize(i, m); if (!n || n > 64) continue;
                if (INS_MemoryOperandIsRead(i, m)) { Load* l = new Load(); l->pc = INS_Address(i); l->n = l->waits = 0; l->from = 0; loads.push_back(l); INS_InsertPredicatedCall(i, IPOINT_BEFORE, (AFUNPTR)Read, IARG_FAST_ANALYSIS_CALL, IARG_PTR, l, IARG_MEMORYOP_EA, m, IARG_UINT32, n, IARG_END); }
                if (INS_MemoryOperandIsWritten(i, m)) INS_InsertPredicatedCall(i, IPOINT_BEFORE, (AFUNPTR)Wrote, IARG_FAST_ANALYSIS_CALL, IARG_INST_PTR, IARG_MEMORYOP_EA, m, IARG_UINT32, n, IARG_END); } } }
}
static VOID Fini(INT32, VOID*) { FILE* f = fopen(KnobOut.Value().c_str(), "a"); for (size_t i = 0; i < loads.size(); i++) { Load* l = loads[i]; if (l->waits) fprintf(f, "%lx %lu %lu %lx\n", (unsigned long)l->pc, (unsigned long)l->n, (unsigned long)l->waits, (unsigned long)l->from); } fclose(f); }
int main(int c, char** v) { if (PIN_Init(c, v)) return 2; window = KnobWindow.Value(); TRACE_AddInstrumentFunction(Trace, 0); PIN_AddFiniFunction(Fini, 0); PIN_StartProgram(); return 0; }
