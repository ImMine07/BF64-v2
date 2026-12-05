#!/usr/bin/env python3
"""BF64 v2.0 build & packaging helper (OS floppy, dynamic PAK1, 32-bit BF64APP)."""

import argparse
import os
import struct
import subprocess
import sys

FLOPPY_SIZE = 1474560
KERNEL_MAX_SECTORS = 127
KERNEL_MAX_BYTES = KERNEL_MAX_SECTORS * 512


def read_elf_symbols(elf_path: str) -> dict:
    out = subprocess.check_output(["nm", elf_path]).decode("utf-8")
    syms = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            syms[parts[2]] = int(parts[0], 16)
    return syms


def cmd_c_array(args: argparse.Namespace) -> None:
    data = open(args.input, "rb").read()
    if args.exact_size is not None and len(data) != args.exact_size:
        sys.exit(f"ERROR: {args.input} size {len(data)} != {args.exact_size}")
    if args.max_size is not None and len(data) > args.max_size:
        sys.exit(f"ERROR: {args.input} size {len(data)} > {args.max_size}")

    lines = ["#include <stdint.h>"]
    if args.size_sym:
        lines.append(f"const uint32_t {args.size_sym} = {len(data)};")
        decl = f"const uint8_t {args.symbol}[]"
    else:
        decl = f"uint8_t {args.symbol}[{len(data)}]"
    body = ",".join(str(b) for b in data)
    lines.append(f"{decl} = {{{body}}};")
    with open(args.output, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def cmd_os_img(args: argparse.Namespace) -> None:
    b1 = open(args.boot, "rb").read()
    b2 = open(args.stage2, "rb").read()
    bk = open(args.kernel, "rb").read()

    if len(b1) != 512 or b1[3:11] != b"bf64exec" or b1[510:512] != b"\x55\xaa":
        sys.exit("ERROR: invalid boot.bin (expected 512B with bf64exec + 0xAA55)")
    if len(b2) != 512:
        sys.exit(f"ERROR: stage2.bin size {len(b2)} != 512")
    if len(bk) > KERNEL_MAX_BYTES:
        sys.exit(f"ERROR: kernel.bin too large: {len(bk)} > {KERNEL_MAX_BYTES}")

    print(f"kernel.bin: {len(bk)} B / {KERNEL_MAX_BYTES} B (free={KERNEL_MAX_BYTES - len(bk)} B)")
    img = (b1 + b2 + bk.ljust(KERNEL_MAX_BYTES, b"\x00")).ljust(FLOPPY_SIZE, b"\x00")
    with open(args.output, "wb") as f:
        f.write(img)
    print(f"Built {args.output}: {len(img)} bytes (1.44 MB floppy, bf64exec OK)")


def cmd_patch_pak(args: argparse.Namespace) -> None:
    syms = read_elf_symbols(args.elf)
    data = bytearray(open(args.bin, "rb").read())
    base = int(args.load_addr, 0)
    if data[0:4] != b"PAK1":
        sys.exit(f"ERROR: {args.bin} missing PAK1 magic header at offset 0")

    init_off = syms["pak_init"] - base
    bss_sz = syms["__bss_end"] - syms["__bss_start"]
    struct.pack_into("<III", data, 28, len(data), bss_sz, init_off)
    with open(args.bin, "wb") as f:
        f.write(data)
    print(f"Built {args.bin}: {len(data)} B (+{bss_sz} B bss, base=0x{base:08x}, init_off=0x{init_off:x})")


def cmd_app_img(args: argparse.Namespace) -> None:
    syms = read_elf_symbols(args.elf)
    app = open(args.bin, "rb").read()
    base = int(args.load_addr, 0)
    entry_off = syms["app_main"] - base
    bss_start_off = syms["__bss_start"] - base
    bss_sz = syms["__bss_end"] - syms["__bss_start"]
    code_secs = (len(app) + 511) // 512

    if bss_start_off != code_secs * 512:
        sys.exit(f"ERROR: .bss start offset 0x{bss_start_off:x} != code_secs*512 (0x{code_secs*512:x})")

    pak_data = b""
    pak_lba = 0
    pak_secs = 0
    if args.pak:
        pak_data = open(args.pak, "rb").read()
        pak_lba = args.pak_lba
        pak_secs = (len(pak_data) + 511) // 512
        if code_secs + 1 > pak_lba:
            sys.exit(f"ERROR: app sectors ({code_secs}) overlap bundled pak LBA ({pak_lba})")

    title_bytes = args.title.encode("ascii")[:31].ljust(32, b"\x00")
    hdr = bytearray(512)
    struct.pack_into(
        "<3s8sIIIII32sII",
        hdr,
        0,
        b"\xeb\xfe\x90",
        b"bf64app1",
        1,
        base,
        entry_off,
        code_secs,
        bss_sz,
        title_bytes,
        pak_lba,
        pak_secs,
    )

    img = bytearray(FLOPPY_SIZE)
    img[0:512] = hdr
    img[512 : 512 + len(app)] = app
    if pak_data:
        img[pak_lba * 512 : pak_lba * 512 + len(pak_data)] = pak_data

    with open(args.output, "wb") as f:
        f.write(img)

    extra = f", pak={os.path.basename(args.pak)} ({len(pak_data)} B @ LBA {pak_lba})" if pak_data else ""
    print(
        f"Built {args.output}: app={len(app)} B ({code_secs} secs, +{bss_sz} B bss, "
        f"entry=0x{entry_off:x}){extra}"
    )


def main() -> None:
    ap = argparse.ArgumentParser(description="BF64 v2.0 packaging helper")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("c-array")
    p.add_argument("input")
    p.add_argument("symbol")
    p.add_argument("output")
    p.add_argument("--size-sym", default=None)
    p.add_argument("--exact-size", type=int, default=None)
    p.add_argument("--max-size", type=int, default=None)
    p.set_defaults(func=cmd_c_array)

    p = sub.add_parser("os-img")
    p.add_argument("boot")
    p.add_argument("stage2")
    p.add_argument("kernel")
    p.add_argument("output")
    p.set_defaults(func=cmd_os_img)

    p = sub.add_parser("patch-pak")
    p.add_argument("elf")
    p.add_argument("bin")
    p.add_argument("load_addr")
    p.set_defaults(func=cmd_patch_pak)

    p = sub.add_parser("app-img")
    p.add_argument("elf")
    p.add_argument("bin")
    p.add_argument("title")
    p.add_argument("output")
    p.add_argument("--load-addr", default="0x00068000")
    p.add_argument("--pak", default=None)
    p.add_argument("--pak-lba", type=int, default=64)
    p.set_defaults(func=cmd_app_img)

    args = ap.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
