# AVOCET GUI 마일스톤

이 문서는 AVOCET GUI의 단계별 목표, 완료 기준, 버전 계획을 관리합니다. 프로젝트 개요와 API 규약은 [README](../README.md)에 있습니다.

## 버전 정책

- **`v0.1.0`에서 공개 API를 동결합니다.** M1에서 공개 API 전체를 `pub extern fn` 선언과 구조체·열거형 정의로 확정합니다.
- `v0.1.1`부터 `v0.1.7`까지의 릴리스는 각 마일스톤의 구현 작업을 포함합니다. 공개 시그니처는 바꾸지 않습니다.
- **`v1.0.0`은 남은 `extern` 선언이 0개인 첫 릴리스입니다.**
- 공개 시그니처는 `avocet doc` 출력을 `api/gui.api`에 저장해 관리합니다. CI는 현재 출력과 이 파일을 비교해 기존 선언이 바뀌거나 삭제되면 실패합니다.
- 동결 이후 허용하는 변경은 새 함수와 새 타입 추가, 기본값이 있는 구조체 필드 추가, 확장 가능 열거형(`event.Event`, `event.Key`, `gui.error.ErrorKind`)의 변형 추가뿐입니다. 이런 추가도 `docs/rfcs/`의 RFC 승인을 거칩니다.
- 마일스톤은 순서대로 진행하며, 날짜 대신 완료 기준으로 종료를 판단합니다.

## 전체 일정

| 마일스톤 | 버전 | 목표 | 핵심 완료 기준 |
| :--- | :--- | :--- | :--- |
| [M0](#m0-프로젝트-기반-v001) | `v0.0.1` | 저장소·도구·CI 기반 | Windows·Linux CI에서 `avocet check`, `avocet test`, API 스냅숏 비교 통과 |
| [M1](#m1-공개-api-설계와-동결-v010) | `v0.1.0` | 공개 API 전체 설계와 동결 | 모든 모듈 선언 완료, 설계 검토 통과, `api/gui.api` 확정 |
| [M2](#m2-창과-이벤트-v011) | `v0.1.1` | 창과 이벤트 | 두 OS에서 창 열기, 입력 이벤트 수신, CPU 경로로 단색 화면 표시 |
| [M3](#m3-2d-그래픽과-텍스트-v012) | `v0.1.2` | 2D 그래픽과 텍스트 | `gfx.Scene`의 모든 명령과 한글 텍스트를 CPU 경로로 그리고 기준 이미지와 일치 |
| [M4](#m4-선언형-ui-핵심-v013) | `v0.1.3` | 선언형 UI 핵심 | README 예제 실행, 기본 위젯·배치·테마·`gui.testing` 동작 |
| [M5](#m5-입력-완성-v014) | `v0.1.4` | 입력 완성 | 한글 IME, 클립보드, 드래그 앤 드롭, 키보드 포커스 이동 |
| [M6](#m6-gpu-렌더링과-성능-v015) | `v0.1.5` | GPU 렌더링과 성능 | Direct3D 11·Vulkan 경로, [성능 목표](#성능-목표) 달성 |
| [M7](#m7-고급-위젯과-애니메이션-v016) | `v0.1.6` | 고급 위젯과 애니메이션 | 가상화 목록·표, 탐색·오버레이 위젯, 전환 애니메이션 |
| [M8](#m8-접근성-다중-창-os-통합-v017) | `v0.1.7` | 접근성, 다중 창, OS 통합 | UIA·AT-SPI 노출, 보조 창, OS 대화상자, 모니터별 DPI |
| [M9](#m9-안정화와-10-v100) | `v1.0.0` | 안정화 | 남은 `extern` 0개, 문서·예제·벤치마크 완료 |

## Avocet 선행 조건

M1 설계 중 `avocet 0.1.0`(Windows 11, 2026-12-14)으로 API 사용 패턴을 검증했습니다. 다음 항목은 Avocet 언어·컴파일러 쪽의 지원이 필요합니다. "차단 대상"의 마일스톤은 해당 항목이 해결되어야 완료할 수 있습니다.

| ID | 필요한 지원 | 현재 동작 | 우회 방법 | 차단 대상 |
| :--- | :--- | :--- | :--- | :--- |
| P1 | 기대 타입으로부터 제네릭 인자 추론 | `let n: ui.Node<Msg> = ui.text("x")`, `return ui.column([...])`가 `E4001 expected 'Node<Msg>', found 'Node<M>'` | 호출마다 `<Msg>`를 명시 (README의 표기 규칙) | 없음 |
| P2 | 열거형·구조체 인자를 받는 함수 값의 간접 호출 | `fn apply(s: i64, m: Msg, f: fn(i64, Msg) -> i64) -> i64 { return f(s, m) }`이 `indirect closure calls are not yet supported in Cranelift JIT`로 빌드 실패. `fn(i64) -> i64`, `fn(i64, i64) -> i64`는 동작 | 없음 | M4 (`gui.run`, 값 변환 이벤트) |
| P3 | 제네릭 구조체 필드에 저장한 함수 값 호출 | `App<S, M> { update: update }`의 필드를 호출하면 `E4017 unresolved cross-module call 'value.__closure$...'` | 없음 | M4 (`gui.App`) |
| P4 | 다른 모듈 제네릭 함수의 기본 인자 | `ui.button<Msg>("+", Msg.Inc)`처럼 앞선 인자가 `M`을 받는 함수의 기본 인자 `props`를 생략하면 `E4003`. 같은 모듈 호출과 `ui.text<Msg>("x")`는 동작 | props를 명시적으로 전달 | M4 (README 예제) |
| P5 | 구조체 필드 기본값으로 리스트 리터럴 | `children: [Node<M>] = []`이 JIT에서 `unsupported expression in contract clause: ListLit([])` | 리스트는 위치 인자로 받고 props 필드 기본값에 쓰지 않음 | 없음 (M1 설계에 반영) |
| P6 | 매니페스트에서 네이티브 라이브러리 링크 지정 | `-l`, `-L` CLI 플래그로만 지정 가능 | 빌드 스크립트에서 플래그 전달 | M2 (의존 패키지로 사용할 때) |
| P7 | C FFI의 리스트 전달, 값으로 전달하는 구조체, 보관되는 콜백 | 명세상 미지원 | C 계층이 스칼라 인자 함수와 이벤트 큐를 제공 | 없음 (README 아키텍처에 반영) |

P1·P4·P5는 우회 방법이 공개 API를 바꾸지 않습니다. Avocet이 지원을 추가하면 사용자 코드에서 `<Msg>`나 props 인자를 생략할 수 있게 될 뿐입니다.

## 마일스톤 상세

### M0: 프로젝트 기반 (`v0.0.1`)

| 과제 | 대상 경로 | 완료 기준 |
| :--- | :--- | :--- |
| 패키지 매니페스트 정리: 패키지 이름 `gui`, `entry = "src/lib.avo"`, `exports` 목록 | `Avocet.toml` | 다른 패키지에서 `use gui.ui`로 가져오는 로컬 의존성 테스트 통과 |
| 템플릿 `src/main.avo`를 라이브러리 진입 모듈 `src/lib.avo`로 교체 | `src/` | `avocet check` 통과 |
| API 스냅숏 도구: `avocet doc` 출력에서 공개 시그니처를 정렬해 `api/gui.api`로 저장·비교 | `tools/`, `api/` | 선언 변경·삭제 시 실패, 추가 시 통과를 확인하는 테스트 |
| API 타입 검사 도구: `extern fn`을 즉시 중단하는 임시 본문으로 바꾼 사본을 만들어 예제 코드를 `avocet check`로 검사. 사본은 `target/`에만 생성하고 배포하지 않음 | `tools/` | README 예제를 검사해 P4 외의 오류가 없음 |
| CI: Windows·Linux에서 `avocet fmt --check`, `avocet check`, `avocet test`, API 스냅숏 비교 | CI 설정 | 두 OS에서 통과 |
| 기여 규칙: API 변경 RFC 양식 | `docs/rfcs/` | RFC 템플릿과 인덱스 |

### M1: 공개 API 설계와 동결

README의 [모듈 구성](../README.md#모듈-구성)에 있는 모든 모듈의 공개 API를 선언합니다. 함수는 `pub extern fn`, 구조체와 열거형은 완전한 정의로 작성합니다.

| 과제 | 대상 경로 | 완료 기준 |
| :--- | :--- | :--- |
| 값 타입 설계와 구현: 계산만 하는 함수는 바로 구현 | `geom.avo`, `color.avo`, `layout.avo` | 인라인 `test`로 모든 공개 함수 검증 |
| 저수준 계층 선언: 창, 모니터, 커서, 이벤트, 그리기 명령, 글꼴, 이미지, 클립보드 | `window.avo`, `event.avo`, `gfx.avo`, `text.avo`, `image.avo`, `clipboard.avo` | 모든 이벤트 변형과 그리기 명령을 정의. `avocet check` 통과 |
| 선언형 계층 선언: `Node<M>`, 위젯 함수와 props 구조체, `Cmd<M>`, 테마 토큰, 애니메이션 | `ui.avo`, `cmd.avo`, `style.avo`, `anim.avo`, `dialog.avo` | README 위젯 목록 전체를 선언. 모든 props가 공통 필드를 같은 이름으로 가짐 |
| 앱 진입점과 오류 | `lib.avo` | `App<S, M>`와 `run` 정의, 공통 오류는 `gui.error`에 정의 |
| 테스트 하네스 선언 | `testing.avo` | 마운트, 입력 흉내, `key`로 찾기, 렌더링, 기준 이미지 비교 함수 선언 |
| 문서 주석: 모든 공개 선언에 한 줄 설명, 단위, 오류 조건 | `src/` | `avocet doc` 출력에 설명이 없는 공개 선언 0개 |
| 사용 예 검증: 카운터, 할 일 목록, 설정 화면, 파일 뷰어, 대시보드, 그림판, 게임 루프(저수준) 7종을 API 타입 검사 도구로 검사 | `examples/design/` | 7종 모두 P1~P5 외의 오류 없이 타입 검사 통과 |
| AI 사용성 검토: `api/gui.api`와 README만 제공하고 AI 에이전트에 위 7종과 다른 과제 10개를 작성하게 함 | `docs/reports/` | 타입 검사 1회 통과율과 오류 유형을 기록. 반복되는 오류가 API 이름·형태 때문이면 동결 전에 수정 |
| 설계 검토와 동결 | `api/gui.api` | 검토 기록 작성, 스냅숏 커밋, `v0.1.0` 태그 |

### M2: 창과 이벤트

| 과제 | 대상 경로 | 완료 기준 |
| :--- | :--- | :--- |
| C 계층 골격과 CMake 빌드, Avocet 링크 방법 확정 (P6 해결 전에는 빌드 스크립트 사용) | `native/`, `tools/` | 두 OS에서 한 명령으로 C 계층과 예제를 빌드 |
| Windows 창: Win32 창 생성, 메시지 펌프, 이벤트 큐, DPI 인식(Per-Monitor V2) | `native/win32/` | 창 열기·크기 변경·닫기, 마우스·키보드·휠 이벤트 수신 |
| Linux 창: Wayland(xdg-shell, xdg-decoration, fractional-scale), X11 대체 경로 | `native/wayland/`, `native/x11/` | Wayland와 X11 세션 각각에서 위와 같은 기준 통과 |
| `gui.window`, `gui.event` 구현 | `window.avo`, `event.avo` | 저수준 이벤트 루프 예제가 두 OS에서 같은 이벤트 순서를 출력 |
| 화면 표시 경로: CPU 프레임 버퍼를 창에 표시 (Win32 DIB, Wayland `wl_shm`, X11 `XPutImage`) | `native/` | 단색 화면과 크기 변경 후 다시 그리기 |

`node tools/build-m2.mjs --smoke`는 같은 Avocet 예제로 열기, 초기 프레임, 크기 변경과 재그리기, 닫기를 검사합니다. `--run`은 포인터, 키, 스크롤 및 닫기 요청을 콘솔에 표시합니다. 입력과 포커스의 발생 시점은 OS가 결정하며, 예제는 창 수명 주기의 공통 순서를 검사합니다.

- Wayland는 `xdg-shell`을 사용합니다. `xdg-decoration`이 있으면 서버 장식을 요청합니다. 장식 협상이 없거나 컴포지터가 클라이언트 장식을 선택하면 클라이언트 영역만 표시합니다. `fractional-scale`과 `viewporter`가 함께 있으면 분수 배율을 적용하고, 그 외에는 출력의 정수 배율을 사용합니다. 데스크톱 위치와 프로그래밍 방식의 최소화 복원은 `Unsupported`를 반환합니다.
- X11의 전체화면과 최소화에는 해당 창 관리자 기능이 필요합니다. X11의 M2 배율은 1입니다. 모니터 열거와 모니터 간 DPI 검증은 M8, 커서 모양과 IME는 M5 범위입니다.
- M2의 `gfx.present`는 CPU에서 단색 사각형을 합성합니다. 다른 명령은 `Unsupported`를 반환하며 M3에서 구현합니다.

### M3: 2D 그래픽과 텍스트

| 과제 | 대상 경로 | 완료 기준 |
| :--- | :--- | :--- |
| `gfx.Scene` 구현: 사각형, 둥근 사각형, 경로, 선, 그라디언트, 그림자, 클립, 변환, 레이어 | `gfx.avo` | 모든 그리기 명령의 인라인 테스트 |
| CPU 래스터라이저: Blend2D 기반 안티앨리어싱 경로 채우기와 선, 그라디언트, 가우시안 흐림 | `native/render/` | 기준 이미지와 픽셀 비교(허용 오차 명시) 통과 |
| 텍스트: 글꼴 로딩·대체 글꼴, HarfBuzz 셰이핑, 글리프 캐시, 줄바꿈, 양방향 텍스트 | `text.avo`, `native/` | 한글·영문·이모지 혼합 문단이 두 OS에서 기준 이미지와 일치 |
| 이미지 디코딩: PNG, JPEG, SVG | `image.avo`, `native/` | 테스트 이미지 디코딩과 크기·픽셀 검증 |
| 외부 라이브러리 결정: CPU 래스터라이저와 디코더를 Apache-2.0 호환 라이브러리로 선택 | `docs/rfcs/`, `THIRD_PARTY_NOTICES.md` | 결정 RFC와 라이선스 목록 |

### M4: 선언형 UI 핵심

선행 조건 P2, P3, P4가 해결되어야 완료할 수 있습니다.

| 과제 | 대상 경로 | 완료 기준 |
| :--- | :--- | :--- |
| 앱 실행 루프: `gui.run`, 메시지 처리, `Cmd` 실행, 변경이 없으면 다시 그리지 않음 | `lib.avo`, `cmd.avo` | README 예제가 두 OS에서 동작 |
| 트리 비교: `key`와 위치 기반 비교, 바뀐 하위 트리만 레이아웃·그리기 | `ui.avo` | 노드 1,000개 중 1개 변경 시 해당 경로만 다시 계산함을 테스트로 확인 |
| 레이아웃 엔진: row, column, stack, grid, wrap, scroll | `ui.avo`, `layout.avo` | 배치 결과 좌표의 인라인 테스트 |
| 기본 위젯: 기본·입력·상태 표시·배치 그룹 ([위젯 목록](../README.md#모듈-구성)) | `ui.avo` | 위젯마다 `gui.testing` 테스트 |
| 테마: 밝게·어둡게·OS 설정 따르기, 디자인 토큰 | `style.avo` | OS 테마 변경 시 화면 갱신 |
| `gui.testing` 구현: 창 없이 마운트·입력·렌더링 | `testing.avo` | CI(화면 없는 Linux)에서 UI 테스트 실행 |
| `cmd.perform`: 작업 스레드 실행과 결과 메시지 전달 | `cmd.avo` | 긴 작업 중에도 UI가 입력에 응답 |

### M5: 입력 완성

| 과제 | 대상 경로 | 완료 기준 |
| :--- | :--- | :--- |
| IME: Windows IMM32(이후 TSF), Wayland `text-input-v3`, X11 XIM | `native/`, `event.avo`, `ui.avo` | 두 OS에서 한글 조합 중 글자가 입력란에 표시되고 확정 후 커서 위치가 맞음 |
| 텍스트 편집: 선택, 커서 이동, 실행 취소, 단어 단위 이동 | `ui.avo` | `text_input`, `text_area` 편집 테스트 |
| 클립보드: 텍스트와 이미지 | `clipboard.avo`, `native/` | 다른 앱과 복사·붙여넣기 |
| 드래그 앤 드롭: 파일 드롭, 앱 내부 끌기 | `ui.avo`, `native/` | 파일 탐색기에서 파일을 끌어 경로 수신 |
| 키보드 포커스 이동과 단축키(`keymap`) | `ui.avo` | Tab·Shift+Tab 순서, 포커스 표시, 단축키 테스트 |
| 커서 모양, 터치·펜, 트랙패드 제스처(확대·회전) | `window.avo`, `event.avo` | 지원 장치에서 이벤트 수신. 장치가 없는 조합은 미검증으로 기록 |

### M6: GPU 렌더링과 성능

| 과제 | 대상 경로 | 완료 기준 |
| :--- | :--- | :--- |
| Direct3D 11 렌더러 (WARP 대체) | `native/render/d3d11/` | CPU 경로 기준 이미지와 허용 오차 내 일치 |
| Vulkan 1.1 렌더러 (사용 불가 시 CPU 경로) | `native/render/vulkan/` | 같은 기준 |
| 변경 영역만 다시 그리기, 그리기 명령 일괄 처리, 레이아웃·텍스트 캐시 | `ui.avo`, `gfx.avo`, `native/render/` | [성능 목표](#성능-목표) 측정 보고서 |
| 렌더러 선택: 환경 변수 `AVOCET_GUI_RENDERER`에 `cpu` 또는 `gpu`를 지정해 강제 | `native/` | 두 값 모두 동작 |

### M7: 고급 위젯과 애니메이션

| 과제 | 대상 경로 | 완료 기준 |
| :--- | :--- | :--- |
| 가상화 `list`, `table`(정렬, 열 크기 조절, 고정 머리글, 행 선택, 스크롤바 썸 드래그·트랙 클릭) | `ui.avo`, `lib.avo` | 10만 행에서 [성능 목표](#성능-목표) 충족 |
| 탐색과 오버레이: `tabs`, `split`, `tree`, `menu_bar`, `context_menu`, `popover`, `tooltip`, `dialog`, `toast` (오버레이 포인터 우선순위·캡처 해제 포함) | `ui.avo`, `lib.avo` | 위젯마다 `gui.testing` 및 좌표 기반 포인터 테스트 |
| 애니메이션: 속성 전환, 이징, 스프링, `animate`, 프레임 대기 타임아웃(`next_frame_timeout`) | `anim.avo`, `ui.avo`, `lib.avo` | 프레임 시간 기준 결정적 테스트 |
| `canvas`: 위젯 트리 안에 `gfx.Scene` 삽입과 포인터 이벤트 | `ui.avo`, `lib.avo` | 그림판 예제 |

### M8: 접근성, 다중 창, OS 통합

| 과제 | 대상 경로 | 완료 기준 |
| :--- | :--- | :--- |
| 접근성 트리: 역할, 이름, 상태, 포커스 | `ui.avo` | 모든 위젯이 역할과 이름을 가짐 |
| Windows UI Automation, Linux AT-SPI2 노출 | `native/` | NVDA(Windows), Orca(Linux)로 README 예제 조작 |
| 보조 창(`ui.window`), 모달 창 | `ui.avo`, `window.avo` | 창 열기·닫기 메시지와 창별 DPI |
| OS 대화상자: 파일 열기·저장, 메시지 상자 | `dialog.avo`, `cmd.avo`, `native/` | 두 OS에서 결과가 메시지로 전달 (Linux는 XDG Desktop Portal) |
| 모니터별 DPI 변경, 모니터 이동 | `window.avo` | 배율이 다른 두 모니터 사이 이동 시 선명도 유지. 장비가 없으면 미검증으로 기록 |

### M9: 안정화 (완료, `0.0.1` 유지)

상세 검증 및 측정 결과는 [M9 안정화 보고서](reports/m9-stabilization.md)를 참고합니다.

| 과제 | 대상 경로 | 완료 기준 |
| :--- | :--- | :--- |
| 남은 `extern` 선언 구현 | `src/` | `pub extern fn` 0개 (달성) |
| 예제와 튜토리얼 | `examples/`, `docs/tutorial.md` | M1의 7종 예제 실제 `gui` 검증 및 `examples/m9` 실행 검증 (달성) |
| 성능·메모리 회귀 벤치마크를 CI에 추가 | `tools/run-benchmarks.mjs`, `.github/workflows/ci.yml` | [성능 목표](#성능-목표) 회귀 시 실패 (달성) |
| API 스냅숏 비교 | `api/gui.api` | 기존 선언 변경 0건 (1189개 기준선 일치) |

## 성능 목표

Release 빌드, GPU 렌더러 기준이며 M6에서 측정 환경과 함께 기록합니다.

| 항목 | 목표 |
| :--- | :--- |
| 시작 시간 (실행부터 첫 프레임 표시까지, README 예제) | 200 ms 이하 |
| 입력이 없을 때 CPU 사용 | 다시 그리기 0회 (애니메이션·타이머가 없을 때) |
| 노드 1,000개 화면에서 노드 하나 변경 시 프레임 CPU 시간 | 2 ms 이하 |
| 10만 행 가상화 `table` 스크롤 | 모니터 주사율 유지 (60 Hz와 120 Hz에서 프레임 누락 1% 미만) |
| README 예제 메모리 사용 (RSS) | 60 MB 이하 |

## 결정 대기 항목

| 항목 | 선택지 | 결정 시점 |
| :--- | :--- | :--- |
| CPU 래스터라이저·이미지 디코더 | 자체 구현, Apache-2.0 호환 라이브러리 | M3 |
| Windows IME | IMM32 먼저, TSF 먼저 | M5 |
| Linux GPU 대체 경로 | CPU 경로만 (확정 — 플랫폼 독립 렌더러 인터페이스 유지) | M6 |

## 위험 요소

| 위험 | 영향 | 대응 |
| :--- | :--- | :--- |
| Avocet 선행 조건 P2·P3 해결 지연 | M4 이후 전체 지연 | M2·M3는 선행 조건과 무관하게 진행. 재현 코드를 Avocet 저장소 이슈로 등록 |
| M1 이후 설계 결함 발견 | API 동결 원칙 훼손 | M1의 예제 7종과 AI 사용성 검토로 동결 전에 사용 형태를 검증. 동결 후에는 RFC로 새 함수를 추가하고 기존 함수 유지 |
| Wayland 컴포지터별 프로토콜 지원 차이 | 일부 기능 미동작 | 필수 프로토콜과 선택 프로토콜을 구분하고, 선택 프로토콜이 없을 때 동작을 문서화 |
| OS별 텍스트 렌더링 차이 | 기준 이미지 불일치 | 기준 이미지를 OS별로 관리하고 레이아웃 좌표는 공통 기준으로 비교 |
