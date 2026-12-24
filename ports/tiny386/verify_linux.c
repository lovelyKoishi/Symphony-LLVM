/* Run assembled Symphony words and connect to the Tiny386 Linux serial shell. */
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define RAM (1u << 24)
static uint8_t ram[RAM], disk[RAM];
static uint32_t registers[16], screen[5];
static uint64_t ticks, step;
static size_t disk_size;
static int last;
static bool shell, verified, interactive;
static volatile sig_atomic_t stop;
static struct termios saved_terminal;
static unsigned pos, match;
static const char command[] = "echo SYMPHONY-LINUX-OK\r";
static const char marker[] = "\nSYMPHONY-LINUX-OK\r\n";

static void restore_terminal(void)
{
    tcsetattr(STDIN_FILENO, TCSANOW, &saved_terminal);
}

static void request_stop(int signum)
{
    (void)signum;
    stop = 1;
}

static bool open_terminal(void)
{
    if (tcgetattr(STDIN_FILENO, &saved_terminal) != 0)
        return false;
    struct termios terminal = saved_terminal;
    terminal.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
    terminal.c_iflag &= ~(ICRNL | INLCR | IGNCR | IXON);
    terminal.c_oflag &= ~OPOST;
    terminal.c_cc[VMIN] = 0;
    terminal.c_cc[VTIME] = 0;
    if (atexit(restore_terminal) != 0 ||
        tcsetattr(STDIN_FILENO, TCSANOW, &terminal) != 0)
        return false;
    signal(SIGINT, request_stop);
    signal(SIGTERM, request_stop);
    signal(SIGHUP, request_stop);
    setvbuf(stdout, NULL, _IONBF, 0);
    return true;
}

static uint32_t terminal_key(void)
{
    struct pollfd input = {STDIN_FILENO, POLLIN, 0};
    if (poll(&input, 1, 0) <= 0)
        return 0;
    if (!(input.revents & POLLIN)) {
        stop = 1;
        return 0;
    }
    unsigned char key;
    if (read(STDIN_FILENO, &key, sizeof(key)) != sizeof(key))
        return 0;
    if (key == 29) { /* Ctrl-] */
        stop = 1;
        return 0;
    }
    if (key == '\r') key = 10;
    if (key == 8 || key == 127) key = 13;
    return key ? key | 0x100 : 0;
}

static uint32_t load(const uint8_t *mem, uint32_t address, unsigned size)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < size; ++i)
        value = (value << 8) | mem[(address + i) & (RAM - 1)];
    return value;
}

static bool emit(uint32_t n)
{
    if (n > 255) {
        fprintf(stderr, "\nDiagnostic %#x at step %llu\n", n, (unsigned long long)step);
        exit(5);
    }
    if (last == '#' && n == ' ')
        shell = true;
    last = n;
    putchar(n);
    if (n == '\n')
        fflush(stdout);
    if (!interactive && !verified)
        match = n == (unsigned char)marker[match] ? match + 1 : (n == '\n');
    return !marker[match];
}

static size_t load_file(const char *name, uint8_t *dst)
{
    FILE *file = fopen(name, "rb");
    if (!file) {
        perror(name);
        exit(3);
    }
    size_t size = fread(dst, 1, RAM, file);
    if (ferror(file) || fgetc(file) != EOF) exit(4);
    fclose(file);
    return size;
}

static bool write_word(FILE *file, uint32_t word)
{
    uint8_t bytes[] = {word >> 24, word >> 16, word >> 8, word};
    return fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
}

static bool checkpoint(const char *path, uint32_t pc)
{
    FILE *file = fopen(path, "wb");
    if (!file) {
        perror(path);
        return false;
    }
    bool ok = fwrite("SYCP", 1, 4, file) == 4 && write_word(file, pc);
    for (unsigned i = 0; i < 16 && ok; ++i)
        ok = write_word(file, registers[i]);
    for (unsigned i = 0; i < 5 && ok; ++i)
        ok = write_word(file, screen[i]);
    if (ok)
        ok = fwrite(ram, 1, sizeof(ram), file) == sizeof(ram);
    if (fclose(file) != 0)
        ok = false;
    if (!ok)
        remove(path);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc < 4 || argc > 5) {
        fprintf(stderr, "Usage: %s PROGRAM.bin DISK.img STEPS [CHECKPOINT]\n"
                        "       %s PROGRAM.bin DISK.img --interactive\n", argv[0], argv[0]);
        return 2;
    }
    size_t program = load_file(argv[1], ram);
    disk_size = load_file(argv[2], disk);
    interactive = argc == 4 && strcmp(argv[3], "--interactive") == 0;
    uint64_t limit = UINT64_MAX;
    if (interactive) {
        if (!open_terminal()) {
            fprintf(stderr, "Interactive mode requires a terminal.\n");
            return 2;
        }
        fputs("Restoring Linux. Press Ctrl-] to quit.\r\n", stderr);
    } else {
        char *end;
        errno = 0;
        limit = strtoull(argv[3], &end, 0);
        if (errno || argv[3][0] == '-' || *end || !limit) {
            fprintf(stderr, "Expected a positive step limit.\n");
            return 2;
        }
    }
    uint32_t pc = 0;
    for (; step < limit && !stop; ++step) {
        if (verified && pc >= 16 && pc < 0x10000)
            return checkpoint(argv[4], pc) ? 0 : 9;
        if (!interactive && !(step & ((1ull << 33) - 1)) && step)
            fprintf(stderr, "[%llu Symphony steps]\n", (unsigned long long)step);
        uint32_t word = load(ram, pc, 4);
        uint32_t current = pc;
        uint32_t mode = (word >> 29) & 3, op = (word >> 24) & 15;
        uint32_t dst = (word >> 20) & 15;
        uint32_t a = registers[(word >> 16) & 15];
        uint32_t b = word & (1u << 28) ? word & 0xffff : registers[(word >> 8) & 15];
        uint32_t value;
        pc += 4;
        if (current >= program || current & 3) goto bad;
        switch (mode) {
        case 0:
            switch (op) {
            case 0: continue;
            case 1: value = 0; break;
            case 2:
                if (emit(b) && !verified) {
                    fprintf(stderr, "Verified interactive shell after %llu Symphony steps\n",
                            (unsigned long long)(step + 1));
                    if (argc == 4)
                        return 0;
                    verified = true;
                }
                continue;
            case 3:
                if (interactive) {
                    value = terminal_key();
                    break;
                }
                value = shell && pos < sizeof(command) - 1 ? (unsigned char)command[pos++] : 0;
                if (value == '\r') value = 10;
                if (value) value |= 0x100;
                break;
            case 4:
                if (a > 4 || (!a && b > 3)) goto bad;
                screen[a] = b;
                continue;
            case 5: ticks = step * 100; value = ticks; break;
            case 6: value = ticks >> 32; break;
            case 7: value = current; break;
            default: goto bad;
            }
            break;
        case 1:
            switch (op) {
            case 0: value = ~(a & b); break;
            case 1: value = a | b; break;
            case 2: value = a & b; break;
            case 3: value = ~(a | b); break;
            case 4: value = a + b; break;
            case 5: value = a - b; break;
            case 6: value = a ^ b; break;
            case 7: if (b >= 32) goto bad; value = a << b; break;
            case 8: if (b >= 32) goto bad; value = a >> b; break;
            case 9: if (b >= 32) goto bad; value = (int32_t)a >> b; break;
            case 10: value = (a == b) | (a < b) * 2 | ((int32_t)a < (int32_t)b) * 4; break;
            case 12: value = a * b; break;
            case 13: if (!b) goto bad; value = a / b; break;
            case 14: if (!b) goto bad; value = a % b; break;
            default: goto bad;
            }
            break;
        case 2:
            if (!!(op & a & 7) != !!(op & 8)) pc = b;
            if (pc == current) {
                fprintf(stderr, "Stopped at %#x, exit register %#x, steps %llu\n", pc, registers[1], (unsigned long long)step);
                return 7;
            }
            continue;
        case 3: {
            unsigned size = op % 4 >= 2 ? 4 : 1u << (op % 4);
            if ((op == 3 || op == 7) && (b > disk_size || size > disk_size - b)) goto bad;
            uint8_t *mem = op == 3 || op == 7 ? disk : ram;
            if (op < 4) value = load(mem, b, size);
            else if (op < 8) {
                for (unsigned i = 0; i < size; ++i)
                    mem[(b + i) & (RAM - 1)] = a >> ((size - 1 - i) * 8);
                continue;
            } else goto bad;
            break;
        }
        default: goto bad;
        }
        if (dst) registers[dst] = value;
        continue;
bad:
        fprintf(stderr, "Invalid operation at %#x: %#x, a=%#x b=%#x\n", current, word, a, b);
        return 6;
    }
    if (stop)
        return 0;
    fprintf(stderr, "Step limit reached at PC %#x\n", pc);
    return 8;
}
