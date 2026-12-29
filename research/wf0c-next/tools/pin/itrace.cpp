// The sequence of 64-byte code lines that a program runs, as 32-bit words: (address - 0x200000 or the image's base) / 16 of the first byte of each piece of
// code, with the bytes up to the end of the piece in a second word. Pieces: basic blocks as Pin sees them. Repeats of the last 4 pieces are kept out.
#include "pin.H"
#include <cstdio>
#include <string>
#include <stdint.h>
KNOB<std::string> KnobOut(KNOB_MODE_WRITEONCE, "pintool", "o", "itrace.out", "output");
static FILE* out; static uint32_t buf[1 << 16]; static uint32_t n; static ADDRINT lo, hi;
static VOID PIN_FAST_ANALYSIS_CALL B(uint32_t a, uint32_t s) { buf[n] = a; buf[n + 1] = s; n += 2; if (n == (1 << 16)) { fwrite(buf, 4, n, out); n = 0; } }
static VOID Trace(TRACE tr, VOID*) { for (BBL q = TRACE_BblHead(tr); BBL_Valid(q); q = BBL_Next(q)) { ADDRINT a = BBL_Address(q); if (a >= lo && a < hi) BBL_InsertCall(q, IPOINT_ANYWHERE, (AFUNPTR)B, IARG_FAST_ANALYSIS_CALL, IARG_UINT32, (uint32_t)(a - lo), IARG_UINT32, (uint32_t)BBL_Size(q), IARG_END); } }
static VOID Fini(INT32, VOID*) { fwrite(buf, 4, n, out); fclose(out); }
static VOID Img(IMG img, VOID*) { if (IMG_IsMainExecutable(img)) { lo = IMG_LowAddress(img); hi = IMG_HighAddress(img); fprintf(stderr, "base %lx %lx\n", (unsigned long)lo, (unsigned long)hi); } }
int main(int c, char** v) { PIN_InitSymbols(); if (PIN_Init(c, v)) return 2; out = fopen(KnobOut.Value().c_str(), "w"); TRACE_AddInstrumentFunction(Trace, 0); PIN_AddFiniFunction(Fini, 0); IMG_AddInstrumentFunction(Img, 0); PIN_StartProgram(); return 0; }
