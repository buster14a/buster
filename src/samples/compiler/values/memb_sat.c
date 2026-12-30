// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Member-index growth fixture (#5487, #6592): 600 structs x 70 fields = 42,000 fields, more than the 32,768 places that eng->members
// starts with at most. The table grows partway through a struct. Then member_l1 is evicted, and structs from before, at and behind
// the growth are checked again via both `.`/`->` and designated initializers.

#include <stddef.h>
#include <stdint.h>

#define MS_F10(p)             \
    uint8_t f##p##_0;         \
    uint16_t f##p##_1;        \
    uint32_t f##p##_2;        \
    uint64_t f##p##_3;        \
    uint8_t f##p##_4;         \
    uint32_t f##p##_5;        \
    uint16_t f##p##_6;        \
    uint64_t f##p##_7;        \
    uint8_t f##p##_8;         \
    uint32_t f##p##_9;

#define MS_S1(id)             \
    struct MsSat##id          \
    {                         \
        MS_F10(0)             \
        MS_F10(1)             \
        MS_F10(2)             \
        MS_F10(3)             \
        MS_F10(4)             \
        MS_F10(5)             \
        MS_F10(6)             \
    };

#define MS_S10(g)             \
    MS_S1(g##0)               \
    MS_S1(g##1)               \
    MS_S1(g##2)               \
    MS_S1(g##3)               \
    MS_S1(g##4)               \
    MS_S1(g##5)               \
    MS_S1(g##6)               \
    MS_S1(g##7)               \
    MS_S1(g##8)               \
    MS_S1(g##9)

MS_S10(10)
MS_S10(11)
MS_S10(12)
MS_S10(13)
MS_S10(14)
MS_S10(15)
MS_S10(16)
MS_S10(17)
MS_S10(18)
MS_S10(19)
MS_S10(20)
MS_S10(21)
MS_S10(22)
MS_S10(23)
MS_S10(24)
MS_S10(25)
MS_S10(26)
MS_S10(27)
MS_S10(28)
MS_S10(29)
MS_S10(30)
MS_S10(31)
MS_S10(32)
MS_S10(33)
MS_S10(34)
MS_S10(35)
MS_S10(36)
MS_S10(37)
MS_S10(38)
MS_S10(39)
MS_S10(40)
MS_S10(41)
MS_S10(42)
MS_S10(43)
MS_S10(44)
MS_S10(45)
MS_S10(46)
MS_S10(47)
MS_S10(48)
MS_S10(49)
MS_S10(50)
MS_S10(51)
MS_S10(52)
MS_S10(53)
MS_S10(54)
MS_S10(55)
MS_S10(56)
MS_S10(57)
MS_S10(58)
MS_S10(59)
MS_S10(60)
MS_S10(61)
MS_S10(62)
MS_S10(63)
MS_S10(64)
MS_S10(65)
MS_S10(66)
MS_S10(67)
MS_S10(68)
MS_S10(69)

// Pass 0: materialize all 600 lazy file-scope structs (42,000 fields) via sizeof so structs 100..641 are
// parsed into eng->struct_fields and evicted from 4,096-slot member_l1 before Pass 1 touches their fields.
#define MS_MAT1(id) acc += (uint64_t)sizeof(struct MsSat##id);
#define MS_MAT10(g)  \
    MS_MAT1(g##0)    \
    MS_MAT1(g##1)    \
    MS_MAT1(g##2)    \
    MS_MAT1(g##3)    \
    MS_MAT1(g##4)    \
    MS_MAT1(g##5)    \
    MS_MAT1(g##6)    \
    MS_MAT1(g##7)    \
    MS_MAT1(g##8)    \
    MS_MAT1(g##9)

static uint64_t ms_pass0_materialize(void)
{
    uint64_t acc = 0u;
    MS_MAT10(10)
    MS_MAT10(11)
    MS_MAT10(12)
    MS_MAT10(13)
    MS_MAT10(14)
    MS_MAT10(15)
    MS_MAT10(16)
    MS_MAT10(17)
    MS_MAT10(18)
    MS_MAT10(19)
    MS_MAT10(20)
    MS_MAT10(21)
    MS_MAT10(22)
    MS_MAT10(23)
    MS_MAT10(24)
    MS_MAT10(25)
    MS_MAT10(26)
    MS_MAT10(27)
    MS_MAT10(28)
    MS_MAT10(29)
    MS_MAT10(30)
    MS_MAT10(31)
    MS_MAT10(32)
    MS_MAT10(33)
    MS_MAT10(34)
    MS_MAT10(35)
    MS_MAT10(36)
    MS_MAT10(37)
    MS_MAT10(38)
    MS_MAT10(39)
    MS_MAT10(40)
    MS_MAT10(41)
    MS_MAT10(42)
    MS_MAT10(43)
    MS_MAT10(44)
    MS_MAT10(45)
    MS_MAT10(46)
    MS_MAT10(47)
    MS_MAT10(48)
    MS_MAT10(49)
    MS_MAT10(50)
    MS_MAT10(51)
    MS_MAT10(52)
    MS_MAT10(53)
    MS_MAT10(54)
    MS_MAT10(55)
    MS_MAT10(56)
    MS_MAT10(57)
    MS_MAT10(58)
    MS_MAT10(59)
    MS_MAT10(60)
    MS_MAT10(61)
    MS_MAT10(62)
    MS_MAT10(63)
    MS_MAT10(64)
    MS_MAT10(65)
    MS_MAT10(66)
    MS_MAT10(67)
    MS_MAT10(68)
    MS_MAT10(69)
    return acc;
}

// Touch one field per struct across all 600 structs: structs 100..641 miss member_l1 and trigger lazy
// indexing of all 70 fields each. The eng->members table grows several times, the last time near struct ~451, when
// three quarters of 32,768 places are taken.
#define MS_TOUCH1(id)                                                           \
    {                                                                           \
        struct MsSat##id s;                                                     \
        s.f0_0 = (uint8_t)(id & 0xffu);                                         \
        s.f3_5 = (uint32_t)(id * 3u + 1u);                                      \
        s.f6_9 = (uint32_t)(id * 7u + 5u);                                      \
        acc += (uint64_t)s.f0_0 + (uint64_t)s.f3_5 + (uint64_t)s.f6_9 +        \
               (uint64_t)((char*)&s.f6_9 - (char*)&s);                          \
    }

#define MS_TOUCH10(g)  \
    MS_TOUCH1(g##0)    \
    MS_TOUCH1(g##1)    \
    MS_TOUCH1(g##2)    \
    MS_TOUCH1(g##3)    \
    MS_TOUCH1(g##4)    \
    MS_TOUCH1(g##5)    \
    MS_TOUCH1(g##6)    \
    MS_TOUCH1(g##7)    \
    MS_TOUCH1(g##8)    \
    MS_TOUCH1(g##9)

static uint64_t ms_pass1_index(void)
{
    uint64_t acc = 0u;
    MS_TOUCH10(10)
    MS_TOUCH10(11)
    MS_TOUCH10(12)
    MS_TOUCH10(13)
    MS_TOUCH10(14)
    MS_TOUCH10(15)
    MS_TOUCH10(16)
    MS_TOUCH10(17)
    MS_TOUCH10(18)
    MS_TOUCH10(19)
    MS_TOUCH10(20)
    MS_TOUCH10(21)
    MS_TOUCH10(22)
    MS_TOUCH10(23)
    MS_TOUCH10(24)
    MS_TOUCH10(25)
    MS_TOUCH10(26)
    MS_TOUCH10(27)
    MS_TOUCH10(28)
    MS_TOUCH10(29)
    MS_TOUCH10(30)
    MS_TOUCH10(31)
    MS_TOUCH10(32)
    MS_TOUCH10(33)
    MS_TOUCH10(34)
    MS_TOUCH10(35)
    MS_TOUCH10(36)
    MS_TOUCH10(37)
    MS_TOUCH10(38)
    MS_TOUCH10(39)
    MS_TOUCH10(40)
    MS_TOUCH10(41)
    MS_TOUCH10(42)
    MS_TOUCH10(43)
    MS_TOUCH10(44)
    MS_TOUCH10(45)
    MS_TOUCH10(46)
    MS_TOUCH10(47)
    MS_TOUCH10(48)
    MS_TOUCH10(49)
    MS_TOUCH10(50)
    MS_TOUCH10(51)
    MS_TOUCH10(52)
    MS_TOUCH10(53)
    MS_TOUCH10(54)
    MS_TOUCH10(55)
    MS_TOUCH10(56)
    MS_TOUCH10(57)
    MS_TOUCH10(58)
    MS_TOUCH10(59)
    MS_TOUCH10(60)
    MS_TOUCH10(61)
    MS_TOUCH10(62)
    MS_TOUCH10(63)
    MS_TOUCH10(64)
    MS_TOUCH10(65)
    MS_TOUCH10(66)
    MS_TOUCH10(67)
    MS_TOUCH10(68)
    MS_TOUCH10(69)
    return acc;
}

// Evict member_l1 completely by touching all 70 fields across 70 distinct structs (4,900 distinct keys > 4,096).
#define MS_EVICT_F10(s, p) \
    acc += (uint64_t)((char*)&(s).f##p##_0 - (char*)&(s)) + \
           (uint64_t)((char*)&(s).f##p##_1 - (char*)&(s)) + \
           (uint64_t)((char*)&(s).f##p##_2 - (char*)&(s)) + \
           (uint64_t)((char*)&(s).f##p##_3 - (char*)&(s)) + \
           (uint64_t)((char*)&(s).f##p##_4 - (char*)&(s)) + \
           (uint64_t)((char*)&(s).f##p##_5 - (char*)&(s)) + \
           (uint64_t)((char*)&(s).f##p##_6 - (char*)&(s)) + \
           (uint64_t)((char*)&(s).f##p##_7 - (char*)&(s)) + \
           (uint64_t)((char*)&(s).f##p##_8 - (char*)&(s)) + \
           (uint64_t)((char*)&(s).f##p##_9 - (char*)&(s));

#define MS_EVICT1(id)          \
    {                          \
        struct MsSat##id ev;   \
        MS_EVICT_F10(ev, 0)    \
        MS_EVICT_F10(ev, 1)    \
        MS_EVICT_F10(ev, 2)    \
        MS_EVICT_F10(ev, 3)    \
        MS_EVICT_F10(ev, 4)    \
        MS_EVICT_F10(ev, 5)    \
        MS_EVICT_F10(ev, 6)    \
    }

#define MS_EVICT10(g)  \
    MS_EVICT1(g##0)    \
    MS_EVICT1(g##1)    \
    MS_EVICT1(g##2)    \
    MS_EVICT1(g##3)    \
    MS_EVICT1(g##4)    \
    MS_EVICT1(g##5)    \
    MS_EVICT1(g##6)    \
    MS_EVICT1(g##7)    \
    MS_EVICT1(g##8)    \
    MS_EVICT1(g##9)

static uint64_t ms_evict_l1(void)
{
    uint64_t acc = 0u;
    MS_EVICT10(20)
    MS_EVICT10(21)
    MS_EVICT10(22)
    MS_EVICT10(23)
    MS_EVICT10(24)
    MS_EVICT10(25)
    MS_EVICT10(26)
    return acc;
}

// Re-check early structs, some behind the last growth (460..474), and later ones AFTER member_l1 eviction,
// covering both wf_member_lookup_l2 (`.`/`->`) and wf_member_lookup_l2_fi (designated initializers).
#define MS_VERIFY1(id)                                                                                 \
    {                                                                                                  \
        struct MsSat##id v = {                                                                         \
            .f0_0 = (uint8_t)(id & 0xffu),                                                             \
            .f2_3 = UINT64_C(0x100000000) + (uint64_t)id,                                              \
            .f4_7 = UINT64_C(0x200000000) + (uint64_t)(id * 11u),                                      \
            .f6_9 = (uint32_t)(id * 13u + 9u),                                                         \
        };                                                                                             \
        struct MsSat##id* p = &v;                                                                      \
        acc += (uint64_t)p->f0_0 + p->f2_3 + p->f4_7 + (uint64_t)p->f6_9;                              \
        acc += (uint64_t)((char*)&p->f2_3 - (char*)p) * 3u +                                           \
               (uint64_t)((char*)&p->f4_7 - (char*)p) * 5u +                                           \
               (uint64_t)((char*)&p->f6_9 - (char*)p) * 7u;                                            \
    }

uint64_t memb_sat_run(void)
{
    uint64_t acc = ms_pass0_materialize();
    acc += ms_pass1_index();
    acc ^= ms_evict_l1();
    MS_VERIFY1(100)
    MS_VERIFY1(105)
    MS_VERIFY1(350)
    MS_VERIFY1(560)
    MS_VERIFY1(561)
    MS_VERIFY1(562)
    MS_VERIFY1(563)
    MS_VERIFY1(564)
    MS_VERIFY1(565)
    MS_VERIFY1(566)
    MS_VERIFY1(567)
    MS_VERIFY1(568)
    MS_VERIFY1(569)
    MS_VERIFY1(570)
    MS_VERIFY1(574)
    MS_VERIFY1(599)
    MS_VERIFY1(650)
    MS_VERIFY1(699)
    return acc;
}
