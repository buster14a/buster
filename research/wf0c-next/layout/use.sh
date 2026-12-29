#!/usr/bin/env bash
# use.sh NAME PROFILE [COMPILE] [LINK]: TREE's buster-cc (B's by default) with PROFILE read before register allocation and before block placement, as bin/NAME
"$(dirname "$0")/variant.sh" $1 "-gline-tables-only -fdebug-info-for-profiling -mllvm -enable-fs-discriminator -mllvm -fs-profile-file=$2 -mllvm -profile-isfs $3" "$4"
