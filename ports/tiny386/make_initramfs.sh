#!/bin/sh
# Create a Linux initramfs with an interactive BusyBox shell on /dev/console.
set -eu

if [ "$#" -ne 3 ]; then
    echo "Usage: $0 KERNEL_GEN_INIT_CPIO I486_STATIC_BUSYBOX OUTPUT.cpio" >&2
    exit 2
fi

generator=$(realpath "$1")
busybox=$(realpath "$2")
output=$(realpath -m "$3")
if [ ! -x "$generator" ] || [ ! -f "$busybox" ]; then
    echo "Expected a built gen_init_cpio and a static i486 BusyBox binary." >&2
    exit 2
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# gen_init_cpio's file list uses whitespace as the field delimiter.
ln -s "$busybox" "$work/busybox"
cd "$work"
cat > init <<'INIT'
#!/bin/sh
export PS1="# "
exec /bin/sh -i
INIT
cat > files <<'FILES'
dir /bin 0755 0 0
dir /dev 0755 0 0
dir /proc 0555 0 0
dir /sys 0555 0 0
nod /dev/console 0600 0 0 c 5 1
nod /dev/null 0666 0 0 c 1 3
file /init init 0755 0 0
file /bin/busybox busybox 0755 0 0
slink /bin/sh busybox 0777 0 0
slink /bin/cat busybox 0777 0 0
slink /bin/ls busybox 0777 0 0
slink /bin/mount busybox 0777 0 0
slink /bin/uname busybox 0777 0 0
FILES
"$generator" -t 0 files > archive
cat archive > "$output"
