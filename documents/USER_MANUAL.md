# BF64 v2.1 사용설명서 (User Manual)

**BF64 Operating System v2.1**에 오신 것을 환영합니다.  
이 설명서는 BF64 v2.1의 설치, BFFS v1 파일 시스템 및 레거시 볼륨 변환(`CONVERT`), 기본 쉘 사용법, 디스크 유틸리티, Brainfuck 프로그래밍, 동적 `.pak` 모듈 관리 및 외부 32비트 앱 실행 방법을 안내합니다.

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

## 2. 설치, 업그레이드 및 제거 (BF64 v2.1 Setup)

설치 플로피(`bf64_pm32.img`)로 부팅하면 하드웨어 자가 점검(POST) 후 **BF64 v2.1 Setup**이 자동 실행됩니다.

### 2.1 Setup Tour (6페이지 안내)
- `SPACE` / `RIGHT` / `ENTER`: 다음 페이지
- `BACKSPACE` / `LEFT`: 이전 페이지
- `S`: 안내를 건너뛰고 바로 설치 단계로 이동
- `ESC`: 설치 취소

### 2.2 설치 모드 선택
하드 디스크 0에 기존 BF64 설치가 없으면 **신규 설치(Clean Install)** 로 진행되며, 기존 설치가 감지되면 3가지 메뉴가 표시됩니다.

1. **`[1] Upgrade / Repair BF64 v2.1 (Keep Data)`**
   - 기존 시스템 커널을 v2.1로 교체하며 `C:` 드라이브의 저장 프로그램과 시스템 설정(`SETTINGS`)을 보존합니다.
   - 기존 볼륨이 레거시 **BF64FS**인 경우, 무손실로 **통합 BFFS v1**로 마이그레이션할지(Y/N) 선택할 수 있습니다.
2. **`[2] Clean Install (Erase Entire Hard Disk)`**
   - 디스크 전체를 단일 활성 `0xBF` 파티션의 **통합 BFFS v1** 볼륨(`BF64.SYS` + 데이터)으로 새로 포맷합니다.
   - **Quick Format**: 슈퍼블록, Next-Cluster Table, 디렉터리 영역만 초기화(빠름).
   - **Full Format**: 데이터 클러스터 전체를 0으로 완전 초기화.
3. **`[3] Uninstall BF64 OS (Remove from Disk)`**
   - 2단계 확인(Step 1 of 2 → Step 2 of 2)을 거쳐 MBR, 커널, 파일 시스템을 안전하게 제거합니다.

설치가 끝나면 설치 플로피를 꺼낸 뒤 아무 키나 눌러 재부팅하면 `C:` 드라이브에서 BF64 v2.1 쉘이 시작됩니다.

---

## 3. BF64 쉘 기본 사용법

부팅이 완료되면 배너와 함께 `READY.` 프롬프트가 나타납니다.

### 쉘 입력 단축키
| 키 | 동작 |
| :--- | :--- |
| `ENTER` | 명령어 또는 Brainfuck 코드 실행 |
| `BACKSPACE` | 이전 글자 삭제 |
| `UP` / `DOWN` | 최근 실행한 명령어 히스토리 탐색 (최대 8개 저장) |
| `ESC` | 현재 입력 중인 줄 전체 지우기 / 프로그램 실행·목록 출력 중단(`?BREAK`) |

### 명령어 전체 레퍼런스

#### A. 프로그램 편집 및 실행
| 명령어 | 설명 | 예시 |
| :--- | :--- | :--- |
| `<번호> <코드>` | 줄 번호(`0`..`65535`)로 프로그램 줄 추가 또는 수정 | `10 ++++++++[>++++<-]>.` |
| `<번호>` | 해당 줄 번호 삭제 | `10` |
| `LIST [N[-M]]` | 메모리의 프로그램 목록 출력 (`ESC`로 중단 가능) | `LIST`, `LIST 10-50` |
| `RUN` | 메모리에 작성된 Brainfuck 프로그램 실행 | `RUN` |
| `RUN X:` | 외부 드라이브 `X:`의 32비트 앱(`bf64app1`) 또는 16비트 앱(`bf64exec`) 실행 | `RUN A:` |
| `NEW` | 프로그램 RAM 초기화 | `NEW` |
| `CLS` | 쉘 화면 지우기 | `CLS` |
| *(직접 입력)* | 명령어 없이 Brainfuck 기호(`+-<>.,[]`)를 입력하면 즉시 실행 | `++++++++[>++++++++<-]>+.` |

#### B. 시스템 정보, 설정 및 전원
| 명령어 | 설명 |
| :--- | :--- |
| `VER` | BF64 OS 버전 및 파일 시스템 정보 출력 |
| `SYSINFO` (별칭: `MEM`) | 전체 RAM, Program RAM 사용량, VM 엔진, 쉘 테마, 로드된 모듈 개수 표시 |
| `HELP` | 2페이지 구성의 대화형 TUI 명령어 도움말 열기 |
| `SETTINGS` (별칭: `CONFIG`) | 시스템 설정 TUI 열기 (VM 엔진 / 쉘 테마 변경 및 `C:` 영구 저장) |
| `PAKS` | 로드된 모든 `[STATIC]` / `[DYNAMIC]` `.pak` 모듈 목록 확인 |
| `PAKS UNLOAD <이름>` | 특정 동적 `.pak` 모듈 언로드 및 메모리 해제 |
| `PAKS CLEAR` | 모든 동적 `.pak` 모듈 일괄 언로드 |
| `REBOOT` | 시스템 재시작 (미저장 프로그램이 있으면 확인 창 표시) |
| `SHUTDOWN` | 시스템 종료 (ACPI S5 → 가상머신 포트 → BIOS APM 순차 시도) |

#### C. 파일 및 디스크 관리 (`A:`/`B:` 플로피, `C:`..`Z:` HDD)
| 명령어 | 설명 | 예시 |
| :--- | :--- | :--- |
| `DIR` | 연결된 모든 드라이브(`A:`..`Z:`) 용량·파일 시스템(BFFS/BF64FS)·앱 여부 표시 | `DIR` |
| `DIR X:` | 특정 드라이브 `X:`에 저장된 프로그램 목록 출력 | `DIR C:` |
| `SAVE "X:이름"` | 현재 Program RAM을 `X:` 드라이브(BFFS, 최대 24자 파일명)에 저장 | `SAVE "C:HELLO_WORLD"` |
| `LOAD "X:이름"` | 저장된 프로그램을 RAM으로 불러오기 (`"A:*"`=첫 파일, `"A:$"`=디렉터리, 레거시 BF64FS 읽기 지원) | `LOAD "C:HELLO_WORLD"` |
| `DEL "X:이름"` | 저장된 프로그램 삭제 (별칭: `SCRATCH`, `BF64.SYS` 보호됨) | `DEL "C:HELLO_WORLD"` |
| `FORMAT [X:]` | BFFS v1 디스크 포맷 유틸리티 실행 (`C:` 시스템 볼륨 및 `bf64app` 디스크는 보호됨) | `FORMAT`, `FORMAT B:` |
| `DEFRAG [X:]` | BFFS v1 클러스터 체인 조각모음 유틸리티 실행 | `DEFRAG C:` |
| `CONVERT [X:]` | 레거시 BF64FS 볼륨을 무손실로 BFFS v1으로 마이그레이션 | `CONVERT`, `CONVERT D:` |

---

## 4. 내장 TUI 유틸리티 안내

- **System Settings (`SETTINGS`)**
  - `[1] Interpreter Engine`: **Classic** (기본 1:1 실행) vs **Optimize** (고속 3-Pass IR 엔진) 전환.
  - `[2] Shell Appearance`: **Classic BF64** (파란 배경 80×25) vs **Extended** (고대비 흑백 80×25) 전환.
  - 변경 즉시 `C:` 드라이브의 슈퍼블록에 저장되어 다음 부팅 때도 자동 적용됩니다.
- **Disk Format (`FORMAT`) / Defragmenter (`DEFRAG`) / Convert (`CONVERT`)**
  - 드라이브를 지정하지 않고 실행하면 연결된 모든 볼륨 목록이 나타나며, `R` 키로 새로 교체한 플로피나 디스크를 즉시 다시 스캔할 수 있습니다.

---

## 5. Brainfuck 프로그래밍 빠른 튜토리얼

### 명령어 8종 요약
- `>` / `<`: 데이터 포인터를 오른쪽/왼쪽으로 이동 (32 KB 원형 테이프)
- `+` / `-`: 현재 셀 값 +1 / -1 (8비트, `0`..`255` 순환)
- `.` / `,`: 현재 셀의 ASCII 문자 출력 / 키보드 1문자 입력 (`Enter`=LF, `ESC`=중단)
- `[` / `]`: 현재 셀이 0이 아닌 동안 루프 반복

### 예제: "HI" 출력 프로그램 작성·저장·실행
```text
NEW
10 ++++++++[>+++++++++<-]>.
20 +.<
LIST
SAVE "C:HI"
RUN
```
실행 결과로 `HI`가 출력되며, 나중에 재부팅한 뒤에도 `LOAD "C:HI"` 후 `RUN`으로 다시 실행할 수 있습니다. 반복문이 많은 무거운 프로그램은 `SETTINGS`에서 **Optimize** 엔진으로 전환하면 훨씬 빠르게 실행됩니다.

---

## 6. 외부 32비트 앱 실행 — BF64 v2.1 Text Editor

BF64 v2.1에는 하이브리드 `.pak` 아키텍처를 활용한 외부 32비트 텍스트 에디터 플로피(`sources/apps/bf64_edit.img`)가 함께 제공됩니다.

### 실행 방법
1. `A:` 드라이브에 `apps/bf64_edit.img`를 삽입합니다.
2. 쉘에서 아래 명령어를 입력합니다.
   ```text
   RUN A:
   ```
3. 확인 화면에서 `Y`를 누르면 커널의 정적 팩(`tui.pak`, `vga.pak`, `kbd.pak`, `memstr.pak`, `fs.pak`)과 디스크의 동적 DLL(`editstat.pak`)을 자동 바인딩하여 텍스트 에디터가 실행됩니다.

### 텍스트 에디터 단축키
| 키 | 동작 |
| :--- | :--- |
| `UP` / `DOWN` / `LEFT` / `RIGHT` | 커서 상하좌우 이동 (최대 160줄 × 75열) |
| `HOME` / `END` | 현재 줄의 맨 앞 / 맨 끝으로 이동 |
| `PGUP` / `PGDN` | 페이지 단위 스크롤 |
| `ENTER` / `BACKSPACE` / `DEL` / `TAB` | 줄 나누기, 앞/뒤 글자 삭제, 4칸 들여쓰기 |
| `Ctrl+K` | 현재 줄 전체 삭제 |
| `F1` (또는 `Ctrl+T`) | **문서 통계 보기** (동적 DLL `editstat.pak`이 줄·단어·문자·Brainfuck 연산자 수 계산) |
| `F2` (또는 `Ctrl+N`) | 새 문서 (편집 버퍼 비우기) |
| `F3` | 현재 로드된 정적/동적 `.pak` 모듈 목록 확인 |
| `ESC` (또는 `Ctrl+Q`) | 편집기를 종료하고 BF64 v2.1 쉘로 안전하게 복귀 |

> 에디터 종료 후 쉘에서 `PAKS`를 입력하면 동적으로 로드된 `editstat.pak`을 확인할 수 있으며, 메모리를 비우고 싶으면 `PAKS UNLOAD editstat.pak` 또는 `PAKS CLEAR`를 실행하면 됩니다.

---

## 7. 자주 묻는 질문 및 문제 해결

- **`?SYNTAX ERROR`**: 명령어 철자나 인자 형식이 잘못되었습니다. `HELP`로 정확한 문법을 확인하세요 (예: `SAVE "C:TEST"`처럼 큰따옴표 필수).
- **`?DISK ERROR` 또는 드라이브가 보이지 않음**: 플로피를 방금 교체했다면 `DIR`을 실행하거나 TUI 목록에서 `R` 키를 눌러 장치를 재스캔하세요.
- **레거시 BF64FS 볼륨에 저장할 수 없음**: v2.1에서 기존 BF64FS 볼륨은 읽기 전용입니다. `CONVERT X:` 명령으로 무손실 BFFS v1 변환 후 `SAVE`/`DEL`을 사용하세요.
- **`Access Denied: System volume (C:) is write-protected`**: `C:` 드라이브는 실수로 OS가 삭제되는 것을 막기 위해 쉘 `FORMAT`에서 보호됩니다. 재설치나 포맷은 설치 플로피(`bf64_pm32.img`)로 부팅해 Setup에서 진행하세요.
- **무한 루프에 빠진 Brainfuck 프로그램 중단**: 실행 중 언제든 `ESC` 키를 누르면 `?BREAK`와 함께 즉시 쉘로 복귀합니다.
