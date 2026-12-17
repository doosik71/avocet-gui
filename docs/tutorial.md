# Avocet GUI 튜토리얼

이 문서는 `avocet-gui`로 Windows 및 Linux(Wayland/X11) 네이티브 데스크톱 앱을 작성하고, 헤드리스 환경에서 테스트하며, 성능을 점검하는 방법을 안내합니다.

## 1. 프로젝트 준비와 네이티브 라이브러리 빌드

`avocet-gui`는 Avocet 패키지(`src/`)와 C/C++ 네이티브 라이브러리(`native/`)로 구성됩니다. 먼저 저장소 루트에서 네이티브 라이브러리를 빌드합니다.

```sh
# Linux
cmake -S native -B native/build/linux -DCMAKE_BUILD_TYPE=Release
cmake --build native/build/linux --config Release

# Windows (Visual Studio / MSVC)
cmake -S native -B native/build/windows -DCMAKE_BUILD_TYPE=Release
cmake --build native/build/windows --config Release
```

앱 패키지의 `Avocet.toml`에서 `gui`를 의존성으로 추가합니다.

```toml
[package]
name = "my_app"
version = "0.0.1"
edition = "2026"

[dependencies]
gui = { path = "../avocet-gui" }
```

## 2. 선언형 UI 아키텍처 (상태 → 뷰 → 메시지)

Avocet GUI는 단방향 데이터 흐름을 따릅니다.

1. **상태(`State`)**: 앱의 모든 데이터를 일반 값(구조체)으로 보관합니다.
2. **뷰(`view(state) -> ui.Node<Msg>`)**: 현재 상태로부터 선언형 위젯 트리를 생성합니다.
3. **갱신(`update(state, msg) -> (State, cmd.Cmd<Msg>)`)**: 사용자 입력이나 타이머(`cmd.after`), 비동기 작업(`cmd.perform`), OS 대화상자(`cmd.open_files` 등)에서 온 메시지를 받아 새 상태와 부수 효과(`Cmd`)를 반환합니다.

모든 위젯 생성 함수는 하나의 규칙을 따릅니다.

```avocet
ui.<위젯><Msg>(필수_인자..., ui.<위젯> { 선택_옵션... })
```

예를 들어 `examples/design/counter.avo`는 `gui.App`과 `gui.run`으로 카운터 앱을 정의합니다.

```avocet
let app = gui.App<Counter, Msg> {
    state: Counter {},
    update: update,
    view: view,
    window: window.WindowOptions { title: "Counter", width: 360.0, height: 240.0 },
}
gui.run(app)
```

> **Avocet 0.1.1 컴파일러 참고 (`E4017`)**: `avocet 0.1.1` 네이티브 코드 생성기는 현재 함수 값(`fn(...)`)과 `Option<Struct>`/`Option<str>` 필드가 같은 함수 본문에서 함께 쓰일 때 `E4017`을 보고합니다. 따라서 현재 컴파일러로 즉시 실행 바이너리를 빌드할 때는 `examples/m4`~`examples/m9`처럼 `gui.mount_view` / `gui.mount_multi_view` + `gui.handle_view_event` 패턴을 사용하세요. `gui.run`, `gui.testing.mount`, 콜백형 위젯(`ui.checkbox`, `ui.switch`, `ui.slider`, `ui.text_input` 등)은 `src/`에 모두 구현되어 있어 컴파일러가 해당 제약을 해제하면 코드 수정 없이 그대로 네이티브 빌드됩니다.

## 3. 7가지 핵심 예제 가이드

M1에서 정의한 7개 설계 예제는 [`examples/design/`](../examples/design/)에 있으며, 실제 실행 가능한 통합 검증 스위트는 [`examples/m9/`](../examples/m9/)에 있습니다.

| 예제 | 파일 | 다루는 핵심 기능 |
| :--- | :--- | :--- |
| 카운터 | [`counter.avo`](../examples/design/counter.avo) | `ui.column`, `ui.row`, `ui.text`, `ui.button`, 상태 갱신 |
| 할 일 목록 | [`todo.avo`](../examples/design/todo.avo) | `ui.text_input` / `ui.editor_field`, `ui.list` / `ui.virtual_list` |
| 설정 화면 | [`settings.avo`](../examples/design/settings.avo) | `ui.switch`, `ui.slider`, `ui.select`, `cmd.set_theme_mode`, `ui.animate` |
| 파일 뷰어 | [`file_viewer.avo`](../examples/design/file_viewer.avo) | `ui.split`, `ui.scroll`, `ui.drop_target` / `ui.drop_zone`, `ui.keymap`, `cmd.open_files` |
| 대시보드 표 | [`dashboard.avo`](../examples/design/dashboard.avo) | `ui.table` / `ui.virtual_table` (고정 헤더, 정렬, 10만 행 가상화 스크롤) |
| 그림판 | [`paint.avo`](../examples/design/paint.avo) | `ui.canvas` / `ui.canvas_view`, 로컬 포인터 이벤트와 `gfx.Scene` 드로잉 |
| 저수준 게임 루프 | [`game_loop.avo`](../examples/design/game_loop.avo) | `window.open`, `event.wait`, `gfx.scene`, `gfx.present` 직접 제어 |

직접 실행해 보려면 저장소 루트에서 다음 명령을 실행합니다.

```sh
# 7개 설계 예제의 전체 타입 검사 및 네이티브 빌드 검증
node tools/check-design.mjs

# M9 통합 예제 (대화형 창)
avocet run examples/m9

# M8 다중 창·모달·접근성·OS 대화상자 예제
avocet run examples/m8
```

## 4. 창 없는 헤드리스 테스트 (`gui.testing`)

`gui.testing`을 사용하면 OS 창을 열지 않고도 레이아웃 좌표, 포커스, 클릭, 키 입력, 타이머(`cmd.after`), 접근성 트리, CPU 오프스크린 스냅숏을 결정적으로 검증할 수 있습니다.

```avocet
let mut rt = gui.mount_view<Msg>(view(state), geom.Size { w: 720.0, h: 480.0 }, style.ThemeMode.Light)?
let msgs = testing.click_view<Msg>(rt, "counter-inc")?
let img = testing.render_view<Msg>(rt)?
assert testing.snapshot_view<Msg>(rt, img)?
```

스모크 테스트 실행:

```sh
avocet run examples/m9 -- --smoke
```

## 5. 렌더러 선택 및 성능·접근성 확인

- **렌더러 선택**: 환경 변수 `AVOCET_GUI_RENDERER`를 `gpu` 또는 `cpu`로 설정할 수 있습니다. 미지정 시 GPU(Windows D3D11, Linux Vulkan 1.1)를 우선 사용하고 불가 시 Blend2D CPU 렌더러로 자동 전환합니다.
- **성능·메모리 회귀 검사**:

```sh
node tools/run-benchmarks.mjs
```

- **접근성 트리 확인**: 모든 위젯은 `ui.a11y_tree`로 역할·이름·값·상태를 노출하며 Windows에서는 UI Automation(UIA), Linux에서는 AT-SPI2(D-Bus)로 동기화됩니다.
