// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The function brings no data of its own (#6596). Even with room for one byte and one relocation,
// only the optimizer's name and symbol tables may grow. Each file-scope object keeps its address.
struct Row
{
    struct Row* self;
    int* element;
    int values[3];
};

int moved[64];
int zero[3];
int* end = zero + 3;
int moved[64] = { 7 };
static struct Row row = { &row, &row.values[1], { 2, 4, 6 } };
static int* const pair[] = { &(int){ 11 }, &(int){ 11 } };
static const char* const text = &"letter"[2];
static _Thread_local int* current = &zero[1];
static _Thread_local int* other = &moved[0];
static volatile int change = 3;

int main(void)
{
    *pair[0] += change;
    *row.self->element += *other;
    *current = *pair[0];
    end[-1] = row.values[1];
    return pair[0] == pair[1] || *pair[1] != 11 || row.self != &row || row.element != &row.values[1] ||
           zero[1] != 14 || zero[2] != 11 || text[0] != 't' || text[3] != 'r';
}
