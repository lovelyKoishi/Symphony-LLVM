#include "i386.h"
#include "symphony.h"
#include <string.h>

enum { RESET_VECTOR = 0xffff0, DEBUG_PORT = 0xe9 };
static char guest_ram[0x100000];

static void write_port(void *opaque, int port, u8 value)
{
    (void)opaque;
    if (port == DEBUG_PORT)
        symphony_out(value);
}

static bool run_until_halt(CPUI386 *cpu)
{
    for (int i = 0; i < 16; ++i) {
        cpui386_step(cpu, 1);
        if (cpui386_halted(cpu))
            return true;
    }
    return false;
}

int main(void)
{
    /* mov ax, 0x4b4f; out 0xe9, al; mov al, ah; out 0xe9, al; hlt */
    static const u8 program[] = {0xb8, 0x4f, 0x4b, 0xe6, 0xe9, 0x88, 0xe0, 0xe6, 0xe9, 0xf4};
    /* mov eax, -1; mov ecx, 2; mul ecx; div ecx; hlt */
    static const u8 protected_program[] = {
        0xb8, 0xff, 0xff, 0xff, 0xff, 0xb9, 2, 0, 0, 0, 0xf7, 0xe1, 0xf7, 0xf1, 0xf4
    };
    const u32 protected_entry = 0x10000;
    memcpy(guest_ram + RESET_VECTOR, program, sizeof(program));
    memcpy(guest_ram + protected_entry, protected_program, sizeof(protected_program));

    CPU_CB *callbacks;
    CPUI386 *cpu = cpui386_new(3, guest_ram, sizeof(guest_ram), &callbacks);
    if (!cpu)
        return 1;
    callbacks->io_write8 = write_port;
    int result = 1;
    if (run_until_halt(cpu)) {
        cpui386_reset_pm(cpu, protected_entry);
        if (run_until_halt(cpu)) {
            CPUI386_State state;
            cpui386_get_state(cpu, &state);
            result = state.gpr[0] != UINT32_MAX || state.gpr[2] != 0;
        }
    }
    cpui386_delete(cpu);
    return result;
}
