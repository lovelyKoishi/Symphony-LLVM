/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <setjmp.h>
#include <spawn.h>
#include <sys/auxv.h>
#include <sys/wait.h>
#include <unistd.h>

static _Thread_local volatile int counter = 41;
static jmp_buf recovery;

static __attribute__((noinline, noreturn)) void unwind(int remaining)
{
	volatile int depth = remaining;
	if (depth)
		unwind(depth - 1);
	longjmp(recovery, 42);
}

int main(int argc, char **argv, char **envp)
{
	static const char ready[] = "Symphony musl OK\n";
	static const char spawned[] = "Symphony spawn child OK\n";
	static const char spawn_ok[] = "Symphony posix_spawn OK\n";
	char buffer[32];
	char *args[] = {argv[0], "spawned", 0};
	pid_t child;
	int status;

	if (argc < 1 || argv[0][0] != '/' || !envp ||
	    getauxval(AT_PAGESZ) != 4096 ||
	    counter != 41 || errno || close(-1) != -1 || errno != EBADF)
		return 1;
	if (argc == 2 && argv[1][0] == 's') {
		write(1, spawned, sizeof(spawned) - 1);
		return 7;
	}
	if (getpid() != 1)
		return 2;
	int jump = setjmp(recovery);
	if (!jump)
		unwind(3);
	if (jump != 42)
		return 5;
	++counter;
	if (posix_spawn(&child, argv[0], 0, 0, args, envp) ||
	    waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 7 ||
	    posix_spawn(&child, "/missing", 0, 0, args, envp) != ENOENT || counter != 42)
		return 3;
	if (write(1, spawn_ok, sizeof(spawn_ok) - 1) != sizeof(spawn_ok) - 1 ||
	    write(1, ready, sizeof(ready) - 1) != sizeof(ready) - 1)
		return 4;
	for (;;) {
		ssize_t n = read(0, buffer, sizeof(buffer));
		if (n > 0)
			write(1, buffer, n);
	}
}
