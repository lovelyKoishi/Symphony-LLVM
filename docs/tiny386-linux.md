# 在 Symphony 上运行 Linux

Tiny386 在 12 MiB 客户机内存中直启 32 位 Linux。8259 中断控制器和 8254 定时器为内核提供时钟，COM1 将输出送到 Symphony 文本屏幕，并将 Localized 模式的按键送给 Linux。根文件系统从 initramfs 加载。

## 在 Turing Complete 中运行

1. 在 Symphony 机器上打开 `build/tiny386-linux.asm`，使用项目的 [ISA 定义](../isa/spec.isa)。
2. 将 `build/tiny386-linux-raw.img` 作为原始字节导入 Persistent Memory 地址 0。启动映像需要约 2.2 MiB 持久空间，Symphony 主内存需为 16 MiB。
3. 将键盘设为 Localized，启动机器。等屏幕显示 BusyBox 的 `#` 提示符后，可以输入 `echo OK` 并回车。

## 构建 Symphony 程序

在仓库根目录执行以下命令。

```bash
cmake --build build -j1
python3 tools/symphony-cc -O1 -DTINY386_SYMPHONY \
  -I third_party/tiny386 -I ports/tiny386 --data-base 0x200000 --tty \
  third_party/tiny386/i386.c third_party/tiny386/i8254.c \
  third_party/tiny386/i8259.c ports/tiny386/linux.c runtime/libc/string.c \
  -o build/tiny386-linux.asm
```

## 验证 Linux 命令行

下面的验证器执行汇编生成的 Symphony 指令。它在 BusyBox 提示符出现后送入键盘事件，执行 `echo SYMPHONY-LINUX-OK`，并检查命令的输出。冷启动实测约需要 679 亿条 Symphony 指令。

```bash
python3 tools/symphony_machine.py build/tiny386-linux.asm --binary build/tiny386-linux.bin
cc -O3 ports/tiny386/verify_linux.c -o build/verify-tiny386-linux
build/verify-tiny386-linux build/tiny386-linux.bin build/tiny386-linux-raw.img \
  140000000000 build/tiny386-linux.checkpoint
```

最后的可选参数保存验证通过时的机器状态。可以用它生成配套的恢复程序与磁盘，再按相同的游戏导入步骤加载这一对文件。

```bash
python3 ports/tiny386/pack_checkpoint.py build/tiny386-linux.asm \
  build/tiny386-linux.checkpoint build/tiny386-linux-resume.asm build/tiny386-linux-resume.img
```

## 生成 Linux 启动映像

启动盘用同一次内核编译生成的 `bzImage` 和 ELF32 `vmlinux`。`bzImage` 提供引导头，直接装入 `vmlinux` 可省去客户机解压。仓库中的 [Linux 6.1 配置](../ports/tiny386/linux-6.1.config) 用于 Linux 6.1.128。将它复制到内核源码目录的 `.config` 后，执行 `make ARCH=x86 CC='gcc -std=gnu11' olddefconfig` 和 `make -j2 ARCH=x86 CC='gcc -std=gnu11' bzImage`。

```bash
python3 ports/tiny386/pack_linux.py /path/to/bzImage \
  --vmlinux /path/to/vmlinux --initrd /path/to/initramfs.cpio \
  --cmdline 'console=ttyS0,115200 nokaslr notsc noapic clocksource=jiffies panic=-1 rdinit=/init initramfs_async=0' \
  -o build/tiny386-linux-raw.img
```

initramfs 使用未压缩的 `newc` CPIO 和 i486 静态 BusyBox，构建时选择适用于 i486 的 libc。实测使用 musl 1.2.5 和 BusyBox 1.37.0。内核构建会生成 `usr/gen_init_cpio`，可用它在普通用户权限下创建归档及其中的设备节点。

```bash
sh ports/tiny386/make_initramfs.sh /path/to/linux/usr/gen_init_cpio \
  /path/to/busybox build/tiny386-initramfs.cpio
```

从源码构建 BusyBox 时，在 BusyBox 1.37.0 源码目录执行下面的命令。将工具链替换为已安装的 i486 Linux musl 交叉工具链。

```bash
make allnoconfig
while IFS='=' read -r symbol value; do
  sed -i "s/^# $symbol is not set$/$symbol=$value/" .config
done </path/to/symphony/ports/tiny386/busybox-1.37.config
sed -i 's/^CONFIG_SH_IS_NONE=y/# CONFIG_SH_IS_NONE is not set/' .config
yes '' | make oldconfig
make -j2 CROSS_COMPILE=i486-linux-musl-
```

[Linux x86 引导协议](https://www.kernel.org/doc/html/latest/arch/x86/boot.html)
