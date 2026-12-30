// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Intentionally unguarded header included more than once by va_comma_raw.c (#6980):
// defines GNU `, ## __VA_ARGS__` and named `, ## args` macros that exercise both
// raw substitution + rescan and compiled fast plans (`BUSTER_WF_BC_VA_COMMA`).

#ifndef VA_HDR_TAG
#define VA_HDR_TAG 11
#endif

#undef VA_F
#undef VA_G
#undef VA_FN
#undef VA_GN
#undef VA_Z0
#undef VA_Z0N
#undef VA_F2
#undef VA_LOG
#undef VA_LOGN
#undef VA_LOG_TAG
#undef VA_LOG_BLUE
#undef VA_LOG_LINE
#undef VA_LOG_STR
#undef VA_LOG_16
#undef VA_LOG_17

#define VA_F(a, ...) VA_F(a, 1, ## __VA_ARGS__)
#define VA_G(a, ...) [a, ## __VA_ARGS__]
#define VA_FN(a, args...) VA_FN(a, 1, ## args)
#define VA_GN(a, args...) [a, ## args]
#define VA_Z0(...) [ , ## __VA_ARGS__ ]
#define VA_Z0N(args...) [ , ## args ]
#define VA_F2(a, b, ...) [a, b, ## __VA_ARGS__]

#define VA_LOG(tag, ...) va_log_sink(tag, ## __VA_ARGS__, -999)
#define VA_LOGN(tag, args...) va_log_sink(tag, ## args, -999)
#define VA_LOG_TAG(tag, ...) va_log_sink((tag) + VA_HDR_TAG, ## __VA_ARGS__, -999)
#define VA_LOG_BLUE(tag, ...) va_log_sink((tag) + va_blue_obj, ## __VA_ARGS__, -999)
#define VA_LOG_LINE(tag, ...) va_log_sink((tag) + (__LINE__ > 0 ? 1 : 0), ## __VA_ARGS__, -999)
#define VA_LOG_STR(tag, ...) va_str_sink(#__VA_ARGS__, (tag), ## __VA_ARGS__, -999)
#define VA_LOG_16(a1,a2,a3,a4,a5,a6,a7,a8,a9,a10,a11,a12,a13,a14,a15, ...) \
    va_log_sink(a1+a2+a3+a4+a5+a6+a7+a8+a9+a10+a11+a12+a13+a14+a15, ## __VA_ARGS__, -999)
#define VA_LOG_17(a1,a2,a3,a4,a5,a6,a7,a8,a9,a10,a11,a12,a13,a14,a15,a16, ...) \
    va_log_sink(a1+a2+a3+a4+a5+a6+a7+a8+a9+a10+a11+a12+a13+a14+a15+a16, ## __VA_ARGS__, -999)
