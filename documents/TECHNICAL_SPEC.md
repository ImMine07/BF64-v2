# BF64 v2.2 운영체제 기술 명세서 (Technical Specification)

- **문서 버전**: 2.2 (BF64 v2.2 Build 2026.00024 기준)
- **대상 아키텍처**: IA-32 (x86 32-bit Flat Protected Mode, Ring 0)
- **소스 경로**: `sources/`

---

## 1. 시스템 개요

**BF64 v2.2**는 32비트 플랫 보호 모드(Flat Protected Mode) 기반의 독립형(Bare-metal) 운영체제로, 다음 핵심 서브시스템을 64 KB 시스템 영역 안에 통합 구현합니다.

1. **2단계 부트, `BFVR` 버전 스탬프 및 2-Phase POST**: 16비트 BIOS 리얼 모드 점검(`[Real Mode Check]`) 후 32비트 보호 모드로 전환해 하드웨어/드라이버를 검증(`[Protected Mode Check]`). `kernel.bin` 첫 섹터(`.rodata.bf64_ver`)에 `BFVR` 버전 스탬프를 내장해 Setup에서 설치된 OS 버전을 직접 판별(`Upgrade` / `Repair` / 상위 버전 보호).
2. **통합 스토리지 드라이버**: 82077AA FDC(PIO + ISA DMA Ch2 폴백 핫플러그), IDE(ATA PIO 멀티섹터), SATA(PCI AHCI MMIO + 16 KB DMA)를 드라이브 문자 `A:`..`Z:`로 통합.
3. **BFFS v1 파일 시스템 + 레거시 BF64FS 호환**: 4 KB 클러스터, **이름 24 B + 확장자 8 B 분리 저장**, `SYSTEM`/`USER` 파일 소유권 보호, `RENAME`(인플레이스), 32비트 연결리스트(Next-Cluster Table) 할당, 시스템+데이터 통합 디스크(단일 활성 `0xBF` 파티션 & `BF64.SYS`), Quick/Full 포맷, 클러스터 체인 조각모음, `OSCFG` 설정 영구 저장.
4. **듀얼 Brainfuck 실행 엔진 & `.BFC` 3-Pass IR 캐시**: 표준 1:1 인터프리터(`Classic`) 및 3-Pass IR 최적화 엔진(`Optimize`, `.BFC` 자동 캐시 연동).
5. **현재 작업 드라이브 & 직접 파일 실행**: `g_cur_drive`(`C:\> `), `X:`/`CD X:`, `DIR .`, 드라이브 생략 파일 명령, `RUN [X:]FILE.BF` 완전 일치 실행 및 `<FILE[.BF]>` 직접 실행.
6. **하이브리드 정적 + 동적 `.pak` 모듈 아키텍처**: 커널에 정적 링크된 8개 팩을 `0x00000600` 레지스트리로 동적 내보내기(Export)하며, 디스크상의 독립 `PAK1` DLL 동적 적재/해제 및 32비트 외부 애플리케이션(`bf64app1`) 실행을 지원.
7. **16비트 호환 트램펄린 및 3단계 전원 종료**: 32→16비트 리얼 모드 복귀를 통해 레거시 `bf64exec` 부트섹터 체인로딩 및 ACPI S5 → VM 포트 → BIOS APM 1.2 전원 종료를 제공.

---

## 2. 부트 시퀀스, `BFVR` 버전 스탬프 및 2-Phase POST

```text
[Floppy Boot: boot.S @ 0x7C00]              [HDD Dual-Mode MBR: mbr.S @ 0x7C00]
  - bf64exec 시그니처 탑재                    - 활성 파티션 1 첫 섹터 검사:
  - 18섹터 트랙 버스트로 Stage 2 + Kernel 로드   · "BFFS" → FAT 체인 추적(BF64.SYS)
                                               · 기타   → 레거시 Raw Stage 2 + Kernel
              \                                    /
               +------> [Stage 2: stage2.S @ 0x7E00 (512 B)]
                          1. [Real Mode Check] 출력 (CPU/BIOS/A20/RAM 점검)
                          2. BootInfo 구조체 기록 @ 0x00000500 (12 B)
                          3. Flat 4 GB GDT 로드, CR0.PE=1 설정, far jmp
                                        |
                                        v
                        [Kernel Entry: entry.S @ 0x00010000]
                          - .rodata.bf64_ver (offset +36): "BFVR" 버전 스탬프
                          - .bss 영역 0 초기화 (__bss_start..__bss_end)
                          - kernel_main(BootInfo *) 호출
                                        |
                                        v
                        [Kernel Main: kernel.c]
                          1. ata_init(), pak_registry_init()
                          2. [Protected Mode Check] 수행 (PM32/RAM/Storage & FS/CFG)
                          3. DL < 0x80(플로피) → 설치 프로그램(tui_run_installer) 실행
                             DL >= 0x80(HDD)   → BF64 v2.2 쉘 진입 (C:\> )
```

### `Bf64VerStamp` 구조체 (`.rodata.bf64_ver`, 16 Bytes, `kernel.bin` 첫 섹터 내장)

| 오프셋 | 크기 | 필드 | 설명 |
| :---: | :---: | :--- | :--- |
| `+0x00` | 4 B | `magic` | `"BFVR"` (`0x52564642`) |
| `+0x04` | 2 B | `major` | 주 버전 (`2`) |
| `+0x06` | 2 B | `minor` | 부 버전 (`2`) |
| `+0x08` | 2 B | `build_year` | 빌드 연도 (`2026`) |
| `+0x0A` | 4 B | `build_seq` | 5자리 빌드 시퀀스 (`24` → `2026.00024`) |
| `+0x0E` | 2 B | `reserved` | 예약 (`0`) |

### BootInfo 구조체 (`0x00000500`, 12 Bytes)

| 오프셋 | 크기 | 필드 | 설명 |
| :---: | :---: | :--- | :--- |
| `+0x00` | 1 B | `boot_drive` | BIOS 부트 드라이브 번호 (`0x00`=FDD, `0x80`=HDD0) |
| `+0x01` | 3 B | `pad0`, `pad1` | 예약/정렬 패딩 |
| `+0x04` | 4 B | `conv_ram_kb` | INT 12h 기반 기본 메모리 (KB) |
| `+0x08` | 4 B | `ext_ram_kb` | INT 15h E801h / 88h 기반 확장 메모리 (KB) |

---

## 3. 32비트 플랫 메모리 맵

GDT는 0x08(32비트 코드, 4 GB 플랫), 0x10(32비트 데이터, 4 GB 플랫), 0x18(16비트 코드), 0x20(16비트 데이터)로 구성됩니다.

| 물리 주소 범위 | 크기 | 용도 | 비고 |
| :--- | ---: | :--- | :--- |
| `0x00000500 .. 0x0000050B` | 12 B | `BootInfo` | Stage 2 → 커널 전달 |
| `0x00000600 .. 0x00000623` | 36 B | **`BF64PakRegistry`** | 고정 물리 주소 동적 API 레지스트리 (`PAK1`) |
| `0x00001000 .. 0x000011FF` | 512 B | FDC ISA DMA Ch2 바운스 버퍼 | 24비트 ISA DMA 64 KB 경계 안전 영역 |
| `0x00006000 .. 0x000063FF` | ≤ 1 KB | 32→16비트 리얼 모드 트램펄린 | `rm16_tramp.S` (`bf64exec` / BIOS APM) |
| `0x00007C00 .. 0x00007DFF` | 512 B | 부트 섹터 / 듀얼 모드 MBR / `bf64exec` | 0xAA55 부트 시그니처 |
| `0x00007E00 .. 0x00007FFF` | 512 B | Stage 2 (`stage2.bin`) | 정확히 512 B 고정 |
| `0x00010000 .. 0x0001FE00` | ≤ 63.5 KB | 32비트 커널 바이너리 (`kernel.bin`) | 현재 **64,196 B / 65,024 B** (여유 828 B) |
| `0x00020000 .. 0x0004F540` | ~189 KB | 커널 `.bss` | Program RAM, Tape, IR, AHCI DMA, Dir/FAT Cache, History |
| `0x00058000 .. 0x00067FFF` | 64 KB | **동적 `.pak` DLL 풀** (`PAK_DYN_BASE`) | 런타임 디스크 `.pak` 적재 영역 (겹침 검사 포함) |
| `0x00068000 .. 0x00083FFF` | 112 KB | **외부 32비트 앱 영역** (`APP_LOAD_ADDR`) | `bf64app1` 코드 + `.bss` 실행 공간 |
| `0x00084000 .. 0x00090000` | 48 KB | 32비트 커널/앱 공용 스택 | `ESP = 0x00090000` 하향 성장 |
| `0x000B8000 .. 0x000B8FFF` | 4 KB | VGA 80×25 컬러 텍스트 프레임버퍼 | 2 B/셀 (문자 + 속성) |

---

## 4. 스토리지 드라이버 및 드라이브 매핑

### 드라이브 문자 체계 (`MAX_ALL_DRIVES = 26`)

| 드라이브 문자 | 내부 `dev_id` | 컨트롤러 / 프로토콜 | 최대 용량 / 비고 |
| :---: | :---: | :--- | :--- |
| `A:`, `B:` | `24`, `25` | 82077AA FDC (PIO + ISA DMA Ch2 폴백) | 1.44 MB (2,880 섹터, CHS 80/2/18), 미디어 교체 감지(DIR bit 7) 기반 핫플러그 지원 |
| `C:` .. `Z:` | `0` .. `23` | IDE (ATA PIO 28/48-bit) / SATA (PCI AHCI) | 최대 2,100,000 섹터 (~1.0 GB) 인식, 멀티섹터 버스트 및 16 KB AHCI DMA 지원 |

---

## 5. BFFS v1 파일 시스템, 소유권 및 확장자 분리 저장

### HDD 파티션 구조 (`C:` 신규 설치 / 통합 마이그레이션 시)

| 영역 | LBA 범위 | 크기 | 용도 |
| :--- | :--- | ---: | :--- |
| **MBR** | `0` | 512 B | `mbr.bin` 듀얼 모드 부트로더 + 단일 활성 파티션 1 (`0xBF`) |
| **Partition 1 (Unified BFFS)** | `1 .. End` | 디스크 전체 | BFFS v1 통합 볼륨 (보호된 시스템 파일 `BF64.SYS` 64 KB = 16클러스터 + 사용자 파일 공존) |

### BFFS v1 볼륨 구조 (파티션 시작 = `base_lba`)

1. **Superblock (`base_lba`, 512 B)**
   - `+0x00`: 매직 `"BFFS"` (4 B), `+0x04`: 버전 `1` (1 B), `+0x05`: `g_vm_opt_mode`, `+0x06`: `g_shell_mode`, `+0x07`: 플래그 (`0x01` = `BFFS_FLAG_UNIFIED`)
   - `+0x0C`: `sys_first_cluster` (`uint32_t`, 통합 부팅 시 `BF64.SYS` 시작 클러스터)
   - `+0x14`/`+0x18`: Next-Cluster Table(FAT) 시작 LBA 및 섹터 수
   - `+0x1C`/`+0x20`: 루트 디렉터리 시작 LBA 및 섹터 수
   - `+0x24`: 데이터 영역 시작 LBA (`Cluster 1` 시작점)
   - `+0x28`: 총 클러스터 수 (`uint32_t`), `+0x2C`: 최대 파일 수 (`uint16_t`), `+0x2E`: 클러스터당 섹터 수 (`8` = 4 KB)
2. **Next-Cluster Table (FAT 영역)**
   - 클러스터당 32비트 엔트리(`0x00000000` = Free, `0xFFFFFFFF` = EOF, 그 외 = 다음 클러스터 번호).
3. **루트 디렉터리 영역 (엔트리당 64 Bytes, 섹터당 8 엔트리)**
   - `+0x00`: 사용 상태 (`1` = 사용 중)
   - `+0x01`: 소유권/속성 (`0x01` = `USER`, `0x02` = `SYSTEM`)
     - `SYSTEM` 파일(`BF64.SYS` 등)은 `SAVE`/`RENAME`/`DEL`/`LOAD`/`RUN` 모두 `?ACCESS DENIED (SYSTEM FILE)`로 차단.
     - `.BFC` 캐시 파일은 `USER` 소유로 생성되어 사용자가 `DEL`로 직접 삭제 가능.
   - `+0x04`: 시작 클러스터 (`uint32_t`), `+0x08`: 파일 크기 (`uint32_t`), `+0x0C`: 클러스터 개수 (`uint32_t`)
   - `+0x10..+0x27`: **확장자 제외 파일명 (최대 24 Bytes)**
   - `+0x28..+0x2F`: **확장자 (최대 8 Bytes, `.` 제외)** — v2.1 레거시 엔트리(`+0x28` 비어 있고 `+0x10`에 `"BF64.SYS"` 저장)도 자동 분리 호환.
4. **데이터 영역 및 조각모음 (`DEFRAG`)**
   - **4 KB (8 섹터)** 클러스터 단위 동적 체인 할당(`cl_lba = data_lba + (cl - 1) * 8`).
   - 공용 2-part 클러스터 I/O(`bffs_write_file_2part`, `bffs_read_file_2part`)로 일반 파일, `BF64.SYS`, `.BFC` 캐시를 일관 처리.

### 레거시 BF64FS v2 하위 호환 및 마이그레이션
- 기존 BF64FS v2 볼륨은 **읽기 전용(`DIR`, `LOAD`, `RUN`)**으로 자동 인식됩니다.
- **Setup 업그레이드(Y/N 선택)** 또는 쉘의 **`CONVERT [X:]`** 유틸리티를 통해 기존 파일을 손실 없이 BFFS v1 볼륨으로 변환할 수 있습니다.

---

## 6. 듀얼 Brainfuck 가상 머신 & `.BFC` 캐시 (`bf_vm.c`)

- **공통 사양**: 32 KB 원형 테이프(`g_tape[32768]`, 포인터는 `& 0x7FFF` 래핑), 8비트 무부호 셀(`0..255`), `,` 입력 시 `Enter → 0x0A`, `ESC`로 즉시 중단(`BREAK`).
- **Classic Mode (기본값)**: 소스를 1:1 직접 해석. `.BFC` 캐시 미사용.
- **Optimize Mode (3-Pass IR 컴파일러 + `.BFC` 자동 캐시, `OPT_IR_MAX_OPS = 8192`)**:
  - **Pass 1 (RLE 축약 & 구문 검사)**: 연속 `+`/`-` → `OP_ADD`, 연속 `>`/`<` → `OP_MOVE`, 괄호 짝 검증.
  - **Pass 2 (루프 패턴 최적화)**: `[-]`/`[+]` → `OP_CLEAR`, 선형 곱셈/복사 루프 → `OP_MUL` + `OP_CLEAR`, 스캔 루프 → `OP_SCAN`.
  - **Pass 3 (O(1) 점프 링크)**: 모든 `[` / `]` 쌍의 목적지 IR 인덱스를 `OP_JZ` / `OP_JNZ`에 직접 바인딩.
  - **`.BFC` IR 캐시 포맷 (`BfcHeader`, 20 Bytes + `BfOp[op_count]`)**:
    - `magic` (`"BFC1"`), `version` (`1`), `src_size`, `src_checksum` (FNV-1a 32-bit), `op_count`
    - `Optimize` 모드에서 BFFS의 `NAME.BF` 실행 시 `NAME.BFC`를 자동 검증·로드하며, 없거나 불일치하면 컴파일 후 덮어쓰기 저장(디스크 가득 참/읽기 전용 등으로 저장 실패해도 실행 자체는 정상 완료).

---

## 7. 하이브리드 정적 + 동적 `.pak` 시스템 및 `bf64app1` ABI

### 7.1 `BF64PakRegistry` (`0x00000600`)
커널 부팅 시 `pak_registry_init()`이 물리 주소 `0x00000600`에 레지스트리를 초기화하고, 커널에 정적 링크된 8개 표준 API 테이블을 등록합니다.

| 등록 이름 | 플래그 | 주요 제공 API (`pak/pak_abi.h`) |
| :--- | :--- | :--- |
| `tui.pak` | `STATIC` | `draw_base`, `draw_dialog`, `draw_menu_row`, `draw_2opt`, `confirm_window`, `notice`, `wait_yn`, 진행률 바 |
| `vga.pak` | `STATIC` | `cursor_enable`, `cursor_set`, `fill_rect`, `draw_box`, `print_at`, `print_center`, `shell_putchar/puts` |
| `kbd.pak` | `STATIC` | `getkey` (화살표/기능키/Ctrl 확장 키코드 포함), `check_esc`, `flush` |
| `memstr.pak` | `STATIC` | `memset`, `memcpy`, `memcmp`, `strlen`, `toupper`, `strcasecmp`, `u32_to_str`, `sb_*` |
| `fs.pak` | `STATIC` | `letter_to_dev_id`, `dev_id_to_letter`, `blk_read`, `read_raw_sector` |
| `timing.pak` | `STATIC` | `delay_ms` (PIT Ch2 교정 밀리초 지연) |
| `endian.pak` | `STATIC` | `rd16`, `rd32`, `wr16`, `wr32` |
| `bfutil.pak` | `STATIC` | `is_bf_op`, `has_bf_op`, `read_input_char`, `exec_bf` |

### 7.2 동적 `.pak` DLL (`PAK1`) 및 외부 32비트 앱 (`bf64app1`)
- `apps/dynpak.ld` + `build_img.py patch-pak`으로 40 B `PakBinHeader`(`"PAK1"`) 생성, `0x00058000..0x00067FFF` 풀에 겹침 검사 후 동적 적재/해제.
- `RUN X:` 실행 시 섹터 0의 `"bf64app1"`(32비트 앱, `0x00068000`)과 `"bf64exec"`(16비트 리얼 모드 체인로드)를 자동 판별.

---

## 8. 3단계 전원 종료 및 재부팅

- **재부팅 (`sys_reboot`)**: 8042 PS/2 리셋(`0x64 ← 0xFE`) → PCI Reset(`0xCF9 ← 0x06`) → 트리플 폴트 폴백.
- **전원 종료 (`sys_shutdown`)**: ACPI S5 (`\_S5_` AML 파싱) → 가상화 포트(QEMU/Bochs/VirtualBox/Cloud Hypervisor) → 레거시 BIOS APM 1.2 (`rm16_tramp.S`).

---

## 9. 빌드 시스템 및 검증 기준

- **빌드 도구**: GNU `gcc -m32 -ffreestanding -Os -Wall -Wextra` (`bf_vm.c`는 `-O2`), `as --32`, `ld -m elf_i386`, `ar`, `objcopy`, Python 3 (`sources/tools/build_img.py`).
- **빌드 명령**: `cd sources && make clean && make`
- **산출물 및 제약 검증**:
  - `stage2.bin` == `512 B`
  - `kernel.bin` ≤ `65,024 B` (현재 `64,196 B`, 여유 `828 B`)
  - `__bss_end` < `0x00058000` (현재 `0x0004F540`, 여유 ~34.7 KB)
  - `bf64_pm32.img` == `1,474,560 B` (1.44 MB OS 설치 플로피)
  - `apps/bf64_edit.img` == `1,474,560 B` (1.44 MB 32비트 텍스트 에디터 + `editstat.pak` LBA 64 번들)
