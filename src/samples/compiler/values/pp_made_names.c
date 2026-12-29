// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Names that `##` makes in a macro's text without a parameter, so that they are known before the macro is used:
// - one that becomes a macro's only after the first use, and is none again later;
// - one in the middle of a chain that is a macro's, which isn't replaced there, as in `a ## b ## c` with `ab`. It was read as __FILE__.

#define PP_M_JOIN_(x, y) x##y
#define PP_M_JOIN(x, y) PP_M_JOIN_(x, y)
#define PP_M_ID(x) x

enum
{
    pp_m_ab = 1,
    pp_m_abc = 2,
    pp_m_ = 3,
};

#define PP_M_TEXT pp_m_##ab
#define PP_M_CALL PP_M_JOIN(pp_m_, ab)
#define PP_M_ARG PP_M_ID(pp_m_##ab)
#define PP_M_OUTER (PP_M_CALL + 10)
#define PP_M_WORD PP_M_JOIN(sho, rt)

const int pp_made_names_first[] = { PP_M_TEXT, PP_M_CALL, PP_M_ARG, PP_M_OUTER, (int)sizeof(PP_M_WORD) };

#define pp_m_ab 5
#define short char
const int pp_made_names_second[] = { PP_M_TEXT, PP_M_CALL, PP_M_ARG, PP_M_OUTER, (int)sizeof(PP_M_WORD) };

#undef pp_m_ab
#undef short
const int pp_made_names_third[] = { PP_M_TEXT, PP_M_CALL, PP_M_ARG, PP_M_OUTER, (int)sizeof(PP_M_WORD) };

#define pp_m_ab(x) (x * 7)
const int pp_made_names_fourth[] = { PP_M_TEXT (3), PP_M_CALL (4), PP_M_ARG (5), PP_M_OUTER };

#define PP_M_CHAIN pp_m_##ab##c
#define PP_M_CHAINS PP_M_JOIN(pp_m_##ab, c)
#define PP_M_NUMBER 1##0##0
#define PP_M_NUMBERS PP_M_CHAIN + 1##2
const int pp_made_names_chain[] = { PP_M_CHAIN, PP_M_CHAINS, PP_M_NUMBER, PP_M_NUMBERS };
#undef pp_m_ab
#define pp_m_ab pp_m_ab
const int pp_made_names_own[] = { PP_M_CHAIN, PP_M_CHAINS, PP_M_TEXT };
