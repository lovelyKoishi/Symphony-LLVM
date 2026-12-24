# Symphony LLVM

将 freestanding C 编译为 Turing Complete 的 Symphony 汇编。驱动调用 Clang 生成 LLVM IR，再由独立后端 `llvm2symphony` 生成汇编。项目附带汇编器和参考仿真器。

## 构建

需要 LLVM 23+ 开发库、相匹配的 Clang 和 `llvm-link`、CMake、Ninja、C++20 编译器和 Python 3。

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure -E bmp_viewer
```

构建产物包含独立后端 `build/llvm2symphony` 以及 C++20 高速参考仿真器 `build/symphony-emu`（支持 `events-isa`、`--irq`、`--mmu`，实测吞吐 120+ MHz，支持 `--interactive` 终端直连）。

若 CMake 找不到 LLVM，可加 `-DLLVM_DIR="$(llvm-config --cmakedir)"`。

## 编译和运行

```bash
python3 tools/symphony-cc examples/arithmetic.c -o build/arithmetic.asm
python3 tools/symphony_machine.py build/arithmetic.asm --run
```

预期输出为 `out: 60 6 2`。也可在 Turing Complete 中使用项目对应的 ISA 定义打开生成的汇编。运行 `python3 tools/symphony-cc --help` 可查看编译选项。LLVM IR 输入格式见 [后端文档](docs/backend.md)。

## 支持的 ISA

工具链内置 4 套 Symphony ISA 定义，可通过 `symphony-cc --isa <名称>` 指定目标 ISA，并用 `symphony_machine.py --isa <路径>` 在参考仿真器中运行验证：

| `--isa` 选项 | ISA 文件 | 输入指令 | 中断 / 特权扩展 | MMU / TLB 扩展 | 说明 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `events`（默认） | [isa/spec.isa](isa/spec.isa) | `read_event`、`set_events` | 无 | 无 | 新版事件输入裸机 ISA，支持键盘与鼠标事件 |
| `keyboard` | [isa/spec.keyboard.isa](isa/spec.keyboard.isa) | `keyboard` | 无 | 无 | 旧版纯键盘裸机 ISA，兼容原版无事件硬件 |
| `irq` | [isa/spec.irq.isa](isa/spec.irq.isa) | `keyboard` | `iret`、`trap`、`rdctl`、`wrctl` 及 `CAUSE`–`USP` | 无 | 中断与特权扩展版（`--irq` 默认选择此项） |
| `mmu` | [isa/spec.mmu.isa](isa/spec.mmu.isa) | `read_event`、`set_events` | 同 `irq` | `BADADDR`、`ASID`、`TLB_IDX`、`TLB_TAG`、`TLB_ENTRY` | 事件输入 + 中断 + MMU 完整扩展版 |

选择旧版纯键盘 ISA 编译并运行的示例：

```bash
python3 tools/symphony-cc -O1 --isa keyboard --tty examples/typewriter.c -o build/typewriter_kb.asm
python3 tools/symphony_machine.py --isa isa/spec.keyboard.isa build/typewriter_kb.asm --run --keys 0x141
```

## 示例程序

- **旋转甜甜圈**。在 Turing Complete 中打开 [donut.asm](asm/donut.asm)。[C 源码](ports/donut.c) · [动画预览](docs/previews/donut.gif)
- **BMP 查看器**。将未压缩的 24/32 位 BMP 导入持久磁盘地址 0，再运行 [bmp_viewer.asm](asm/bmp_viewer.asm)。程序自动识别图片尺寸。[使用说明](docs/bmp-viewer.md) · [示例图片](images/test_pattern.bmp)
- **简单 Shell**。支持 `help`、`echo`、`clear`、`about`、`exit`。[ASCII32 版](asm/shell.asm) · [ASCII8 版](asm/shell_ascii8.asm) · [使用说明](docs/shell.md)

其他程序见 [汇编示例](asm/README.md)。

## 支持范围

支持 32 位以内整数、64 位整数（`i64` 存取、算术、位运算、移位、比较及参数/返回值传递）、可变参数（`va_list`）、指针、数组、结构体、递归和函数指针。运行库提供设备接口、常用 C 库函数子集、TTY 和 2D 图形。硬件浮点与完整 libc 尚未支持。

## Linux 移植（NOMMU & MMU v1）

项目包含完整的 `arch/symphony` Linux 6.1.128 移植（位于 [ports/linux/](ports/linux/)），支持 NOMMU（bFLT）与完整 `CONFIG_MMU=y`（1024 项 TLB、ASID、Global 位、双栈特权隔离、按需缺页、写时复制 COW、ELF32 BusyBox `ash` 真 `fork()` 管道与 ASCII32 彩色 VT100 控制台）：

```bash
# 在 C++ 高速仿真器中交互式启动 MMU Linux（Ctrl+] 退出）
./build/symphony-emu --mmu --ram-mib 32 --interactive build/native-linux/kernel-mmu/symphony-kernel.bin
```

## 文档

- [MMU v1 硬件规范与架构说明](docs/mmu.md)
- [原生 Linux 移植说明](docs/native-linux-plan.md)
- [MMU 升级前基线架构文档](docs/previous.md)
- [C 库接口和使用示例](docs/libc.md)
- [图形库接口和使用示例](docs/gfx.md)
- [TTY 接口和使用示例](docs/tty.md)
- [后端实现、ABI、内存布局和限制](docs/backend.md)
- [架构与硬件行为](docs/architecture.md)
- [汇编器规定](docs/assembly.md)

第三方移植代码保留各自许可证，见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
