# BF64 v2.2 사용설명서 (User Manual)

**BF64 Operating System v2.2**에 오신 것을 환영합니다.  
이 설명서는 BF64 v2.2의 설치·업그레이드/복구, BFFS v1 파일 시스템(소유권·확장자 분리·`RENAME`), 현재 작업 드라이브(`C:\> `) 및 직접 실행, `.BFC` 3-Pass IR 캐시, `SETTINGS` → `System Info`, 동적 `.pak` 모듈 및 외부 32비트 앱 실행 방법을 안내합니다.

---

## 1. 시스템 요구사항 및 빠른 시작 (QEMU 기준)

### 권장 사양
- **CPU**: x86 32비트 호환 프로세서 (i386 이상)
- **메모리**: 1 MB 이상 RAM
- **디스플레이 / 입력**: VGA 호환 텍스트 어댑터(80×25), PS/2 키보드
- **저장장치**: 1.44 MB 플로피 드라이브(`A:`/`B:`) 및 IDE 또는 SATA(AHCI) 하드 디스크(`C:`..`Z:`)

### QEMU에서 바로 체험하기

1. **하드 디스크 이미지 생성 및 설치 플로피로 부팅** (`sources/` 디렉터리에서 빌드 후)
   ```bash
   qemu-img create -f raw hdd.img 16M
   qemu-system-i386 -fda bf64_pm32.img -hda hdd.img -boot a
   ```
2. 설치가 완료되면 **하드 디스크로 부팅** (외부 텍스트 에디터 플로피를 `A:`에 삽입):
   ```bash
   qemu-system-i386 -hda hdd.img -fda apps/bf64_edit.img -boot c
   ```
   > **팁**: QEMU 모니터(`Ctrl+Alt+2`)에서 `change floppy0 <이미지.img>` 명령으로 실행 중에도 플로피 디스크를 교체(핫플러그)할 수 있습니다.

---

## 2. 설치, 업그레이드, 복구 및 제거 (BF64 v2.2 Setup)

설치 플로피(`bf64_pm32.img`)로 부팅하면 하드웨어 자가 점검(POST) 후 **BF64 v2.2 Setup**이 자동 실행됩니다.

### 2.1 Setup Tour (6페이지 안내)
- `SPACE` / `RIGHT` / `ENTER`: 다음 페이지
- `BACKSPACE` / `LEFT`: 이전 페이지
- `S`: 안내를 건너뛰고 바로 설치 단계로 이동
- `ESC`: 설치 취소

### 2.2 기존 OS 버전 감지 및 설치 모드 선택
하드 디스크 0에 기존 BF64 설치가 감지되면 커널(`BF64.SYS` 또는 레거시 시스템 영역)의 `BFVR` 버전 스탬프를 직접 읽어 조건부 메뉴를 표시합니다.

1. **`[1] Upgrade` 또는 `[1] Repair` (Keep Data)**
   - 기존 버전 < 설치 이미지 버전(또는 레거시): **`Upgrade`** 표시 (`C:` 데이터·설정 유지, 레거시 BF64FS는 통합 BFFS 마이그레이션 선택 가능)
   - 기존 버전 == 설치 이미지 버전: **`Repair`** 표시 (`BF64.SYS`만 복구)
   - 기존 버전 > 설치 이미지 버전: 업그레이드 비활성 (`Clean Install` / `Uninstall`만 허용)
2. **`[2] Clean Install (Unified BFFS, Erase Disk)`**
   - 디스크 전체를 단일 활성 `0xBF` 파티션의 **통합 BFFS v1** 볼륨(`BF64.SYS` + 데이터)으로 새로 포맷합니다(Quick / Full 선택).
3. **`[3] Uninstall BF64 OS (Remove from Disk)`**
   - 2단계 확인을 거쳐 MBR, 커널, 파일 시스템을 안전하게 제거합니다.

설치가 끝나면 설치 플로피를 꺼낸 뒤 `ENTER`로 재부팅하면 `C:` 드라이브에서 BF64 v2.2 쉘이 시작됩니다.

---

## 3. BF64 쉘 기본 사용법

부팅이 완료되면 배너와 함께 현재 작업 드라이브 프롬프트(`C:\> `)가 나타납니다.

### 쉘 입력 단축키
| 키 | 동작 |
| :--- | :--- |
| `ENTER` | 명령어, 파일 또는 Brainfuck 코드 실행 |
| `BACKSPACE` | 이전 글자 삭제 |
| `UP` / `DOWN` | 최근 실행한 명령어 히스토리 탐색 (최대 8개 저장) |
| `ESC` | 현재 입력 중인 줄 전체 지우기 / 프로그램 실행·목록 출력 중단(`BREAK`) |

### 명령어 전체 레퍼런스

#### A. 프로그램 편집 및 실행
| 명령어 | 설명 | 예시 |
| :--- | :--- | :--- |
| `<번호> <코드>` | 줄 번호(`0`..`65535`)로 프로그램 줄 추가 또는 수정 | `10 ++++++++[>++++<-]>.` |
| `<번호>` | 해당 줄 번호 삭제 | `10` |
| `LIST [N[-M]]` | 메모리의 프로그램 목록 출력 (`ESC`로 중단 가능) | `LIST`, `LIST 10-50` |
| `RUN` | 메모리에 작성된 Brainfuck 프로그램 실행 | `RUN` |
| `RUN X:` | 외부 드라이브 `X:`의 32비트 앱(`bf64app1`) 또는 16비트 앱(`bf64exec`) 실행 | `RUN A:` |
| `RUN [X:]FILE.BF` | 디스크의 `.BF` 파일 실행 (**입력 이름 완전 일치 필수**, 없으면 `?FILE NOT FOUND ERROR`) | `RUN HELLO.BF`, `RUN C:HELLO.BF` |
| `<FILE[.BF]>` | `RUN`·드라이브 없이 현재 작업 드라이브의 `.BF` 파일 바로 실행 (확장자 생략 시 `.BF` 자동 탐색) | `HELLO.BF`, `HELLO` |
| `NEW` / `CLS` | 프로그램 RAM 초기화 / 쉘 화면 지우기 | `NEW`, `CLS` |
| *(직접 입력)* | 명령어/파일이 아닌 Brainfuck 기호(`+-<>.,[]`)를 입력하면 즉시 실행 | `++++++++[>++++++++<-]>+.` |

#### B. 시스템 정보, 설정 및 전원
| 명령어 | 설명 |
| :--- | :--- |
| `VER` | BF64 OS 버전 및 파일 시스템 정보 출력 |
| `SYSINFO` (별칭: `MEM`) | 전체 RAM, Program RAM 사용량, VM 엔진, 쉘 테마, 로드된 모듈 개수 표시 |
| `HELP` | 2페이지 구성의 대화형 TUI 명령어 도움말 열기 |
| `SETTINGS` (별칭: `CONFIG`) | 시스템 설정 TUI 열기 (`[1] Interpreter Engine`, `[2] Shell Appearance`, **`[3] System Info`**) |
| `PAKS` / `PAKS UNLOAD <이름>` / `PAKS CLEAR` | `.pak` 모듈 목록 확인 및 동적 모듈 언로드 |
| `REBOOT` / `SHUTDOWN` | 시스템 재시작 / 3단계 전원 종료(ACPI S5 → VM 포트 → BIOS APM) |

#### C. 작업 드라이브 및 파일 관리 (`A:`/`B:` 플로피, `C:`..`Z:` HDD)
> 드라이브 문자(`X:`)를 생략하면 현재 작업 드라이브(기본 `C:`)가 자동 적용됩니다.

| 명령어 | 설명 | 예시 |
| :--- | :--- | :--- |
| `X:` 또는 `CD X:` | 현재 작업 드라이브 전환 (`CD` 단독 입력 시 현재 드라이브 출력) | `A:`, `CD C:` |
| `DIR` / `DIR .` / `DIR X:` | 전체 드라이브 요약 / 현재 드라이브 목록 / `X:` 드라이브 목록 출력 | `DIR`, `DIR .`, `DIR C:` |
| `SAVE [X:]이름[.확장자]` | 현재 Program RAM을 입력한 이름 그대로 저장 (확장자 제외 24자 + 확장자 8자) | `SAVE HELLO.BF`, `SAVE C:NOTE.TXT` |
| `LOAD [X:]이름[.확장자]` | 저장된 파일을 RAM으로 불러오기 (`*`=첫 파일, `$`=디렉터리) | `LOAD HELLO.BF`, `LOAD A:*` |
| `RENAME [X:]원본 [X:]새이름` | BFFS 사용자 파일의 이름/확장자를 데이터 복사 없이 인플레이스 변경 | `RENAME HELLO.BF HI.BF` |
| `DEL [X:]이름[.확장자]` | BFFS 사용자 파일 삭제 (별칭: `SCRATCH`, `.BFC` 캐시 삭제 가능) | `DEL HELLO.BFC` |
| `FORMAT [X:]` / `DEFRAG [X:]` / `CONVERT [X:]` | BFFS v1 포맷 / 클러스터 조각모음 / 레거시 BF64FS 무손실 변환 | `FORMAT B:`, `DEFRAG C:`, `CONVERT D:` |

> **소유권 보호**: `BF64.SYS` 등 `SYSTEM` 파일에 `SAVE`/`RENAME`/`DEL`/`LOAD`/`RUN`을 시도하면 `?ACCESS DENIED (SYSTEM FILE)`로 차단됩니다.

---

## 4. 내장 TUI 유틸리티 안내

- **System Settings (`SETTINGS`)**
  - `[1] Interpreter Engine`:
    - **Classic** (기본 1:1 실행, `.BFC` 캐시 비활성)
    - **Optimize** (3-Pass IR 최적화 엔진 + `.BFC` 자동 캐시 활성)
  - `[2] Shell Appearance`: **Classic BF64** (파란 배경 80×25) vs **Extended** (고대비 흑백 80×25)
  - `[3] System Info`: **OS 버전(`BF64 v2.2`)**, **빌드 번호(`2026.00024`)**, 아키텍처, 파일 시스템, RAM, 엔진, 테마를 한 화면에서 확인
  - 엔진·테마 변경 시 즉시 `C:` 슈퍼블록에 저장되어 재부팅 후에도 유지됩니다.
- **Disk Format (`FORMAT`) / Defragmenter (`DEFRAG`) / Convert (`CONVERT`)**
  - 드라이브를 지정하지 않고 실행하면 연결된 모든 볼륨 목록이 나타나며, `R` 키로 새로 교체한 플로피나 디스크를 즉시 다시 스캔할 수 있습니다.

---

## 5. Brainfuck 프로그래밍 & `.BFC` 캐시 빠른 튜토리얼

### 예제: "HI" 출력 프로그램 작성·저장·실행
```text
NEW
10 ++++++++[>+++++++++<-]>.
20 +.<
LIST
SAVE HELLO.BF
HELLO
```
- `HELLO.BF` 또는 `HELLO`만 입력해도 현재 드라이브(`C:`)에서 바로 실행되어 `HI`가 출력됩니다.
- `SETTINGS`에서 **Optimize** 모드를 켜두면 `HELLO.BF` 첫 실행 시 3-Pass IR이 `HELLO.BFC`(`USER` 소유)로 자동 캐싱되어 다음 실행부터 컴파일 없이 즉시 실행됩니다.

---

## 6. 외부 32비트 앱 실행 — BF64 v2.2 Text Editor

BF64 v2.2에는 하이브리드 `.pak` 아키텍처를 활용한 외부 32비트 텍스트 에디터 플로피(`sources/apps/bf64_edit.img`)가 함께 제공됩니다.

1. `A:` 드라이브에 `apps/bf64_edit.img`를 삽입합니다.
2. 쉘에서 `RUN A:`를 입력하고 확인 화면에서 `Y`를 누릅니다.
3. 단축키: 화살표/`HOME`/`END`/`PGUP`/`PGDN` 이동, `Ctrl+K` 줄 삭제, `F1`(`Ctrl+T`) 문서 통계(`editstat.pak`), `F2`(`Ctrl+N`) 새 문서, `F3` 모듈 목록, `ESC`(`Ctrl+Q`) 쉘 복귀.

---

## 7. 자주 묻는 질문 및 문제 해결

- **`?ACCESS DENIED (SYSTEM FILE)`**: `BF64.SYS` 등 OS 보호 파일은 쉘에서 수정·삭제·실행할 수 없습니다.
- **`?EXTENSION REQUIRED` / `?UNSUPPORTED FILE TYPE`**: 디스크 파일 실행(`RUN` / 직접 실행)은 `.BF` 확장자 파일만 지원합니다.
- **`?FILE NOT FOUND ERROR`**: `RUN` 명령은 입력한 파일명과 확장자가 완전히 일치해야 합니다(예: `HELLO.BF`를 실행할 때 `RUN HELLO` 대신 `RUN HELLO.BF` 또는 직접 실행 `HELLO` 사용).
- **레거시 BF64FS 볼륨에 저장할 수 없음**: 기존 BF64FS 볼륨은 읽기 전용입니다. `CONVERT X:` 명령으로 무손실 BFFS v1 변환 후 `SAVE`/`RENAME`/`DEL`을 사용하세요.
- **무한 루프 중단**: 실행 중 언제든 `ESC` 키를 누르면 `BREAK`와 함께 즉시 쉘로 복귀합니다.
