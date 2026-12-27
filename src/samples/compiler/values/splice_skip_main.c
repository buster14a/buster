// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of splice_skip.c (and of its CRLF copy); the values suite builds this with clang.

#include <stdio.h>
int sk_guard(void);
int sk_01(void);
int sk_02(void);
int sk_03(void);
int sk_04(void);
int sk_05(void);
int sk_06(void);
int sk_07(void);
int sk_08(void);
int sk_09(void);
int sk_10(void);
int sk_11(void);
int sk_12(void);
int sk_13(void);
int sk_14(void);
int sk_15(void);
int sk_16(void);
int sk_17(void);
int sk_18(void);
int sk_19(void);
int sk_20(void);
int sk_21(void);
int sk_22(void);
int sk_23(void);
int sk_24(void);
int sk_25(void);
int sk_26(void);
int sk_27(void);
int sk_28(void);
int sk_29(void);
int sk_30(void);
int sk_31(void);
int sk_32(void);
int sk_33(void);
int sk_34(void);
int sk_35(void);
int sk_36(void);
int sk_37(void);
int sk_38(void);
int sk_39(void);
int sk_40(void);
int sk_41(void);
int sk_42(void);
int sk_43(void);
int sk_44(void);
int sk_45(void);
int sk_46(void);
int sk_47(void);
int sk_48(void);
int sk_49(void);
int sk_50(void);
int sk_51(void);
int sk_52(void);
int sk_53(void);
int sk_54(void);
int sk_55(void);
int sk_56(void);
int sk_57(void);
int sk_58(void);
int sk_59(void);
int sk_60(void);
int sk_61(void);
int sk_62(void);
int sk_63(void);
int sk_64(void);
int sk_65(void);
int sk_66(void);
int sk_67(void);
int sk_68(void);
int sk_69(void);
int sk_70(void);
int sk_71(void);
int sk_72(void);
int sk_73(void);
int sk_74(void);
int sk_75(void);
int sk_76(void);
int sk_77(void);
int sk_78(void);
int sk_79(void);
int sk_80(void);
int sk_81(void);
int sk_82(void);
int sk_83(void);
int sk_84(void);
int sk_85(void);
int sk_86(void);
int sk_87(void);
int sk_88(void);
int sk_89(void);
int sk_90(void);
int sk_91(void);
int sk_92(void);
int sk_93(void);
int sk_94(void);
int sk_95(void);
int sk_96(void);
int sk_97(void);
int sk_98(void);
int sk_99(void);
int sk_100(void);
int sk_101(void);
int sk_102(void);
int sk_103(void);
int sk_104(void);
int sk_105(void);
int sk_106(void);
int sk_107(void);
int sk_108(void);
int sk_109(void);
int sk_110(void);
int sk_111(void);
int sk_112(void);
int sk_113(void);
int sk_114(void);
int sk_115(void);
int sk_116(void);
int sk_117(void);
int sk_118(void);
int sk_119(void);
int sk_120(void);
int sk_121(void);
int sk_122(void);
int sk_123(void);
int sk_124(void);
int sk_125(void);
static int (*const cases[])(void) = {
    sk_01,
    sk_02,
    sk_03,
    sk_04,
    sk_05,
    sk_06,
    sk_07,
    sk_08,
    sk_09,
    sk_10,
    sk_11,
    sk_12,
    sk_13,
    sk_14,
    sk_15,
    sk_16,
    sk_17,
    sk_18,
    sk_19,
    sk_20,
    sk_21,
    sk_22,
    sk_23,
    sk_24,
    sk_25,
    sk_26,
    sk_27,
    sk_28,
    sk_29,
    sk_30,
    sk_31,
    sk_32,
    sk_33,
    sk_34,
    sk_35,
    sk_36,
    sk_37,
    sk_38,
    sk_39,
    sk_40,
    sk_41,
    sk_42,
    sk_43,
    sk_44,
    sk_45,
    sk_46,
    sk_47,
    sk_48,
    sk_49,
    sk_50,
    sk_51,
    sk_52,
    sk_53,
    sk_54,
    sk_55,
    sk_56,
    sk_57,
    sk_58,
    sk_59,
    sk_60,
    sk_61,
    sk_62,
    sk_63,
    sk_64,
    sk_65,
    sk_66,
    sk_67,
    sk_68,
    sk_69,
    sk_70,
    sk_71,
    sk_72,
    sk_73,
    sk_74,
    sk_75,
    sk_76,
    sk_77,
    sk_78,
    sk_79,
    sk_80,
    sk_81,
    sk_82,
    sk_83,
    sk_84,
    sk_85,
    sk_86,
    sk_87,
    sk_88,
    sk_89,
    sk_90,
    sk_91,
    sk_92,
    sk_93,
    sk_94,
    sk_95,
    sk_96,
    sk_97,
    sk_98,
    sk_99,
    sk_100,
    sk_101,
    sk_102,
    sk_103,
    sk_104,
    sk_105,
    sk_106,
    sk_107,
    sk_108,
    sk_109,
    sk_110,
    sk_111,
    sk_112,
    sk_113,
    sk_114,
    sk_115,
    sk_116,
    sk_117,
    sk_118,
    sk_119,
    sk_120,
    sk_121,
    sk_122,
    sk_123,
    sk_124,
    sk_125,
};
int main(void)
{
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        printf("sk_%02u %d\n", i + 1, cases[i]());
    }
    printf("sk_guard %d\n", sk_guard());
    return 0;
}
