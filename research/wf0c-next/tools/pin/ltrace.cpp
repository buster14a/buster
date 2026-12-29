// Every executed block of a run: 4 bytes of address, 4 bytes of size
#include "pin.H"
#include <cstdio>
#include <stdint.h>
KNOB<std::string> KnobOut(KNOB_MODE_WRITEONCE, "pintool", "o", "ltrace.out", "output");
static uint32_t buf[1 << 20]; static uint32_t n; static FILE* f;
static VOID PIN_FAST_ANALYSIS_CALL B(UINT32 a, UINT32 s) { buf[n++] = a; buf[n++] = s; if (n == 1 << 20) { fwrite(buf, 4, n, f); n = 0; } }
static VOID Trace(TRACE tr, VOID*) { for (BBL q = TRACE_BblHead(tr); BBL_Valid(q); q = BBL_Next(q)) BBL_InsertCall(q, IPOINT_BEFORE, (AFUNPTR)B, IARG_FAST_ANALYSIS_CALL, IARG_UINT32, (UINT32)BBL_Address(q), IARG_UINT32, (UINT32)BBL_Size(q), IARG_END); }
static VOID Fini(INT32, VOID*) { fwrite(buf, 4, n, f); fclose(f); }
int main(int c, char** v) { if (PIN_Init(c, v)) return 2; f = fopen(KnobOut.Value().c_str(), "wb"); TRACE_AddInstrumentFunction(Trace, 0); PIN_AddFiniFunction(Fini, 0); PIN_StartProgram(); return 0; }
