# Changelog

BF64 Operating System v2 시리즈의 주요 변경 이력을 기록합니다.

---

## [v2.2] - 2026-12-20 (Build 2026.00024)

### Added (신규 기능)
- **버전 및 빌드 번호 체계 (`sources/bf64.h`, `sources/linker.ld`, `sources/tui.c`)**
  - 단일 출처 매크로(`BF64_VER_MAJOR`, `BF64_VER_MINOR`, `BF64_BUILD_YEAR`, `BF64_BUILD_SEQ`, `BF64_VERSION="v2.2"`, `BF64_BUILD_STR="2026.00024"`) 도입 및 `kernel.bin` 첫 섹터(`.rodata.bf64_ver`)에 `BFVR` 버전 스탬프 내장.
  - `SETTINGS`에 **`[3] System Info`** 메뉴를 추가하여 OS 버전·빌드 번호·아키텍처·RAM·엔진·테마를 통합 표시하고, 나머지 부팅 배너/`VER`/`SYSINFO`/TUI 헤더에서는 빌드 번호를 제거해 깔끔하게 정리.
- **파일 소유권(`SYSTEM`/`USER`) 및 확장자 분리 저장 (`sources/bf64fs.c`)**
  - `SYSTEM` 파일에 대한 `SAVE`/`RENAME`/`DEL`/`LOAD`/`RUN` 접근을 `?ACCESS DENIED (SYSTEM FILE)`로 통일 차단.
  - BFFS 64 B 엔트리에 확장자 제외 파일명(`+0x10`, 24 B)과 확장자(`+0x28`, 8 B)를 분리 저장 (`DIR` 출력 예: `"BF64" SYS`, `"HELLO" BF`, `"HELLO" BFC`, `"README"`).
- **현재 작업 드라이브 & 직접 파일 실행 (`sources/kernel.c`, `sources/bf64fs.c`)**
  - 쉘 프롬프트에 현재 작업 드라이브 표시(`C:\> `), `X:` 또는 `CD X:`로 드라이브 전환, `DIR .` 지원.
  - `SAVE`/`LOAD`/`DEL`/`RENAME`/`RUN`에서 드라이브 생략 시 현재 작업 드라이브 자동 사용.
  - `RUN`과 드라이브 없이 파일명만 입력(`HELLO.BF` 또는 `HELLO`)해도 현재 드라이브의 `.BF` 파일을 바로 실행.
- **`RENAME` 명령어 (`sources/bf64fs.c`, `sources/kernel.c`)**
  - `RENAME [X:]OLD [X:]NEW` 지원, 데이터 클러스터 복사 없이 BFFS 디렉터리 엔트리 파일명/확장자만 인플레이스 수정.
- **`RUN [X:]FILE.EXT` 및 `.BFC` 3-Pass IR 캐시 (`sources/bf64fs.c`, `sources/bf_vm.c`, `sources/tui.c`)**
  - `RUN`은 입력한 파일명(확장자 포함)이 디스크에 완전히 일치할 때만 실행하며, 없으면 `?FILE NOT FOUND ERROR` 반환 (존재하는 파일의 확장자 없음→`?EXTENSION REQUIRED`, `.BF` 외→`?UNSUPPORTED FILE TYPE`).
  - `.BFC` 캐시는 별도 옵션 없이 **`Optimize` 모드 ON 시 자동 활성화 / `Classic` 모드 시 자동 비활성화**.
  - `HELLO.BF` → `HELLO.BFC`(`USER` 소유, `BFC1` 헤더 + FNV-1a 체크섬 + 3-Pass IR 덤프) 캐시 로드/덮어쓰기 지원(캐시 저장 실패 시에도 정상 실행).
- **Setup 기존 OS 버전 감지 및 조건부 업그레이드 (`sources/bf64fs.c`, `sources/tui.c`)**
  - 설치된 `BF64.SYS` 또는 레거시 시스템 영역에서 `BFVR` 스탬프를 직접 읽어 `Upgrade` / `Repair` / 상위 버전 시 업그레이드 비활성 처리.

### Fixed (버그 수정 및 안정화)
- **VirtualBox 트리플 폴트 방지 (`sources/Makefile`, `sources/bf64fs.c`)**
  - `Build 2026.00018`에서 임시 도입했던 `-fomit-frame-pointer` / `--gc-sections` 빌드 옵션을 제거하고, BFFS/BFC 2-part 클러스터 I/O(`bffs_write_file_2part`, `bffs_read_file_2part`)를 공용화하여 안전 옵션에서도 64 KB 한도 이내로 유지.
- **`DIR` 출력 시 VGA 빨간 블록/깜빡임 및 프롬프트 드라이브 깨짐 수정 (`sources/vga.c`, `sources/kernel.c`)**
  - `.data` 선두(`0x1f8a0..0x1f8a1`)에 인접 배치되어 있던 `g_cur_drive`와 `s_attr`를 `.bss`로 분리하고, 쉘 출력 시 VGA 속성을 `g_shell_mode`에서 직접 계산(`shell_cur_attr()`)하도록 변경하여 `DIR` 중 빨간 블록 출력 현상 근본 차단.

---

## [v2.1] - 2026-12-20

### Added (신규 기능)
- **BFFS v1 파일 시스템 (`sources/bf64fs.c`, `sources/bf64.h`)**
  - **4 KB 클러스터 (8 섹터)** 기반 32비트 연결리스트(Next-Cluster Table / FAT) 동적 할당 엔진 도입.
  - 파일명 최대 길이를 16자 → **24자**로 확장하고, 64 B 루트 디렉터리 엔트리(속성 플래그 `BFFS_ATTR_BF` / `BFFS_ATTR_SYS`) 도입.
  - **시스템 + 데이터 통합 디스크**: 단일 활성 `0xBF` 파티션에 보호된 시스템 파일 `BF64.SYS` (64 KB = 16 클러스터)와 사용자 프로그램이 공존.
  - BFFS 전용 Quick/Full 포맷 및 클러스터 체인 조각모음(`DEFRAG`) 구현.
- **듀얼 모드 HDD MBR (`sources/mbr.S`)**
  - 파티션 1 첫 섹터 매직(`"BFFS"`)을 자동 판별하여 통합 BFFS 볼륨에서는 `BF64.SYS`의 FAT 클러스터 체인을 따라 부팅하고, 기존 레거시 2-파티션 볼륨에서는 원시 Stage 2 + 커널을 부팅하도록 지원.
- **레거시 BF64FS 하위 호환 및 무손실 마이그레이션 (`sources/bf64fs.c`, `sources/tui.c`, `sources/kernel.c`)**
  - 기존 BF64FS v2 볼륨을 읽기 전용(`BF64FS[RO]`, `DIR`/`LOAD`)으로 자동 인식.
  - Setup 업그레이드 과정에서 레거시 볼륨을 통합 BFFS v1으로 변환할지(Y/N) 선택 가능.
  - 쉘 명령어 **`CONVERT [X:]`** 및 TUI 변환 유틸리티(`tui_launch_convert`) 추가.

### Changed (개선 및 변경)
- **빌드 최적화 (`sources/Makefile`)**: 기본 커널 컴파일 옵션을 `-Os`로 전환하고 성능 핵심 모듈(`bf_vm.c`, `ata.c`)에만 `-O2`를 유지하여 `kernel.bin` 크기를 58,596 B → **57,348 B** (여유 7,676 B)로 절감.
- **시스템 표시 및 버전 갱신**:
  - `BF64PakRegistry.os_version`을 `0x020100` (v2.1)으로 갱신 (`sources/pak/pak_abi.h`, `sources/pak/pakreg.pak`).
  - POST 메시지, 쉘 배너(`sources/vga.c`), `VER`/`SYSINFO` 출력(`sources/kernel.c`), 드라이브 요약 표시(`sources/pak/driveutil.pak`), 외부 텍스트 에디터(`sources/apps/bf64_edit.c`), Stage 2 헤더(`sources/stage2.S`)를 v2.1 및 BFFS 기준으로 정리.
- **저장소 및 문서 정비**:
  - `sources/tool/build_img.py` → `sources/tools/build_img.py`로 경로 통일 (`Makefile` 기준).
  - `.gitignore` 추가 및 자동 생성되는 빌드 산출물(`mbr_data.c`, `rm16_data.c`, `bf64_edit.img`) 추적 해제.
  - `README.md`, `documents/ARCHITECTURE.md`, `documents/TECHNICAL_SPEC.md`, `documents/USER_MANUAL.md`를 v2.1 / BFFS v1 기준으로 동기화.

---

## [v2.0] - 2026-12-05

### Added (초기 릴리스)
- **32비트 플랫 보호 모드 커널 & 2-Phase POST**: 16비트 리얼 모드 점검(`stage2.S`) 후 32비트 보호 모드 전환(`entry.S`, `kernel.c`), `BootInfo` 전달 및 RAM 무결성 검사.
- **통합 스토리지 드라이버 (`A:`..`Z:`)**: 82077AA FDC(ISA DMA Ch2 핫플러그), IDE(ATA PIO), SATA(PCI AHCI MMIO + 16 KB DMA).
- **BF64FS v2 파일 시스템**: 16 KB 고정 슬롯, 16 KB 디렉터리 청크 캐시(`pak/dirscan.pak`), Quick/Full 포맷, 온라인 조각모음, `OSCFG` 영구 설정 저장, v1.3 하위 호환.
- **듀얼 Brainfuck VM (`sources/bf_vm.c`)**: Classic(1:1 인터프리터) 및 Optimize(3-Pass IR 최적화 엔진), 32 KB 원형 테이프.
- **C64 스타일 쉘 및 내장 TUI**: 줄 번호 에디터, 8단계 명령어 히스토리(`UP`/`DOWN`/`ESC`), `VER`/`SYSINFO`/`HELP`/`SETTINGS`/`FORMAT`/`DEFRAG`, 6페이지 Setup Tour 및 설치/업그레이드/제거 프로그램.
- **하이브리드 정적 + 동적 `.pak` 아키텍처 & 32비트 외부 앱 (`bf64app1`)**: 고정 레지스트리(`0x00000600`), 정적 내보내기 `.pak` 8종, 동적 DLL(`PAK1`) 로드/언로드(`PAKS`), 외부 32비트 텍스트 에디터(`apps/bf64_edit.c` + `apps/editstat.pak`).
- **호환성 및 전원 관리**: 32→16비트 트램펄린(`rm16_tramp.S`) 기반 `bf64exec` 체인로드 및 3단계 전원 종료(ACPI S5 → VM 포트 → BIOS APM 1.2).
