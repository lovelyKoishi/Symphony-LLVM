#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
import argparse
from collections import defaultdict
from pathlib import Path
import subprocess


def undefined_symbols(ir):
    bitcode = subprocess.check_output(['llvm-as', str(ir), '-o', '-'])
    symbols = subprocess.check_output(
        ['llvm-nm', '--undefined-only', '--format=posix', '-'], input=bitcode,
    )
    return {line.split(maxsplit=1)[0] for line in symbols.decode().splitlines() if line}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path)
    parser.add_argument('merged')
    parser.add_argument('units', nargs='+')
    args = parser.parse_args()

    unresolved = undefined_symbols(args.build / args.merged)
    references = defaultdict(list)
    for unit in args.units:
        for symbol in undefined_symbols(args.build / unit) & unresolved:
            references[symbol].append(unit)

    print('symbol\treferenced by')
    for symbol in sorted(unresolved):
        print(symbol, ', '.join(references[symbol]), sep='\t')


if __name__ == '__main__':
    main()
