// How much of a code line runs in one stay in a 32 KiB L1I, and what other caches of the same size would miss: whole lines with full associativity, and
// pieces of 16 bytes (four pieces count as one line), which is what a perfect layout could reach.
#include "pin.H"
#include <cstdio>
#include <cstring>
#include <list>
#include <unordered_map>
#include <string>
#include <stdint.h>
KNOB<std::string> KnobOut(KNOB_MODE_WRITEONCE, "pintool", "o", "stay.out", "output");
struct Blk { ADDRINT a; UINT32 nb; };
static UINT64 t[64][8], bits[64][8]; static UINT64 age[64][8]; static UINT64 clk, miss, evicted, ran, H[9];
struct LRU { size_t cap; std::list<UINT64> q; std::unordered_map<UINT64, std::list<UINT64>::iterator> m; UINT64 miss; LRU(size_t c) : cap(c), miss(0) {}
    void hit(UINT64 l) { auto i = m.find(l); if (i != m.end()) { q.splice(q.begin(), q, i->second); return; } miss++; q.push_front(l); m[l] = q.begin(); if (q.size() > cap) { m.erase(q.back()); q.pop_back(); } } };
static LRU full(512), piece(2048), dbl(1024);
static VOID C(ADDRINT a, UINT32 n) {
    for (UINT64 l = a >> 6, z = (a + n - 1) >> 6; l <= z; l++) {
        UINT64 from = l == (a >> 6) ? (a & 63) : 0, to = l == z ? ((a + n - 1) & 63) + 1 : 64, b = (to == 64 ? ~0ull : (1ull << to) - 1) & ~((1ull << from) - 1);
        UINT32 s = l & 63; int v = 0, h = -1; for (int i = 0; i < 8; i++) { if (t[s][i] == l + 1) h = i; if (age[s][i] < age[s][v]) v = i; }
        if (h < 0) { miss++; if (t[s][v]) { int c = __builtin_popcountll(bits[s][v]); evicted++; ran += c; H[c / 8]++; } h = v; t[s][v] = l + 1; bits[s][v] = 0; }
        bits[s][h] |= b; age[s][h] = ++clk; full.hit(l); dbl.hit(l);
    }
    for (UINT64 l = a >> 4, z = (a + n - 1) >> 4; l <= z; l++) piece.hit(l);
}
static VOID Trace(TRACE tr, VOID*) { for (BBL q = TRACE_BblHead(tr); BBL_Valid(q); q = BBL_Next(q)) BBL_InsertCall(q, IPOINT_BEFORE, (AFUNPTR)C, IARG_ADDRINT, BBL_Address(q), IARG_UINT32, (UINT32)BBL_Size(q), IARG_END); }
static VOID Fini(INT32, VOID*) { FILE* f = fopen(KnobOut.Value().c_str(), "w"); fprintf(f, "misses %lu, bytes run in a stay %.1f of 64; full associativity %lu (%.2f), twice the size %lu (%.2f), pieces of 16 bytes / 4: %lu (%.2f)\n stays by bytes run:", (unsigned long)miss, (double)ran / evicted, (unsigned long)full.miss, (double)full.miss / miss, (unsigned long)dbl.miss, (double)dbl.miss / miss, (unsigned long)piece.miss / 4, piece.miss / 4.0 / miss); for (int i = 0; i < 9; i++) fprintf(f, " %.0f%%", 100.0 * H[i] / evicted); fprintf(f, "\n"); fclose(f); }
int main(int c, char** v) { if (PIN_Init(c, v)) return 1; TRACE_AddInstrumentFunction(Trace, 0); PIN_AddFiniFunction(Fini, 0); PIN_StartProgram(); return 0; }
