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
work=$(mktemp -d "$build/elf-image.XXXXXX")
trap 'rm -rf -- "$work"' EXIT

# 1. Build BusyBox + musl as a fixed-address MMU ELF32 executable at 0x00010000
"$backend" "$build/busybox-musl.bc" --entry symphony_musl_start \
    --elf-user --cond-jmp-reg --vaddr-offset 0x10000 --data-base 0x100000 --flat-external-tls \
    -o "$work/busybox.asm"
python3 "$repo/tools/symphony_machine.py" --mmu --binary "$work/busybox.raw" "$work/busybox.asm"
python3 "$repo/ports/linux/pack-elf.py" "$work/busybox.raw" --layout "$work/busybox.asm" -o "$work/busybox"

# 2. Build /init as an MMU ELF32 executable at 0x00010000
clang --target=armeb-none-eabi -march=armv7-a -mfloat-abi=soft -std=c11 -O1 \
    -ffreestanding -fno-builtin -fno-stack-protector -fno-vectorize -fno-slp-vectorize \
    -I "$repo/include" "${init_flags[@]}" -c -emit-llvm "$port/init.c" -o "$work/init.bc"
"$backend" "$work/init.bc" --entry main --elf-user --cond-jmp-reg --vaddr-offset 0x10000 --data-base 0x4000 \
    -o "$work/init.asm"
python3 "$repo/tools/symphony_machine.py" --mmu --binary "$work/init.raw" "$work/init.asm"
python3 "$repo/ports/linux/pack-elf.py" "$work/init.raw" --layout "$work/init.asm" -o "$work/init"

# 3. Build /bin/fastfetch as an MMU ELF32 executable at 0x00010000
clang --target=armeb-none-eabi -march=armv7-a -mfloat-abi=soft -std=c11 -O1 \
    -ffreestanding -fno-builtin -fno-stack-protector -fno-vectorize -fno-slp-vectorize \
    -I "$repo/include" -c -emit-llvm "$port/fastfetch.c" -o "$work/fastfetch.bc"
"$backend" "$work/fastfetch.bc" --entry main --elf-user --cond-jmp-reg --vaddr-offset 0x10000 --data-base 0x8000 \
    -o "$work/fastfetch.asm"
python3 "$repo/tools/symphony_machine.py" --mmu --binary "$work/fastfetch.raw" "$work/fastfetch.asm"
python3 "$repo/ports/linux/pack-elf.py" "$work/fastfetch.raw" --layout "$work/fastfetch.asm" -o "$work/fastfetch"

# 4. Assemble initramfs list
cat "$kernel/usr/default_cpio_list" >"$work/initramfs.list"
cat >>"$work/initramfs.list" <<LIST

file /init $build/init 0755 0 0
dir /bin 0755 0 0
dir /proc 0555 0 0
dir /sys 0555 0 0
dir /tmp 1777 0 0
file /bin/busybox $build/busybox 0755 0 0
file /bin/fastfetch $build/fastfetch 0755 0 0
slink /bin/sh busybox 0777 0 0
slink /bin/clear busybox 0777 0 0
LIST
while IFS= read -r source; do
    name=${source##*/}
    printf 'slink /bin/%s busybox 0777 0 0\n' "${name%.c}"
done <"$port/applets.txt" >>"$work/initramfs.list"
mv "$work/busybox" "$work/init" "$work/fastfetch" "$work/initramfs.list" "$build/"
