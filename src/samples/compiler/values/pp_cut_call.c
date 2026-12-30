// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A call that a macro's text opens and a directive interrupts. What has been read of it waits until the lines behind the directive are there, and a
// macro's own name in it isn't replaced after that either (C17 6.10.3.4p2). It was, and took parentheses of the call around it, so that these functions
// were refused.

#define PP_C_CALL(f, x) f(x
#define PP_C_DROPS(...)
#define PP_C_HALF ((())
#define PP_C_OWN(x) PP_C_CALL(PP_C_DROPS, x)
#define PP_C_KEEPS(...) + 5
#define PP_C_LIST(x) PP_C_CALL(PP_C_KEEPS, x)

int pp_cut_dropped(void)
{
    int result = 1 PP_C_OWN(PP_C_OWN PP_C_HALF)
#if 1
#endif
    ));
    result += 2;
    result *= (3 );
    result += 4;
    return result;
}

int pp_cut_kept(void)
{
    int result = 10 PP_C_LIST(PP_C_LIST PP_C_HALF)
#undef PP_C_NOTHING
    ));
    result += (100 );
    return result;
}

// The same without a directive, and with one but without the macro's own name.
int pp_cut_not(int which)
{
    int result = 1 PP_C_OWN(PP_C_OWN PP_C_HALF)
    ));
    int other = 2 PP_C_OWN(which PP_C_HALF)
#if 1
#endif
    ));
    return which ? result : other;
}
