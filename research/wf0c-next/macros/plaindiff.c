// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// plaindiff.c: wf_dm_plain_item against the slow reader (wf_dm_item_end_cold, wf_dm_item_cold) on random token streams, right and wrong ones. Two differences are meant and
// left out: `T (f)(params);` may wait only for the masks, and `* inline` and the like, which is no C, is known only to them.
//     clang $(BUSTER_HOST_ARCH=vector ./build.sh print-host-flags | tr '\\0' ' ') -O2 -w -fno-strict-aliasing -fsigned-char -fno-pie -no-pie -Isrc plaindiff.c -lm; ./a.out SEED COUNT
#define BUSTER_WF_ENABLE_TRACE 0
#include <buster/compiler/unit.c>
static uint64_t st;
static uint32_t rnd(uint32_t n) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; return (uint32_t)((st * UINT64_C(0x9e3779b97f4a7c15)) >> 33) % n; }
static const uint8_t soup[] = { 1,1,1,1,1,58,58,16,17,16,17,20,21,18,19,22,22,22,23,23,32,2,2,26,3,57, 64,65,66,67,68,69,70,71,72,73,74,75,75,76,77,77,77,78,79,80,81,95,96,97,98,99,100,102,103,103,103,104,105,106,107,108,109,110,111,154, 82 };
static uint8_t k[1u << 12]; static uint32_t d[1u << 12]; static uint32_t n;
static void put(uint8_t t) { k[n] = t; d[n] = t == 1u ? 1u + rnd(40u) : rnd(50u); n += 1u; }
static void any(uint32_t c) { for (uint32_t i = 0; i < c; i += 1u) put(soup[rnd(sizeof soup)]); }
static void group(uint32_t depth) { put(16); for (uint32_t c = rnd(6u); c; c -= 1u) { if (depth < 3u && rnd(5u) == 0u) group(depth + 1u); else { uint8_t t = soup[rnd(sizeof soup)]; if (t >= 16u && t <= 22u && rnd(12u)) t = 1; put(t); } } put(17); }
static void attr(void) { put(103); put(16); group(1); put(17); }
static void item(void)
{
    static const uint8_t type[] = { 64,65,66,67,68,69,70,71,95,96,97,106,107 }, qual[] = { 75,76,77,77,77,78,79,80,81,104,108 };
    for (uint32_t c = rnd(3u); c; c -= 1u) { if (rnd(6u) == 0u) attr(); else put(qual[rnd(sizeof qual)]); }
    if (rnd(12u) == 0u) { put((uint8_t)(72u + rnd(3u))); if (rnd(4u)) put(1); if (rnd(3u) == 0u) { put(18); any(rnd(4u)); put(19); } }
    else if (rnd(14u) == 0u) { put(111); group(0); }
    else if (rnd(3u) == 0u) put(1); else for (uint32_t c = 1u + rnd(3u); c; c -= 1u) put(type[rnd(sizeof type)]);
    for (uint32_t c = rnd(3u); c; c -= 1u) { const uint32_t w = rnd(5u); if (w < 2u) put(58); else if (w == 2u) put(qual[rnd(sizeof qual)]); else if (w == 3u && rnd(4u) == 0u) attr(); }
    const uint32_t f = rnd(8u);
    if (f < 3u) { put(1); group(0); } else if (f < 5u) { put(16); if (rnd(4u) == 0u) put(58); put(1); put(17); if (rnd(4u)) group(0); } else { put(1); if (rnd(4u) == 0u) { put(20); any(rnd(3u)); put(21); } }
    for (uint32_t c = rnd(3u); c; c -= 1u) { const uint32_t w = rnd(6u); if (w < 3u) attr(); else if (w == 3u) { put(105); group(0); } else if (w == 4u) put(soup[rnd(sizeof soup)]); }
    if (rnd(14u) == 0u) { put(23); put(1); }
    if (rnd(16u) == 0u) { put(32); put(2); }
    if (rnd(12u) == 0u) { put(18); any(rnd(4u)); put(19); } else if (rnd(20u)) put(22);
}
int main(int argc, char** argv)
{
    st = strtoull(argv[1], NULL, 0) * 2u + 1u; const uint64_t count = strtoull(argv[2], NULL, 0); (void)argc;
    WfDemand* const dm = calloc(1, sizeof *dm); WfHdrIdent* const ids = calloc(256, sizeof *ids); dm->ids = ids;
    dm->refs = calloc(1u << 16, sizeof *dm->refs); dm->refs_cap = 1u << 16; dm->marks = aligned_alloc(64, 1u << 20); dm->marks_cap = 1u << 13;
    uint64_t items = 0, plains = 0, bad = 0, streams = 0;
    for (uint64_t t = 0; t < count; t += 1u)
    {
        n = 0; const uint32_t many = 1u + rnd(9u); for (uint32_t c = 0; c < many; c += 1u) { if (rnd(12u) == 0u) any(rnd(20u)); else item(); }
        if (n == 0u) continue; for (uint32_t c = rnd(3u); c && rnd(3u) == 0u; c -= 1u) k[rnd(n)] = soup[rnd(sizeof soup)];
        memset(k + n, 0, 64); for (uint32_t c = 0; c < 64u; c += 1u) ids[c].attr = (uint8_t)(rnd(3u) ? 1u : 1u + rnd(4u));
        bool pragmas; if (!wf_dm_marks_cold(dm, k, n, &pragmas)) continue;
        streams += 1u;
        for (uint32_t i = 0; i < n;)
        {
            uint32_t name = 0; bool waits = false; uint64_t attributes = 0; bool body = false;
            WfDmScan a = { .dm = dm, .k = k, .d = d, .eng = NULL, .at = dm->marks }; WfDmScan b = a;
            const uint32_t e1 = wf_dm_plain_item(k, dm->marks, i, n, &name, &waits, &attributes);
            const bool pragma = k[i] == WF_TOK_PRAGMA_PACK; const uint32_t e = pragma ? i + 1u : wf_dm_item_end_cold(k, dm->marks, i, n, &body); items += 1u;
            if (e1 != 0u)
            {
                plains += 1u; a.ok = true; a.waits = waits; a.marks = false;
                for (uint64_t left = attributes; left != 0u; left &= left - 1u) { const uint32_t at = i + (uint32_t)__builtin_ctzll(left); if (at < n && k[at] == WF_TOK_IDENT) wf_dm_attribute_name(&a, d[at]); }
                if (e != 0u && !pragma) wf_dm_item_cold(&b, i, e, body);
                dm->ref_count = 0; for (uint32_t c = 0; c < 64u; c += 1u) { ids[c].head = 0; ids[c].tag_kinds = 0; }
                const bool proto = name + 2u < n && k[name - 1u] == WF_TOK_LPAREN && k[name + 1u] == WF_TOK_RPAREN && k[name + 2u] == WF_TOK_LPAREN; b.waits = proto ? a.waits : b.waits; // the slow reader is only careful there
                const bool same = e == e1 && !body && !pragma && k[i] != WF_TOK_KW_STATIC_ASSERT && b.ok && a.waits == b.waits && a.marks == b.marks && a.whole == b.whole && b.declared_n == 1u && b.declared[0] == d[name] && k[name] == WF_TOK_IDENT;
                bool star = false, late = false; for (uint32_t c = i; c < e1; c += 1u) { star = star || k[c] == WF_TOK_STAR; late = late || (star && (k[c] == WF_TOK_KW_INLINE || k[c] == WF_TOK_KW_EXTENSION || k[c] == WF_TOK_KW_NORETURN)); } static uint64_t lates; if (!same && !b.ok && late) { lates += 1u; if (lates % 4000u == 0u) printf("(%lu with a late specifier)\n", (unsigned long)lates); }
                else if (!same) { bad += 1u; if (bad <= 12u) { printf("i %u e %u slow %u body %d ok %d waits %d/%d marks %d/%d whole %d/%d declared %u: %u name %u|", i, e1, e, body, b.ok, a.waits, b.waits, a.marks, b.marks, a.whole, b.whole, b.declared_n, b.declared[0], d[name]); for (uint32_t c = i; c < e1 && c < i + 64u; c += 1u) printf(k[c] == 1 ? " %u:%u" : " %u", k[c], d[c]); printf("\n"); } }
            }
            i = e != 0u ? e : n;
        }
    }
    printf("%lu streams, %lu items, %lu plain, %lu different\n", (unsigned long)streams, (unsigned long)items, (unsigned long)plains, (unsigned long)bad);
    return bad != 0;
}
