# BF64 Operating System v2.0

32비트 플랫 보호 모드(IA-32 Flat Protected Mode) 기반의 경량 독립형 운영체제입니다.  
64 KB 시스템 파티션 안에 네이티브 스토리지 드라이버, 독자 파일 시스템(BF64FS v2), 듀얼 Brainfuck VM, TUI 유틸리티, 하이브리드 `.pak` 모듈 런타임을 통합 구현했습니다.

---

## 주요 기능

- **32비트 커널 & 2-Phase POST**: 16비트 리얼 모드 점검 후 32비트 보호 모드로 전환 (`kernel.bin` 58.6 KB / 63.5 KB).
- **통합 스토리지 드라이버 (`A:`..`Z:`)**: 82077AA FDC 플로피 핫플러그, IDE(ATA PIO), SATA(PCI AHCI MMIO+DMA).
- **BF64FS v2 파일 시스템**: 16 KB 슬롯 기반 저장소, Quick/Full 포맷, 온라인 조각모음, `C:` 설정 영구 저장, v1.3 볼륨 하위 호환.
- **듀얼 Brainfuck VM & C64 스타일 쉘**: Classic(1:1) / Optimize(3-Pass IR) 엔진, 줄 번호 에디터, 8단계 명령어 히스토리(`UP`/`DOWN`/`ESC`), `VER`/`SYSINFO`/`HELP`/`SETTINGS`.
- **하이브리드 정적 + 동적 `.pak` & 32비트 앱 (`bf64app1`)**: 고정 레지스트리(`0x00000600`)를 통한 커널 API 공유, 디스크 동적 DLL(`PAK1`) 로드/언로드, 외부 32비트 TUI 텍스트 에디터(`apps/bf64_edit.img`) 포함.
- **호환성 및 전원 관리**: 16비트 `bf64exec` 체인로드 및 3단계 전원 종료(ACPI S5 → VM 포트 → BIOS APM 1.2).

---

## 빌드 및 실행

### 요구 도구
- `gcc` (32비트 멀티립 지원), GNU Binutils (`as`, `ld`, `ar`, `objcopy`), `python3`, `qemu-system-i386`

### 빌드
```bash
make clean && make
```
- `bf64_pm32.img` — 1.44 MB BF64 v2.0 OS 설치 플로피
- `apps/bf64_edit.img` — 1.44 MB 외부 32비트 텍스트 에디터 플로피 (`editstat.pak` 번들)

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
bf64_pm32/
├── boot.S, mbr.S, stage2.S, entry.S, rm16_tramp.S  # 부트로더 및 16/32비트 전환
├── kernel.c, vga.c, kbd.c, ata.c, fdc.c            # 커널, 쉘, 디바이스 드라이버
├── bf64fs.c, bf_vm.c, tui.c, bf64.h                # 파일 시스템, VM, TUI
├── pak/                                            # 정적 내보내기 .pak 8종 & 레지스트리 ABI
├── apps/                                           # 동적 DLL(editstat.pak) & 32비트 텍스트 에디터
├── tools/build_img.py                              # 이미지 조립 및 헤더 패치 도구
└── Makefile, linker.ld                             # 빌드 스크립트
```

---

## 문서

- [USER_MANUAL.md](USER_MANUAL.md) — 설치, 쉘 명령어, Brainfuck 튜토리얼, 텍스트 에디터 사용법
- [TECHNICAL_SPEC.md](TECHNICAL_SPEC.md) — 메모리 맵, 드라이버, BF64FS v2, VM, `.pak` ABI 기술 명세
- [ARCHITECTURE.md](ARCHITECTURE.md) — 하이브리드 `.pak` 아키텍처 요약
