# Symphony LLVM Agent Guide

面向 Turing Complete 中 **Symphony** 32 位 CPU 的独立 LLVM IR 后端、汇编器、参考仿真器与裸机运行库。

## 1. 架构速览（`events-isa` 分支）

- **字宽与端序**：32 位寄存器、32 位字节地址、**大端字节序**、基础指令定长 **4 字节**、无分支延迟槽、无硬件浮点。
- **寄存器（16 个，无 `r0`/`r14`/`r15`）**：
  - `zr` (`0`) 恒为 0；`r1`–`r13` (`1..13`) 通用；`sp` (`14`) 栈指针；`flags` (`15`) 比较标志；独立 `PC`。
- **指令类别（`bit 30:29`）**：`0`=I/O、`1`=ALU、`2`=Jump、`3`=Memory；`bit 28` 为 `I`（1 表示低 16 位为 U16 立即数）。
- **I/O 指令（`M = 0`，当前分支默认）**：
  | Opcode | 汇编 | 行为 |
  | :---: | :--- | :--- |
  | `0` | `nop` | 空操作 |
  | `1` | `in %d` | 读输入引脚 32 位值 |
  | `2` | `out %b` / `out %imm16` | 输出到标准输出引脚 |
  | `3` | `screen %a, %b` / `%imm16` | 写屏幕配置寄存器 `%a`（0 模式、1 显存基址、2 前景色/分辨率、3 背景色、4 字体） |
  | `4` | `read_event %d` | 读 32 位输入事件 `(type << 24) \| value`；无事件时 `type = 255` (`0xff000000`) |
  | `5` | `set_events %b` / `%imm16` | 写 14 位事件监听掩码（bit `0..12` 对应事件类型，bit `13` 隐藏屏幕光标；默认仅 bit `0` 开启） |
  | `6` | `time_0 %d` | 刷新 64 位纳秒时间快照并返回低 32 位 |
  | `7` | `time_1 %d` | 返回上次快照的高 32 位（必须先调 `time_0`） |
  | `8` | `counter %d` | 返回本条指令的 `PC`（`call` 伪指令依赖此编码） |

## 2. 高危避坑清单（写汇编 / 改后端必看）

1. **大端序**：`store_32` 写入 `0x12345678` 时，低字节 `0x78` 在 `addr + 3`，不在 `addr`。
2. **寄存器命名**：只能写 `zr`、`sp`、`flags`，不能写 `r0`、`r14`、`r15`。
3. **`flags` 语义**：普通 `add`/`sub`/`mul` 等**不会**修改 `flags`，仅 `cmp` 更新低 3 位（`bit0=E`, `bit1=U`, `bit2=S`）；但 `call` 和 `ret` 伪指令**会覆盖 `flags`**，切勿放在 `cmp` 与条件跳转之间。
4. **无符号与零扩展**：
   - U16 立即数是**零扩展**，不是符号扩展；
   - `load_8` / `load_16` 是**零扩展**，有符号加载需手动符号扩展；
   - `div` / `mod` 是**无符号**运算，C 有符号除法不能直接用硬件 `div`。
5. **寻址方式受限**：仅支持 `[%reg]` 和 `[%imm16]`，**不支持** `[base + offset]` 或 `[label]`（标签地址需先 `mov` 到寄存器）。
6. **没有 `halt` 指令**：程序停机靠自循环（如 `jmp self`），参考仿真器在 `__sym_halt` 标签处停机并返回 `breakpoint`。
7. **输入事件默认掩码**：上电默认只监听 `key_down`（type 0）。要读鼠标（type `4..12`，低 20 位为 `Y[19:10] | X[9:0]`）或按键弹起，必须先执行 `set_events` / `symphony_set_events()`。
8. **主存容量可配置**：参考机默认 16 MiB（`--stack-top 0x1000000`），硬件实际容量由游戏电路决定，可用 `--stack-top` 和 `--ram-mib` 调整。

## 3. 权威真相源与示例索引

- **机器码定义**：[isa/spec.isa](isa/spec.isa)
- **硬件语义与外设规范**：[docs/architecture.md](docs/architecture.md)
- **汇编器语法**：[docs/assembly.md](docs/assembly.md)
- **后端 ABI 与内存布局**：[docs/backend.md](docs/backend.md)
- **可执行参考实现**：[tools/symphony_machine.py](tools/symphony_machine.py)（`Machine.step()` 即硬件行为真相源）
- **C 设备内建函数**：[include/symphony.h](include/symphony.h)
- **黄金示例**：
  - 基础算术：[examples/arithmetic.c](examples/arithmetic.c)
  - 文本显示与鼠标事件：[examples/mouse_pos.c](examples/mouse_pos.c)
  - Pixel8 像素屏幕与鼠标点亮：[examples/mouse_light.c](examples/mouse_light.c)

## 4. 必做验证闭环

修改汇编、C 程序或后端后，不要凭心算假设正确，必须通过工具链实测：

```bash
# 重新编译后端（修改 src/backend.cpp 后）
cmake --build build

# 编译 C 到汇编并自动用 isa/spec.isa 校验编码
python3 tools/symphony-cc -O1 examples/mouse_light.c -o build/mouse_light.asm

# 在参考仿真器中运行验证（可用 --input / --input-events / --keys 注入激励）
python3 tools/symphony_machine.py build/mouse_light.asm --run

# 运行回归测试（排除耗时较长的 bmp_viewer）
ctest --test-dir build --output-on-failure -E bmp_viewer
```
