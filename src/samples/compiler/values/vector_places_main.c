// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of vector_places.c; the values suite builds this with clang.
#include <stdio.h>
typedef int VpV __attribute__((vector_size(16)));
int vp_objects(int);
int vp_signs(int);
int vp_lists(int);
int vp_derived(int);
int vp_others(int);
int vp_typedefs(int);
long vp_layout(void);
int vp_fields(int);
int vp_named_parameter(VpV, int, VpV, VpV, VpV*, VpV*, int);
int vp_old_style(VpV, int, VpV);
int vp_abstract(VpV, int, VpV*);
VpV vp_result_prefix(int);
int vp_calls(int);
int vp_locals(int);
int vp_variable(int);
int vp_type_names(int);
int vp_variadic(int, ...);
int vp_pass_variadic(void);
void vp_scalars(const float*, float*, int*, signed char*);
int vp_scalar_shift(int, int);
int vp_deduced(int);
int vp_registers(int);
long vp_streamed(int);

int main(void)
{
    for (int i = 0; i < 4; i += 1)
    {
        VpV a = { 1, 2, 3, 4 };
        VpV b[2] = { { 5, 6, 7, 8 }, { 9, 10, 11, 12 } };
        printf("%d: objects %d signs %d lists %d derived %d others %d typedefs %d fields %d\n", i, vp_objects(i), vp_signs(i), vp_lists(i), vp_derived(i), vp_others(i), vp_typedefs(i),
               vp_fields(i));
        printf("%d: named %d old %d abstract %d result %d calls %d locals %d names %d\n", i, vp_named_parameter(a, 7, a + 1, a * 3, &a, b, i), vp_old_style(a, i, b[1]), vp_abstract(a, i, b),
               vp_result_prefix(i)[3], vp_calls(i), vp_locals(i), vp_type_names(i));
        printf("%d: shift %d variable %d deduced %d registers %d\n", i, vp_scalar_shift(i, 3), vp_variable(i), vp_deduced(i), vp_registers(i));
        printf("%d: streamed %ld\n", i, vp_streamed(i));
    }
    printf("layout %ld variadic %d %d\n", vp_layout(), vp_variadic(2, (VpV){ 1, 2, 3, 4 }, (VpV){ 5, 6, 7, 8 }), vp_pass_variadic());
    static const float in[2][4] = { { 1.0f, -2.5f, 0.375f, 100.0f }, { 3.0f, 0.5f, -7.25f, 1e6f } };
    for (int k = 0; k < 2; k += 1)
    {
        float out[6];
        int bits[4];
        signed char bytes[8];
        vp_scalars(in[k], out, bits, bytes);
        printf("scalars %a %a %a %a %a %a, %d %d %d %d, %d %d %d %d %d %d %d %d\n", out[0], out[1], out[2], out[3], out[4], out[5], bits[0], bits[1], bits[2], bits[3], bytes[0], bytes[1], bytes[2],
               bytes[3], bytes[4], bytes[5], bytes[6], bytes[7]);
    }
    return 0;
}
