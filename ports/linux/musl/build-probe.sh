#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail

if [[ $# != 3 ]]; then
    echo "Usage: bash $0 MUSL_1_2_5_SOURCE LINUX_UAPI_INCLUDE BUILD_DIR" >&2
    exit 2
fi
port=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$port/../../.." && pwd)
musl=$(realpath "$1")
uapi=$(realpath "$2")
build=$(realpath -m "$3")
backend=${SYMPHONY_BACKEND:-"$repo/build/llvm2symphony"}
clang=${CLANG:-clang}
CLANG="$clang" bash "$port/prepare-headers.sh" "$musl" "$uapi" "$build"

units=(
    env/__libc_start_main.c env/__init_tls.c env/__environ.c
    internal/libc.c internal/defsysinfo.c internal/syscall_ret.c
    misc/getauxval.c errno/__errno_location.c
    thread/__syscall_cp.c thread/default_attr.c string/memcpy.c
    unistd/read.c unistd/write.c unistd/getpid.c unistd/close.c
    unistd/pipe.c unistd/pipe2.c unistd/_exit.c
    exit/exit.c exit/_Exit.c exit/abort_lock.c
    signal/sigaction.c signal/sigismember.c signal/block.c
    thread/__lock.c thread/pthread_setcancelstate.c thread/pthread_sigmask.c
    process/posix_spawn.c process/execve.c process/waitpid.c
)
for i in "${!units[@]}"; do
    units[$i]="$musl/src/${units[i]}"
done
python3 "$repo/tools/symphony-cc" "$port/startup.c" "$port/probe.c" "$port/clone.c" "${units[@]}" \
    --linux-bflt --linux-external-tls --entry symphony_musl_start \
    --data-base 65536 -O1 --backend "$backend" --clang "$clang" \
    -D_GNU_SOURCE -I "$port" -I "$musl/src/include" -I "$musl/src/internal" \
    -I "$build/include" -I "$musl/arch/arm" -I "$musl/arch/generic" \
    -I "$musl/include" -I "$uapi" -o "$build/init"
