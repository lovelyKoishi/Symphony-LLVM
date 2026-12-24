#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail

if [[ $# != 3 ]]; then
    echo "Usage: bash $0 MUSL_1_2_5_SOURCE LINUX_UAPI_INCLUDE BUILD_DIR" >&2
    exit 2
fi
musl=$(realpath "$1")
uapi=$(realpath "$2")
build=$(realpath -m "$3")
clang=${CLANG:-clang}
if [[ $(cat "$musl/VERSION") != 1.2.5 || ! -f "$uapi/asm/unistd.h" ]]; then
    echo "Expected musl 1.2.5 sources and Symphony Linux UAPI headers" >&2
    exit 1
fi
mkdir -p "$build/include/bits"
# Symphony uses asm-generic open flags, including O_DIRECTORY and O_DIRECT.
cp "$musl/arch/generic/bits/fcntl.h" "$build/include/bits/fcntl.h"
sed -f "$musl/tools/mkalltypes.sed" "$musl/arch/arm/bits/alltypes.h.in" \
    "$musl/include/alltypes.h.in" >"$build/include/bits/alltypes.h"
awk '
    /^typedef int greg_t/ { print "#include <symphony_signal_context.h>"; context = 1 }
    /^#define SA_NOCLDSTOP/ { context = 0 }
    !context && $2 != "SA_RESTORER" { print }
' "$musl/arch/arm/bits/signal.h" |
    sed '/^#if defined(_GNU_SOURCE) || defined(_BSD_SOURCE)$/d' >"$build/include/bits/signal.h"
{
    printf '#include <asm/unistd.h>\n'
    "$clang" --target=armeb-none-eabi -march=armv7-a -ffreestanding -I "$uapi" \
        -dM -E -include asm/unistd.h -x c /dev/null |
        awk '$2 ~ /^__NR_[[:alnum:]_]+$/ {print "#define SYS_" substr($2, 6) " " $2}'
    # The 32-bit asm-generic UAPI calls this number llseek.
    printf '#define SYS__llseek SYS_llseek\n'
} >"$build/include/bits/syscall.h"
