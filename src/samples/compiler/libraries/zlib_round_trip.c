// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ten inputs through zlib (#5641), for wf_gates' libraries gate, which has one compiler's build pack and another's unpack:
//   zlib_round_trip pack FILE     makes the inputs and writes each one compressed, after its number of bytes
//   zlib_round_trip unpack FILE   prints each one's length and FNV-1a hash after decompression, which zlib_round_trip.txt has
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define INPUT_CAPACITY 400000u
#define STREAM_CAPACITY 500000u

typedef struct Input Input;
struct Input
{
    const char* name;
    unsigned int length;
    int kind;
    int level;
    int window; // zlib's windowBits: negative for a raw stream, more than 15 for gzip's format
    int strategy;
};

static const Input inputs[10] = {
    { "empty", 0u, 0, 6, 15, Z_DEFAULT_STRATEGY },
    { "one byte", 1u, 1, 9, 31, Z_DEFAULT_STRATEGY },
    { "short binary", 97u, 1, 6, -15, Z_DEFAULT_STRATEGY },
    { "zeros", 300000u, 0, 9, 15, Z_DEFAULT_STRATEGY },
    { "text, fast", 200000u, 2, 1, 15, Z_DEFAULT_STRATEGY },
    { "text, best", 400000u, 2, 9, 31, Z_DEFAULT_STRATEGY },
    { "random, stored", 150000u, 1, 0, 15, Z_DEFAULT_STRATEGY },
    { "random", 150000u, 1, 6, 15, Z_DEFAULT_STRATEGY },
    { "runs", 250000u, 3, 6, -9, Z_RLE },
    { "text, fixed codes", 70000u, 2, 5, 12, Z_FIXED },
};

static unsigned char data[INPUT_CAPACITY];
static unsigned char stream[STREAM_CAPACITY];

static unsigned int next_random(unsigned int* state)
{
    *state = *state * 1103515245u + 12345u;
    return *state >> 16;
}

static void make_input(const Input* input)
{
    static const char* const words[8] = { "wavefront ", "compiler ", "deflate ", "window ", "a ", "of ", "tokens\n", "and " };
    unsigned int state = input->length;
    unsigned int at = 0u;
    while (at < input->length)
    {
        if (input->kind == 2)
        {
            const char* word = words[next_random(&state) % 8u];
            while (*word != '\0' && at < input->length)
            {
                data[at] = (unsigned char)*word;
                at += 1u;
                word += 1;
            }
        }
        else if (input->kind == 3)
        {
            const unsigned char value = (unsigned char)next_random(&state);
            unsigned int count = next_random(&state) % 600u + 1u;
            while (count != 0u && at < input->length)
            {
                data[at] = value;
                at += 1u;
                count -= 1u;
            }
        }
        else
        {
            data[at] = input->kind == 0 ? 0u : (unsigned char)next_random(&state);
            at += 1u;
        }
    }
}

static int pack(FILE* file)
{
    int ok = 1;
    for (int i = 0; i < 10 && ok; i += 1)
    {
        z_stream z;
        memset(&z, 0, sizeof(z));
        make_input(&inputs[i]);
        ok = deflateInit2(&z, inputs[i].level, Z_DEFLATED, inputs[i].window, 8, inputs[i].strategy) == Z_OK;
        z.next_in = data;
        z.next_out = stream;
        int status = Z_OK;
        // A part of the input and of the room for the output at a time, so that the calls stop in the middle of both.
        while (ok && status == Z_OK)
        {
            const unsigned int left = inputs[i].length - (unsigned int)z.total_in;
            z.avail_in = left < 7001u ? left : 7001u;
            z.avail_out = STREAM_CAPACITY - z.total_out < 1009u ? (unsigned int)(STREAM_CAPACITY - z.total_out) : 1009u;
            status = deflate(&z, left <= 7001u ? Z_FINISH : Z_NO_FLUSH);
        }
        ok = ok && status == Z_STREAM_END && deflateEnd(&z) == Z_OK;
        const unsigned int size = (unsigned int)z.total_out;
        ok = ok && fwrite(&size, sizeof(size), 1u, file) == 1u && fwrite(stream, 1u, size, file) == size;
    }
    return ok;
}

static int unpack(FILE* file)
{
    int ok = 1;
    for (int i = 0; i < 10 && ok; i += 1)
    {
        unsigned int size = 0u;
        z_stream z;
        memset(&z, 0, sizeof(z));
        ok = fread(&size, sizeof(size), 1u, file) == 1u && size <= STREAM_CAPACITY && fread(stream, 1u, size, file) == size && inflateInit2(&z, inputs[i].window) == Z_OK;
        z.next_in = stream;
        z.next_out = data;
        int status = Z_OK;
        while (ok && status == Z_OK)
        {
            const unsigned int left = size - (unsigned int)z.total_in;
            z.avail_in = left < 499u ? left : 499u;
            z.avail_out = INPUT_CAPACITY - z.total_out < 6007u ? (unsigned int)(INPUT_CAPACITY - z.total_out) : 6007u;
            status = inflate(&z, Z_NO_FLUSH);
        }
        ok = ok && status == Z_STREAM_END && z.total_in == size && inflateEnd(&z) == Z_OK;
        unsigned int hash = 2166136261u;
        for (unsigned long b = 0u; ok && b < z.total_out; b += 1u)
        {
            hash = (hash ^ data[b]) * 16777619u;
        }
        if (ok)
        {
            printf("%s: %lu bytes, %08x\n", inputs[i].name, z.total_out, hash);
        }
    }
    return ok && fgetc(file) == EOF;
}

int main(int argc, char** argv)
{
    const int packs = argc == 3 && strcmp(argv[1], "pack") == 0;
    FILE* const file = argc == 3 ? fopen(argv[2], packs ? "wb" : "rb") : NULL;
    int ok = file != NULL && (packs ? pack(file) : unpack(file));
    ok = file != NULL && fclose(file) == 0 && ok;
    return ok ? 0 : 1;
}
