// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Keeps links in memory and patches them.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/linker/resolve.h>
#include <buster/linker/wire.h>

#define BUSTER_LD_LINK_LRU_MAX 4096u

bool buster_ld_client_request(const char* socket_path, DaemonRequestKind kind, int argc, char** argv, int* out_exit);

String8 daemon_cache_map(void* cache_ptr, const char* path, int* error, ForeignFileIdentity* identity, ForeignFileTimes* times);

int buster_ld_daemon_run(const char* socket_path, uint32_t requested_lanes, uint32_t entry_count);
