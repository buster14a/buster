#!/bin/bash
# ext4-test.sh: the setup and the cleanup of the ext4 folder, with an image of 64 MiB in place of the real one (#6367).
# Runs in contain.sh, as they do. Every case starts and ends without the folder.
set -u
here=$(cd "$(dirname "$0")" && pwd); base=${BASE:-/home/david/buster-fast-bench/6363-claude/ext4}
work=$(mktemp -d)
test ! -e "$base" || { echo "ext4-test: $base is there already, nothing done"; exit 1; }
sed -e "s|^base=.*|base=$base|" -e "s|fallocate -l 60G|fallocate -l 64M|" "$here/ext4-setup.sh" > "$work/setup.sh"
sed -e "s|^base=.*|base=$base|" "$here/ext4-cleanup.sh" > "$work/cleanup.sh"
if [ "${COW:-}" = keep ]; then sed -i '/^chattr +C/d' "$work/setup.sh"; fi     # for a try on a file system without that flag
grep -q "fallocate -l 64M" "$work/setup.sh" || { echo "ext4-test: the setup has changed"; exit 1; }
# The first failure ends the test, with everything as it is, so that it can be looked at.
say() { if [ "$2" = yes ]; then echo "pass: $1"; else echo "FAIL: $1"; cat "$work"/*out >&2 2> /dev/null; state >&2; echo "ext4-test: FAIL, left as it is: $base and $work"; exit 1; fi; }
is() { if "$@" > /dev/null 2>&1; then echo yes; else echo no; fi; }
isnt() { if "$@" > /dev/null 2>&1; then echo no; else echo yes; fi; }
identity() { stat -c '%i %w' "$base"; }
# all that a cleanup could have changed: the names with their inodes, the mounts and the loop devices
state() { find "$base" -xdev -printf '%i %y %n %s %p\n' 2> /dev/null | sort; grep -F "$base" /proc/self/mountinfo; losetup --raw -nO NAME,BACK-FILE | grep -F "$base/image"; true; }
unchanged() { # NAME COMMAND...: the command fails, and nothing has changed
    local name=$1 before after status; shift; before=$(state); "$@" > "$work/out" 2>&1; status=$?; after=$(state)
    say "$name" "$([ $status != 0 ] && [ "$before" = "$after" ] && [ -n "$before" ] && echo yes || echo no)"
}
clean() { bash "$work/cleanup.sh" "$1" > "$work/out" 2>&1; }

# 1. a folder with a file `image` that isn't ours
mkdir -m 700 "$base" && echo precious > "$base/image"
unchanged "the setup refuses a folder that is there" bash "$work/setup.sh"
unchanged "no identity" bash "$work/cleanup.sh"
unchanged "a made-up identity" bash "$work/cleanup.sh" "1 2026-12-25 00:00:00.000000000 +0000"
old=$(identity); rm "$base/image"; rmdir "$base"; sleep 0.1; mkdir -m 700 "$base"; echo precious > "$base/image"
unchanged "the identity of an older folder" bash "$work/cleanup.sh" "$old"
rm "$base/image"; rmdir "$base"

# 2. the setup's stat fails
mkdir "$work/bin"; printf '#!/bin/sh\nexit 1\n' > "$work/bin/stat"; chmod 755 "$work/bin/stat"
PATH=$work/bin:$PATH bash "$work/setup.sh" > "$work/out" 2>&1; status=$?; rm "$work/bin/stat"
say "the setup stops before the image when stat fails" "$([ $status != 0 ] && [ -d "$base" ] && [ -z "$(ls -A "$base")" ] && echo yes || echo no)"
say "and a plain rmdir removes the folder" "$(is rmdir "$base")"

# 3. the whole setup, and what the cleanup refuses then
bash "$work/setup.sh" > "$work/setup.out" 2>&1; status=$?
created=$(sed -n 's/^created: //p' "$work/setup.out"); loop=$(losetup --raw -nO NAME -j "$base/image")
say "the setup runs to its end" "$([ $status = 0 ] && [ -n "$created" ] && mountpoint -q "$base/mnt" && [ "$(stat -f -c %T "$base/mnt")" = ext2/ext3 ] && echo yes || echo no)"
say "its files are ours, and nothing runs from there" "$(cp /bin/true "$base/mnt/true" && ! "$base/mnt/true" 2> /dev/null && rm "$base/mnt/true" && echo yes || echo no)"
for tool in realpath stat find losetup findmnt mountpoint; do
    printf '#!/bin/sh\nexit 1\n' > "$work/bin/$tool"; chmod 755 "$work/bin/$tool"
    unchanged "$tool fails" env PATH="$work/bin:$PATH" bash "$work/cleanup.sh" "$created"
    rm "$work/bin/$tool"
done
touch "$base/other"; unchanged "another file in the folder" bash "$work/cleanup.sh" "$created"; rm "$base/other"
ln "$base/image" "$work/link" 2> /dev/null || ln "$base/image" "$base/../ext4-test-link"
unchanged "a second name of the image" bash "$work/cleanup.sh" "$created"; rm -f "$work/link" "$base/../ext4-test-link"
second=$(sudo losetup --find --show --read-only "$base/image")
unchanged "a second loop device" bash "$work/cleanup.sh" "$created"; sudo losetup -d "$second"
sudo mount -t tmpfs tmpfs "$base/mnt"
unchanged "another file system on top" bash "$work/cleanup.sh" "$created"; sudo umount "$base/mnt"
say "the cleanup removes all of it" "$(clean "$created" && [ ! -e "$base" ] && [ -z "$(losetup -j "$base/image")" ] && ! grep -qF "$base" /proc/self/mountinfo && echo yes || echo no)"

# 4. the setup stopped after each of its lines from the identity on
lines=$(wc -l < "$work/setup.sh"); first=$(grep -n '^printf .created' "$work/setup.sh" | cut -d: -f1)
for n in $(seq "$first" "$lines"); do
    { head -n "$n" "$work/setup.sh"; echo "exit 7"; } > "$work/part.sh"
    bash "$work/part.sh" > "$work/setup.out" 2>&1; status=$?; created=$(sed -n 's/^created: //p' "$work/setup.out")
    say "stopped after: $(sed -n "${n}p" "$work/setup.sh" | cut -c1-60)" "$([ $status = 7 ] && clean "$created" && [ ! -e "$base" ] && [ -z "$(losetup -j "$base/image")" ] && echo yes || echo no)"
done
rm -r "$work"
echo "ext4-test: PASS"
