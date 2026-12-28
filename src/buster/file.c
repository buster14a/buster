// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "file.h"
#include "os.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>

bool perf_read_file(const char *path, PerfBuffer *buffer)
{
    int descriptor = os_open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
    struct stat information;
    bool result = descriptor >= 0 && os_fstat(descriptor, &information) == 0 && S_ISREG(information.st_mode) && information.st_size >= 0 && information.st_size <= BUSTER_PERF_BYTE_LIMIT;
    if (result)
    {
        unsigned char block[65536];
        bool done = false;
        while (result && !done)
        {
            const long size = os_read(descriptor, block, sizeof(block));
            if (size > 0)
            {
                result = perf_buffer_append(buffer, (PerfBytes){.data = block, .size = (size_t)size});
            }
            else if (size == 0)
            {
                done = true;
            }
            else
            {
                result = size == -EINTR;
            }
        }
    }
    if (descriptor >= 0)
    {
        result = os_close(descriptor) == 0 && result;
    }
    return result;
}
