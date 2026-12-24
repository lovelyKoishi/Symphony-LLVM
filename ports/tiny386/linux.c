#include "i386.h"
#include "i8254.h"
#include "i8259.h"
#include "symphony.h"
#include "tty.h"

enum {
    RAM_SIZE = 12 << 20,
    BOOT_PARAMS = 0x90000,
    BOOT_STACK = 0x8f000,
    BOOT_GDT = 0x8f000,
    COM1 = 0x3f8,
    DEBUG_PORT = 0xe9,
};

static u8 guest_ram[RAM_SIZE];
static u8 uart[8];
static u8 uart_divisor[2];
static u8 received;
static bool receive_ready;
static bool transmit_ready;
static PicState2 *pic;
static PITState *pit;
static u32 pit_ticks;
static u8 cmos_index;

u32 symphony_pit_ticks(void)
{
    return pit_ticks;
}

static void raise_irq(void *cpu, PicState2 *controller)
{
    (void)controller;
    cpui386_raise_irq(cpu);
}

static void set_irq(void *controller, int irq, int level)
{
    i8259_set_irq(controller, irq, level);
}

static int read_irq(void *controller)
{
    return i8259_read_irq(controller);
}

static unsigned uart_interrupt(void)
{
    if (receive_ready && (uart[1] & 1))
        return 4;
    if (transmit_ready && (uart[1] & 2))
        return 2;
    return 1;
}

static void update_uart_irq(void)
{
    set_irq(pic, 4, (uart[4] & 8) && uart_interrupt() != 1);
}

static bool load_image(u32 *entry)
{
    if (symphony_pload(0) != 0x534c4e58) /* SLNX */
        return false;
    *entry = symphony_pload(4);
    u32 count = symphony_pload(8);
    if (*entry < 0x100000 || *entry >= RAM_SIZE || count < 3 || count > 16)
        return false;
    u32 offset = 12;
    u32 previous_end = BOOT_PARAMS;
    bool entry_loaded = false;
    for (u32 i = 0; i < count; ++i) {
        u32 address = symphony_pload(offset);
        u32 length = symphony_pload(offset + 4);
        offset += 8;
        if (address < previous_end || address >= RAM_SIZE ||
            length == 0 || length > RAM_SIZE - address)
            return false;
        previous_end = address + length;
        if (address <= *entry && *entry < previous_end)
            entry_loaded = true;
        for (u32 n = 0; n < length;) {
            u32 word = symphony_pload(offset);
            offset += 4;
            for (int shift = 24; shift >= 0 && n < length; shift -= 8)
                guest_ram[address + n++] = word >> shift;
        }
    }
    return entry_loaded;
}

static void console_byte(u8 value)
{
    symphony_out(value);
    tty_putc(value);
}

static void poll_keyboard(void)
{
    if (receive_ready)
        return;
    u32 event = symphony_keyboard();
    u8 key = event & SYMPHONY_KEY_MASK;
    if ((event & SYMPHONY_KEY_DOWN) && ((key >= 32 && key <= 126) ||
        key == SYMPHONY_KEY_ENTER || key == SYMPHONY_KEY_BACKSPACE)) {
        received = key == SYMPHONY_KEY_ENTER ? '\r' :
                   key == SYMPHONY_KEY_BACKSPACE ? 127 : key;
        receive_ready = true;
        update_uart_irq();
    }
}

static u8 read_port(void *opaque, int port)
{
    (void)opaque;
    if ((port & ~1) == 0x20 || (port & ~1) == 0xa0)
        return i8259_ioport_read(pic, port);
    if (port >= 0x40 && port <= 0x43)
        return i8254_ioport_read(pit, port - 0x40);
    if (port == 0x61)
        return (pit_get_out(pit, 2) << 5) | pit_get_gate(pit, 2);
    if (port == 0x71) {
        static const u8 cmos[] = {0, 0, 0, 0, 0, 0, 7, 1, 1, 0x26, 0x26, 2, 0, 0x80};
        return cmos_index < sizeof(cmos) ? cmos[cmos_index] : 0;
    }
    unsigned reg = (unsigned)port - COM1;
    if (reg >= 8)
        return 0xff;
    if (reg < 2 && (uart[3] & 0x80))
        return uart_divisor[reg];
    switch (reg) {
    case 0:
        receive_ready = false;
        update_uart_irq();
        return received;
    case 2: {
        unsigned irq = uart_interrupt();
        if (irq == 2) {
            transmit_ready = false;
            update_uart_irq();
        }
        return irq;
    }
    case 5:
        poll_keyboard();
        return 0x60 | receive_ready;
    case 6:
        return uart[4] & 0x10 ? (uart[4] & 0x0c) << 4 |
               (uart[4] & 2) << 3 | (uart[4] & 1) << 5 : 0xb0;
    default:
        return uart[reg];
    }
}

static void write_port(void *opaque, int port, u8 value)
{
    (void)opaque;
    if ((port & ~1) == 0x20 || (port & ~1) == 0xa0) {
        i8259_ioport_write(pic, port, value);
        return;
    }
    if (port >= 0x40 && port <= 0x43) {
        i8254_ioport_write(pit, port - 0x40, value);
        return;
    }
    if (port == 0x61) {
        pit_set_gate(pit, 2, value & 1);
        return;
    }
    if (port == 0x70) {
        cmos_index = value & 0x7f;
        return;
    }
    if (port == DEBUG_PORT) {
        console_byte(value);
        return;
    }
    unsigned reg = (unsigned)port - COM1;
    if (reg >= 8)
        return;
    if (reg < 2 && (uart[3] & 0x80)) {
        uart_divisor[reg] = value;
    } else if (reg == 0) {
        transmit_ready = true;
        if (uart[4] & 0x10) {
            received = value;
            receive_ready = true;
        } else {
            console_byte(value);
        }
    } else {
        if (reg == 1 && (value & 2) && !(uart[1] & 2))
            transmit_ready = true;
        uart[reg] = value;
    }
    update_uart_irq();
}

static u16 read_port16(void *opaque, int port)
{
    return read_port(opaque, port) | (u16)read_port(opaque, port + 1) << 8;
}

static u32 read_port32(void *opaque, int port)
{
    return (u32)read_port16(opaque, port) | (u32)read_port16(opaque, port + 2) << 16;
}

static void write_port16(void *opaque, int port, u16 value)
{
    write_port(opaque, port, value);
    write_port(opaque, port + 1, value >> 8);
}

static void write_port32(void *opaque, int port, u32 value)
{
    write_port16(opaque, port, value);
    write_port16(opaque, port + 2, value >> 16);
}

int main(void)
{
    tty_init();
    u32 entry;
    if (!load_image(&entry)) {
        tty_puts("Invalid Linux boot disk\n");
        return 1;
    }

    CPU_CB *cb;
    CPUI386 *cpu = cpui386_new(6, (char *)guest_ram, sizeof(guest_ram), &cb);
    if (!cpu || !cpui386_reset_linux(cpu, entry, BOOT_GDT, BOOT_PARAMS, BOOT_STACK))
        return 1;
    pic = i8259_init(raise_irq, cpu);
    pit = i8254_init(0, pic, set_irq);
    cb->pic = pic;
    cb->pic_read_irq = read_irq;
    cb->io_read8 = read_port;
    cb->io_read16 = read_port16;
    cb->io_read32 = read_port32;
    cb->io_write8 = write_port;
    cb->io_write16 = write_port16;
    cb->io_write32 = write_port32;
    for (;;) {
        poll_keyboard();
        i8254_update_irq(pit);
        cpui386_step(cpu, 128);
        pit_ticks += 128;
    }
}
