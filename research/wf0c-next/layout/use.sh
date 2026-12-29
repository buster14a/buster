#!/usr/bin/env bash
# use.sh NAME PROFILE [COMPILE] [LINK]: B's buster-cc laid out by PROFILE, as bin/NAME
"$(dirname "$0")/variant.sh" $1 "-gline-tables-only -fdebug-info-for-profiling -mllvm -enable-fs-discriminator -mllvm -fs-profile-file=$2 -mllvm -profile-isfs -mllvm -disable-ra-fsprofile-loader $3" "$4"
