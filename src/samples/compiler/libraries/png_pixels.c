// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Decodes PNG files with libpng (#5643), for wf_gates' libraries gate:
//   png_pixels OUT FILE...
// writes the pixels of all of them to OUT, one image after the other, from the top row down, with 8 bits each of red, green, blue and
// alpha, and prints each image's size, bit depth and color type, and the FNV-1a hash of its pixels, which png_pixels.txt has. Gamma is
// left alone.
#include <png.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int decode(const char* path, FILE* out)
{
    FILE* const file = fopen(path, "rb");
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png != NULL ? png_create_info_struct(png) : NULL;
    unsigned char* volatile pixels = NULL;
    volatile int ok = 0;
    if (file != NULL && info != NULL && setjmp(png_jmpbuf(png)) == 0)
    {
        png_init_io(png, file);
        png_read_info(png, info);
        const unsigned int width = png_get_image_width(png, info);
        const unsigned int height = png_get_image_height(png, info);
        const int depth = png_get_bit_depth(png, info);
        const int type = png_get_color_type(png, info);
        png_set_expand(png);
        png_set_gray_to_rgb(png);
        png_set_add_alpha(png, 255u, PNG_FILLER_AFTER);
        const int passes = png_set_interlace_handling(png);
        png_read_update_info(png, info);
        const size_t size = (size_t)width * height * 4u;
        if (png_get_rowbytes(png, info) == (size_t)width * 4u)
        {
            pixels = calloc(size, 1u);
        }
        for (int pass = 0; pixels != NULL && pass < passes; pass += 1)
        {
            for (unsigned int y = 0u; y < height; y += 1u)
            {
                png_read_row(png, pixels + (size_t)y * width * 4u, NULL);
            }
        }
        png_read_end(png, NULL);
        unsigned int hash = 2166136261u;
        for (size_t i = 0u; pixels != NULL && i < size; i += 1u)
        {
            hash = (hash ^ pixels[i]) * 16777619u;
        }
        ok = pixels != NULL && fwrite(pixels, 1u, size, out) == size;
        const char* const slash = strrchr(path, '/');
        printf("%s: %ux%u, depth %d, type %d, %08x\n", slash != NULL ? slash + 1 : path, width, height, depth, type, hash);
    }
    free(pixels);
    png_destroy_read_struct(&png, &info, NULL);
    if (file != NULL)
    {
        fclose(file);
    }
    return ok;
}

int main(int argc, char** argv)
{
    FILE* const out = argc > 2 ? fopen(argv[1], "wb") : NULL;
    int ok = out != NULL;
    for (int i = 2; i < argc && ok; i += 1)
    {
        ok = decode(argv[i], out);
    }
    ok = out != NULL && fclose(out) == 0 && ok;
    return ok ? 0 : 1;
}
