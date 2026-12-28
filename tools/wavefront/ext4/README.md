# The ext4 image for the comparison of linkers

Part of #6367. mold's README asks for its benchmark's files on ext4, and the 9700X has btrfs. These scripts make a 60 GB
ext4 image in a file, mount it, and take all of it away again.

**The real image has never been made.** David approved the scripts on December 25, 2026. `ext4-test.sh` passed in a cloud container. On the
9700X it stopped the same day at the loop device: the running kernel's modules were gone from the disk after an update, so `loop` couldn't
be loaded. David decided that this waits until the machine has restarted, which it hadn't by December 28.

- **`ext4-setup.sh`** makes a new folder, the image in it and the mount, and prints the folder's identity. It fails if the
  folder exists.
- **`ext4-cleanup.sh IDENTITY`** first checks that the folder is the one that the setup made and holds nothing else, and
  changes nothing if any check fails.
- **`ext4-test.sh`** tries both with a small image: folders that are there already, tools that fail, a second loop
  device, and a setup that stops after each of its lines. Run it before the first real use.

All three name a folder on the 9700X, use `sudo`, and run there in `contain.sh` under the host's lock:

```sh
exclusive.sh systemd-run --user --scope --quiet -p Delegate=yes bash contain.sh 90 bash ext4-test.sh
```
