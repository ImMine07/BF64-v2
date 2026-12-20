# BF64 Operating System v2.1

32비트 플랫 보호 모드(IA-32 Flat Protected Mode) 기반의 경량 독립형 운영체제입니다.  
64 KB 시스템 영역 안에 네이티브 스토리지 드라이버, **BFFS v1 파일 시스템**, 듀얼 Brainfuck VM, TUI 유틸리티, 하이브리드 `.pak` 모듈 런타임을 통합 구현했습니다.

---

## 주요 기능

- **32비트 커널 & 2-Phase POST**: 16비트 리얼 모드 점검 후 32비트 보호 모드로 전환 (`kernel.bin` 56.0 KB / 63.5 KB).
- **통합 스토리지 드라이버 (`A:`..`Z:`)**: 82077AA FDC 플로피 핫플러그, IDE(ATA PIO), SATA(PCI AHCI MMIO+DMA).
- **BFFS v1 파일 시스템 (v2.1 신규)**: **4 KB 클러스터**, **24자 파일명**, **연결리스트(Next-Cluster Table) 할당**, **시스템+데이터 통합 디스크(단일 활성 `0xBF` 파티션 & `BF64.SYS`)**, Quick/Full 포맷, 클러스터 체인 조각모음.
- **레거시 BF64FS 호환 & 마이그레이션**: 기존 BF64FS 디스크는 읽기 전용(`DIR`/`LOAD`) 지원 및 Setup 업그레이드(Y/N 선택) / 쉘 `CONVERT [X:]`로 무손실 BFFS 마이그레이션 지원.
- **듀얼 Brainfuck VM & C64 스타일 쉘**: Classic(1:1) / Optimize(3-Pass IR) 엔진, 줄 번호 에디터, 8단계 명령어 히스토리(`UP`/`DOWN`/`ESC`), `VER`/`SYSINFO`/`HELP`/`SETTINGS`/`CONVERT`.
- **하이브리드 정적 + 동적 `.pak` & 32비트 앱 (`bf64app1`)**: 고정 레지스트리(`0x00000600`)를 통한 커널 API 공유, 디스크 동적 DLL(`PAK1`) 로드/언로드, 외부 32비트 TUI 텍스트 에디터(`sources/apps/bf64_edit.img`) 포함.
- **호환성 및 전원 관리**: 16비트 `bf64exec` 체인로드 및 3단계 전원 종료(ACPI S5 → VM 포트 → BIOS APM 1.2).

---

## 빌드 및 실행

### 요구 도구
- `gcc` (32비트 멀티립 지원), GNU Binutils (`as`, `ld`, `ar`, `objcopy`), `python3`, `qemu-system-i386`

### 빌드
```bash
cd sources
make clean && make
```
- `sources/bf64_pm32.img` — 1.44 MB BF64 v2.1 OS 설치 플로피
- `sources/apps/bf64_edit.img` — 1.44 MB 외부 32비트 텍스트 에디터 플로피 (`editstat.pak` 번들)

### QEMU 실행
```bash
# 1. 가상 하드 디스크 생성 및 설치 플로피 부팅
qemu-img create -f raw hdd.img 16M
qemu-system-i386 -fda bf64_pm32.img -hda hdd.img -boot a

# 2. 설치 완료 후 HDD 부팅 (A:에 텍스트 에디터 플로피 삽입 -> 쉘에서 RUN A:)
qemu-system-i386 -hda hdd.img -fda apps/bf64_edit.img -boot c
```

---

## 프로젝트 구조

```text
BF64-v2/
├── documents/                                           # 사용자 매뉴얼, 기술 명세서, 아키텍처 문서
│   ├── USER_MANUAL.md
│   ├── TECHNICAL_SPEC.md
│   └── ARCHITECTURE.md
├── sources/
│   ├── boot.S, mbr.S, stage2.S, entry.S, rm16_tramp.S   # 부트로더(듀얼 모드 MBR) 및 16/32비트 전환
│   ├── kernel.c, vga.c, kbd.c, ata.c, fdc.c             # 커널, 쉘, 디바이스 드라이버
│   ├── bf64fs.c, bf_vm.c, tui.c, bf64.h                 # BFFS v1 / 레거시 BF64FS, VM, TUI
│   ├── pak/                                             # 정적 내보내기 .pak 8종 & 레지스트리 ABI
│   ├── apps/                                            # 동적 DLL(editstat.pak) & 32비트 텍스트 에디터
│   ├── tools/build_img.py                               # 이미지 조립 및 헤더 패치 도구
│   └── Makefile, linker.ld                              # 빌드 스크립트
├── LICENSE
├── CHANGELOG.md
└── README.md
```

---

## 문서

- [CHANGELOG.md](CHANGELOG.md) — 버전별 주요 변경 이력 (v2.0 ~ v2.1)
- [documents/USER_MANUAL.md](documents/USER_MANUAL.md) — 설치, 업그레이드/변환(`CONVERT`), 쉘 명령어, Brainfuck 튜토리얼, 텍스트 에디터 사용법
- [documents/TECHNICAL_SPEC.md](documents/TECHNICAL_SPEC.md) — 메모리 맵, 드라이버, BFFS v1 / 레거시 BF64FS, VM, `.pak` ABI 기술 명세
- [documents/ARCHITECTURE.md](documents/ARCHITECTURE.md) — 하이브리드 `.pak` 아키텍처 요약
