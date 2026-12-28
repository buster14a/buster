set -euo pipefail
base=/home/david/buster-fast-bench/6363-claude/ext4
created=${1:?give the identity that the setup printed}

# All checks come first. A command that fails, or a check that doesn't hold, ends the script with nothing changed.
path=$(realpath -e "$base")
test "$path" = "$base"
identity=$(stat -c '%i %w' "$base")
test "$identity" = "$created"                    # the very folder that the setup made
# Name and type of what is in it, and a file's hard links.
contents=$(find "$base" -mindepth 1 -maxdepth 1 \( -type f -printf '%f %y %n\n' -o -printf '%f %y\n' \) | sort)
case $contents in
    "") image=no; mnt=no ;;
    "image f 1") image=yes; mnt=no ;;
    "image f 1"$'\n'"mnt d") image=yes; mnt=yes ;;
    *) echo "unexpected contents, nothing changed" >&2; exit 1 ;;
esac
loop=""
if [ "$image" = yes ]; then
    loop=$(losetup --raw -nO NAME -j "$base/image")
    test "$(wc -w <<< "$loop")" -le 1
fi
state=32
if [ "$mnt" = yes ]; then
    state=0
    mountpoint -q "$base/mnt" || state=$?        # 0 is mounted, 32 is not, anything else is an error
    if [ "$state" = 0 ]; then
        test -n "$loop"
        source=$(findmnt -nro SOURCE --mountpoint "$base/mnt")
        test "$source" = "$loop"
        backing=$(losetup --raw -nO BACK-FILE "$loop")
        test "$backing" = "$base/image"
    else
        test "$state" = 32
        inside=$(find "$base/mnt" -mindepth 1 -print -quit)
        test -z "$inside"
    fi
fi
group=$(cat /proc/self/cgroup)
root_group=$(sudo cat /proc/self/cgroup)
test "$root_group" = "$group"                    # the wrapper covers what sudo runs, too

if [ "$state" = 0 ]; then sync -f "$base/mnt"; sudo umount "$base/mnt"; fi
if [ -n "$loop" ]; then sudo losetup -d "$loop"; fi
if [ "$mnt" = yes ]; then rmdir "$base/mnt"; fi
if [ "$image" = yes ]; then rm "$base/image"; fi
rmdir "$base"
