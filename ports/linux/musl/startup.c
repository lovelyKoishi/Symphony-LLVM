/* SPDX-License-Identifier: MIT */
#include <elf.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include "syscall.h"

extern int main(int, char **, char **);
int __libc_start_main(int (*)(int, char **, char **), int, char **,
		      void (*)(void), void (*)(void), void (*)(void));

int __set_thread_area(void *pointer)
{
	return __syscall(SYS_symphony_set_thread_area, pointer);
}

int symphony_musl_start(int argc, char **argv, char **envp)
{
	static Elf32_Phdr tls;
	size_t envc = 0;
	char **vectors;

	while (envp[envc])
		++envc;

	tls.p_type = PT_TLS;
	tls.p_vaddr = (uintptr_t)symphony_linux_tls_template();
	tls.p_filesz = symphony_linux_tls_data_size();
	tls.p_memsz = symphony_linux_tls_size();
	tls.p_align = SYMPHONY_LINUX_TLS_ALIGNMENT;

	/* bFLT supplies argv and envp. musl reads auxiliary entries after envp. */
	const size_t auxiliary[] = {
		AT_PAGESZ, 4096,
		AT_PHDR, (uintptr_t)&tls, AT_PHENT, sizeof(tls), AT_PHNUM, 1,
		AT_UID, __syscall(SYS_getuid), AT_EUID, __syscall(SYS_geteuid),
		AT_GID, __syscall(SYS_getgid), AT_EGID, __syscall(SYS_getegid),
		AT_EXECFN, (uintptr_t)argv[0],
		AT_NULL, 0,
	};
	size_t entries = (size_t)argc + envc + 2;
	unsigned long mapping = __syscall(SYS_mmap2, 0,
					  entries * sizeof(*vectors) + sizeof(auxiliary),
					  PROT_READ | PROT_WRITE,
					  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (mapping >= (unsigned long)-4095)
		_Exit(127);
	vectors = (char **)mapping;
	for (int i = 0; i <= argc; ++i)
		vectors[i] = argv[i];
	for (size_t i = 0; i <= envc; ++i)
		vectors[argc + 1 + i] = envp[i];
	for (size_t i = 0; i < sizeof(auxiliary) / sizeof(auxiliary[0]); ++i)
		((size_t *)(vectors + entries))[i] = auxiliary[i];

	return __libc_start_main(main, argc, vectors, 0, 0, 0);
}
