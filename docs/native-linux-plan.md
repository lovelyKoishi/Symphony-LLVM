# 计划任务：让 Linux 原生运行在 Symphony 上

## 目标与完成标准

从复位加载 **Symphony 机器码的 Linux 内核**，启动同样编译为 Symphony 机器码的 BusyBox，在 Turing Complete 的屏幕和键盘上进入交互式 `ash`。首版采用单核、32 位大端、无 MMU，使用 initramfs 和可信的静态用户程序。用户态可执行格式和 ABI 在工具链阶段确认。无 MMU 会限制普通 `fork()` 和部分 `mmap()` 行为。 [Linux 无 MMU 文档](https://docs.kernel.org/admin-guide/mm/nommu-mmap.html)

- 一条文档化的构建流程能从锁定版本的 Linux、libc 和 BusyBox 源码生成可加载的原生镜像。
- 参考仿真器和实际 Turing Complete 电路都能从复位进入 Shell。键盘输入 `echo a`、`uname -a` 及至少一个需要加载程序的命令，确认输出正确。
- 一个从不主动让出 CPU 的用户程序运行时，另一个程序仍能得到调度。
- 记录原生镜像、启动盘和内核运行时的 RAM 用量。按用户的新电路，内存和磁盘容量不设项目预算。用实际镜像和运行数据核对装载地址和可寻址范围。记录从回车到 `echo a` 输出的周期数，Tiny386 版的同口径基线为 **38.88 M 周期**。

## 当前进度

- [x] Tiny386 版 Linux 已进入 BusyBox Shell，作为功能和性能对照。 [现有启动方式](tiny386-linux.md)
- [x] 用户实机验证了定时器和键盘 IRQ、`STATUS.IE` 读写、`CAUSE` 仲裁及 `EPC` 捕获。两路同时挂起时显示 `TK`。 [IRQ 测试](../asm/irq_priority_probe.asm)
- [x] 用户实机验证了中断中用 `wrctl EPC` 改写返回地址，`iret` 使屏幕从 `A` 变成 `B`。 [EPC 改写测试](../asm/irq_epc_switch.asm)
- [x] 用户实机确认了 **A ↔ B 反复切换**的显示结果。参考测试在比较栈哨兵与执行条件跳转之间注入 IRQ，完成 11 次切换并达到 `A6/B6`。 [双任务测试](../asm/irq_context_switch.asm)
- [x] 用户实机确认同步 `trap` 测试显示 `01`，在 `IE=0` 和 `IE=1` 下均能进入并返回。 [同步异常测试](../asm/trap_probe.asm)
- [x] 用户实机确认同步 `trap` 的独立内核栈测试显示 `P`。 [双栈测试](../asm/kernel_stack_probe.asm)
- [x] 用户实机确认定时器 IRQ 的双栈测试显示 `P`。 [定时器双栈测试](../asm/kernel_stack_irq_probe.asm)原生内核和工具链扩展仍待实现。
- [x] 用户实机确认处理程序在内核栈上改写 `USP` 和 `EPC` 后，`iret` 从 A 切到了 B。 [用户栈切换测试](../asm/user_stack_switch_probe.asm)

## 阶段 1 · 完整中断现场与参考模型

- [x] 跑通双任务汇编测试。A、B 各用自己的栈和计数器，二者都持续运行且从不主动让出 CPU。IRQ 入口在覆盖寄存器前保存 `r1–r13`、`flags` 和 `EPC`，按任务记录各自的帧栈指针。恢复另一任务的现场，再执行 `iret`。该测试的两个任务共用相同的 IRQ 返回使能状态。
- [x] 参考仿真器支持控制寄存器别名、IRQ、`trap` 与双栈。自动测试覆盖定时器与键盘仲裁、`trap` 优先、`iret` 恢复、写栈指针与 IRQ 同拍，以及现有的任务切换汇编。 [自动测试](../tests/test_irq.py)

**验收**：参考机与实机均能长时间交替运行。两行计数各自递增，栈哨兵保持正确。故意让 IRQ 撞上跳转、内存写入及 `cmp` 后的条件跳转，确认下一 PC、写入次数和 `flags` 都正确。

## 阶段 2 · 系统调用入口与平台接口

- [x] 实现并验证同步 `trap` 的基础入口。使用 `CAUSE=3`，捕获 `EPC=PC+4`，进入时屏蔽 IRQ，`iret` 恢复返回地址和原 `IE`。测试使用当前栈，不涉及内核栈切换。
- [x] 在参考仿真器里从复位进入 C，再经独立的内核栈完成 `trap` 和定时器 IRQ。 [启动汇编](../asm/native_boot.asm) · [C 入口](../examples/native_boot.c)
- [x] 启动样例使用 64 字节异常帧从汇编调用 C 处理函数。样例 ABI 用 `r1` 传系统调用号，`r2–r4` 传 `write(fd, buf, count)` 的参数，通过 `r1` 返回写入字节数或负错误码。参考测试验证成功写入、`EBADF`、`ENOSYS` 和 `iret` 的寄存器恢复。
- [ ] 为 Linux 定义正式系统调用 ABI 和用户内存访问规则，明确内核临界区的 IRQ 嵌套约定。
- [ ] 固定复位入口、内存布局、控制台和键盘接口。保留现有可重装定时器，给 Linux 提供单调时钟读口和可编程到期中断。
- [ ] 核对新电路的主内存和持久存储地址线，并按实际寻址范围调整汇编器、链接布局和参考仿真器。现有参考实现的 24 位主存索引属于旧配置。
- [ ] 明确首版用户／内核边界。若采取可信用户程序和共享物理内存，记录其权限限制以及内核栈切换机制。隔离可作为后续扩展。

**验收**：汇编用户程序通过 `trap` 进入内核，在内核栈上调用一个处理函数后恢复现场，回到 `trap` 的下一条指令。分别在 `IE=0` 和定时器 IRQ 挂起时验证。

### 启动接口

| 接口 | 已知行为与移植约定 |
| --- | --- |
| 复位与异常 | 从 `0x0000` 启动。IRQ 与 `trap` 共用固定入口 `0x0100`，按 `CAUSE` 分发。链接时检查复位代码和异常入口的位置，并在初始化栈和中断处理程序后打开 `STATUS.IE`。 |
| 初始栈和 BSS | 链接脚本提供栈顶和 BSS 起止符号。启动汇编设栈并显式清零 BSS 后调用 C。样例的 `0x3000`、`0x4000` 是测试镜像的栈顶，正式地址由链接布局决定。 |
| 早期控制台 | 使用 `screen` 选择 ASCII 8 模式。当前样例从 `0x1000` 起使用 96 × 40 字节，范围为 `[0x1000, 0x1f00)`。如果沿用该显存地址，链接脚本应为这段 RAM 留空间。 |
| 键盘与定时器 | `CAUSE=2` 时用 `keyboard` 读队列。`CAUSE=1` 时用 `out 0` 确认并停表，非零值重装倒计时。首版先验证周期节拍可以持续驱动内核。 |
| 时间读口 | 按 `time_0`、`time_1` 读取同一份 64 位快照。若中断处理程序也读取时间，两次指令之间必须避免快照被覆盖。确认读数来源后再决定是否注册为单调时钟源。 |

参考仿真器已验证 `--clear-bss` 生成的启动镜像。镜像装载初始化数据，启动代码设栈并清空 `__sym_bss_start` 到 `__sym_bss_end`，随后进入 C。测试以非零值预填 BSS，并检查 BSS 之后的哨兵和初始化数据保持原值。样例由 Symphony 后端分配这两个边界，接入 Linux 时由正式链接布局提供。

参考：[Linux clocksource 与 clockevent](https://docs.kernel.org/timers/timekeeping.html) · [Linux 异常入口参考](https://github.com/torvalds/linux/blob/master/arch/riscv/kernel/entry.S)

## 阶段 3 · Symphony 编译器与链接器

这一阶段可与阶段 1、2 并行。现有 `symphony-cc` 仍是大端 ARM32 Clang 前端生成 IR、再由独立后端生成 Symphony 汇编。先用最小内核配置收集实际出现的 IR 和链接需求，逐项补齐。 [当前后端能力](backend.md)

- [ ] 固定大端 32 位 C ABI。验证整数和指针宽度、栈对齐、调用约定、结构布局和字节序。
- [ ] 补齐内核实际使用的 `i64` 存取和运算、`varargs`、聚合 ABI、必要的内建函数与屏障。单核原子操作需和 IRQ 屏蔽语义一致。架构专用汇编用 Symphony 手写入口或明确支持的内建接口对接。
- [ ] 支持 C 和汇编混合构建、符号解析、重定位和段布局。明确内核入口、只读数据、初始化数据、BSS、initramfs 和栈之间的地址边界。为静态用户程序确定装载地址或重定位策略。
- [ ] 现有工具先用于打通最小构建。根据 Linux Kbuild 和用户态的实际需求决定何时接入正式的目标对象格式和链接流程。

**验收**：小型跨文件 C／汇编程序能正确链接运行。用测试覆盖 64 位边界值、调用约定、临界区和重定位。冷启动构建中，入口汇编能清 BSS、设栈并成功调用 C 代码打印一行。

## 阶段 4 · 移植 Linux 内核

已在 Linux 6.1.128 源码上运行 `ARCH=symphony defconfig` 和 `prepare`。将仓库的 [arch/symphony](../ports/linux/arch/symphony) 复制到干净的 Linux 源码树的 `arch/` 目录。

```bash
make -C "$kernel" O="$output" ARCH=symphony LLVM=1 CROSS_COMPILE=armeb-linux-gnueabi- defconfig
make -C "$kernel" O="$output" ARCH=symphony LLVM=1 CROSS_COMPILE=armeb-linux-gnueabi- -j1 prepare
```

这里的 Clang 大端 ARM32 目标用于 Kbuild 的编译探测和结构偏移生成。Kbuild 生成的异常帧大小为 64 字节，`USP`、`EPC`、`flags`、`r1` 的偏移分别为 0、4、8、60，与启动样例一致。Symphony 后端已能将该架构的 IRQ 屏蔽接口编译成控制寄存器指令，并通过参考仿真器验证。

用 [构建脚本](../ports/linux/build-kernel-ir.sh) 执行 `ports/linux/build-kernel-ir.sh "$kernel" "$output"` 可复现当前 IR 链接。脚本用 Kbuild 编译已接入的内核单元，生成 `$output/symphony-kernel.ll`，再以 `start_kernel` 为入口尝试生成 Symphony 汇编。目前仍在补齐内核单元和 LLVM 指令支持。后端按 Linux 链接布局放置启动参数表和 initcall 表，允许某个 initcall 级别为空。

同一次构建生成 `$output/symphony-external-symbols.tsv`，列出合并 IR 中的外部符号及引用它们的输入单元。报告在 Symphony 数据布局前生成，因此也会列出后端随后绑定的链接符号。

`ports/linux/build-kernel-ir.sh --list-units "$kernel" "$output"` 从 Kbuild 的归档计划生成 `$output/symphony-kbuild-units.txt`。它展开嵌套归档，按内核链接顺序列出目标 C 单元，包含已经生成过对象的单元。

`ports/linux/build-kernel-ir.sh --compile-all "$kernel" "$output"` 把清单中所有目标交给 Kbuild 生成 LLVM IR。遇到失败会继续编译独立目标，成功的 IR 保留在输出目录，并以非零状态报告整批失败。可用 `SYMPHONY_KBUILD_JOBS` 控制并行度，默认单任务。

精简后的 6.1.128 配置保留 initramfs、TTY、devtmpfs、procfs 和 sysfs，关闭块设备、USB、HID、通用输入驱动、命名空间和 kallsyms。首启用未压缩的 cpio，关闭压缩 initramfs 解码器。`--link-all` 以 Kbuild 归档顺序合并内核 IR，并把 Kbuild 生成的 initramfs 和长度嵌入可回收的初始化区。调度及 CPU idle 代码的边界单独绑定，供内核识别这些代码地址。默认构建模式用于单独检查早期启动依赖。

首份镜像由 389 个内核 C 编译单元构建，二进制大小为 6,864,896 字节。参考仿真器从复位执行镜像，已输出 Linux 版本、内存分区、`ttySY0` 控制台、延时校准及 devtmpfs 初始化日志。按每步 100 ns 运行到 4,000 万步时，仍在 BLAKE2s 初始化自检中。当前嵌入的是 Kbuild 的默认 cpio，它提供 `/dev/console`。

`--link-init-probe` 为内置 initramfs 增加一个位置无关的 bFLT v4 `/init`。它通过 Linux `write()` 打印 `Symphony /init OK`，然后用 `read()` 和 `write()` 从控制台读回并写出一行。已有构建目录需要启用 `CONFIG_BINFMT_FLAT`。新的 Symphony 默认配置已经启用 bFLT，并关闭启动时会批量创建 256 对设备的旧式 BSD PTY。

```bash
ports/linux/build-kernel-ir.sh --link-init-probe "$kernel" "$output"
python3 ports/linux/smoke-init.py --process --signals --tls "$output/symphony-kernel.bin"
```

现在的探针来自 `init-probe.c`。用 `tools/symphony-cc --linux-bflt` 可以生成 C 用户程序。首版 ABI 传递 `argc`、`argv` 和 `envp`，在 `r10` 中保留代码基址，在内核固定的 `0x70` 入口完成远条件跳转。Linux 的 bFLT 装载器重定位数据中的指针并清零 BSS。C 探针通过全局函数指针调用 `write()`，通过另一个全局指针访问输出字符串。

参考仿真器以每步 100 ns 冷启动精简镜像。C 探针作为 PID 1 读取自己的 bFLT 文件头，测试匿名映射，并用无 MMU 的 `CLONE_VM | CLONE_VFORK` 模式启动子进程。子进程通过 `execve()` 加载程序并返回退出码 7，父进程通过 `wait4()` 检查这个退出码。信号探针验证了屏蔽后投递、备用信号栈、由时钟中断投递的 `SIGALRM`，以及阻塞 `read()` 返回 `EINTR` 和使用 `SA_RESTART` 重试这两条路径。TLS 探针检查 `_Thread_local` 的初始值、零填充、指针重定位和 64 字节对齐。子进程用 `CLONE_SETTLS` 接收独立的初始模板并改写自己的变量，父进程保留原值。`execve()` 重新初始化静态 TLS，`rt_sigreturn` 恢复信号前的线程指针。仿真器看到 TLS 标记后注入一行 `xy`，检查终端回显和用户程序写回。完整流程在 9,450 万条仿真指令内通过。编译器集成测试也覆盖两个装载地址和跨 C 文件的零填充 TLS。

`setup_arch` 用 `CONFIG_SYMPHONY_RAM_MIB` 登记从物理地址零开始的 RAM，按页保留内核镜像和 RAM 最后一页。最后一页用于 Linux 的早期文本控制台，避开启动代码和页分配器。默认 16 MiB 来自参考仿真器，新电路使用它实际暴露的值。

内核构建使用 `init_stack` 作为启动栈，配置为 8 KiB 且按栈大小对齐。后端在静态数据和 BSS 之后定义 `_end`，使 `setup_arch` 的保留范围包含启动栈。

调度器的 `__switch_to` 更新单核 `current` 并切换内核栈。被挂起的栈顶保存恢复 PC 和帧指针，恢复时 `r1` 带回刚切出的任务。`copy_thread` 以相同布局构造 Linux 新线程的栈，首次调度时通过 `ret_from_fork` 调用 `schedule_tail` 和线程入口。参考仿真器以两个编译后的 C 执行流验证了同一套栈构造和切换代码。

首次进入用户态时，`symphony_return_to_user` 跳到固定的板级入口，以 `trap` 切进准备好的异常帧，再由 `iret` 恢复用户寄存器和堆栈。用户系统调用先保存现场，再用 `iret` 进入普通内核上下文，释放硬件异常状态后调用 C。用户态 IRQ 在完成硬件处理后，也在普通内核上下文处理重新调度和待投递信号。信号处理函数返回到固定的 `0x60` 入口，由 `rt_sigreturn` 恢复寄存器与掩码。Symphony 采用 Linux 的 asm-generic 32 位系统调用号，用户态构建可用 Kbuild 的 `headers` 目标导出头文件。`r9` 是用户线程指针，架构系统调用 244 设置该值，C 可通过 `__builtin_thread_pointer()` 读取。bFLT 的 C 入口在调用 `main()` 前初始化静态 TLS，链接器提供可供线程运行时复制的 TLS 模板。用户态 API 另提供非局部跳转原语，已测试从递归调用中恢复栈和寄存器。完整 libc 初始化仍待接入。

板上倒计时已注册为 Linux 周期 clockevent。驱动每次确认中断后重装倒计时，并把当前异常帧交给 Linux 的 tick 处理。默认 250 Hz 使用分数累积在 3 和 4 个硬件计数之间切换。当前计时依赖内核周期节拍，单独的单调时钟源仍待接入。

板级控制台绑定到 `ttySY0`。键盘 IRQ 把本地化键码翻译为字符，经过 Linux TTY 的输入队列和行规程。TTY 写出和早期 `printk` 共用屏幕渲染器。参考仿真器已验证键码转换和退格显示，整条 Linux 控制台路径尚待启动验证。

- [ ] 锁定内核版本和最小配置，建立 `arch/symphony`。把启动、内存初始化、异常与系统调用、上下文切换、单核原子/屏障以及用户内存访问接入 Linux。
- [ ] 接入控制台、键盘、IRQ 和时钟。先跑最小配置的内核日志，再验证调度、睡眠和唤醒。
- [x] 接入 initramfs 和 bFLT，构建最小 `/init`。参考仿真器已验证 `/init` 通过 Symphony 系统调用 ABI 执行 `write()` 并打印标记，也验证了键盘到用户态的 `read()`。

**验收**：原生 Linux 从复位输出启动日志，装载 `/init`，而且 `/init` 的首次输出确实经过内核的 `write()`。定时器中断能够调度另一个任务。

参考：[Linux 无 MMU 配置示例](https://github.com/torvalds/linux/blob/master/arch/riscv/configs/nommu_virt_defconfig)

## 阶段 5 · BusyBox 与实机交付

musl 1.2.5 的启动、静态 TLS、`errno` 和基础文件描述符接口已在 bFLT `/init` 中验证。启动适配层把 bFLT 参数和环境补成 musl 需要的辅助向量，并描述链接器生成的 TLS 模板，由 musl 建立自己的线程控制块。上游 `posix_spawn()` 接上 Symphony 的 `__clone` 后，可以在独立的子进程栈上执行 `execve()`。探针验证了子进程退出码 7，以及目标不存在时由错误管道返回 `ENOENT`。参考仿真器在 9,900 万条指令内完成了这组检查和键盘往返。

```bash
make -C "$kernel" O="$output" ARCH=symphony LLVM=1 CROSS_COMPILE=armeb-linux-gnueabi- headers
bash ports/linux/musl/build-probe.sh "$musl" "$output/usr/include" "$userspace"
ports/linux/build-kernel-ir.sh --link-init "$userspace/init" "$kernel" "$output"
python3 ports/linux/smoke-init.py --ready-line 'Symphony musl OK' "$output/symphony-kernel.bin"
```

BusyBox 1.37.0 的 `ash` 上游配置要求 MMU，源码也依赖 `fork()` 继续执行子进程中的 shell 代码。外部命令可通过已验证的 `posix_spawn()` 路径执行。无 MMU 的 `ash` 移植还需要处理子 shell、命令替换、管道和后台任务中的 shell 状态。

[`ash-nommu.patch`](../ports/linux/busybox/ash-nommu.patch) 增加 `CONFIG_ASH_NOMMU` 并将前台外部命令接到 `posix_spawn()`。在宿主机上以 `CONFIG_NOMMU=y` 构建的 BusyBox 已验证子进程退出码、PATH 搜索、无 shebang 脚本回退、环境变量传递，以及启动错误返回 126/127 后继续执行。

在独立、干净的 BusyBox 1.37.0 源码目录准备配置和生成头，再用 Symphony UAPI 与 musl 头编译目标 IR。基础命令由 [applets.txt](../ports/linux/busybox/applets.txt) 列出，编译和 initramfs 里的命令链接都使用这份清单。`CONFIG_LFS=y` 对应 musl 的 64 位 `off_t`。生成的 `busybox.bc` 保留入口 `main`，`busybox-undefined.txt` 列出链接用户态运行库需要补齐的符号。

```bash
patch -d "$busybox" -p1 < ports/linux/busybox/ash-nommu.patch
make -C "$busybox" allnoconfig
options='NOMMU|ASH_NOMMU|ASH|SH_IS_ASH|ASH_ECHO|LFS|BUSYBOX|LONG_OPTS|FEATURE_LS_SORTFILES|FEATURE_LS_COLOR|FEATURE_FAST_TOP'
while IFS= read -r source; do
    name=${source##*/}
    name=${name%.c}
    options+="|${name^^}"
done <ports/linux/busybox/applets.txt
sed -i -E "s/^# (CONFIG_($options)) is not set$/\\1=y/; s/^CONFIG_SH_IS_NONE=y$/# CONFIG_SH_IS_NONE is not set/" "$busybox/.config"
make -C "$busybox" oldconfig </dev/null
make -C "$busybox" -j2
bash ports/linux/busybox/build-ir.sh "$busybox" "$musl" "$output/usr/include" "$userspace/busybox"
bash ports/linux/busybox/link-musl.sh "$musl" "$output/usr/include" "$userspace/busybox" "$compiler_rt"
bash ports/linux/busybox/build-initramfs.sh "$userspace/busybox" "$kernel"
ports/linux/build-kernel-ir.sh --link-initramfs "$userspace/busybox/initramfs.list" "$kernel" "$output"
```

`busybox-musl.bc` 已与选定的 musl 组件静态合并。强未定义符号只剩 Symphony 后端负责的系统调用、线程本地存储和非局部跳转入口。后端已越过 BusyBox 的运行时栈分配、bFLT 窄地址常量和 musl 的 64 位乘法溢出检查。`$compiler_rt` 指向 [compiler-rt 21.1.8](https://github.com/llvm/llvm-project/releases/tag/llvmorg-21.1.8) 源码。LLVM 后端将双精度算术、比较及与 32 位整数的转换降到 compiler-rt，并保留 musl 的浮点格式化路径。完整 BusyBox 可以生成 Symphony bFLT 文件。

内核的 `--link-initramfs` 可以嵌入自定义 Kbuild cpio 清单。`ports/linux/busybox/init.c` 作为 PID 1 执行 `/bin/sh -i`，清单提供 `/dev/console`、`/bin/busybox` 和指向 BusyBox 的 `/bin/sh`。用 `smoke-init.py --shell` 冷启动这类镜像，验证键盘输入、`ash` 内建 `echo`、`uname -a` 和通过 `posix_spawn()` 运行的外部 BusyBox 命令。

参考仿真器的 RAM 默认配置为 16 MiB，可通过 `--ram-mib` 改变。内核的 `CONFIG_SYMPHONY_RAM_MIB` 使用同一个值。内核构建脚本会把该配置传给汇编器，冷启动时把相同的值传给 `smoke-init.py`。例如 32 MiB 镜像使用 `CONFIG_SYMPHONY_RAM_MIB=32` 构建，并用 `smoke-init.py --ram-mib 32 --shell` 验证。

32 MiB 镜像把 `symphony-kernel.bin` 装入主存的字节地址 0，从 PC 0 复位。内核保留起始地址为 `0x01fff000` 的最后一页作为 ASCII8 显存。初始文件系统随内核镜像装载，启动不读取持久存储。电路使用异常入口 `0x100`、键盘 IRQ 和倒计时 IRQ，以及 STATUS 的 IE／内核栈使能位。可用游戏存档中的 `spec.isa` 再汇编一次内核，并逐字节比较输出，以校验指令编码。

32 MiB 的参考镜像为 7,946,240 字节，在 174,500,000 条指令内出现 `ash` 提示符。内核报告早期可用内存为 24,508 KiB，另有 1,760 KiB 初始化区在启动过程中回收。内核已接通 `readv`、`writev` 和 `uname`。实际 `newtech` 存档的 ISA 重汇编结果与参考镜像逐字节相同。

独立的 `/init` 探针用共享地址空间和独立用户栈创建第二个任务。两个任务都在用户态忙等对方推进共享状态，等待期间没有系统调用。参考仿真器冷启动验证了定时器抢占、子任务退出和键盘往返，在 94,500,000 条指令内观察到全部结果。

### 在 Turing Complete 中从主存冷启动

1. 将 `newtech` 电路的主存设为 32 MiB，把 `symphony-kernel.bin` 作为原始字节打开到主存地址 `0`，从 PC `0` 复位。内核镜像已内嵌 initramfs，这条路径无需配置 Persistent Memory。
2. 使用 Localized 键盘和 ASCII8 屏幕。出现 `BusyBox v1.37.0 built-in shell (ash)` 和 `#` 后，输入 `echo a`、`uname -a` 和 `/bin/busybox echo symphony-child-ok`。预期输出分别是 `a`、含 `6.1.128` 与 `symphony` 的版本行，以及 `symphony-child-ok`。

参考仿真器使用同一个镜像，验证了上面的三条命令。按回车后，`echo a` 的输出在 80,384 条指令内可见，采样间隔为 512 条指令。Tiny386 版的记录为 38.88 M 周期。游戏电路上的冷启动和周期数待实测。

游戏实测的早期内核停在 `kernel/irq_work.c:235`。在参考模型中让外设 IRQ 入口保留 `STATUS.IE` 的读值，同时继续禁止 IRQ 嵌套，可复现同一处 panic。修正版在进入 Linux 的 C 中断处理函数前显式清零 IE，保留栈选择位，并由 `iret` 恢复中断前的 IE。当前实机复测镜像为 `build/native-linux/kernel-32m/symphony-kernel-irq-mask.bin`。

电路修改后，用户实测定时器探针显示 `001`。下一步用原始 `symphony-kernel.bin` 冷启动，验证电路自身的 IRQ 入口清零和返回恢复能否通过 Linux 的检查。

用户随后报告游戏电路已进入 shell。基础工具镜像包含 `ls`、`pwd`、`mkdir`、`rmdir`、`touch`、`rm`、`cp`、`mv`、`ln`、`cat`、`head`、`tail`、`wc`、`ps`、`uptime`、`dmesg`、`uname` 和 `echo`。`/init` 挂载 `/proc` 和 `/sys`，根文件系统提供可写的 `/tmp`。musl 使用 Symphony 的 asm-generic 文件打开标志。

用 `smoke-init.py --shell --check-ls` 检查 `ls -l /bin` 的目录列表和链接目标。用 `--shell --check-tools --max-steps 460000000` 验证建目录、复制文件、通过链接读取字节数、进程列表及运行时间。

32 MiB 基础工具版在参考仿真器冷启动通过，`ls -l` 显示 `link -> copy`，`wc -c` 通过链接读到 6 字节，`ps` 列出 PID 1 的 `/bin/sh -i`，`uptime` 输出负载。测试在 417,100,864 条指令内完成。

### ASCII32 彩色控制台

启用 `CONFIG_SYMPHONY_CONSOLE_ASCII32=y` 后，启动日志和 `ttySY0` 共用 ASCII32 显存。字符格仍是 96 × 40，每格按大端字节顺序存放字符、RGB332 前景、RGB332 背景和填充。32 MiB 配置下，显存基址是 `0x01ffc000`，占用最后四页。主存镜像仍从地址 `0` 装载。

在 Shell 中运行 `ls --color=always -l /bin`。控制台支持 BusyBox 使用的 ANSI SGR 颜色、亮色、反色和重置，也能续读跨多次写入的颜色序列。用 `smoke-init.py --ram-mib 32 --shell --check-color` 同时检查目录输出和显存中 `ls -> busybox` 的前景色字节。

```bash
python3 ports/linux/smoke-init.py "$output/symphony-kernel.bin" --ram-mib 32 --shell
```

### 从 Persistent Memory 启动

遇到只能导入持久存储的电路时，可另行生成引导程序和存储镜像。

```bash
python3 ports/linux/pack-game.py "$output/symphony-kernel.bin" "$output/game" --ram-mib 32
python3 ports/linux/smoke-init.py "$output/game/symphony-linux-loader.bin" \
    --persistent-image "$output/game/symphony-linux-persistent.bin" --ram-mib 32 --shell
```

1. 在 `newtech` 电路中将主内存设为 32 MiB，使用该电路的 IRQ 版 ISA 打开 `symphony-linux-loader.asm`。
2. 将 `symphony-linux-persistent.bin` 作为原始字节导入 Persistent Memory 的地址 0，随后从 PC 0 复位。引导程序将镜像搬到主存地址 0，最后经 `0x01ffe000` 的临时代码补齐入口并跳入内核。
3. 出现 `ash` 提示符后，运行主存冷启动所列的验收命令。参考仿真器已验证整条持久存储启动路径。

- [x] 移植最小 libc 的启动和系统调用封装，构建无 MMU 配置的静态 BusyBox。把它和控制台设备节点装入 initramfs。
- [x] 打包可在游戏里导入的程序和数据，写明主内存、持久内存地址、IRQ 接法、启动方式和预期输出。
- [ ] 用同一镜像完成参考仿真器与游戏实机验收，记录内存余量、启动周期和 `echo a` 周期，并对照 Tiny386 结果。
