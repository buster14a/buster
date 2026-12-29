// The 4 KiB pages of the image that a process reads, writes or runs, in the order in which it first does.
#include "pin.H"
#include <cstdio>
#include <map>
#include <vector>
#include <string>
KNOB<std::string> KnobOut(KNOB_MODE_WRITEONCE, "pintool", "o", "touch.out", "output");
static std::map<ADDRINT, int> seen; static std::vector<std::pair<ADDRINT, int> > order; static ADDRINT hi;
static VOID T(ADDRINT a, UINT32 kind) { if (a >= hi) return; ADDRINT p = a >> 12; int& s = seen[p]; if (!s) order.push_back(std::make_pair(p, (int)kind)); s |= 1 << kind; }
static VOID Trace(TRACE tr, VOID*) { for (BBL q = TRACE_BblHead(tr); BBL_Valid(q); q = BBL_Next(q)) { BBL_InsertCall(q, IPOINT_BEFORE, (AFUNPTR)T, IARG_ADDRINT, BBL_Address(q), IARG_UINT32, 0, IARG_END); BBL_InsertCall(q, IPOINT_BEFORE, (AFUNPTR)T, IARG_ADDRINT, BBL_Address(q) + BBL_Size(q) - 1, IARG_UINT32, 0, IARG_END);
    for (INS i = BBL_InsHead(q); INS_Valid(i); i = INS_Next(i)) if (INS_IsStandardMemop(i)) for (UINT32 m = 0; m < INS_MemoryOperandCount(i); m++) INS_InsertPredicatedCall(i, IPOINT_BEFORE, (AFUNPTR)T, IARG_MEMORYOP_EA, m, IARG_UINT32, INS_MemoryOperandIsWritten(i, m) ? 2 : 1, IARG_END); } }
static VOID Img(IMG img, VOID*) { if (IMG_IsMainExecutable(img)) hi = IMG_HighAddress(img) + 1; }
static VOID Fini(INT32, VOID*) { FILE* f = fopen(KnobOut.Value().c_str(), "w"); for (size_t i = 0; i < order.size(); i++) fprintf(f, "%lx %d %d\n", (unsigned long)order[i].first << 12, order[i].second, seen[order[i].first]); fclose(f); }
int main(int c, char** v) { if (PIN_Init(c, v)) return 1; IMG_AddInstrumentFunction(Img, 0); TRACE_AddInstrumentFunction(Trace, 0); PIN_AddFiniFunction(Fini, 0); PIN_StartProgram(); return 0; }
