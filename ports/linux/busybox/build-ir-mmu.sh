#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build native MMU BusyBox (CONFIG_NOMMU=n, true fork()) LLVM IR bitcode.
set -euo pipefail

if [[ $# != 4 ]]; then
    echo "Usage: bash $0 BUSYBOX_1_37_0_MMU_SOURCE MUSL_1_2_5_SOURCE LINUX_UAPI_INCLUDE BUILD_DIR" >&2
    exit 2
fi
recipe=$(cd "$(dirname "$0")" && pwd)
port="$recipe/../musl"
busybox=$(realpath "$1")
musl=$(realpath "$2")
uapi=$(realpath "$3")
build=$(realpath -m "$4")
clang=${CLANG:-clang}
mapfile -t applet_sources < "$recipe/applets.txt"
if grep -qx "CONFIG_NOMMU=y" "$busybox/.config"; then
    echo "MMU BusyBox requires CONFIG_NOMMU to be disabled" >&2
    exit 1
fi
options=(ASH SH_IS_ASH ASH_ECHO LFS BUSYBOX LONG_OPTS
         FEATURE_LS_SORTFILES FEATURE_LS_COLOR FEATURE_LS_COLOR_IS_DEFAULT
         FEATURE_FAST_TOP FEATURE_EDITING)
for source in "${applet_sources[@]}"; do
    name=${source##*/}
    name=${name%.c}
    options+=("${name^^}")
done
for option in "${options[@]}"; do
    if ! grep -qx "CONFIG_$option=y" "$busybox/.config"; then
        echo "BusyBox requires CONFIG_$option=y" >&2
        exit 1
    fi
done
mkdir -p "$build"
CLANG="$clang" bash "$port/prepare-headers.sh" "$musl" "$uapi" "$build"
work=$(mktemp -d "$build/busybox-ir.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
cd "$busybox"
flags=(
    --target=armeb-none-eabi -march=armv7-a -mfloat-abi=soft -std=gnu99 -O1
    -ffreestanding -fno-builtin -fno-stack-protector -fno-vectorize -fno-slp-vectorize
    '-DBB_VER="1.37.0"' '-DBB_EXTRA_VERSION=""' -DBB_GLOBAL_CONST=
    -D__linux__ -D_GNU_SOURCE -D_LARGEFILE64_SOURCE -D_FILE_OFFSET_BITS=64
    -include include/autoconf.h -I include
    -I "$port" -I "$build/include" -I "$musl/arch/arm" -I "$musl/arch/generic"
    -I "$musl/include" -I "$uapi"
)
sources=(
    "${applet_sources[@]}"
    console-tools/clear.c
    coreutils/libcoreutils/cp_mv_stat.c
    shell/{ash,ash_ptr_hack,shell_common}.c
    libbb/{appletlib,auto_string,bb_cat,bb_strtonum,common_bufsiz,compare_string_array,const_hack,copyfd}.c
    libbb/{concat_path_file,mode_string,printable_string,xreadlink}.c
    libbb/{ask_confirmation,copy_file,fclose_nonstdin,human_readable,isdirectory,make_directory}.c
    libbb/{lineedit,lineedit_ptr_hack,perror_nomsg_and_die,procps,read_key,remove_file,vfork_daemon_rexec,xgetcwd}.c
    libbb/{bb_pwd,concat_subpath_file,inode_hash,xrealloc_vector}.c
    libbb/{default_error_retval,endofname,fflush_stdout_and_exit,full_write,get_last_path_component,getopt32}.c
    libbb/{last_char_is,llist,messages,parse_mode,perror_msg,ptr_to_globals,read,read_printf}.c
    libbb/{safe_poll,safe_strncpy,safe_write,signals,sysconf,time,u_signal_names,verror_msg}.c
    libbb/{wfopen,wfopen_input,xatonum,xfunc_die,xfuncs,xfuncs_printf}.c
)
units=()
for source in "${sources[@]}"; do
    module="$work/${source//\//-}.bc"
    "$clang" "${flags[@]}" -c -emit-llvm "$source" -o "$module"
    units+=("$module")
done
"${LLVM_LINK:-llvm-link}" "${units[@]}" -o "$work/linked.bc"
"${LLVM_OPT:-opt}" -passes=internalize,globaldce,strip-dead-prototypes \
    -internalize-public-api-list=main "$work/linked.bc" -o "$work/busybox.bc"
"${LLVM_NM:-llvm-nm}" --undefined-only "$work/busybox.bc" >"$work/busybox-undefined.txt"
mv "$work/busybox.bc" "$work/busybox-undefined.txt" "$build/"
