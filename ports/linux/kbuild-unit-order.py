#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Recover kernel C-unit order from the Kbuild vmlinux archive dry run."""
import posixpath
import re
import sys


COMMAND = re.compile(r"^set -e;\s+echo '  (.*?)';")
COMPILE = re.compile(r'(?:^|\s)-c -o ([^\s]+\.o) [^\s]+\.c(?:\s|$)')
BUILTIN = re.compile(r'^rm -f (\S+);\s+printf "(.*?)%s " (.*?) \| xargs llvm-ar ')
ARCHIVE = re.compile(r'^rm -f (\S+);\s+llvm-ar \S+ \1(?: ([^;]+))?(?:;|$)')


def kernel_objects(lines):
    objects = set()
    archives = {}
    for line in lines:
        match = COMMAND.match(line)
        if not match:
            continue
        command = match[1]
        if '-DSYMPHONY_KBUILD_INVENTORY' in command and '-D__KERNEL__' in command:
            compile_match = COMPILE.search(command)
            if compile_match and not compile_match[1].startswith('scripts/'):
                objects.add(posixpath.normpath(compile_match[1]))
        archive = BUILTIN.match(command)
        if archive:
            name, prefix, members = archive.groups()
            archives[posixpath.normpath(name)] = [prefix + member for member in members.split()]
            continue
        archive = ARCHIVE.match(command)
        if archive:
            name, members = archive.groups()
            archives[posixpath.normpath(name)] = (members or '').split()

    if 'vmlinux.a' not in archives or not objects:
        raise ValueError('Kbuild trace is missing the vmlinux archive or target C commands')
    ordered = []
    visited = set()

    def visit(name):
        name = posixpath.normpath(name)
        if name in visited:
            return
        visited.add(name)
        if name in archives:
            for member in archives[name]:
                visit(member)
        elif name in objects:
            ordered.append(name[:-2] + '.ll')
            objects.remove(name)

    visit('vmlinux.a')
    # Kernel library archives follow the built-in archive at final link.
    for name in archives:
        if name.endswith('/lib.a'):
            visit(name)
    if objects:
        raise ValueError('Kbuild archive order is missing C objects: ' + ', '.join(sorted(objects)))
    return ordered


if __name__ == '__main__':
    try:
        with open(sys.argv[1]) as trace:
            print(*kernel_objects(trace), sep='\n')
    except ValueError as exc:
        sys.exit(str(exc))
