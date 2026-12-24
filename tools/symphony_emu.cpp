// SPDX-License-Identifier: MIT
// High-speed C++20 reference emulator for Symphony 32-bit CPU (events-isa + IRQ + MMU v1).
// Semantics match tools/symphony_machine.py 1:1.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#if defined(__linux__) || defined(__unix__)
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {

constexpr uint32_t IRQ_VECTOR = 0x100;
constexpr uint32_t IRQ_ENABLE = 1u << 0;
constexpr uint32_t IRQ_KERNEL_STACK = 1u << 1;
constexpr uint32_t STATUS_MMU_EN = 1u << 2;
constexpr uint32_t STATUS_USER = 1u << 3;
constexpr uint32_t STATUS_PIE = 1u << 4;
constexpr uint32_t STATUS_PUSER = 1u << 5;
constexpr uint32_t STATUS_MMU_MASK =
    IRQ_ENABLE | IRQ_KERNEL_STACK | STATUS_MMU_EN | STATUS_USER | STATUS_PIE | STATUS_PUSER;

enum CtlReg : uint32_t {
    CTL_CAUSE = 0,
    CTL_EPC = 1,
    CTL_STATUS = 2,
    CTL_TVEC = 3,
    CTL_KSP = 4,
    CTL_USP = 5,
    CTL_BADADDR = 6,
    CTL_ASID = 7,
    CTL_TLB_IDX = 8,
    CTL_TLB_TAG = 9,
    CTL_TLB_ENTRY = 10,
};

constexpr uint32_t CAUSE_ITLB_FAULT = 4;
constexpr uint32_t CAUSE_DTLB_LOAD_FAULT = 5;
constexpr uint32_t CAUSE_DTLB_STORE_FAULT = 6;
constexpr uint32_t CAUSE_PRIV_FAULT = 7;

constexpr uint32_t TLB_SIZE = 1024;
constexpr uint32_t TLB_MASK = TLB_SIZE - 1;
constexpr uint32_t TLB_PERM_R = 1u << 20;
constexpr uint32_t TLB_PERM_W = 1u << 21;
constexpr uint32_t TLB_PERM_X = 1u << 22;
constexpr uint32_t TLB_PERM_U = 1u << 23;
constexpr uint32_t TIMER_SHIFT = 20;

enum class Access { Exec, Load, Store };

struct Machine {
    std::vector<uint8_t> memory;
    std::vector<uint8_t> persistent;
    uint32_t ram_mask = 0;

    uint32_t r[16] = {};
    uint32_t pc = 0;
    uint64_t steps = 0;

    bool mmu = false;
    bool irq = false;
    bool events_isa = true;

    uint32_t status = 0;
    uint32_t saved_ie = 0;
    uint32_t epc = 0;
    uint32_t cause = 0;
    uint32_t tvec = IRQ_VECTOR;
    uint32_t badaddr = 0;
    uint32_t asid = 0;
    uint32_t tlb_idx = 0;
    uint32_t tlb_tag = 0;
    uint32_t tlb_tags[TLB_SIZE] = {};
    uint32_t tlb_entries[TLB_SIZE] = {};

    bool in_irq = false;
    bool use_ksp = false;
    uint32_t inactive_sp = 0;

    uint64_t step_ns = 25;
    bool realtime = false;
    uint64_t rt_base_ns = 0;
    uint64_t cached_rt_ns = 0;
    uint64_t saved_time = 0;
    uint64_t timer_remaining = 0;
    uint64_t timer_bucket = 0;
    bool timer_pending = false;

    uint32_t event_mask = 1;
    uint32_t screen[5] = {};
    std::deque<uint32_t> inputs;
    std::deque<uint32_t> keyboard;
    std::deque<uint32_t> input_events;
    std::vector<uint32_t> outputs;

    static inline uint64_t host_now_ns() {
        using namespace std::chrono;
        return static_cast<uint64_t>(
            duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
    }

    void init(size_t ram_bytes, bool enable_irq, bool enable_mmu, bool force_keyboard_isa = false) {
        memory.assign(ram_bytes, 0);
        persistent.assign(1u << 20, 0);
        ram_mask = static_cast<uint32_t>(ram_bytes - 1);
        mmu = enable_mmu;
        irq = enable_irq || enable_mmu;
        events_isa = force_keyboard_isa ? false : (!irq || mmu);
        rt_base_ns = host_now_ns();
        cached_rt_ns = 0;
    }

    inline uint64_t current_time_ns() {
        if (!realtime)
            return steps * step_ns;
        if ((steps & 1023u) == 0)
            cached_rt_ns = host_now_ns() - rt_base_ns;
        return cached_rt_ns;
    }

    inline void update_timer() {
        if (__builtin_expect(timer_remaining != 0, 1)) {
            uint64_t bucket = current_time_ns() >> TIMER_SHIFT;
            if (__builtin_expect(bucket > timer_bucket, 0)) {
                uint64_t elapsed = bucket - timer_bucket;
                timer_bucket = bucket;
                if (elapsed >= timer_remaining) {
                    timer_remaining = 0;
                    timer_pending = true;
                } else {
                    timer_remaining -= elapsed;
                }
            }
        }
    }

    inline void swap_sp() {
        uint32_t tmp = r[14];
        r[14] = inactive_sp;
        inactive_sp = tmp;
    }

    inline uint32_t enter_irq(uint32_t c, uint32_t next_pc, bool set_badaddr, uint32_t bad) {
        cause = c;
        epc = next_pc;
        if (set_badaddr)
            badaddr = bad;
        saved_ie = status & IRQ_ENABLE;
        if (mmu) {
            uint32_t pie = (status & IRQ_ENABLE) ? STATUS_PIE : 0;
            uint32_t puser = (status & STATUS_USER) ? STATUS_PUSER : 0;
            status = (status & ~(IRQ_ENABLE | STATUS_USER | STATUS_PIE | STATUS_PUSER)) | pie | puser;
        } else {
            status &= ~IRQ_ENABLE;
        }
        in_irq = true;
        if ((status & IRQ_KERNEL_STACK) && !use_ksp) {
            use_ksp = true;
            swap_sp();
        }
        return tvec;
    }

    inline uint32_t return_irq() {
        if (use_ksp) {
            if (!mmu || (status & STATUS_PUSER)) {
                swap_sp();
                use_ksp = false;
            }
        }
        in_irq = false;
        if (mmu) {
            uint32_t ie = (status & STATUS_PIE) ? IRQ_ENABLE : 0;
            uint32_t user = (status & STATUS_PUSER) ? STATUS_USER : 0;
            status = (status & ~(IRQ_ENABLE | STATUS_USER | STATUS_PIE | STATUS_PUSER)) | ie | user;
            saved_ie = ie;
        } else {
            status = (status & ~IRQ_ENABLE) | saved_ie;
        }
        return epc;
    }

    inline uint32_t read_control(uint32_t idx) const {
        uint32_t ksp = use_ksp ? r[14] : inactive_sp;
        uint32_t usp = use_ksp ? inactive_sp : r[14];
        switch (idx) {
            case CTL_CAUSE: return cause;
            case CTL_EPC: return epc;
            case CTL_STATUS: return status;
            case CTL_TVEC: return mmu ? tvec : IRQ_VECTOR;
            case CTL_KSP: return ksp;
            case CTL_USP: return usp;
            case CTL_BADADDR: return mmu ? badaddr : 0;
            case CTL_ASID: return mmu ? asid : 0;
            case CTL_TLB_IDX: return mmu ? tlb_idx : 0;
            case CTL_TLB_TAG: return mmu ? tlb_tag : 0;
            default: return 0;
        }
    }

    inline void write_control(uint32_t idx, uint32_t val) {
        switch (idx) {
            case CTL_EPC: epc = val; break;
            case CTL_STATUS:
                status = val & (mmu ? STATUS_MMU_MASK : (IRQ_ENABLE | IRQ_KERNEL_STACK));
                break;
            case CTL_TVEC:
                if (mmu) tvec = val;
                break;
            case CTL_KSP:
                if (use_ksp) r[14] = val; else inactive_sp = val;
                break;
            case CTL_USP:
                if (!use_ksp) r[14] = val; else inactive_sp = val;
                break;
            case CTL_ASID:
                if (mmu) asid = val & 0xffu;
                break;
            case CTL_TLB_IDX:
                if (mmu) tlb_idx = val & TLB_MASK;
                break;
            case CTL_TLB_TAG:
                if (mmu) tlb_tag = val;
                break;
            case CTL_TLB_ENTRY:
                if (mmu) {
                    tlb_tags[tlb_idx] = tlb_tag;
                    tlb_entries[tlb_idx] = val;
                }
                break;
            default:
                break;
        }
    }

    template <Access Acc>
    inline bool translate(uint32_t vaddr, uint32_t &paddr, uint32_t &fault_cause) const {
        if (!mmu || !(status & STATUS_MMU_EN)) {
            paddr = vaddr;
            return true;
        }
        const bool is_user = (status & STATUS_USER) != 0;
        if (vaddr & 0x80000000u) {
            if (__builtin_expect(is_user, 0)) {
                fault_cause = CAUSE_PRIV_FAULT;
                return false;
            }
            paddr = (vaddr >= 0xFFFF0000u) ? vaddr : (vaddr & 0x7FFFFFFFu);
            return true;
        }
        if constexpr (Acc == Access::Exec) {
            if ((vaddr & 0xFFFFFFE0u) == 0x00000060u) {
                paddr = vaddr;
                return true;
            }
        }
        const uint32_t idx = (vaddr >> 12) & TLB_MASK;
        const uint32_t tag = tlb_tags[idx];
        const uint32_t entry = tlb_entries[idx];
        const uint32_t vpn_hi = (vaddr >> 22) & 0x1ffu;
        constexpr uint32_t base_perm =
            (Acc == Access::Exec) ? TLB_PERM_X : (Acc == Access::Load ? TLB_PERM_R : TLB_PERM_W);
        const uint32_t need_perm = base_perm | (is_user ? TLB_PERM_U : 0u);
        const bool valid = (tag & 0x80000000u) != 0;
        const bool global = (tag & 0x40000000u) != 0;
        const bool asid_ok = global || (((tag >> 9) & 0xffu) == asid);
        if (__builtin_expect(valid && asid_ok && ((tag & 0x1ffu) == vpn_hi) &&
                                 ((entry & need_perm) == need_perm),
                             1)) {
            paddr = ((entry & 0xFFFFFu) << 12) | (vaddr & 0xFFFu);
            return true;
        }
        fault_cause = (Acc == Access::Exec)
                          ? CAUSE_ITLB_FAULT
                          : (Acc == Access::Load ? CAUSE_DTLB_LOAD_FAULT : CAUSE_DTLB_STORE_FAULT);
        return false;
    }

    inline uint32_t read32(uint32_t addr) const {
        const uint32_t a = addr & ram_mask;
        if (__builtin_expect(a <= ram_mask - 3, 1)) {
            uint32_t v;
            std::memcpy(&v, memory.data() + a, 4);
            return __builtin_bswap32(v);
        }
        return (uint32_t(memory[a]) << 24) |
               (uint32_t(memory[(addr + 1) & ram_mask]) << 16) |
               (uint32_t(memory[(addr + 2) & ram_mask]) << 8) |
               uint32_t(memory[(addr + 3) & ram_mask]);
    }

    inline uint32_t read16(uint32_t addr) const {
        const uint32_t a = addr & ram_mask;
        if (__builtin_expect(a <= ram_mask - 1, 1)) {
            uint16_t v;
            std::memcpy(&v, memory.data() + a, 2);
            return __builtin_bswap16(v);
        }
        return (uint32_t(memory[a]) << 8) | uint32_t(memory[(addr + 1) & ram_mask]);
    }

    inline uint32_t read8(uint32_t addr) const { return memory[addr & ram_mask]; }

    inline void write32(uint32_t addr, uint32_t val) {
        const uint32_t a = addr & ram_mask;
        if (__builtin_expect(a <= ram_mask - 3, 1)) {
            uint32_t be = __builtin_bswap32(val);
            std::memcpy(memory.data() + a, &be, 4);
            return;
        }
        memory[a] = uint8_t(val >> 24);
        memory[(addr + 1) & ram_mask] = uint8_t(val >> 16);
        memory[(addr + 2) & ram_mask] = uint8_t(val >> 8);
        memory[(addr + 3) & ram_mask] = uint8_t(val);
    }

    inline void write16(uint32_t addr, uint32_t val) {
        const uint32_t a = addr & ram_mask;
        if (__builtin_expect(a <= ram_mask - 1, 1)) {
            uint16_t be = __builtin_bswap16(uint16_t(val));
            std::memcpy(memory.data() + a, &be, 2);
            return;
        }
        memory[a] = uint8_t(val >> 8);
        memory[(addr + 1) & ram_mask] = uint8_t(val);
    }

    inline void write8(uint32_t addr, uint32_t val) { memory[addr & ram_mask] = uint8_t(val); }

    inline bool step() {
        const uint32_t old_pc = pc;
        if (irq)
            update_timer();

        uint32_t pc_phys = 0, fault_cause = 0;
        if (__builtin_expect(!translate<Access::Exec>(old_pc, pc_phys, fault_cause), 0)) {
            pc = enter_irq(fault_cause, old_pc, true, old_pc);
            ++steps;
            return true;
        }

        const uint32_t w = read32(pc_phys);
        const uint32_t mode = (w >> 29) & 3u;
        const uint32_t op = (w >> 24) & 15u;
        const uint32_t d = (w >> 20) & 15u;
        const uint32_t a = r[(w >> 16) & 15u];
        const uint32_t b = (w & (1u << 28)) ? (w & 0xFFFFu) : r[(w >> 8) & 15u];

        if (__builtin_expect(mmu && (status & (STATUS_MMU_EN | STATUS_USER)) ==
                                        (STATUS_MMU_EN | STATUS_USER),
                             0)) {
            const bool priv_io =
                (mode == 0) && ((op >= 1 && op <= 5) || (op >= 9 && op <= 11));
            const bool priv_p = (mode == 3) && (op == 3 || op == 7);
            if (__builtin_expect(priv_io || priv_p, 0)) {
                pc = enter_irq(CAUSE_PRIV_FAULT, old_pc, true, old_pc);
                ++steps;
                return true;
            }
        }

        uint32_t next_pc = old_pc + 4u;
        uint32_t result = 0;
        bool write_rd = false;
        bool defer_irq = false;

        switch (mode) {
            case 1: {  // ALU (hottest path)
                write_rd = true;
                switch (op) {
                    case 0: result = ~(a & b); break;
                    case 1: result = a | b; break;
                    case 2: result = a & b; break;
                    case 3: result = ~(a | b); break;
                    case 4: result = a + b; break;
                    case 5: result = a - b; break;
                    case 6: result = a ^ b; break;
                    case 7: result = a << (b & 31u); break;
                    case 8: result = a >> (b & 31u); break;
                    case 9: result = uint32_t(int32_t(a) >> (b & 31u)); break;
                    case 10:
                        result = uint32_t(a == b) | (uint32_t(a < b) << 1) |
                                 (uint32_t(int32_t(a) < int32_t(b)) << 2);
                        break;
                    case 12: result = a * b; break;
                    case 13: result = b ? (a / b) : 0u; break;
                    case 14: result = b ? (a % b) : 0u; break;
                    default: return false;
                }
                break;
            }
            case 3: {  // Memory
                const bool is_load = op < 4u;
                const bool is_persistent = (op == 3u || op == 7u);
                uint32_t paddr = b;
                if (!is_persistent) {
                    bool ok = is_load ? translate<Access::Load>(b, paddr, fault_cause)
                                      : translate<Access::Store>(b, paddr, fault_cause);
                    if (__builtin_expect(!ok, 0)) {
                        pc = enter_irq(fault_cause, old_pc, true, b);
                        ++steps;
                        return true;
                    }
                    if (is_load) {
                        write_rd = true;
                        if (op == 2u) result = read32(paddr);
                        else if (op == 0u) result = read8(paddr);
                        else result = read16(paddr);
                    } else {
                        if (op == 6u) write32(paddr, a);
                        else if (op == 4u) write8(paddr, a);
                        else write16(paddr, a);
                    }
                } else {
                    if (paddr + 4u > persistent.size()) return false;
                    if (is_load) {
                        write_rd = true;
                        uint32_t v;
                        std::memcpy(&v, persistent.data() + paddr, 4);
                        result = __builtin_bswap32(v);
                    } else {
                        uint32_t be = __builtin_bswap32(a);
                        std::memcpy(persistent.data() + paddr, &be, 4);
                    }
                }
                break;
            }
            case 2: {  // Jump
                const bool taken = ((op & (a & 7u)) != 0) != ((op & 8u) != 0);
                if (taken) next_pc = b;
                break;
            }
            case 0: {  // I/O
                if (events_isa) {
                    switch (op) {
                        case 0: break;  // nop
                        case 1:
                            write_rd = true;
                            if (!inputs.empty()) {
                                result = inputs.front();
                                inputs.pop_front();
                            }
                            break;
                        case 2:
                            outputs.push_back(b);
                            if (irq) {
                                timer_remaining = b;
                                timer_pending = false;
                                timer_bucket = current_time_ns() >> TIMER_SHIFT;
                            }
                            break;
                        case 3:
                            if (a <= 4u) screen[a] = b;
                            break;
                        case 4:  // read_event
                            write_rd = true;
                            result = 255u << 24;
                            if (!input_events.empty()) {
                                while (!input_events.empty()) {
                                    uint32_t ev = input_events.front();
                                    input_events.pop_front();
                                    uint32_t ev_type = ev >> 24;
                                    if (ev_type <= 12u && ((event_mask >> ev_type) & 1u)) {
                                        result = ev;
                                        break;
                                    }
                                }
                            } else if (!keyboard.empty()) {
                                uint32_t raw = keyboard.front();
                                keyboard.pop_front();
                                uint32_t ev_type = (raw & 0x100u) ? 0u : 1u;
                                result = (ev_type << 24) | (raw & 0xffu);
                            }
                            break;
                        case 5:  // set_events
                            event_mask = b & 0x3fffu;
                            break;
                        case 6:  // time_0
                            write_rd = true;
                            saved_time = current_time_ns();
                            result = uint32_t(saved_time);
                            break;
                        case 7:  // time_1
                            write_rd = true;
                            result = uint32_t(saved_time >> 32);
                            break;
                        case 8:  // counter
                            write_rd = true;
                            result = old_pc;
                            break;
                        case 9:  // iret
                            if (!mmu) return false;
                            defer_irq = true;
                            next_pc = return_irq();
                            break;
                        case 10:  // rdctl
                            if (!mmu) return false;
                            write_rd = true;
                            result = read_control(w & 255u);
                            break;
                        case 11: {  // wrctl
                            if (!mmu) return false;
                            uint32_t ctl = w & 255u;
                            write_control(ctl, a);
                            defer_irq = (ctl == CTL_STATUS);
                            break;
                        }
                        case 12:  // trap
                            if (!mmu) return false;
                            next_pc = enter_irq(3u, next_pc, false, 0);
                            break;
                        default:
                            return false;
                    }
                } else {
                    switch (op) {
                        case 0: break;
                        case 1:
                            write_rd = true;
                            if (!inputs.empty()) {
                                result = inputs.front();
                                inputs.pop_front();
                            }
                            break;
                        case 2:
                            outputs.push_back(b);
                            if (irq) {
                                timer_remaining = b;
                                timer_pending = false;
                                timer_bucket = current_time_ns() >> TIMER_SHIFT;
                            }
                            break;
                        case 3:
                            write_rd = true;
                            if (!keyboard.empty()) {
                                result = keyboard.front();
                                keyboard.pop_front();
                            }
                            break;
                        case 4:
                            if (a <= 4u) screen[a] = b;
                            break;
                        case 5:
                            write_rd = true;
                            saved_time = current_time_ns();
                            result = uint32_t(saved_time);
                            break;
                        case 6:
                            write_rd = true;
                            result = uint32_t(saved_time >> 32);
                            break;
                        case 7:
                            write_rd = true;
                            result = old_pc;
                            break;
                        case 8:
                            if (!irq) return false;
                            defer_irq = true;
                            next_pc = return_irq();
                            break;
                        case 9:
                            if (!irq) return false;
                            write_rd = true;
                            result = read_control(w & 255u);
                            break;
                        case 10: {
                            if (!irq) return false;
                            uint32_t ctl = w & 255u;
                            write_control(ctl, a);
                            defer_irq = (ctl == CTL_STATUS);
                            break;
                        }
                        case 11:
                            if (!irq) return false;
                            next_pc = enter_irq(3u, next_pc, false, 0);
                            break;
                        default:
                            return false;
                    }
                }
                break;
            }
        }

        if (write_rd && d)
            r[d] = result;

        if (__builtin_expect(irq && !defer_irq && !in_irq && (status & IRQ_ENABLE), 0)) {
            if (timer_pending) {
                next_pc = enter_irq(1u, next_pc, false, 0);
            } else if (!keyboard.empty() || (mmu && !input_events.empty())) {
                next_pc = enter_irq(2u, next_pc, false, 0);
            }
        }

        r[0] = 0;
        pc = next_pc;
        ++steps;
        return true;
    }

    void push_ascii_key(uint8_t ch) {
        auto push_ev = [&](uint32_t type, uint32_t val) {
            if (mmu)
                input_events.push_back((type << 24) | (val & 0xFFFFFFu));
            else
                keyboard.push_back((type == 0 ? 0x100u : 0u) | (val & 0xFFu));
        };
        if (ch == '\r' || ch == '\n') {
            push_ev(0, '\n');
            push_ev(1, '\n');
            return;
        }
        if (ch == 127 || ch == 8) {
            push_ev(0, 13);
            push_ev(1, 13);
            return;
        }
        if (ch >= 1 && ch <= 26) {
            uint8_t lower = uint8_t('a' + ch - 1);
            push_ev(0, 15);
            push_ev(0, lower);
            push_ev(1, lower);
            push_ev(1, 15);
            return;
        }
        static const char *plain = "`1234567890-=[]\\;',./";
        static const char *upper = "~!@#$%^&*()_+{}|:\"<>?";
        if (ch >= 'A' && ch <= 'Z') {
            uint8_t lower = uint8_t(ch - 'A' + 'a');
            push_ev(0, 16);
            push_ev(0, lower);
            push_ev(1, lower);
            push_ev(1, 16);
            return;
        }
        for (int i = 0; upper[i]; ++i) {
            if (ch == uint8_t(upper[i])) {
                push_ev(0, 16);
                push_ev(0, uint8_t(plain[i]));
                push_ev(1, uint8_t(plain[i]));
                push_ev(1, 16);
                return;
            }
        }
        push_ev(0, ch);
        push_ev(1, ch);
    }

    void dump_screen(std::ostream &os, bool ansi_color) const {
        const uint32_t mode = screen[0];
        const uint32_t base = screen[1];
        constexpr int W = 96, H = 40;
        if (mode == 1) {
            for (int row = 0; row < H; ++row) {
                std::string line;
                int last_nonspace = -1;
                for (int col = 0; col < W; ++col) {
                    uint32_t cell = read32(base + uint32_t((row * W + col) * 4));
                    char ch = char((cell >> 24) & 0xFFu);
                    if (ch < 32 || ch > 126) ch = ' ';
                    if (ch != ' ') last_nonspace = col;
                }
                if (last_nonspace < 0) continue;
                for (int col = 0; col <= last_nonspace; ++col) {
                    uint32_t cell = read32(base + uint32_t((row * W + col) * 4));
                    char ch = char((cell >> 24) & 0xFFu);
                    if (ch < 32 || ch > 126) ch = ' ';
                    if (ansi_color) {
                        uint8_t fg = uint8_t((cell >> 16) & 0xFFu);
                        uint8_t bg = uint8_t((cell >> 8) & 0xFFu);
                        int fr = ((fg >> 5) & 7) * 255 / 7;
                        int fg_ = ((fg >> 2) & 7) * 255 / 7;
                        int fb = (fg & 3) * 255 / 3;
                        int br = ((bg >> 5) & 7) * 255 / 7;
                        int bg_ = ((bg >> 2) & 7) * 255 / 7;
                        int bb = (bg & 3) * 255 / 3;
                        char esc[48];
                        std::snprintf(esc, sizeof(esc), "\033[38;2;%d;%d;%d;48;2;%d;%d;%dm",
                                      fr, fg_, fb, br, bg_, bb);
                        line += esc;
                    }
                    line.push_back(ch);
                }
                if (ansi_color) line += "\033[0m";
                os << line << '\n';
            }
        } else {
            for (int row = 0; row < H; ++row) {
                std::string line;
                int last_nonspace = -1;
                for (int col = 0; col < W; ++col) {
                    char ch = char(read8(base + uint32_t(row * W + col)));
                    if (ch < 32 || ch > 126) ch = ' ';
                    if (ch != ' ') last_nonspace = col;
                    line.push_back(ch);
                }
                if (last_nonspace >= 0) {
                    line.resize(size_t(last_nonspace + 1));
                    os << line << '\n';
                }
            }
        }
    }
};

void print_usage(const char *argv0) {
    std::cerr << "Usage: " << argv0 << " [options] <image.bin>\n"
              << "  --mmu               Enable Symphony MMU v1 (implies --irq)\n"
              << "  --irq               Enable IRQ mode (legacy keyboard I/O)\n"
              << "  --keyboard          Use legacy keyboard-only I/O without IRQ\n"
              << "  --ram-mib N         RAM size in MiB (power of 2, default 32)\n"
              << "  --max-steps N       Max steps (default 200000000, 0 = unlimited)\n"
              << "  --step-ns N         Deterministic ns/step (default 25)\n"
              << "  --realtime          Use host steady_clock for time_0/time_1\n"
              << "  --stop-pc HEX       Stop when PC equals address\n"
              << "  --send STR          Inject ASCII keys after --send-after steps\n"
              << "  --send-after N      Step to inject --send keys (default 170000000)\n"
              << "  --dump-screen       Dump text framebuffer on exit\n"
              << "  --ansi              Render ASCII32 truecolor ANSI in --dump-screen\n"
              << "  --interactive       Live interactive terminal mode (Ctrl+] to quit)\n";
}

}  // namespace

int main(int argc, char **argv) {
    bool mmu = false, irq = false, keyboard_isa = false, realtime = false, dump_screen = false,
         ansi = false, interactive = false;
    uint32_t ram_mib = 32;
    uint64_t max_steps = 200000000ULL;
    uint64_t step_ns = 25;
    bool has_stop_pc = false;
    uint32_t stop_pc = 0;
    std::string send_str;
    uint64_t send_after = 170000000ULL;
    std::string image_path;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--mmu") mmu = true;
        else if (arg == "--irq") irq = true;
        else if (arg == "--keyboard") keyboard_isa = true;
        else if (arg == "--realtime") realtime = true;
        else if (arg == "--dump-screen") dump_screen = true;
        else if (arg == "--ansi") ansi = true;
        else if (arg == "--interactive") { interactive = true; max_steps = 0; realtime = true; }
        else if (arg == "--ram-mib" && i + 1 < argc) ram_mib = uint32_t(std::stoul(argv[++i]));
        else if (arg == "--max-steps" && i + 1 < argc) max_steps = std::stoull(argv[++i]);
        else if (arg == "--step-ns" && i + 1 < argc) step_ns = std::stoull(argv[++i]);
        else if (arg == "--stop-pc" && i + 1 < argc) {
            has_stop_pc = true;
            stop_pc = uint32_t(std::stoul(argv[++i], nullptr, 0));
        } else if (arg == "--send" && i + 1 < argc) send_str = argv[++i];
        else if (arg == "--send-after" && i + 1 < argc) send_after = std::stoull(argv[++i]);
        else if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (!arg.empty() && arg[0] != '-') {
            image_path = arg;
        } else {
            std::cerr << "Unknown option: " << arg << '\n';
            print_usage(argv[0]);
            return 2;
        }
    }

    if (image_path.empty()) {
        print_usage(argv[0]);
        return 2;
    }
    if (ram_mib == 0 || (ram_mib & (ram_mib - 1)) != 0) {
        std::cerr << "--ram-mib must be a power of 2\n";
        return 2;
    }

    std::ifstream in(image_path, std::ios::binary);
    if (!in) {
        std::cerr << "Failed to open " << image_path << '\n';
        return 1;
    }
    std::vector<uint8_t> image((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());

    Machine m;
    const size_t ram_bytes = size_t(ram_mib) << 20;
    if (image.size() > ram_bytes) {
        std::cerr << "Image (" << image.size() << " bytes) exceeds RAM (" << ram_bytes << ")\n";
        return 1;
    }
    m.init(ram_bytes, irq, mmu, keyboard_isa);
    m.step_ns = step_ns;
    m.realtime = realtime;
    std::memcpy(m.memory.data(), image.data(), image.size());

    // Decode escape sequences (\n, \x04, etc.) in --send
    std::string decoded_send;
    for (size_t i = 0; i < send_str.size(); ++i) {
        if (send_str[i] == '\\' && i + 1 < send_str.size()) {
            char c = send_str[++i];
            if (c == 'n') decoded_send.push_back('\n');
            else if (c == 't') decoded_send.push_back('\t');
            else if (c == 'b') decoded_send.push_back(127);
            else if (c == 'x' && i + 2 < send_str.size()) {
                char hex[3] = {send_str[i + 1], send_str[i + 2], 0};
                decoded_send.push_back(char(std::strtoul(hex, nullptr, 16)));
                i += 2;
            } else {
                decoded_send.push_back(c);
            }
        } else {
            decoded_send.push_back(send_str[i]);
        }
    }

    auto t0 = std::chrono::steady_clock::now();
    bool sent = decoded_send.empty();

#if defined(__linux__) || defined(__unix__)
    struct termios orig_term {};
    bool raw_tty = false;
    if (interactive && isatty(STDIN_FILENO)) {
        tcgetattr(STDIN_FILENO, &orig_term);
        struct termios raw = orig_term;
        raw.c_iflag &= ~(ICRNL | IXON);
        raw.c_lflag &= ~(ECHO | ICANON | ISIG | IEXTEN);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
        raw_tty = true;
        std::cout << "\033[2J\033[H" << std::flush;
    }
    auto last_render = std::chrono::steady_clock::now();
#endif

    const char *reason = "step-limit";
    while (max_steps == 0 || m.steps < max_steps) {
        if (has_stop_pc && m.pc == stop_pc) {
            reason = "breakpoint";
            break;
        }
        if (!sent && m.steps >= send_after) {
            for (unsigned char c : decoded_send) m.push_ascii_key(c);
            sent = true;
        }
        if (!m.step()) {
            reason = "illegal-instruction";
            break;
        }
#if defined(__linux__) || defined(__unix__)
        if (interactive && (m.steps & 65535u) == 0) {
            uint8_t ch;
            while (read(STDIN_FILENO, &ch, 1) == 1) {
                if (ch == 29) {  // Ctrl+]
                    reason = "user-quit";
                    goto done;
                }
                if (ch == 27) {  // Escape sequence (arrow keys)
                    uint8_t seq[2];
                    if (read(STDIN_FILENO, &seq[0], 1) == 1 && seq[0] == '[' &&
                        read(STDIN_FILENO, &seq[1], 1) == 1) {
                        uint32_t k = 0;
                        if (seq[1] == 'A') k = 1;
                        else if (seq[1] == 'C') k = 2;
                        else if (seq[1] == 'B') k = 3;
                        else if (seq[1] == 'D') k = 4;
                        if (k) {
                            m.input_events.push_back(k);
                            m.input_events.push_back((1u << 24) | k);
                        }
                        continue;
                    }
                }
                m.push_ascii_key(ch);
            }
            auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_render).count() >= 33) {
                last_render = now;
                std::cout << "\033[H";
                m.dump_screen(std::cout, true);
                std::cout << "\033[J" << std::flush;
            }
        }
#endif
    }

#if defined(__linux__) || defined(__unix__)
done:
    if (raw_tty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &orig_term);
        std::cout << "\033[0m\n";
    }
#endif

    auto t1 = std::chrono::steady_clock::now();
    double sec = std::chrono::duration<double>(t1 - t0).count();
    double mhz = sec > 0 ? (double(m.steps) / sec / 1e6) : 0.0;

    if (dump_screen)
        m.dump_screen(std::cout, ansi);

    std::fprintf(stderr,
                 "%s: steps=%llu (%.3fs, %.1f MHz), r1=%u (0x%08x), pc=0x%08x, status=0x%x, cause=%u\n",
                 reason, static_cast<unsigned long long>(m.steps), sec, mhz, m.r[1], m.r[1], m.pc,
                 m.status, m.cause);
    if (!m.outputs.empty()) {
        std::fprintf(stderr, "out:");
        size_t n = m.outputs.size() > 16 ? 16 : m.outputs.size();
        for (size_t i = 0; i < n; ++i) std::fprintf(stderr, " %u", m.outputs[i]);
        if (m.outputs.size() > 16) std::fprintf(stderr, " ... (%zu total)", m.outputs.size());
        std::fprintf(stderr, "\n");
    }
    return (std::strcmp(reason, "illegal-instruction") == 0) ? 1 : 0;
}
