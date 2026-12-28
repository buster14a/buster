set -euo pipefail
base=/home/david/buster-fast-bench/6363-claude/ext4
mkdir -m 700 "$base"                             # fails if it exists: nothing else runs, and no identity is printed
created=$(stat -c '%i %w' "$base")               # inode and time of birth, which the cleanup asks for
test -n "$created"
printf 'created: %s\n' "$created"
chattr +C "$base"                                # its files are neither compressed nor copied on write
fallocate -l 60G "$base/image"
mkfs.ext4 -q -m 0 -b 4096 -E root_owner=1000:1000,lazy_itable_init=0,lazy_journal_init=0 "$base/image"
mkdir -m 500 "$base/mnt"                         # can't be written to while nothing is mounted
group=$(cat /proc/self/cgroup)
root_group=$(sudo cat /proc/self/cgroup)
test "$root_group" = "$group"                    # the wrapper covers what sudo runs, too
loop=$(sudo losetup --find --show --sector-size 4096 --direct-io=on "$base/image")
sudo mount -t ext4 -o nodev,nosuid,noexec,noatime "$loop" "$base/mnt"
