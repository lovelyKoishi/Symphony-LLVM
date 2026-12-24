# Third-party code

The project's MIT license covers original Symphony LLVM code.

The fixed-point donut demo in `ports/donut.c` and `asm/donut.asm` is
adapted from Andy Sloane's 2020 implementation distributed in LiteX.
See the [LiteX BSD 2-Clause license](third_party/litex_donut/LICENSE).

Original author: https://gist.github.com/a1k0n/80f48aa8911fffd805316b8ba8f48e83

Pinned upstream:
https://github.com/enjoy-digital/litex/blob/c2cceb84723ac892b65ea39557b75efd9564f6b7/litex/soc/software/demo/donut.c

The i386 interpreter in `third_party/tiny386` is adapted from Chunhui He's
Tiny386. See the [BSD 3-Clause license](third_party/tiny386/LICENSE) and
the [pinned upstream revision](https://github.com/hchunhui/tiny386/tree/a080c5d347f432481710902423c93992edde52d7).
The 8254 and 8259 emulators in the same directory originate in QEMU.
Their MIT license and Fabrice Bellard's copyright notice are in the source files.

The native Symphony BusyBox build links selected floating-point routines from
[LLVM compiler-rt 21.1.8](https://github.com/llvm/llvm-project/releases/tag/llvmorg-21.1.8).
Those routines are covered by the
[Apache 2.0 License with LLVM exceptions](https://github.com/llvm/llvm-project/blob/llvmorg-21.1.8/compiler-rt/LICENSE.TXT).
