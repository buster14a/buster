#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p build/performance
clang -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
    ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/main.c -o build/performance/bmf
clang -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
    ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/paired.c -lm -o build/performance/paired
clang -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
    ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/build_work.c -o build/performance/build-work
clang -std=c17 -O2 -g -Wall -Wextra -Werror \
    ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/serve.c -o build/performance/serve
clang -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
    ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/publish.c -o build/performance/publish
if [[ $(uname -s) == Linux ]]; then
    clang -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
        ${BUSTER_PERFORMANCE_CFLAGS:-} tools/performance/programs.c -lm -o build/performance/programs
    for tool in capture profile trace_query; do
        clang -std=c17 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror \
            ${BUSTER_PERFORMANCE_CFLAGS:-} "tools/performance/$tool.c" -o "build/performance/${tool/_/-}"
    done
fi
