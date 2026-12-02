#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p build/performance
"${CC:-clang}" -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
    ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/main.c -o build/performance/bmf
"${CC:-clang}" -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
    ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/paired.c -lm -o build/performance/paired
"${CC:-clang}" -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
    ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/build_work.c -o build/performance/build-work
"${CC:-clang}" -std=c17 -O2 -g -Wall -Wextra -Werror \
    ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/serve.c -o build/performance/serve
"${CC:-clang}" -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
    ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/publish.c -o build/performance/publish
if [[ $(uname -s) == Linux ]]; then
    "${CC:-clang}" -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
        ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/programs.c -lm -o build/performance/programs
    for tool in capture profile trace_query; do
        "${CC:-clang}" -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
            ${BUSTER_PERFORMANCE_CFLAGS:-} "tools/performance/$tool.c" -o "build/performance/${tool/_/-}"
    done
fi
