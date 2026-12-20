# BF64 v2.2 — Hybrid Static + Dynamic `.pak` Architecture

## 1. 32-Bit Flat Memory Map

| Address Range | Size | Purpose |
| :--- | ---: | :--- |
| `0x00000500` | 12 B | `BootInfo` (boot drive, BIOS conventional/extended RAM) |
| `0x00000600` | 36 B | **`BF64PakRegistry`** (fixed dynamic lookup & loader table) |
| `0x00001000` | 512 B | FDC ISA DMA Ch2 bounce buffer |
| `0x00006000` | <= 1 KB | 32→16-bit Real Mode trampoline (`bf64exec` & BIOS APM) |
| `0x00007C00` | 512 B | Boot sector / Dual-mode MBR / `bf64exec` chainload target |
| `0x00007E00` | 512 B | Stage 2 (`[Real Mode Check]` + GDT + PM32 switch) |
| `0x00010000` | <= 63.5 KB | 32-bit Flat Kernel (`kernel.bin` + `BFVR` stamp + static `pak/bf64_paks.a`) |
| `0x00020000..0x0004F540` | ~189 KB | Kernel `.bss` (Program RAM, Tape, IR, AHCI DMA, Dir/FAT Cache) |
| `0x00058000..0x00067FFF` | 64 KB | **Dynamic `.pak` DLL Pool** (`PAK_DYN_BASE`) |
| `0x00068000..0x00083FFF` | 112 KB | **External 32-bit `BF64APP` Region** (`APP_LOAD_ADDR`) |
| `0x00084000..0x00090000` | 48 KB | 32-bit Stack (grows downward from `0x00090000`) |
| `0x000B8000` | 4 KB | VGA 80×25 Color Text Framebuffer |

---

## 2. Hybrid `.pak` Module System

### A. Kernel Static Packs (`pak/<feature>.pak`)
Compiled with `gcc -x c` into `pak/bf64_paks.a` and statically linked into `kernel.bin` (zero runtime call overhead), while simultaneously **exported dynamically** via `BF64PakRegistry` at `0x00000600`:

- `pak/memstr.pak` — `k_memset`, `k_memcpy`, string helpers, string builder (`pak_sb_*`)
- `pak/endian.pak` — Little-endian 16/32-bit read/write (`pak_rd16/32`, `pak_wr16/32`)
- `pak/timing.pak` — PIT Ch2 calibrated millisecond delay (`k_delay_ms`)
- `pak/bfutil.pak` — Brainfuck operator predicates & `,` input loop
- `pak/driveutil.pak` — Drive index mapping, BFFS/BF64FS drive summary formatter, filename extraction
- `pak/dirscan.pak` — Shared 16 KB directory chunk cache & legacy BF64FS callback scanner
- `pak/tuiutil.pak` — TUI menu row, notice dialog, Y/N prompt
- `pak/pakreg.pak` — `BF64PakRegistry`, dynamic `PAK1` loader/unloader, 32-bit `BF64APP` loader

### B. Dynamic Disk Packs (`PAK1` DLLs)
Standalone binaries built with `apps/dynpak.ld` and patched with `tools/build_img.py patch-pak`.
Loaded at runtime into `0x00058000..0x00067FFF` via `reg->load_disk(dev_id, lba, max_secs)` with address-overlap protection, and unloadable via `reg->unload(name)` or shell commands:
- `PAKS` — List all `[STATIC]` and `[DYNAMIC]` packs with load address & ABI version
- `PAKS UNLOAD <name>` — Unload a dynamic `.pak` DLL and zero its pool memory
- `PAKS CLEAR` — Unload all dynamic `.pak` DLLs

### C. External 32-bit Apps (`bf64app1`)
Standalone 32-bit Protected Mode binaries built with `apps/app.ld` and packaged onto a 1.44 MB floppy via `tools/build_img.py app-img`.
- Include only `pak/pak_abi.h` — dynamically bind `tui.pak`, `vga.pak`, `kbd.pak`, `memstr.pak`, `fs.pak` via `reg->get(...)` and optional bundled dynamic `.pak` DLLs via `reg->load_disk(...)`.
- Launched automatically via `RUN X:` (auto-distinguishes 32-bit `bf64app1` from 16-bit `bf64exec`) and return cleanly to the BF64 shell on exit.

### Example Included
- `apps/editstat.pak` → `apps/editstat.pak.bin` (280 B dynamic DLL analyzing lines/words/chars/BF ops)
- `apps/bf64_edit.c` → `apps/bf64_edit.img` (1.44 MB runnable floppy with 32-bit Arrow-Key TUI Text Editor + bundled `editstat.pak` at LBA 64)

---

## 3. Build Commands

```bash
cd sources
make clean && make
```

Outputs:
- `sources/bf64_pm32.img` — 1.44 MB BF64 v2.2 OS Setup floppy
- `sources/apps/bf64_edit.img` — 1.44 MB runnable BF64 v2.2 Text Editor floppy (`RUN A:`)
