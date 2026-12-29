// The 64-byte lines that a program's own instructions read or write in [LO, HI), by Pin: LINE-ADDRESS READS WRITES, one a line.
#include "pin.H"
#include <cstdio>
#include <string>
#include <map>
KNOB<std::string> KnobOut(KNOB_MODE_WRITEONCE, "pintool", "o", "lines.out", "output"); KNOB<ADDRINT> KnobLo(KNOB_MODE_WRITEONCE, "pintool", "lo", "0", "start"); KNOB<ADDRINT> KnobHi(KNOB_MODE_WRITEONCE, "pintool", "hi", "0", "end");
static std::map<ADDRINT, std::pair<UINT64, UINT64> > M; static ADDRINT lo, hi;
static VOID R(ADDRINT a, UINT32 n) { for (ADDRINT l = a >> 6; l <= (a + n - 1) >> 6; l++) if ((l << 6) >= lo && (l << 6) < hi) M[l << 6].first++; }
static VOID W(ADDRINT a, UINT32 n) { for (ADDRINT l = a >> 6; l <= (a + n - 1) >> 6; l++) if ((l << 6) >= lo && (l << 6) < hi) M[l << 6].second++; }
static VOID Ins(INS i, VOID*) { if (!INS_IsStandardMemop(i)) return; for (UINT32 m = 0; m < INS_MemoryOperandCount(i); m++) { if (INS_MemoryOperandIsRead(i, m)) INS_InsertPredicatedCall(i, IPOINT_BEFORE, (AFUNPTR)R, IARG_MEMORYOP_EA, m, IARG_UINT32, (UINT32)INS_MemoryOperandSize(i, m), IARG_END); if (INS_MemoryOperandIsWritten(i, m)) INS_InsertPredicatedCall(i, IPOINT_BEFORE, (AFUNPTR)W, IARG_MEMORYOP_EA, m, IARG_UINT32, (UINT32)INS_MemoryOperandSize(i, m), IARG_END); } }
static VOID Fini(INT32, VOID*) { FILE* o = fopen(KnobOut.Value().c_str(), "a"); for (std::map<ADDRINT, std::pair<UINT64, UINT64> >::iterator i = M.begin(); i != M.end(); ++i) fprintf(o, "%lx %lu %lu\n", (long)i->first, (long)i->second.first, (long)i->second.second); fclose(o); }
int main(int c, char** v) { if (PIN_Init(c, v)) return 2; lo = KnobLo.Value(); hi = KnobHi.Value(); INS_AddInstrumentFunction(Ins, 0); PIN_AddFiniFunction(Fini, 0); PIN_StartProgram(); return 0; }
