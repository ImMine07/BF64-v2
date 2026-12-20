# BF64 v2.1 운영체제 기술 명세서 (Technical Specification)

- **문서 버전**: 2.1 (BF64 v2.1 정식 릴리스 기준)
- **대상 아키텍처**: IA-32 (x86 32-bit Flat Protected Mode, Ring 0)
- **소스 경로**: `sources/`

---

## 1. 시스템 개요

**BF64 v2.1**은 32비트 플랫 보호 모드(Flat Protected Mode) 기반의 독립형(Bare-metal) 운영체제로, 다음 핵심 서브시스템을 64 KB 시스템 영역 안에 통합 구현합니다.

1. **2단계 부트 및 2-Phase POST**: 16비트 BIOS 리얼 모드 점검(`[Real Mode Check]`) 후 32비트 보호 모드로 전환해 하드웨어/드라이버를 검증(`[Protected Mode Check]`). 듀얼 모드 MBR(`mbr.S`)은 통합 BFFS 볼륨의 `BF64.SYS` 클러스터 체인 부팅과 레거시 2-파티션 원시 커널 부팅을 모두 지원.
2. **통합 스토리지 드라이버**: 82077AA FDC(ISA DMA Ch2 핫플러그), IDE(ATA PIO 멀티섹터), SATA(PCI AHCI MMIO + 16 KB DMA)를 드라이브 문자 `A:`..`Z:`로 통합.
3. **BFFS v1 파일 시스템 + 레거시 BF64FS 호환**: 4 KB 클러스터, 24자 파일명, 32비트 연결리스트(Next-Cluster Table) 할당, 시스템+데이터 통합 디스크(단일 활성 `0xBF` 파티션 & `BF64.SYS`), Quick/Full 포맷, 클러스터 체인 조각모음, `OSCFG` 설정 영구 저장. 기존 BF64FS 볼륨은 읽기 전용(`DIR`/`LOAD`) 및 무손실 마이그레이션(`CONVERT`) 지원.
4. **듀얼 Brainfuck 실행 엔진**: 표준 1:1 인터프리터(`Classic`) 및 3-Pass IR 최적화 엔진(`Optimize`).
5. **하이브리드 정적 + 동적 `.pak` 모듈 아키텍처**: 커널에 정적 링크된 8개 팩을 `0x00000600` 레지스트리로 동적 내보내기(Export)하며, 디스크상의 독립 `PAK1` DLL 동적 적재/해제 및 32비트 외부 애플리케이션(`bf64app1`) 실행을 지원.
6. **16비트 호환 트램펄린 및 3단계 전원 종료**: 32→16비트 리얼 모드 복귀를 통해 레거시 `bf64exec` 부트섹터 체인로딩 및 ACPI S5 → VM 포트 → BIOS APM 1.2 전원 종료를 제공.

---

## 2. 부트 시퀀스 및 2-Phase POST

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
                          - 세그먼트(0x10), 스택(ESP=0x00090000) 설정
                          - .bss 영역 0 초기화 (__bss_start..__bss_end)
                          - kernel_main(BootInfo *) 호출
                                        |
                                        v
                        [Kernel Main: kernel.c]
                          1. ata_init(), pak_registry_init()
                          2. [Protected Mode Check] 수행 (PM32/RAM/Storage & FS/CFG)
                          3. DL < 0x80(플로피) → 설치 프로그램(tui_run_installer) 실행
                             DL >= 0x80(HDD)   → BF64 v2.1 쉘 진입
```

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
| `0x00010000 .. 0x0001FE00` | ≤ 63.5 KB | 32비트 커널 바이너리 (`kernel.bin`) | 현재 **57,348 B / 65,024 B** (여유 7,676 B) |
| `0x0001E004 .. 0x0004E540` | ~193 KB | 커널 `.bss` | Program RAM, Tape, IR, AHCI DMA, Dir/FAT Cache, History |
| `0x00058000 .. 0x00067FFF` | 64 KB | **동적 `.pak` DLL 풀** (`PAK_DYN_BASE`) | 런타임 디스크 `.pak` 적재 영역 (겹침 검사 포함) |
| `0x00068000 .. 0x00083FFF` | 112 KB | **외부 32비트 앱 영역** (`APP_LOAD_ADDR`) | `bf64app1` 코드 + `.bss` 실행 공간 |
| `0x00084000 .. 0x00090000` | 48 KB | 32비트 커널/앱 공용 스택 | `ESP = 0x00090000` 하향 성장 |
| `0x000B8000 .. 0x000B8FFF` | 4 KB | VGA 80×25 컬러 텍스트 프레임버퍼 | 2 B/셀 (문자 + 속성) |

---

## 4. 스토리지 드라이버 및 드라이브 매핑

### 드라이브 문자 체계 (`MAX_ALL_DRIVES = 26`)

| 드라이브 문자 | 내부 `dev_id` | 컨트롤러 / 프로토콜 | 최대 용량 / 비고 |
| :---: | :---: | :--- | :--- |
| `A:`, `B:` | `24`, `25` | 82077AA FDC (ISA DMA Ch2) | 1.44 MB (2,880 섹터, CHS 80/2/18), 미디어 교체 감지(DIR bit 7) 기반 핫플러그 지원 |
| `C:` .. `Z:` | `0` .. `23` | IDE (ATA PIO 28/48-bit) / SATA (PCI AHCI) | 최대 2,100,000 섹터 (~1.0 GB) 인식, 멀티섹터 버스트 및 16 KB AHCI DMA 지원 |

### 드라이버 핵심 설계
- **IDE (`ata.c`)**: Primary(`0x1F0`) / Secondary(`0x170`) 채널의 Master/Slave 탐색. `insw`/`outsw` 16비트 스트링 I/O로 멀티섹터 전송.
- **SATA AHCI (`ata.c`)**: PCI 버스 스캔(Class `0x01`, Subclass `0x06`, ProgIF `0x01`)으로 ABAR(BAR5) MMIO 매핑. 정렬된 커널 `.bss` 영역에 Command List(`1 KB`), FIS(`256 B`), Command Table(`256 B`), 16 KB DMA 버퍼(`s_ahci_dma`)를 배치하여 최대 32섹터 단일 DMA 명령으로 처리.
- **Floppy (`fdc.c`)**: 82077AA 레지스터(`0x3F0`..`0x3F7`) 제어 및 ISA DMA 채널 2(`0x04`/`0x05`/`0x81`) 프로그래밍. 매 프로브 시 모터 구동 + `DIR(0x3F7)` 미디어 체인지 비트 검사 + 트랙 0 재교정으로 런타임 플로피 교체(핫플러그)를 안정적으로 처리.

---

## 5. BFFS v1 파일 시스템 및 레거시 BF64FS 호환

### HDD 파티션 구조 (`C:` 신규 설치 / 통합 마이그레이션 시)

| 영역 | LBA 범위 | 크기 | 용도 |
| :--- | :--- | ---: | :--- |
| **MBR** | `0` | 512 B | `mbr.bin` 듀얼 모드 부트로더 + 단일 활성 파티션 1 (`0xBF`) |
| **Partition 1 (Unified BFFS)** | `1 .. End` | 디스크 전체 | BFFS v1 통합 볼륨 (보호된 시스템 파일 `BF64.SYS` 64 KB = 16클러스터 + 사용자 파일 공존) |

### BFFS v1 볼륨 구조 (파티션 시작 = `base_lba`)

1. **Superblock (`base_lba`, 512 B)**
   - `+0x00`: 매직 `"BFFS"` (4 B), `+0x04`: 버전 `1` (1 B), `+0x07`: 플래그 (`0x01` = `BFFS_FLAG_UNIFIED`)
   - `+0x0C`: `sys_first_cluster` (`uint32_t`, 통합 부팅 시 `BF64.SYS` 시작 클러스터)
   - `+0x14`/`+0x18`: Next-Cluster Table(FAT) 시작 LBA 및 섹터 수
   - `+0x1C`/`+0x20`: 루트 디렉터리 시작 LBA 및 섹터 수
   - `+0x24`: 데이터 영역 시작 LBA (`Cluster 1` 시작점)
   - `+0x28`: 총 클러스터 수 (`uint32_t`), `+0x2C`: 최대 파일 수 (`uint16_t`), `+0x2E`: 클러스터당 섹터 수 (`8` = 4 KB)
   - `+0x1F0`: **영구 OS 설정 (`OSCFG`)** — 매직 `"BF64CFG1"`, `g_vm_opt_mode`, `g_shell_mode` 저장. 부팅 시 자동 로드.
2. **Next-Cluster Table (FAT 영역)**
   - 클러스터당 32비트 엔트리(`0x00000000` = Free, `0xFFFFFFFF` = EOF, 그 외 = 다음 클러스터 번호).
   - 1섹터 쓰기 캐시(`s_fat_sec`)로 연결리스트 순회 및 할당을 고속 처리.
3. **루트 디렉터리 영역**
   - 엔트리당 **64 Bytes** (섹터당 8 엔트리): 상태, 속성(`0x01`=Brainfuck 프로그램, `0x02`=보호 시스템 파일 `BF64.SYS`), 파일 크기, 시작 클러스터, **최대 24자 파일명**(`+0x10..+0x27`).
4. **데이터 영역 및 조각모음 (`DEFRAG`)**
   - **4 KB (8 섹터)** 클러스터 단위 동적 체인 할당(`cl_lba = data_lba + (cl - 1) * 8`).
   - 조각모음 시 각 파일의 클러스터 체인을 연속 배치로 재배치하여 단편화를 제거.

### 레거시 BF64FS v2 하위 호환 및 마이그레이션
- 기존 BF64FS v2 볼륨(2-파티션 HDD 또는 16 KB 슬롯 플로피/데이터 디스크)은 **읽기 전용(`DIR`, `LOAD`)**으로 자동 인식됩니다.
- **Setup 업그레이드(Y/N 선택)** 또는 쉘의 **`CONVERT [X:]`** 유틸리티를 통해 기존 파일을 손실 없이 BFFS v1 볼륨으로 변환할 수 있습니다.

---

## 6. 듀얼 Brainfuck 가상 머신 (`bf_vm.c`)

- **공통 사양**: 32 KB 원형 테이프(`g_tape[32768]`, 포인터는 `& 0x7FFF` 래핑), 8비트 무부호 셀(`0..255`), `,` 입력 시 `Enter → 0x0A`, `ESC`로 즉시 중단(`?BREAK`).
- **Classic Mode (기본값)**: 소스를 1:1 직접 해석. 중첩 루프 매칭 및 매 1024 스텝마다 `kbd_check_esc()` 폴링.
- **Optimize Mode (3-Pass IR 컴파일러, `OPT_IR_MAX_OPS = 8192`)**:
  - **Pass 1 (RLE 축약 & 구문 검사)**: 연속 `+`/`-` → `OP_ADD`, 연속 `>`/`<` → `OP_MOVE`, 괄호 짝 검증.
  - **Pass 2 (루프 패턴 최적화)**:
    - `[-]` / `[+]` → `OP_CLEAR` (셀 즉시 0 초기화)
    - 단순 선형 곱셈/복사 루프 (`[- >++ <]` 등) → `OP_MUL` + `OP_CLEAR`
    - 일정 간격 스캔 루프 (`[>]`, `[<]`, `[>>]` 등) → `OP_SCAN`
  - **Pass 3 (O(1) 점프 링크)**: 모든 `[` / `]` 쌍의 목적지 IR 인덱스를 `OP_JZ` / `OP_JNZ`에 직접 바인딩.
  - IR 버퍼 초과 시 자동으로 `Classic` 모드로 안전 폴백.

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

### 7.2 동적 `.pak` DLL (`PAK1`)
- `apps/dynpak.ld`로 링크하고 `tools/build_img.py patch-pak`으로 40 B `PakBinHeader`(`magic="PAK1"`, `load_addr`, `image_size`, `bss_size`, `init_off`)를 패치합니다.
- `reg->load_disk(dev_id, lba, max_secs)` 호출 시:
  1. 이미 같은 이름의 팩이 등록되어 있으면 기존 API 포인터 즉시 반환.
  2. 목표 주소가 `0x00058000..0x00067FFF` 범위 내인지 및 기존 동적 팩과 주소 범위가 겹치지 않는지 검증.
  3. 디스크에서 바이너리 적재 후 `.bss` 영역 0 초기화.
  4. `pak_init(reg)` 진입점 호출 → 반환된 API 테이블을 레지스트리에 등록(`PAK_FLAG_DYNAMIC`).
- `reg->unload(name)` 또는 `PAKS UNLOAD <name>` / `PAKS CLEAR`로 레지스트리 해제 및 풀 메모리 제로화.

### 7.3 외부 32비트 애플리케이션 (`bf64app1`)
- 섹터 0에 `Bf64AppHeader`(오프셋 `+3`에 `"bf64app1"`, `load_addr=0x00068000`, `entry_off`, `code_sectors`, `bss_size`, `title[32]`, 선택적 `extra_pak_lba/secs`)를 기록합니다.
- `RUN X:` 실행 시 커널이 섹터 0 시그니처를 자동 판별:
  - `"bf64app1"` → `0x00068000`에 적재 후 `app_main(reg, dev_id)` 호출, 종료 시 BF64 쉘로 안전 복귀.
  - `"bf64exec"` (16비트 레거시) → `rm16_tramp.S`를 통해 16비트 리얼 모드로 복귀해 `0000:7C00` 체인로드.

---

## 8. 3단계 전원 종료 및 재부팅

- **재부팅 (`sys_reboot`)**: 8042 PS/2 키보드 컨트롤러 리셋(`0x64 ← 0xFE`) → PCI Reset(`0xCF9 ← 0x06`) → 트리플 폴트 폴백.
- **전원 종료 (`sys_shutdown`)**:
  1. **Tier 1 (ACPI S5)**: RSDP(EBDA / `0xE0000..0xFFFFF`) → RSDT → FADT → DSDT `\_S5_` AML 파싱 후 `PM1a_CNT_BLK`에 `SLP_TYP | SLP_EN` 기록.
  2. **Tier 2 (가상화 포트)**: QEMU (`0x604`), Bochs/구형 QEMU (`0xB004`), VirtualBox (`0x4004`), Cloud Hypervisor (`0x600`) 순차 시도.
  3. **Tier 3 (레거시 BIOS APM 1.2)**: `rm16_tramp.S` (`mode=1`)로 16비트 리얼 모드 복귀 후 `INT 15h AX=5307h` APM Power-Off 실행.

---

## 9. 빌드 시스템 및 검증 기준

- **빌드 도구**: GNU `gcc -m32 -ffreestanding -Os -Wall -Wextra` (`bf_vm.c`/`ata.c`는 `-O2`), `as --32`, `ld -m elf_i386`, `ar`, `objcopy`, Python 3 (`sources/tools/build_img.py`).
- **빌드 명령**: `cd sources && make clean && make`
- **산출물 및 제약 검증**:
  - `stage2.bin` == `512 B` (초과 시 어셈블 오류)
  - `kernel.bin` ≤ `65,024 B` (현재 `57,348 B`, 여유 `7,676 B`)
  - `__bss_end` < `0x00058000` (현재 `0x0004E540`, 여유 ~38.7 KB)
  - `bf64_pm32.img` == `1,474,560 B` (1.44 MB OS 설치 플로피)
  - `apps/bf64_edit.img` == `1,474,560 B` (1.44 MB 32비트 텍스트 에디터 + `editstat.pak` LBA 64 번들)
