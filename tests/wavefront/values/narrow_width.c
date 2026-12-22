// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Access widths of char and short call arguments read from volatile and _Atomic objects (#5747): the caller reads the
// whole object, then converts the value, so no access is narrowed. The values suite disassembles wavefront's object and
// rejects a byte or word load from memory in any nw_ function: one call through each path of the direct call (a leaf,
// the single computed argument, its p->field form, a multi-argument call) and the full path.

int nw_take_u8(unsigned char v);
int nw_take_s16(short v);
int nw_take3(unsigned char a, unsigned char b, short c);

extern volatile int nw_vol_int;
extern volatile long nw_vol_long;
extern _Atomic int nw_atomic_int;

struct NwRegs
{
    volatile unsigned ctl;
    volatile unsigned long data;
};

int nw_vol_global(void)
{
    return nw_take_u8(nw_vol_int);
}

int nw_vol_global_long(void)
{
    return nw_take_s16(nw_vol_long);
}

int nw_vol_deref(volatile int* p)
{
    return nw_take_u8(*p);
}

int nw_vol_field(struct NwRegs* r)
{
    return nw_take_s16(r->data);
}

int nw_vol_local(int x)
{
    volatile int v = x;
    return nw_take_u8(v);
}

int nw_vol_multi(volatile long* p, int a, int b)
{
    return nw_take3(a + 1, b + 1, *p);
}

int nw_atomic_global(void)
{
    return nw_take_u8(nw_atomic_int);
}
