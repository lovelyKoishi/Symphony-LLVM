#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail

if [[ $# != 2 && ( $# != 3 || $3 != --ascii32 ) ]]; then
    echo "Usage: bash $0 BUSYBOX_IR_BUILD_DIR LINUX_SOURCE [--ascii32]" >&2
    exit 2
fi
port=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$port/../../.." && pwd)
build=$(realpath "$1")
kernel=$(realpath "$2")
backend=${SYMPHONY_BACKEND:-"$repo/build/llvm2symphony"}
init_flags=()
if [[ ${3-} == --ascii32 ]]; then
    init_flags+=(-D SYMPHONY_ASCII32_CONSOLE)
fi
work=$(mktemp -d "$build/image.XXXXXX")
trap 'rm -rf -- "$work"' EXIT

"$backend" "$build/busybox-musl.bc" --entry symphony_musl_start \
    --data-base 1048576 --flat-user --flat-external-tls -o "$work/busybox.asm"
python3 "$repo/tools/symphony_machine.py" --irq --binary "$work/busybox.raw" "$work/busybox.asm"
python3 "$repo/ports/linux/pack-flat.py" "$work/busybox.raw" "$work/busybox" --layout "$work/busybox.asm"
python3 "$repo/tools/symphony-cc" "$port/init.c" -O1 --linux-bflt --data-base 4096 \
    "${init_flags[@]}" --backend "$backend" -o "$work/init"
cat "$kernel/usr/default_cpio_list" >"$work/initramfs.list"
cat >>"$work/initramfs.list" <<LIST

file /init $build/init 0755 0 0
dir /bin 0755 0 0
dir /proc 0555 0 0
dir /sys 0555 0 0
dir /tmp 1777 0 0
file /bin/busybox $build/busybox 0755 0 0
slink /bin/sh busybox 0777 0 0
LIST
while IFS= read -r source; do
    name=${source##*/}
    printf 'slink /bin/%s busybox 0777 0 0\n' "${name%.c}"
done <"$port/applets.txt" >>"$work/initramfs.list"
mv "$work/busybox" "$work/init" "$work/initramfs.list" "$build/"
