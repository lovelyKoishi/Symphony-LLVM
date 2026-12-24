/* SPDX-License-Identifier: MIT */
#include "symphony_linux.h"

enum { sys_mount = 40, sys_write = 64, sys_execve = 221 };

int main(void)
{
    static char *const argv[] = { "/bin/sh", "-i", 0 };
    static char *const envp[] = {
        "PATH=/bin", "HOME=/",
#ifdef SYMPHONY_ASCII32_CONSOLE
        "TERM=symphony",
#else
        "TERM=dumb",
#endif
        0,
    };
    static const char failure[] = "Symphony: could not execute /bin/sh\n";
    static const char mount_failure[] = "Symphony: could not mount procfs or sysfs\n";

    long proc = symphony_linux_syscall(sys_mount, (long)"proc", (long)"/proc",
                                      (long)"proc", 0, 0, 0);
    long sys = symphony_linux_syscall(sys_mount, (long)"sysfs", (long)"/sys",
                                     (long)"sysfs", 0, 0, 0);
    if (proc < 0 || sys < 0)
        symphony_linux_syscall(sys_write, 2, (long)mount_failure, sizeof(mount_failure) - 1, 0, 0, 0);
    symphony_linux_syscall(sys_execve, (long)argv[0], (long)argv, (long)envp, 0, 0, 0);
    symphony_linux_syscall(sys_write, 2, (long)failure, sizeof(failure) - 1, 0, 0, 0);
    return 127;
}
