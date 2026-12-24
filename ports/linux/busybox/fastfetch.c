/* SPDX-License-Identifier: MIT */
/* Lightweight native MMU ELF fastfetch for Symphony Linux (Arch ASCII logo). */
#include "symphony_linux.h"

enum {
    SYS_openat = 56,
    SYS_close = 57,
    SYS_read = 63,
    SYS_write = 64,
    SYS_exit_group = 94,
    SYS_uname = 160,
    AT_FDCWD = -100,
};

struct utsname_s {
    char sysname[65];
    char nodename[65];
    char release[65];
    char version[65];
    char machine[65];
    char domainname[65];
};

static char out_buf[4096];
static unsigned int out_len;

static void out_flush(void)
{
    if (out_len) {
        symphony_linux_syscall(SYS_write, 1, (long)out_buf, (long)out_len, 0, 0, 0);
        out_len = 0;
    }
}

static void put_ch(char c)
{
    if (out_len >= sizeof(out_buf))
        out_flush();
    out_buf[out_len++] = c;
}

static void put_s(const char *s)
{
    while (*s)
        put_ch(*s++);
}

static void put_u(unsigned int v)
{
    char tmp[16];
    unsigned int n = 0;
    if (!v) {
        put_ch('0');
        return;
    }
    while (v) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n--)
        put_ch(tmp[n]);
}

static int read_proc_file(const char *path, char *buf, unsigned int cap)
{
    long fd = symphony_linux_syscall(SYS_openat, AT_FDCWD, (long)path, 0, 0, 0, 0);
    if (fd < 0)
        return -1;
    long n = symphony_linux_syscall(SYS_read, fd, (long)buf, (long)(cap - 1), 0, 0, 0);
    symphony_linux_syscall(SYS_close, fd, 0, 0, 0, 0, 0);
    if (n < 0)
        return -1;
    buf[n] = '\0';
    return (int)n;
}

static int starts_with(const char *s, const char *p)
{
    while (*p) {
        if (*s++ != *p++)
            return 0;
    }
    return 1;
}

static unsigned int parse_uint(const char *s)
{
    unsigned int v = 0;
    while (*s == ' ' || *s == '\t')
        ++s;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (unsigned int)(*s - '0');
        ++s;
    }
    return v;
}

static unsigned int parse_meminfo_kb(const char *buf, const char *key)
{
    const char *p = buf;
    while (*p) {
        if (starts_with(p, key)) {
            while (*p && *p != ':')
                ++p;
            if (*p == ':')
                ++p;
            return parse_uint(p);
        }
        while (*p && *p != '\n')
            ++p;
        if (*p == '\n')
            ++p;
    }
    return 0;
}

static void append_u(char *dst, unsigned int *pos, unsigned int v)
{
    char tmp[16];
    unsigned int n = 0;
    if (!v) {
        dst[(*pos)++] = '0';
        return;
    }
    while (v) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n--)
        dst[(*pos)++] = tmp[n];
}

static void append_s(char *dst, unsigned int *pos, const char *s)
{
    while (*s)
        dst[(*pos)++] = *s++;
}

int main(void)
{
    static const char *const logo[] = {
        "                  -`                    ",
        "                 .o+`                   ",
        "                `ooo/                   ",
        "               `+oooo:                  ",
        "              `+oooooo:                 ",
        "              -+oooooo+:                ",
        "            `/:-:++oooo+:               ",
        "           `/++++/+++++++:              ",
        "          `/++++++++++++++:             ",
        "         `/+++ooooooooooooo/`           ",
        "        ./ooosssso++osssssso+`          ",
        "       .oossssso-````/ossssss+`         ",
        "      -osssssso.      :ssssssso.        ",
        "     :osssssss/        osssso+++.       ",
        "    /ossssssss/        +ssssooo/-       ",
        "  `/ossssso+/:-        -:/+osssso+-     ",
        " `+sso+:-`                 `.-/+oso:    ",
        "`++:.                           `-/+/   ",
        ".`                                 `/   ",
    };

    struct utsname_s uts;
    uts.sysname[0] = uts.nodename[0] = uts.release[0] = uts.machine[0] = '\0';
    symphony_linux_syscall(SYS_uname, (long)&uts, 0, 0, 0, 0, 0);

    char proc_buf[1024];
    unsigned int up_secs = 0;
    if (read_proc_file("/proc/uptime", proc_buf, sizeof(proc_buf)) > 0)
        up_secs = parse_uint(proc_buf);

    unsigned int mem_total = 0, mem_avail = 0, mem_free = 0;
    if (read_proc_file("/proc/meminfo", proc_buf, sizeof(proc_buf)) > 0) {
        mem_total = parse_meminfo_kb(proc_buf, "MemTotal:");
        mem_avail = parse_meminfo_kb(proc_buf, "MemAvailable:");
        mem_free = parse_meminfo_kb(proc_buf, "MemFree:");
        if (!mem_avail)
            mem_avail = mem_free;
    }
    unsigned int mem_used = mem_total > mem_avail ? (mem_total - mem_avail) : 0;

    char load_str[64];
    load_str[0] = '\0';
    if (read_proc_file("/proc/loadavg", proc_buf, sizeof(proc_buf)) > 0) {
        unsigned int i = 0;
        while (proc_buf[i] && proc_buf[i] != '\n' && i < sizeof(load_str) - 1) {
            load_str[i] = proc_buf[i];
            ++i;
        }
        load_str[i] = '\0';
    }

    /* Format dynamic info strings. */
    char title_str[96];
    unsigned int tp = 0;
    append_s(title_str, &tp, "root@");
    append_s(title_str, &tp, uts.nodename[0] ? uts.nodename : "symphony");
    title_str[tp] = '\0';

    char kernel_str[96];
    unsigned int kp = 0;
    append_s(kernel_str, &kp, uts.sysname[0] ? uts.sysname : "Linux");
    append_s(kernel_str, &kp, " ");
    append_s(kernel_str, &kp, uts.release[0] ? uts.release : "6.1.128");
    kernel_str[kp] = '\0';

    char up_str[64];
    unsigned int up = 0;
    unsigned int hrs = up_secs / 3600;
    unsigned int mins = (up_secs % 3600) / 60;
    unsigned int secs = up_secs % 60;
    if (hrs) {
        append_u(up_str, &up, hrs);
        append_s(up_str, &up, " hours, ");
    }
    if (mins || hrs) {
        append_u(up_str, &up, mins);
        append_s(up_str, &up, " mins, ");
    }
    append_u(up_str, &up, secs);
    append_s(up_str, &up, " secs");
    up_str[up] = '\0';

    char mem_str[64];
    unsigned int mp = 0;
    unsigned int used_mib = mem_used / 1024;
    unsigned int total_mib = mem_total / 1024;
    unsigned int pct = mem_total ? (mem_used * 100) / mem_total : 0;
    append_u(mem_str, &mp, used_mib);
    append_s(mem_str, &mp, " MiB / ");
    append_u(mem_str, &mp, total_mib);
    append_s(mem_str, &mp, " MiB (");
    append_u(mem_str, &mp, pct);
    append_s(mem_str, &mp, "%)");
    mem_str[mp] = '\0';

    const char *keys[19] = {
        0,
        0,
        "OS",
        "Host",
        "Kernel",
        "Uptime",
        "Shell",
        "Display",
        "Terminal",
        "CPU",
        "MMU",
        "Memory",
        "Load",
        "Locale",
        0,
        0,
        0,
        0,
        0,
    };
    const char *vals[19] = {
        title_str,
        "---------------",
        "Symphony Linux (MMU) [Arch-style]",
        "Turing Complete (Single-Cycle CPU)",
        kernel_str,
        up_str,
        "BusyBox ash 1.37.0 (fork+COW)",
        "96x40 ASCII32 (16-color VT100)",
        "ttySY0",
        "Symphony 32-bit Big-Endian",
        "v1 (1024-entry TLB, ASID, Global)",
        mem_str,
        load_str[0] ? load_str : "0.00 0.00 0.00",
        "C",
        0,
        0,
        0,
        0,
        0,
    };

    put_ch('\n');
    for (unsigned int i = 0; i < 19; ++i) {
        /* Arch cyan logo: bright cyan on upper half, cyan on lower half */
        put_s(i < 7 ? "\033[1;36m" : "\033[0;36m");
        put_s(logo[i]);
        put_s("\033[0m");

        if (i == 0) {
            put_s("\033[1;36m");
            put_s(vals[0]);
            put_s("\033[0m");
        } else if (i == 1) {
            put_s(vals[1]);
        } else if (keys[i]) {
            put_s("\033[1;36m");
            put_s(keys[i]);
            put_s("\033[0m: ");
            put_s(vals[i]);
        } else if (i == 15) {
            /* Standard 8 ANSI background colors */
            for (unsigned int c = 40; c <= 47; ++c) {
                put_s("\033[");
                put_u(c);
                put_s("m   ");
            }
            put_s("\033[0m");
        } else if (i == 16) {
            /* Bright 8 ANSI background colors */
            for (unsigned int c = 100; c <= 107; ++c) {
                put_s("\033[");
                put_u(c);
                put_s("m   ");
            }
            put_s("\033[0m");
        }
        put_ch('\n');
    }
    put_ch('\n');
    out_flush();
    symphony_linux_syscall(SYS_exit_group, 0, 0, 0, 0, 0, 0);
    return 0;
}
