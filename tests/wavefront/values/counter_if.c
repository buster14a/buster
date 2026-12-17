// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __COUNTER__ read by #if and #elif (#5317): every expansion, in text or in a directive, directly or through a
// macro, gets the number of expansions before it in source order, as clang's does, at every tile target. Each arm
// that a wrong order would pick records a different value. Comments give clang's values.

// 1. Text, then a directive in the same tile.
enum { ci_a = __COUNTER__ };            // 0
#if __COUNTER__ == 1
int ci_selected = 1;
#else
int ci_selected = 0;
#endif

// 2. Text uses before and after the directive.
int ci_x0 = __COUNTER__;                // 2
int ci_x1 = __COUNTER__;                // 3
#if __COUNTER__ == 4
int ci_ok = 1;
#else
int ci_ok = 0;
#endif
int ci_x3 = __COUNTER__;                // 5

// 3. Through function-like and object-like macros, in text and in the directive.
#define CI_F() __COUNTER__
#define CI_C __COUNTER__
#define CI_IS(n) (CI_F() == (n))
int ci_y0 = CI_F();                     // 6
#if CI_F() == 7 && CI_C == 8
int ci_okf = 1;
#else
int ci_okf = 0;
#endif
int ci_y1 = CI_C;                       // 9
#  if CI_IS(10)
int ci_okm = 1;
#  else
int ci_okm = 0;
#  endif

// 4. #elif: after a false #if that read the counter, in a skipped #if 0 and #ifdef, and a chain of them.
int ci_e0 = __COUNTER__;                // 11
#if __COUNTER__ == 999
int ci_elif = -1;
#elif __COUNTER__ == 13
int ci_elif = 1;
#else
int ci_elif = 0;
#endif
int ci_e1 = __COUNTER__;                // 14
#if 0
int ci_elif0 = -1;
#elif CI_F() == 15
int ci_elif0 = 1;
#else
int ci_elif0 = 0;
#endif
int ci_e2 = __COUNTER__;                // 16
#ifdef CI_NOT_DEFINED
int ci_elifd = -1;
#  elif __COUNTER__ == 17
int ci_elifd = 1;
#else
int ci_elifd = 0;
#endif
int ci_e3 = __COUNTER__;                // 18
#if 0
int ci_chain = -1;
#elif __COUNTER__ == 99
int ci_chain = -2;
#elif CI_C == 20
int ci_chain = 1;
#elif __COUNTER__ == 21
int ci_chain = -3;
#else
int ci_chain = 0;
#endif
int ci_e4 = __COUNTER__;                // 21

// 5. Two directives that read the counter in one tile, with text between and after them, in a function body.
int ci_body(int* out)
{
    int t0 = __COUNTER__;               // 22
#if __COUNTER__ == 23
    int t1 = __COUNTER__ * 100;         // 2400
#else
    int t1 = -1;
#endif
    int t2 = CI_F();                    // 25
#if CI_IS(26)
    int t3 = __COUNTER__ * 100;         // 2700
#elif 1
    int t3 = -1;
#endif
    int t4 = __COUNTER__;               // 28
    out[0] = t0;
    out[1] = t1;
    out[2] = t2;
    out[3] = t3;
    out[4] = t4;
    return 5;
}

// 6. Far: 300 declarations between the text use and the directive, which tile targets 16 to 80 put in other tiles.
int ci_far0 = __COUNTER__;              // 29
int ci_pad0, ci_pad1, ci_pad2, ci_pad3, ci_pad4, ci_pad5, ci_pad6, ci_pad7, ci_pad8, ci_pad9;
int ci_pad10, ci_pad11, ci_pad12, ci_pad13, ci_pad14, ci_pad15, ci_pad16, ci_pad17, ci_pad18, ci_pad19;
int ci_pad20, ci_pad21, ci_pad22, ci_pad23, ci_pad24, ci_pad25, ci_pad26, ci_pad27, ci_pad28, ci_pad29;
int ci_pad30, ci_pad31, ci_pad32, ci_pad33, ci_pad34, ci_pad35, ci_pad36, ci_pad37, ci_pad38, ci_pad39;
int ci_pad40, ci_pad41, ci_pad42, ci_pad43, ci_pad44, ci_pad45, ci_pad46, ci_pad47, ci_pad48, ci_pad49;
int ci_pad50, ci_pad51, ci_pad52, ci_pad53, ci_pad54, ci_pad55, ci_pad56, ci_pad57, ci_pad58, ci_pad59;
int ci_pad60, ci_pad61, ci_pad62, ci_pad63, ci_pad64, ci_pad65, ci_pad66, ci_pad67, ci_pad68, ci_pad69;
int ci_pad70, ci_pad71, ci_pad72, ci_pad73, ci_pad74, ci_pad75, ci_pad76, ci_pad77, ci_pad78, ci_pad79;
int ci_pad80, ci_pad81, ci_pad82, ci_pad83, ci_pad84, ci_pad85, ci_pad86, ci_pad87, ci_pad88, ci_pad89;
int ci_pad90, ci_pad91, ci_pad92, ci_pad93, ci_pad94, ci_pad95, ci_pad96, ci_pad97, ci_pad98, ci_pad99;
int ci_pad100, ci_pad101, ci_pad102, ci_pad103, ci_pad104, ci_pad105, ci_pad106, ci_pad107, ci_pad108, ci_pad109;
int ci_pad110, ci_pad111, ci_pad112, ci_pad113, ci_pad114, ci_pad115, ci_pad116, ci_pad117, ci_pad118, ci_pad119;
int ci_pad120, ci_pad121, ci_pad122, ci_pad123, ci_pad124, ci_pad125, ci_pad126, ci_pad127, ci_pad128, ci_pad129;
int ci_pad130, ci_pad131, ci_pad132, ci_pad133, ci_pad134, ci_pad135, ci_pad136, ci_pad137, ci_pad138, ci_pad139;
int ci_pad140, ci_pad141, ci_pad142, ci_pad143, ci_pad144, ci_pad145, ci_pad146, ci_pad147, ci_pad148, ci_pad149;
int ci_pad150, ci_pad151, ci_pad152, ci_pad153, ci_pad154, ci_pad155, ci_pad156, ci_pad157, ci_pad158, ci_pad159;
int ci_pad160, ci_pad161, ci_pad162, ci_pad163, ci_pad164, ci_pad165, ci_pad166, ci_pad167, ci_pad168, ci_pad169;
int ci_pad170, ci_pad171, ci_pad172, ci_pad173, ci_pad174, ci_pad175, ci_pad176, ci_pad177, ci_pad178, ci_pad179;
int ci_pad180, ci_pad181, ci_pad182, ci_pad183, ci_pad184, ci_pad185, ci_pad186, ci_pad187, ci_pad188, ci_pad189;
int ci_pad190, ci_pad191, ci_pad192, ci_pad193, ci_pad194, ci_pad195, ci_pad196, ci_pad197, ci_pad198, ci_pad199;
int ci_pad200, ci_pad201, ci_pad202, ci_pad203, ci_pad204, ci_pad205, ci_pad206, ci_pad207, ci_pad208, ci_pad209;
int ci_pad210, ci_pad211, ci_pad212, ci_pad213, ci_pad214, ci_pad215, ci_pad216, ci_pad217, ci_pad218, ci_pad219;
int ci_pad220, ci_pad221, ci_pad222, ci_pad223, ci_pad224, ci_pad225, ci_pad226, ci_pad227, ci_pad228, ci_pad229;
int ci_pad230, ci_pad231, ci_pad232, ci_pad233, ci_pad234, ci_pad235, ci_pad236, ci_pad237, ci_pad238, ci_pad239;
int ci_pad240, ci_pad241, ci_pad242, ci_pad243, ci_pad244, ci_pad245, ci_pad246, ci_pad247, ci_pad248, ci_pad249;
int ci_pad250, ci_pad251, ci_pad252, ci_pad253, ci_pad254, ci_pad255, ci_pad256, ci_pad257, ci_pad258, ci_pad259;
int ci_pad260, ci_pad261, ci_pad262, ci_pad263, ci_pad264, ci_pad265, ci_pad266, ci_pad267, ci_pad268, ci_pad269;
int ci_pad270, ci_pad271, ci_pad272, ci_pad273, ci_pad274, ci_pad275, ci_pad276, ci_pad277, ci_pad278, ci_pad279;
int ci_pad280, ci_pad281, ci_pad282, ci_pad283, ci_pad284, ci_pad285, ci_pad286, ci_pad287, ci_pad288, ci_pad289;
int ci_pad290, ci_pad291, ci_pad292, ci_pad293, ci_pad294, ci_pad295, ci_pad296, ci_pad297, ci_pad298, ci_pad299;
#if __COUNTER__ == 30
int ci_far = 1;
#else
int ci_far = 0;
#endif
int ci_far1 = __COUNTER__;              // 31

// 7. A conditional that reads the counter with no text before it in its tile, and a skipped group's reads.
#if 0
int ci_skipped = __COUNTER__;
#if __COUNTER__
#endif
#endif
#if __COUNTER__ == 32
int ci_first = 1;
#else
int ci_first = 0;
#endif
int ci_last = __COUNTER__;              // 33

int counter_if_values(int* out)
{
    int n = 0;
    out[n++] = ci_a;
    out[n++] = ci_selected;
    out[n++] = ci_x0;
    out[n++] = ci_x1;
    out[n++] = ci_ok;
    out[n++] = ci_x3;
    out[n++] = ci_y0;
    out[n++] = ci_okf;
    out[n++] = ci_y1;
    out[n++] = ci_okm;
    out[n++] = ci_e0;
    out[n++] = ci_elif;
    out[n++] = ci_e1;
    out[n++] = ci_elif0;
    out[n++] = ci_e2;
    out[n++] = ci_elifd;
    out[n++] = ci_e3;
    out[n++] = ci_chain;
    out[n++] = ci_e4;
    n += ci_body(out + n);
    out[n++] = ci_far0;
    out[n++] = ci_far;
    out[n++] = ci_far1;
    out[n++] = ci_first;
    out[n++] = ci_last;
    out[n++] = ci_pad0 + ci_pad299;
    return n;
}
