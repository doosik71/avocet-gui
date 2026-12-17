# M2 수동 검증 예제 (`v0.1.1` 창과 이벤트)

[마일스톤 M2](../../docs/milestone.md#m2-창과-이벤트-v011)의 완료 기준을 사람이 직접 실행해 확인할 수 있도록 기능별로 분리한 예제 패키지입니다.

## 구성

| 예제 | 검증 대상 | 주요 확인 내용 |
| :--- | :--- | :--- |
| [`solid_resize`](solid_resize/src/main.avo) | CPU 프레임 버퍼 렌더링·리사이즈·DPI | 단색 배경 채우기, 크기 변경 및 DPI 배율 변경 후 잔상 없이 재그리기, 알파 블렌딩·논리 좌표 경계 일치 |
| [`event_logger`](event_logger/src/main.avo) | 창·입력 이벤트와 이벤트 순서 | `Opened`·`Resized`·`Moved`·`Focused`/`Unfocused`·`ScaleChanged`·`RedrawRequested`·`Pointer`·`Scroll`·`Key`·`CloseRequested`·`Closed` 순번 로그 출력, 포인터 위치 시각화 |
| [`window_controls`](window_controls/src/main.avo) | `gui.window` 창 제어 API와 오류 처리 | `set_title`, `set_size`, `set_position`(Wayland `Unsupported` 포함), `set_fullscreen`, `set_minimized`, `set_visible`, `is_focused`, `scale_factor`, `close` 및 닫힘 후 `WindowClosed` 오류 |

## 실행 방법

먼저 저장소 루트에서 현재 OS에 맞는 C 네이티브 라이브러리를 빌드합니다.

Windows:

```sh
cmake -S native -B native/build/windows
cmake --build native/build/windows
```

Linux:

```sh
cmake -S native -B native/build/linux
cmake --build native/build/linux
```

그다음 저장소 루트에서 원하는 예제를 실행합니다. 각 예제의 `Avocet.toml`은 로컬 `gui` 패키지에 의존하며, 루트 `Avocet.toml`의 `[native]` 설정을 자동으로 상속합니다.

```sh
avocet run examples/m2/solid_resize
avocet run examples/m2/event_logger
avocet run examples/m2/window_controls
```

## 사람 확인 체크리스트

### 1. `solid_resize` (단색 화면 표시 및 리사이즈)
- 창이 열리자마자 지정된 단색 배경과 모서리 사각형 4개·중앙 반투명 패널이 표시된다.
- `Space` 또는 좌클릭할 때마다 배경색이 5가지 단색으로 순환된다.
- `C` 또는 우클릭으로 순수 단색 모드와 경계 오버레이 모드를 전환할 수 있다.
- 창 가장자리를 드래그해 크기를 키우거나 줄여도 모서리 사각형이 네 꼭짓점에 맞춰 다시 그려지고 잔상·잘림이 없다.
- 최소 크기(`240×160`) 이하로 줄어들지 않는다.
- 배율이 다른 모니터로 이동할 때(`ScaleChanged`) 깨짐 없이 다시 그려진다.

### 2. `event_logger` (이벤트 수신 및 OS 간 순서 비교)
- 실행 직후 `window opened` → `window resized` → (`window focused`) → `window redraw_requested` 순으로 출력된다.
- 마우스를 창 안으로 들이고 움직이고 클릭하고 밖으로 뺄 때 `enter` → `move` → `down` → `up` → `leave` 이벤트와 논리 좌표·버튼·수식키가 출력되며, 창 안의 사각형이 커서 위치를 따라간다.
- 마우스 휠·트랙패드 스크롤 시 `scroll delta=(...)`가 출력된다.
- 키를 누르고 유지했다가 뗄 때 `key down` → `key repeat` → `key up` 및 `Shift`/`Ctrl`/`Alt`/`Super` 수식키가 출력된다. (`M`으로 `move` 로그 출력 토글)
- `Esc` 또는 닫기 버튼으로 종료할 때 `window close_requested`와 종료 후 `window closed`가 출력된다.
- Windows와 Linux(Wayland/X11)에서 동일한 조작을 했을 때 핵심 이벤트 순서가 일치한다.

### 3. `window_controls` (창 제어 API와 오류 처리)
- `T`: 창 제목이 `#1`, `#2`, ...로 갱신된다.
- `S`: 창 클라이언트 크기가 `480×320` → `720×480` → `560×360`으로 변경되고 화면이 다시 그려진다.
- `P`: Windows·X11에서는 창이 이동하고, Wayland에서는 오류로 종료되지 않고 `Unsupported`가 출력된다.
- `F`: 전체화면 진입/해제가 토글되며 배경색과 상단 바 색상이 전환된다.
- `M`: 창이 최소화되고, 작업 표시줄/독에서 복원하면 정상 동작을 이어간다.
- `H`: 창이 1.5초 동안 숨겨졌다가 자동으로 다시 표시된다.
- `I`: 현재 `is_focused`, `scale_factor`, 창 크기가 콘솔에 출력된다.
- `Esc` 또는 닫기 버튼으로 종료하면 `window.close -> Ok` 뒤에 닫힌 창 ID에 대한 `set_title` 호출이 `WindowClosed` 오류를 반환하는지 확인하고 정상 종료(exit 0)한다.
