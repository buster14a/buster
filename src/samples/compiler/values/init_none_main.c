// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for init_none.c (#6495): prints every object's bytes.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct NaMiddle NaMiddle;
struct NaMiddle
{
    int32_t n;
    int32_t behind;
};

typedef struct NaRows NaRows;
struct NaRows
{
    int32_t row[2];
    int32_t guard;
};

typedef struct NaText NaText;
struct NaText
{
    char bytes[7];
};

typedef struct NaDeep NaDeep;
struct NaDeep
{
    int32_t n;
    int32_t behind[2];
};

extern NaMiddle na_middle;
extern NaMiddle na_middles[3];
extern NaRows na_rows;
extern NaText na_text;
extern NaText na_text_braced;
extern NaText na_text_values;
extern NaDeep na_deep;
extern NaDeep na_deep_named;
extern int32_t na_open[4];
extern int32_t na_open_flat[3];
extern int32_t na_open_named[4];
extern char na_open_text[9];
void na_locals(int32_t a, int32_t b, NaMiddle* middle, NaRows* rows, NaDeep* deep);
void na_texts(int32_t a, NaText* text);
int32_t na_static(uint32_t i);
int32_t na_effects(int32_t a);

static void na_print(const char* name, const void* object, size_t size)
{
    unsigned char bytes[64];
    memcpy(bytes, object, size);
    printf("%s:", name);
    for (size_t i = 0u; i < size; i += 1u)
    {
        printf(" %02x", bytes[i]);
    }
    printf("\n");
}

int main(void)
{
    NaMiddle middle[2];
    NaRows rows[1];
    NaText text[2];
    NaDeep deep[2];
    na_print("middle", &na_middle, sizeof(na_middle));
    na_print("middles", &na_middles, sizeof(na_middles));
    na_print("rows", &na_rows, sizeof(na_rows));
    na_print("text", &na_text, sizeof(na_text));
    na_print("text braced", &na_text_braced, sizeof(na_text_braced));
    na_print("text values", &na_text_values, sizeof(na_text_values));
    na_print("deep", &na_deep, sizeof(na_deep));
    na_print("deep named", &na_deep_named, sizeof(na_deep_named));
    na_print("open", &na_open, sizeof(na_open));
    na_print("open flat", &na_open_flat, sizeof(na_open_flat));
    na_print("open named", &na_open_named, sizeof(na_open_named));
    na_print("open text", &na_open_text, sizeof(na_open_text));
    na_locals(17, 34, middle, rows, deep);
    na_texts(17, text);
    na_print("local middle", middle, sizeof(middle));
    na_print("local rows", rows, sizeof(rows));
    na_print("local text", text, sizeof(text));
    na_print("local deep", deep, sizeof(deep));
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        printf("static %u: %d\n", i, na_static(i));
    }
    printf("effects: %d\n", na_effects(5));
    return 0;
}
