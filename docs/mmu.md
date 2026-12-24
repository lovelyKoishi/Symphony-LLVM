# Symphony MMU v1 架构规范（`spec.mmu.isa`）

面向在 Turing Complete 单周期 Symphony CPU 上运行完整 MMU Linux（`CONFIG_MMU=y`、标准 ELF、COW `fork()`）的最小硬件 MMU 扩展。设计遵循 **MIPS / Nios II 风格软件装填 TLB**：零新指令 opcode、保持单周期执行、完全向后兼容 `spec.irq.isa`。

## 1. 控制寄存器扩展（复用 `rdctl` / `wrctl`）

| 编号 | 名称 | 读写 | 复位值 | 说明 |
| :---: | :--- | :---: | :---: | :--- |
| `0` | `CAUSE` | RO | `0` | 最近一次异常/中断原因 |
| `1` | `EPC` | RW | `0` | 异常返回 PC |
| `2` | `STATUS` | RW | `0` | 状态与特权级寄存器（见第 2 节） |
| `3` | `TVEC` | RW | `0x100` | 异常向量入口虚拟地址（MMU 模式下可写，如 `0x80000100`） |
| `4` | `KSP` | RW | `0` | 内核栈指针 |
| `5` | `USP` | RW | `0` | 用户栈指针 |
| `6` | `BADADDR` | RO | `0` | 触发 MMU / 权限异常时的 32 位虚拟地址 |
| `7` | `ASID` | RW | `0` | 低 8 位为当前进程地址空间 ID（`0..255`） |
| `8` | `TLB_IDX` | RW | `0` | 低 10 位为 TLB 槽位号（`0..1023`，对应 `vaddr[21:12]`） |
| `9` | `TLB_TAG` | RW | `0` | 待写入 TLB 的 Tag：`[31]=Valid`, `[30]=Global(忽略ASID)`, `[16:9]=ASID(8b)`, `[8:0]=VPN_high(vaddr[30:22])` |
| `10` | `TLB_ENTRY` | WO | `0` | `[23:20]=U,X,W,R`, `[19:0]=PPN`（支持 4 GB 物理内存）。写入此寄存器立即将 `(TLB_TAG, TLB_ENTRY)` 写入 `TLB_RAM[TLB_IDX]` |

## 2. `STATUS` 位定义

| Bit | 名称 | 含义 |
| :---: | :--- | :--- |
| `0` | `IE` | 当前中断使能 |
| `1` | `KSTACK` | 异常入口将 `sp` 切换至 `KSP` |
| `2` | `MMU_EN` | `0` = 物理直通（兼容旧程序与启动阶段）；`1` = 开启 MMU 翻译 |
| `3` | `USER` | `0` = 内核态；`1` = 用户态 |
| `4` | `PIE` | 异常入口保存的旧 `IE`，`iret` 恢复到 `IE` |
| `5` | `PUSER` | 异常入口保存的旧 `USER`，`iret` 恢复到 `USER` |

- **异常入口**：`PIE = IE`，`PUSER = USER`，`IE = 0`，`USER = 0`；若 `KSTACK == 1` 且尚未在内核栈，则交换 `sp` 与 `KSP`；跳转到 `TVEC`。
- **`iret` 返回**：`IE = PIE`，`USER = PUSER`，`PIE = 0`，`PUSER = 0`；若入口切换过内核栈则换回 `USP`；跳转到 `EPC`。
- **从内核首次进入用户态**：内核设置 `EPC = user_pc`、`USP = user_sp`、`STATUS = MMU_EN | KSTACK | PIE | PUSER`，通过 `iret`（或异常返回路径）一拍原子切入用户态。

## 3. `CAUSE` 异常编码

| `CAUSE` | 名称 | `EPC` 捕获值 | `BADADDR` | 说明 |
| :---: | :--- | :---: | :---: | :--- |
| `1` | `IRQ_TIMER` | 下一 PC | 不变 | 定时器中断 |
| `2` | `IRQ_KEYBOARD` | 下一 PC | 不变 | 键盘中断 |
| `3` | `TRAP` | `PC + 4` | 不变 | 同步 `trap`（系统调用） |
| `4` | `ITLB_FAULT` | **`PC`** | 虚拟 `PC` | 取指 TLB 未命中或无 `X`/用户权限 |
| `5` | `DTLB_LOAD_FAULT` | **`PC`** | 虚拟读地址 | `load_8/16/32` TLB 未命中或无 `R`/用户权限 |
| `6` | `DTLB_STORE_FAULT` | **`PC`** | 虚拟写地址 | `store_8/16/32` TLB 未命中或无 `W`/用户权限（支持 COW `fork()`） |
| `7` | `PRIV_FAULT` | **`PC`** | 违规地址或 `PC` | 用户态执行特权指令或访问 `0x80000000+` |

- **精确异常保证**：`CAUSE = 4/5/6/7` 触发时，硬件必须**屏蔽本拍所有通用寄存器写回与主存/持久内存写入**，并将 `EPC` 设为当前 `PC`。内核装填 TLB 或处理异常后 `iret` 即可精确重执行该指令。

## 4. 地址翻译规则（`MMU_EN == 1`）

- **页大小**：4 KiB（`PAGE_SHIFT = 12`，低 12 位 `vaddr[11:0]` 为页内偏移）。
- **内核直映区（`vaddr[31] == 1`，`0x80000000..0xFFFFFFFF`）**：
  - `USER == 1`：触发 `PRIV_FAULT`（`BADADDR = vaddr`）。
  - `USER == 0`：不查 TLB、永不缺页：
    - `0xFFFF0000..0xFFFFFFFF`：保持原地址直通 MMIO；
    - `0x80000000..0xFFFEFFFF`：物理地址 `paddr = vaddr & 0x7FFFFFFF`（`0x80000000` 直映物理 `0x00000000`）。
- **固定指令门区（`0x00000060..0x0000007F`，仅限取指 `exec`）**：
  - 对应 `@96`（`sigreturn` 门）与 `@112`（远条件跳转门 `jmp r11`），取指时直通物理地址 `paddr = vaddr`（不查 TLB、内核/用户均可执行），使 16 位条件跳转指令（`je 112`）在高位 `0x80000000+` 内核空间和任意用户虚拟空间均可零开销工作；
  - 对该区域的 `load`/`store` 及 `0x00000000` 空指针取指仍走 TLB，确保空指针解引用与调用均正常触发缺页异常。
- **用户虚拟区（`vaddr[31] == 0`，`0x00000000..0x7FFFFFFF`）**：
  - 索引 `idx = (vaddr >> 12) & 0x3FF`（1024 项直接映射 TLB）；
  - 查 `TLB_TAG_RAM[idx]` 与 `TLB_ENTRY_RAM[idx]`；
  - **命中条件**：`Valid == 1` 且（`Global == 1` 或 `Tag.ASID == (ASID & 0xFF)`）且 `Tag.VPN_high == ((vaddr >> 22) & 0x1FF)`；
  - **权限位**（`Entry[23:20]`）：`bit 20 = R`、`bit 21 = W`、`bit 22 = X`、`bit 23 = U`；
    - 取指需 `X == 1`，读需 `R == 1`，写需 `W == 1`；若 `USER == 1` 还需 `U == 1`；
  - 全部满足 → `paddr = ((Entry & 0xFFFFF) << 12) | (vaddr & 0xFFF)`；
  - 否则触发 `ITLB_FAULT (4)` / `DTLB_LOAD_FAULT (5)` / `DTLB_STORE_FAULT (6)`。

## 5. 用户态特权指令限制（`MMU_EN == 1 && USER == 1`）

用户态执行以下指令触发 `PRIV_FAULT (7)`（`EPC = PC`, `BADADDR = PC`）：
- `iret`、`rdctl`、`wrctl`（IO opcode `9/10/11`）
- `in`、`out`、`screen`、`read_event`、`set_events`（IO opcode `1..5`）
- `pload`、`pstore`

（`nop`、`time_0`、`time_1`、`counter`、`trap` 及全部 ALU / Jump / `load_*` / `store_*` 指令允许在用户态执行。）

## 6. Turing Complete 硬件实现提示

- 只需新增 **2 块 4 KiB `com_ram`**（`TLB_TAG_RAM` 与 `TLB_ENTRY_RAM`，各 `1024 × 32 bit`），各挂 2 个读口（取指 + 数据）和 1 个写口（由 `wrctl TLB_ENTRY` 使能）。
- 不新增任何主指令 opcode，不改变现有 64 路 `field_dispatch` 译码结构，保持单周期全速运行。
