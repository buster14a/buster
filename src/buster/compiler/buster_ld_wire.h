// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What buster-ld's daemon and its clients send each other over the socket. The daemon and buster-ld's own client
// (buster_ld_daemon.c), the thin client buster-ldc (buster_ld_client.c) and their tests (tests/foreign) all have it from
// here. A change here changes BUSTER_LD_MAGIC too: then a daemon of another version gives no answer, and the client links
// by itself.
//
// A request is its header, the strings of DaemonClientString and then the arguments, each string as its length in 32 bits,
// its bytes and a NUL. An answer is its header and the messages' bytes.
#pragma once
#include <stdint.h>

#define BUSTER_LD_MAGIC 0x37444C42u // "BLD7"
#define BUSTER_LD_MAX_PAYLOAD (32u << 20)

typedef enum DaemonRequestKind
{
    DAEMON_REQ_LINK = 0,
    DAEMON_REQ_STOP = 1,
    DAEMON_REQ_PING = 2,
} DaemonRequestKind;

// What decides a client's link beside its arguments (#6312): its working directory and the two variables that GNU ld's
// search for the DT_NEEDED names off the line reads (foreign_search_offline), empty for one that isn't set. A request has
// them in this order, before its arguments, each as an argument is: its length, its bytes and a NUL. Its umask, which the
// output's mode follows, is in the request's header, and so is which directory its working directory is: the path may lead
// to another one for the daemon, or by the time that the daemon goes there.
typedef enum DaemonClientString
{
    DAEMON_CLIENT_DIRECTORY,
    DAEMON_CLIENT_RUN_PATH,
    DAEMON_CLIENT_LIBRARY_PATH,
    DAEMON_CLIENT_STRINGS,
} DaemonClientString;

typedef struct DaemonWireRequest DaemonWireRequest;
struct DaemonWireRequest
{
    uint32_t magic;
    uint32_t kind;
    uint32_t argc;
    uint32_t payload_bytes;
    uint32_t mask;
    uint32_t reserved;
    uint64_t device;
    uint64_t inode;
};

typedef struct DaemonWireResponse DaemonWireResponse;
struct DaemonWireResponse
{
    uint32_t magic;
    int32_t exit_code;
    uint32_t stderr_bytes;
};
