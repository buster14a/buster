// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Labelled `#pragma pack(push/pop, id[, n])` and `_Pragma("pack(...)")` (#6809):
// named pops crossing inner pushes, repeated labels, intervening unnamed pushes, label-only pushes,
// active-pack resets, include boundaries (guarded and unguarded), #pragma/_Pragma mixing, splices,
// comments, macro operands, unmatched labels (Clang/MSVC preserve stack; GCC pops top frame),
// malformed ignored forms, struct/function bodies, depth-16 boundary, and runtime stored bytes.
#include <stddef.h>
#include <string.h>

#define PPL_DO_PRAGMA(x) _Pragma(#x)
#define PPL_PAIR(tag) struct tag { char c; double d; }
#define PPL_CD(tag) sizeof(struct tag), _Alignof(struct tag), offsetof(struct tag, d)
#define PPL_CI(tag) sizeof(struct tag), _Alignof(struct tag), offsetof(struct tag, i)

// 1. Reduced #6809 reproducer: named pop crosses an inner labelled push and restores default packing.
#pragma pack(push, outer, 2)
#pragma pack(push, inner, 1)
struct PplReproPacked
{
    char c;
    int i;
};
#pragma pack(pop, outer)
PPL_PAIR(PplReproRestored);

// 2. Repeated labels: pop matches the topmost frame with that label and preserves deeper duplicates.
#pragma pack(push, dup, 4)
#pragma pack(push, dup, 2)
#pragma pack(push, deep_inner, 1)
PPL_PAIR(PplDup1);
#pragma pack(pop, dup)
PPL_PAIR(PplDup2);
#pragma pack(pop, dup)
PPL_PAIR(PplDup3);

// 3. Intervening plain unnamed pushes between labelled frames.
#pragma pack(push, 4)
#pragma pack(push, mid_lbl, 2)
#pragma pack(push)
#pragma pack(push, 1)
PPL_PAIR(PplPlain1);
#pragma pack(pop, mid_lbl)
PPL_PAIR(PplPlain2);
#pragma pack(pop)
PPL_PAIR(PplPlain3);

// 4. Label-only push saves the current active pack without changing it.
#pragma pack(2)
#pragma pack(push, save_only)
#pragma pack(1)
PPL_PAIR(PplSave1);
#pragma pack(pop, save_only)
PPL_PAIR(PplSave2);
#pragma pack()
PPL_PAIR(PplAfterReset0);

// 5. Explicit resets (`pack()` and `pack(0)`) and `push(lbl, 0)` leave the labelled stack intact.
#pragma pack(push, rst_outer, 2)
#pragma pack(push, rst_inner, 1)
#pragma pack()
PPL_PAIR(PplRstDefault);
#pragma pack(pop, rst_inner)
PPL_PAIR(PplRstInner);
#pragma pack(0)
PPL_PAIR(PplRstZero);
#pragma pack(pop, rst_outer)
PPL_PAIR(PplRstOuter);

#pragma pack(1)
#pragma pack(push, zero_push, 0)
PPL_PAIR(PplPushZeroActive);
#pragma pack(pop, zero_push)
PPL_PAIR(PplPushZeroRestored);
#pragma pack()

// 6. Explicit pack(N) between labelled pushes: each push captures the active setting at its own point.
#pragma pack(push, mod_outer, 4)
#pragma pack(2)
#pragma pack(push, mod_inner, 1)
PPL_PAIR(PplMod1);
#pragma pack(pop, mod_inner)
PPL_PAIR(PplMod2);
#pragma pack(pop, mod_outer)
PPL_PAIR(PplMod3);

// 7. Include boundaries: unguarded pop when unmatched first, then unguarded push/pop pairs, and guarded header.
#pragma pack(4)
#include "pragma_pack_label_pop.h"
PPL_PAIR(PplHdrUnmatchedEmpty);
#pragma pack()

#include "pragma_pack_label_push.h"
PPL_PAIR(PplHdrPush1);
#include "pragma_pack_label_push.h"
#pragma pack(4)
#include "pragma_pack_label_pop.h"
PPL_PAIR(PplHdrPopTop);
#include "pragma_pack_label_pop.h"
PPL_PAIR(PplHdrPopBase);

#include "pragma_pack_label_guarded.h"
#pragma pack(push, over_guarded, 1)
#include "pragma_pack_label_guarded.h"
PPL_PAIR(PplHdrGuardedStill1);
#pragma pack(pop, guarded_lbl)
PPL_PAIR(PplHdrGuardedRestored);

// 8. Mixing `#pragma` and `_Pragma`, macro-generated `_Pragma`, prefixes, comments, splices, hex/octal/unsigned/16.
#pragma pack(push, mix_a, 2)
_Pragma("pack(push, mix_b, 1)")
struct PplMix1
{
    char c;
    int i;
};
_Pragma("pack(pop, mix_a)")
PPL_PAIR(PplMix2);

_Pragma(L"pack(push, mix_c, 4)")
#pragma pack(push /* ) */, mix_d, 0x2) /* comment */
PPL_DO_PRAGMA(pack(push, mix_e, 01))
struct PplMix3
{
    char c;
    int i;
};
#pragma pack(pop /* ) */, mix_c) // trailing line comment
PPL_PAIR(PplMix4);

#define PPL_LBL macro_lbl
#define PPL_TWO 2u
#define PPL_ID(x) x
#pragma pack(push, PPL_LBL, PPL_ID(PPL_TWO))
_Pragma("pack(pu\
sh, spl_lbl, 1)")
struct PplMacro1
{
    char c;
    int i;
};
_Pragma(u8"pack(po\
p, macro_lbl)")
PPL_PAIR(PplMacro2);

// Labels named `push`, `pop`, typedef name, struct tag, and alignment 16.
typedef int PplLabelType;
struct ppl_tag
{
    int x;
};
#pragma pack(push, push, 16)
#pragma pack(push, PplLabelType, 4)
#pragma pack(push, ppl_tag, 2)
#pragma pack(push, pop, 1)
struct PplKw1
{
    char c;
    long double ld;
};
#pragma pack(pop, PplLabelType)
struct PplKw2
{
    char c;
    long double ld;
};
#pragma pack(pop, push)
struct PplKw3
{
    char c;
    long double ld;
};

// 9. Unmatched named pop (Clang/MSVC keep stack and active pack unchanged; GCC pops the top frame)
//    and empty unnamed pop after explicit pack(2) (both GCC and Clang keep active pack 2).
#pragma pack(push, unm_outer, 2)
#pragma pack(push, unm_inner, 1)
#pragma pack(pop, never_pushed)
PPL_PAIR(PplUnm1);
#pragma pack(pop)
PPL_PAIR(PplUnm2);
#pragma pack(pop)
PPL_PAIR(PplUnm3);

// Popping an inner label that was already discarded by an outer pop is unmatched and leaves frames below intact.
#pragma pack(push, keep_base, 4)
#pragma pack(push, drop_mid, 2)
#pragma pack(push, drop_top, 1)
#pragma pack(pop, drop_mid)
PPL_PAIR(PplDrop1);
#pragma pack(pop, drop_top)
PPL_PAIR(PplDrop2);
#pragma pack(pop, keep_base)
PPL_PAIR(PplDrop3);

#pragma pack(2)
#pragma pack(pop)
PPL_PAIR(PplEmptyPop);
#pragma pack(pop, still_empty)
PPL_PAIR(PplEmptyLabelPop);
#pragma pack()

// 10. Malformed/ignored forms leave both stack and active pack unchanged.
#pragma pack(push, ok_outer, 2)
#pragma pack(show)
#pragma pack(bogus)
#pragma pack(push, bad_align, 3)
#pragma pack(push, bad_big, 32)
#pragma pack(push, 1, bad_order)
#pragma pack(push, bad_a, bad_b)
#pragma pack(pop, bad_a, bad_b)
#pragma pack(push, bad_extra, 1) extra
#pragma pack(push, bad_open, 1
PPL_PAIR(PplAfterIgnored1);
#pragma pack(pop, ok_outer)
PPL_PAIR(PplAfterIgnored2);

// 11. Exact 16-entry stack depth boundary: 16 pushes, labelled pop to 0, then 16 more pushes.
#pragma pack(push, d01, 1)
#pragma pack(push, d02, 2)
#pragma pack(push, d03, 4)
#pragma pack(push, d04, 8)
#pragma pack(push, d05, 1)
#pragma pack(push, d06, 2)
#pragma pack(push, d07, 4)
#pragma pack(push, d08, 8)
#pragma pack(push, d09, 1)
#pragma pack(push, d10, 2)
#pragma pack(push, d11, 4)
#pragma pack(push, d12, 8)
#pragma pack(push, d13, 1)
#pragma pack(push, d14, 2)
#pragma pack(push, d15, 4)
#pragma pack(push, d16, 1)
PPL_PAIR(PplDepth16A);
#pragma pack(pop, d01)
PPL_PAIR(PplDepth0A);
#pragma pack(push, e01, 2)
#pragma pack(push, e02, 1)
#pragma pack(push, e03, 4)
#pragma pack(push, e04, 8)
#pragma pack(push, e05, 2)
#pragma pack(push, e06, 1)
#pragma pack(push, e07, 4)
#pragma pack(push, e08, 8)
#pragma pack(push, e09, 2)
#pragma pack(push, e10, 1)
#pragma pack(push, e11, 4)
#pragma pack(push, e12, 8)
#pragma pack(push, e13, 2)
#pragma pack(push, e14, 1)
#pragma pack(push, e15, 4)
#pragma pack(push, e16, 2)
PPL_PAIR(PplDepth16B);
#pragma pack(pop, e01)
PPL_PAIR(PplDepth0B);

// 12. Inside struct bodies: open struct keeps opening pack, labelled pop updates stack for structs opened after.
#pragma pack(push, sb_outer, 2)
struct PplStructBody
{
    char c;
#pragma pack(push, sb_inner, 1)
    double d;
#pragma pack(pop, sb_outer)
};
PPL_PAIR(PplAfterStructBody);

// 13. Inside and across function bodies (ordinary, unused static inline, deferred static inline, always_inline).
#pragma pack(push, fn_outer, 2)
static inline int ppl_unused_inline(void)
{
#pragma pack(push, fn_unused_inner, 1)
    return 1;
}
PPL_PAIR(PplAfterUnusedInline);

static inline int ppl_deferred_pop(int x)
{
    PPL_PAIR(LocalBefore);
#pragma pack(pop, fn_outer)
    PPL_PAIR(LocalAfter);
    return x + (int)sizeof(struct LocalBefore) * 100 + (int)sizeof(struct LocalAfter);
}
PPL_PAIR(PplAfterDeferredPop);

static inline __attribute__((always_inline)) int ppl_always_inline_pack(int x)
{
#pragma pack(push, ai_outer, 2)
#pragma pack(push, ai_inner, 1)
    struct AiPacked
    {
        char c;
        int i;
    };
#pragma pack(pop, ai_outer)
    PPL_PAIR(AiRestored);
    return x + (int)sizeof(struct AiPacked) * 100 + (int)sizeof(struct AiRestored);
}
PPL_PAIR(PplAfterAlwaysInline);

int ppl_fn_body_cross(int x)
{
    int r = ppl_deferred_pop(x);
    r += ppl_always_inline_pack(x + 1) * 1000;
    r += ppl_always_inline_pack(x + 2) * 10000;
    return r;
}

// 14. Macro-expanded operands crossing 30, 32, 34, and 70 raw tokens (#6809).
#define PPL_PICK(x, ...) x
#pragma pack(push, pick_outer30, 2)
#pragma pack(push, pick_inner30, 1)
#pragma pack(pop, PPL_PICK(pick_outer30,0,0,0,0,0,0,0,0,0,0,0))
PPL_PAIR(PplPick30);
_Static_assert(sizeof(struct PplPick30) == 16, "30 raw tokens restored");

#pragma pack(push, pick_outer32, 2)
#pragma pack(push, pick_inner32, 1)
#pragma pack(pop, PPL_PICK(pick_outer32,0,0,0,0,0,0,0,0,0,0,0,0))
PPL_PAIR(PplPick32);
_Static_assert(sizeof(struct PplPick32) == 16, "32 raw tokens restored");

#pragma pack(push, pick_outer34, 2)
#pragma pack(push, pick_inner34, 1)
#pragma pack(pop, PPL_PICK(pick_outer34,0,0,0,0,0,0,0,0,0,0,0,0,0))
PPL_PAIR(PplPick34);
_Static_assert(sizeof(struct PplPick34) == 16, "34 raw tokens restored");

#pragma pack(push, pick_outer70, 2)
#pragma pack(push, pick_inner70, 1)
#pragma pack(pop, PPL_PICK(pick_outer70,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0))
PPL_PAIR(PplPick70);
_Static_assert(sizeof(struct PplPick70) == 16, "70 raw tokens restored");

// 15. Ignored #pragma pack crossing the 64-token output buffer must not double-increment __COUNTER__ (#6809).
enum
{
    PPL_CTR_BASE = __COUNTER__
};
#pragma pack(__COUNTER__,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0)
enum
{
    PPL_CTR_AFTER_30 = __COUNTER__
};
#pragma pack(__COUNTER__,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0)
enum
{
    PPL_CTR_AFTER_31 = __COUNTER__
};
#pragma pack(__COUNTER__,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0)
enum
{
    PPL_CTR_AFTER_32 = __COUNTER__
};
_Static_assert(PPL_CTR_AFTER_30 - PPL_CTR_BASE == 2, "63-token pragma advances __COUNTER__ once");
_Static_assert(PPL_CTR_AFTER_31 - PPL_CTR_AFTER_30 == 2, "65-token pragma advances __COUNTER__ once");
_Static_assert(PPL_CTR_AFTER_32 - PPL_CTR_AFTER_31 == 2, "67-token pragma advances __COUNTER__ once");

const unsigned long ppl_layouts[] = {
    PPL_CI(PplReproPacked),
    PPL_CD(PplReproRestored),
    PPL_CD(PplDup1),
    PPL_CD(PplDup2),
    PPL_CD(PplDup3),
    PPL_CD(PplPlain1),
    PPL_CD(PplPlain2),
    PPL_CD(PplPlain3),
    PPL_CD(PplSave1),
    PPL_CD(PplSave2),
    PPL_CD(PplAfterReset0),
    PPL_CD(PplRstDefault),
    PPL_CD(PplRstInner),
    PPL_CD(PplRstZero),
    PPL_CD(PplRstOuter),
    PPL_CD(PplPushZeroActive),
    PPL_CD(PplPushZeroRestored),
    PPL_CD(PplMod1),
    PPL_CD(PplMod2),
    PPL_CD(PplMod3),
    PPL_CD(PplHdrUnmatchedEmpty),
    PPL_CD(PplHdrPush1),
    PPL_CD(PplHdrPopTop),
    PPL_CD(PplHdrPopBase),
    PPL_CD(PplGuarded),
    PPL_CD(PplHdrGuardedStill1),
    PPL_CD(PplHdrGuardedRestored),
    PPL_CI(PplMix1),
    PPL_CD(PplMix2),
    PPL_CI(PplMix3),
    PPL_CD(PplMix4),
    PPL_CI(PplMacro1),
    PPL_CD(PplMacro2),
    sizeof(struct PplKw1), _Alignof(struct PplKw1), offsetof(struct PplKw1, ld),
    sizeof(struct PplKw2), _Alignof(struct PplKw2), offsetof(struct PplKw2, ld),
    sizeof(struct PplKw3), _Alignof(struct PplKw3), offsetof(struct PplKw3, ld),
    PPL_CD(PplUnm1),
    PPL_CD(PplUnm2),
    PPL_CD(PplUnm3),
    PPL_CD(PplDrop1),
    PPL_CD(PplDrop2),
    PPL_CD(PplDrop3),
    PPL_CD(PplEmptyPop),
    PPL_CD(PplEmptyLabelPop),
    PPL_CD(PplAfterIgnored1),
    PPL_CD(PplAfterIgnored2),
    PPL_CD(PplDepth16A),
    PPL_CD(PplDepth0A),
    PPL_CD(PplDepth16B),
    PPL_CD(PplDepth0B),
    PPL_CD(PplStructBody),
    PPL_CD(PplAfterStructBody),
    PPL_CD(PplAfterUnusedInline),
    PPL_CD(PplAfterDeferredPop),
    PPL_CD(PplAfterAlwaysInline),
    PPL_CD(PplPick30),
    PPL_CD(PplPick32),
    PPL_CD(PplPick34),
    PPL_CD(PplPick70),
};

unsigned long ppl_layout_count(void)
{
    return sizeof(ppl_layouts) / sizeof(ppl_layouts[0]);
}

unsigned long ppl_store_repro(unsigned char* out)
{
    struct PplReproPacked a;
    struct PplReproRestored b;
    memset(&a, 0xcc, sizeof(a));
    memset(&b, 0xdd, sizeof(b));
    a.c = 0x11;
    a.i = 0x55443322;
    b.c = 0x66;
    b.d = 1.5;
    memcpy(out, &a, sizeof(a));
    memcpy(out + sizeof(a), &b, sizeof(b));
    return sizeof(a) + sizeof(b);
}
