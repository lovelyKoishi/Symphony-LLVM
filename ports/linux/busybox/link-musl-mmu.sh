#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Link MMU BusyBox IR with musl (including native fork() / _Fork()) and compiler-rt.
set -euo pipefail

if [[ $# != 4 ]]; then
    echo "Usage: bash $0 MUSL_1_2_5_SOURCE LINUX_UAPI_INCLUDE BUSYBOX_IR_BUILD_DIR COMPILER_RT_21_1_8_SOURCE" >&2
    exit 2
fi
busybox=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$busybox/../musl" && pwd)
repo=$(cd "$port/../../.." && pwd)
musl=$(realpath "$1")
uapi=$(realpath "$2")
build=$(realpath "$3")
runtime=$(realpath "$4")/lib/builtins
clang=${CLANG:-clang}
CLANG="$clang" bash "$port/prepare-headers.sh" "$musl" "$uapi" "$build"
work=$(mktemp -d "$build/musl-ir.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
target_flags=(
    --target=armeb-none-eabi -march=armv7-a -mfloat-abi=soft -std=c11 -O1
    -ffreestanding -fno-builtin -fno-stack-protector -fno-vectorize -fno-slp-vectorize
)
flags=(
    "${target_flags[@]}"
    -D_XOPEN_SOURCE=700 -I "$port" -I "$musl/src/include" -I "$musl/src/internal"
    -I "$build/include" -I "$musl/arch/arm" -I "$musl/arch/generic" -I "$musl/include"
    -I "$uapi" -I "$repo/include"
)
units=("$build/busybox.bc")
for name in startup clone; do
    "$clang" "${flags[@]}" -D_GNU_SOURCE -c -emit-llvm "$port/$name.c" -o "$work/$name.bc"
    units+=("$work/$name.bc")
done
extra_musl=(
    process/fork.c
    process/_Fork.c
    signal/block.c
    thread/__lock.c
    thread/__wait.c
    thread/__timedwait.c
    thread/lock_ptc.c
    thread/pthread_rwlock_rdlock.c
    thread/pthread_rwlock_wrlock.c
    thread/pthread_rwlock_timedwrlock.c
    thread/pthread_rwlock_trywrlock.c
    thread/pthread_rwlock_unlock.c
)
mapfile -t musl_sources < "$busybox/musl-sources.txt"
for extra in "${extra_musl[@]}"; do
    if ! printf '%s\n' "${musl_sources[@]}" | grep -qx "$extra"; then
        musl_sources+=("$extra")
    fi
done
for source in "${musl_sources[@]}"; do
    module="$work/${source//\//-}.bc"
    "$clang" "${flags[@]}" -c -emit-llvm "$musl/src/$source" -o "$module"
    units+=("$module")
done
"${LLVM_LINK:-llvm-link}" "${units[@]}" -o "$work/linked.bc"
"${LLVM_OPT:-opt}" -passes=internalize,globaldce,strip-dead-prototypes \
    -internalize-public-api-list=symphony_musl_start "$work/linked.bc" -o "$work/pruned.bc"
# The backend introduces calls to these routines before its own GlobalDCE pass.
units=("$work/pruned.bc")
for name in adddf3 subdf3 muldf3 divdf3 comparedf2 fixdfsi fixunsdfsi floatsidf floatunsidf fp_mode; do
    module="$work/rt-$name.bc"
    "$clang" "${target_flags[@]}" -c -emit-llvm "$runtime/$name.c" -o "$module"
    units+=("$module")
done
"${LLVM_LINK:-llvm-link}" "${units[@]}" -o "$work/busybox-musl.bc"
"${LLVM_NM:-llvm-nm}" --undefined-only "$work/busybox-musl.bc" >"$work/busybox-musl-undefined.txt"
awk '
    $1 != "U" { next }
    $2 ~ /^(setjmp|longjmp|symphony_linux_(clone|syscall|tls_data_size|tls_size|tls_template))$/ { next }
    { print "Unresolved BusyBox symbol: " $2 > "/dev/stderr"; failed = 1 }
    END { exit failed }
' "$work/busybox-musl-undefined.txt"
mv "$work/busybox-musl.bc" "$work/busybox-musl-undefined.txt" "$build/"
