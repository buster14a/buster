// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Wire protocol between buster-wfd (src/buster/app/wfd.c), buster-wfc (src/buster/app/wfc.c), and daemon tests.
// Supports both Linux abstract Unix sockets ('@name', sun_path[0] == '\0') and filesystem Unix sockets, with
// persistent keepalive framing (multiple sequential requests per connection unless BUSTER_WF_DAEMON_FLAG_CLOSE is set).
//
// A request is WfDaemonWireRequest followed by payload_bytes holding WF_DAEMON_CLIENT_STRINGS length-prefixed
// NUL-terminated client context strings (directory, SOURCE_DATE_EPOCH, TZ), followed by argc length-prefixed
// NUL-terminated command-line arguments. A response is WfDaemonWireResponse followed by stdout_bytes and stderr_bytes.
// Any wire-format change bumps BUSTER_WF_DAEMON_MAGIC so mismatched clients fall back cleanly to cold buster-cc.
#pragma once

#include <stdint.h>

#define BUSTER_WF_DAEMON_MAGIC 0x31444657
#define BUSTER_WF_DAEMON_MAX_PAYLOAD ((uint32_t)32 << 20)
#define BUSTER_WF_DAEMON_MAX_ARGC 131072
#define BUSTER_WF_DAEMON_MAX_CLIENTS 64
#define BUSTER_WF_DAEMON_MAX_SLOTS 16

#define BUSTER_WF_DAEMON_FLAG_CLOSE ((uint32_t)1 << 0)
#define BUSTER_WF_DAEMON_FLAG_HAS_SDE ((uint32_t)1 << 1)
#define BUSTER_WF_DAEMON_FLAG_HAS_TZ ((uint32_t)1 << 2)

typedef enum WfDaemonRequestKind
{
    WF_DAEMON_REQ_COMPILE = 0,
    WF_DAEMON_REQ_STOP = 1,
    WF_DAEMON_REQ_PING = 2,
    WF_DAEMON_REQ_STATS = 3,
} WfDaemonRequestKind;

typedef enum WfDaemonClientString
{
    WF_DAEMON_CLIENT_DIRECTORY = 0,
    WF_DAEMON_CLIENT_SOURCE_DATE_EPOCH = 1,
    WF_DAEMON_CLIENT_TZ = 2,
    WF_DAEMON_CLIENT_STRINGS = 3,
} WfDaemonClientString;

typedef struct WfDaemonWireRequest WfDaemonWireRequest;
struct WfDaemonWireRequest
{
    uint32_t magic;
    uint32_t kind;
    uint32_t flags;
    uint32_t argc;
    uint32_t payload_bytes;
    uint32_t mask;
    uint64_t device;
    uint64_t inode;
};

typedef struct WfDaemonWireResponse WfDaemonWireResponse;
struct WfDaemonWireResponse
{
    uint32_t magic;
    int32_t exit_code;
    uint32_t stdout_bytes;
    uint32_t stderr_bytes;
};

_Static_assert(sizeof(WfDaemonWireRequest) == 40, "WfDaemonWireRequest has fixed packed wire layout");
_Static_assert(sizeof(WfDaemonWireResponse) == 16, "WfDaemonWireResponse has fixed packed wire layout");
