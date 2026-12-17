# AVOCET GUI

[Avocet](https://github.com/doosik71/avocet) 언어(`.avo`)로 작성하는 Windows·Linux용 네이티브 GUI 라이브러리입니다.

> **상태: M9 안정화 (`0.0.1`).** Win32·Wayland·X11 창, GPU(D3D11/Vulkan 1.1)·CPU(Blend2D) 렌더링, 선언형 위젯, IME, 가상화 목록·표, 접근성(UIA/AT-SPI2), 다중 창·모달, OS 대화상자와 헤드리스 테스트를 제공합니다. [튜토리얼](docs/tutorial.md) · [개발 마일스톤](docs/milestone.md) · [M9 안정화 보고서](docs/reports/m9-stabilization.md)

## 목표

- **다중 OS**: 같은 소스로 Windows와 Linux(Wayland, X11)에서 빌드하고 같은 결과를 얻습니다.
- **간결하고 체계적인 API**: 사람과 AI 에이전트가 문서 없이도 호출 형태를 예측할 수 있도록 하나의 규칙으로 API를 구성합니다.
- **빠른 실행**: GPU 렌더링, 변경된 부분만 다시 계산·그리기, 화면에 보이는 항목만 만드는 가상화 목록을 기본으로 합니다.
- **최신 GUI 기능**: HiDPI, 다크 모드와 테마, 애니메이션, 벡터 그래픽, 리치 텍스트, 한글 IME, 접근성, 다중 창, 클립보드, 드래그 앤 드롭을 지원합니다.
- **안정된 API**: 버전이 바뀌어도 공개 API의 시그니처는 바뀌지 않습니다. [API 안정성 정책](#api-안정성-정책)을 참고하세요.

## 예제

`gui.event.run`은 `Handler`를 구현한 상태를 받아 이벤트를 전달합니다. 이 예제는 창 크기가 바뀌면 새 크기를 저장하고 `RedrawRequested`에서 창 전체를 채웁니다.

<!-- avocet:typecheck -->
```avocet
use gui.color
use gui.error
use gui.event
use gui.geom
use gui.gfx
use gui.window

struct Demo {
    id: window.WindowId
    size: geom.Size
}

impl event.Handler for Demo {
    fn handle(self, current: event.Event) -> Result<event.RunControl<Demo>, error.GuiError> {
        match current {
            event.Event.Window(event.WindowEvent.Resized { window: _, size: size }) => {
                return Ok(event.RunControl.Continue(Demo { id: self.id, size: size }))
            }
            event.Event.Window(event.WindowEvent.RedrawRequested(_)) => {
                let mut scene = gfx.scene()
                let bounds = geom.Rect { w: self.size.w, h: self.size.h }
                gfx.fill_rect(scene, bounds, gfx.Paint.Solid(color.hex(0x2468A0)))
                gfx.present(self.id, scene)?
            }
            event.Event.Window(event.WindowEvent.CloseRequested(_)) => {
                return Ok(event.RunControl.Exit(self))
            }
            _ => {}
        }
        return Ok(event.RunControl.Continue(self))
    }
}

fn run_demo() -> Result<(), error.GuiError> {
    let options = window.WindowOptions { title: "Avocet GUI", width: 640.0, height: 400.0 }
    let id = window.open(options)?
    let result = event.run<Demo>(Demo { id: id, size: geom.Size { w: options.width, h: options.height } })
    let closed = window.close(id)
    result?
    return closed
}

pub fn main() -> i32 {
    match run_demo() {
        Ok(_) => { return 0 }
        Err(e) => {
            std.io.eprintln("gui error: {e.message}")
            return 1
        }
    }
}
```

`Continue`는 다음 이벤트에서 사용할 상태를 넘기고, `Exit`는 이벤트 루프를 끝냅니다. [RFC 0001](docs/rfcs/0001-event-run.md)

[네이티브 라이브러리를 빌드한 뒤](examples/m2/README.md#실행-방법) 저장소 루트에서 같은 API를 사용하는 `solid_resize`를 실행할 수 있습니다.

```sh
avocet run examples/m2/solid_resize
```

선언형 뷰와 메시지 처리는 [실행 가능한 M4 카운터 예제](examples/m4/README.md)에서, IME·편집·클립보드·드래그 앤 드롭·포커스 이동은 [M5 입력 예제](examples/m5/README.md)에서, GPU 렌더링과 성능 벤치마크는 [M6 GPU 예제](examples/m6/README.md)와 [M6 성능 보고서](docs/reports/m6-performance.md)에서, 가상화 목록·표·탐색/오버레이 위젯·애니메이션·그림판 캔버스는 [M7 고급 위젯 예제](examples/m7/README.md)에서, 접근성 트리·다중 창·모달 창·OS 대화상자·모니터별 DPI는 [M8 통합 예제](examples/m8/README.md)에서, M1 7종 워크플로우 통합 검증과 10만 행 가상화 표 벤치마크는 [M9 안정화 예제](examples/m9/README.md)와 [튜토리얼](docs/tutorial.md)에서 확인할 수 있습니다. `gui.run`의 사용 형태는 [카운터 설계 예제](examples/design/counter.avo)에 있습니다.

## 설계 원칙

1. **상태는 값, 화면은 상태의 함수.** 전역 위젯 객체, 부모 포인터, 콜백 등록이 없습니다. 참조를 저장할 수 없고 순환이 없는 Avocet 메모리 모델과 그대로 맞습니다.
2. **한 가지 호출 형태.** 모든 위젯은 `ui.<위젯><M>(필수 인자..., props = <위젯> {})` 형태입니다. 필수 인자는 1~3개의 위치 인자이고, 선택 항목은 기본값이 있는 props 구조체 필드입니다.
3. **두 단계 API.** 대부분의 앱은 선언형 `gui.ui` 계층만 씁니다. 게임, 시각화, 자체 이벤트 루프가 필요한 경우에는 `gui.window`·`gui.event`·`gui.gfx` 저수준 계층을 직접 사용합니다. 두 계층은 같은 `gfx.Scene` 그리기 모델을 공유합니다.
4. **예외 없는 오류 처리.** 실패할 수 있는 함수는 `Result<T, gui.error.GuiError>`를, 없을 수 있는 값은 `T?`를 반환합니다.
5. **검증 가능한 UI.** `gui.testing`으로 창 없이 렌더링하고 입력을 흉내 내며, `key`로 노드를 찾아 결과를 검사합니다. AI 에이전트가 `avocet test`만으로 UI 변경을 검증할 수 있습니다.

## API 규약

| 항목 | 규칙 | 예 |
| :--- | :--- | :--- |
| 이름 | 함수는 `snake_case`, 타입은 `PascalCase`. 위젯 생성 함수는 명사, 동작은 동사, 질의는 `is_`·`has_` | `ui.button`, `window.set_title`, `window.is_focused` |
| 위젯 props | 위젯과 같은 이름의 구조체. 모든 필드에 기본값이 있음 | `ui.button<Msg>("OK", Msg.Ok, ui.Button { variant: ui.Variant.Primary })` |
| 메시지 타입 | `ui`·`cmd` 생성 함수에는 메시지 타입 인자를 명시. `cmd.perform`에는 작업 결과 타입도 명시 | `ui.text<Msg>("Hi")`, `cmd.empty<Msg>()` |
| 값 변환 이벤트 | 입력값을 메시지로 바꾸는 함수를 받음 | `ui.slider<Msg>(state.volume, \|v\| Msg.Volume(v))` |
| 공통 props 필드 | 모든 위젯 props에 같은 이름으로 존재 | `key`, `width`, `height`, `padding`, `margin`, `enabled`, `visible`, `tooltip`, `label` |
| 단위 | 좌표·크기는 논리 픽셀 `f32`, 시간은 `std.time.Duration`, 각도는 라디안, 색은 sRGB | `geom.Rect { x: 0.0, y: 0.0, w: 100.0, h: 40.0 }` |
| 오류 | `gui.error.GuiError { kind: gui.error.ErrorKind, message: str }` | `Err(e) => e.kind` |
| 스레드 | `gui.run`과 창·그리기 함수는 메인 스레드에서 호출. `cmd.perform<M, T>`는 작업의 반환 타입 `T`를 받아 결과를 GUI 스레드에서 메시지로 변환 | `cmd.perform<Msg, str>(\|\| load(path), \|r\| Msg.Loaded(r))` |
| 확장 가능 열거형 | `event.Event`, `event.Key`, `gui.error.ErrorKind`는 이후 버전에 변형이 추가될 수 있으므로 `match`에 `_` 갈래를 둠 | `_ => {}` |

메시지 타입 인자를 항상 적는 규칙은 현재 Avocet 컴파일러가 기대 타입으로부터 제네릭 인자를 추론하지 못하기 때문입니다. 추론이 지원된 뒤에도 이 표기는 그대로 유효합니다. [선행 조건](docs/milestone.md#avocet-선행-조건)

Avocet은 문장을 줄바꿈으로 구분하고, 선택 값은 `Some(value)`와 `none`으로 표현합니다. Avocet 0.1.0에서 구조체 리터럴을 인자로 받은 호출 결과를 `match`할 때는 결과를 먼저 변수에 담습니다. 애니메이션은 전환을 `ui.animate`의 위치 인자로 받습니다. 드롭 대상과 단축키는 `ui.drop_target`과 `ui.keymap`에 자식 노드를 먼저 넘깁니다. [설정 화면 예제](examples/design/settings.avo) · [파일 뷰어 예제](examples/design/file_viewer.avo) · [저수준 게임 루프](examples/design/game_loop.avo)

## 모듈 구성

| 모듈 | 역할 | 주요 선언 |
| :--- | :--- | :--- |
| `gui` | 앱 실행 진입점 | `App<S, M>`, `run`, `version` |
| `gui.error` | 공통 오류 | `GuiError`, `ErrorKind` |
| `gui.geom` | 기하 값 타입 | `Point`, `Size`, `Rect`, `Insets`, `Transform` |
| `gui.color` | 색과 그라디언트 | `Color`, `rgb`, `rgba`, `hex`, `mix`, `Gradient` |
| `gui.window` | 창·모니터·커서 (저수준) | `WindowId`, `WindowOptions`, `open`, `close`, `set_title`, `set_size`, `set_fullscreen`, `scale_factor`, `monitors`, `Cursor` |
| `gui.event` | 입력·창 이벤트 (저수준) | `Event`, `PointerEvent`, `KeyEvent`, `Key`, `Modifiers`, `ImeEvent`, `poll`, `wait`, `Handler`, `RunControl`, `run` |
| `gui.gfx` | 2D 그리기 모델 | `Scene`, `Paint`, `Path`, `Stroke`, `Shadow`, `fill_rect`, `fill_path`, `stroke_path`, `draw_text`, `draw_image`, `push_clip`, `push_transform`, `push_layer`, `present` |
| `gui.text` | 글꼴·텍스트 배치 | `Font`, `FontWeight`, `TextStyle`, `Span`, `load_font`, `measure` |
| `gui.image` | 이미지 디코딩 | `Image`, `load`, `decode`, `from_rgba` (PNG, JPEG, SVG) |
| `gui.layout` | 배치 값 타입 | `Length`, `Align`, `Justify`, `Axis`, `Wrap`, `Track` |
| `gui.style` | 테마와 디자인 토큰 | `Theme`, `ThemeMode`, `Palette`, `Typography`, `light`, `dark`, `system` |
| `gui.ui` | 선언형 위젯 트리 | `Node<M>`, 위젯·컨테이너 생성 함수와 props 구조체 |
| `gui.cmd` | `update`가 반환하는 부수 효과 | `Cmd<M>`, `empty`, `batch`, `after`, `perform`, `next_frame`, `focus`, `copy_text`, `open_files`, `save_file`, `close_window` |
| `gui.anim` | 전환 애니메이션 | `Easing`, `Transition`, `Spring` |
| `gui.clipboard` | 클립보드 (저수준) | `read_text`, `write_text`, `read_image`, `write_image` |
| `gui.dialog` | OS 기본 대화상자 옵션 | `FileFilter`, `OpenOptions`, `SaveOptions`, `MessageOptions` |
| `gui.testing` | 창 없는 UI 테스트 | `Harness`, `mount`, `click`, `type_text`, `press_key`, `find`, `render`, `snapshot` |

`gui.ui`가 제공할 위젯은 다음과 같습니다.

- **기본**: `text`, `rich_text`, `icon`, `image`, `divider`, `spacer`
- **입력**: `button`, `icon_button`, `checkbox`, `switch`, `radio`, `slider`, `text_input`, `text_area`, `number_input`, `select`, `combo_box`
- **상태 표시**: `progress`, `spinner`, `badge`
- **배치**: `row`, `column`, `stack`, `grid`, `wrap`, `scroll`, `container`, `card`
- **탐색과 오버레이**: `tabs`, `split`, `tree`, `menu_bar`, `context_menu`, `popover`, `tooltip`, `dialog`, `toast`
- **데이터**: `list`(가상화), `table`(가상화, 열 정렬·크기 조절)
- **고급**: `canvas`(`gfx.Scene` 삽입), `window`(보조 창), `keymap`(단축키), `focus_scope`, `drag_source`, `drop_target`, `animate`

## 아키텍처

```text
┌──────────────────────────────────────────────────────────────┐
│ 사용자 앱 (.avo)                                               │
├──────────────────────────────────────────────────────────────┤
│ gui.ui · gui.cmd · gui.anim · gui.style      선언형 계층 (Avocet) │
│   트리 비교(diff) → 레이아웃 → 스타일 → gfx.Scene 생성            │
├──────────────────────────────────────────────────────────────┤
│ gui.window · gui.event · gui.gfx · gui.text  저수준 계층 (Avocet) │
├──────────────────────────────────────────────────────────────┤
│ native/ (C11 shim · C++20 CPU renderer, use c 로 호출)           │
│   Windows: Win32 · Direct3D 11 · FreeType/HarfBuzz · IMM32/TSF │
│   Linux:   Wayland/X11 · Vulkan · FreeType/HarfBuzz/fontconfig │
│            · text-input-v3/XIM · AT-SPI                        │
│   공통:    Blend2D CPU 래스터라이저 · LunaSVG 정적 SVG             │
└──────────────────────────────────────────────────────────────┘
```

위젯, 레이아웃, 트리 비교, 스타일, 애니메이션, 이벤트 분배는 모두 Avocet으로 작성합니다. `native/`는 OS와 GPU API에 닿는 부분만 담는 얇은 C 계층이며, 다음 이유로 필요합니다.

- `WndProc`과 Wayland 리스너는 C 계층에서 플랫폼 이벤트를 받아 공통 큐에 넣습니다. Avocet은 `event.poll`·`event.wait`로 이벤트를 직접 읽거나 `event.run`으로 핸들러에 전달합니다.
- C 계층은 플랫폼 API에 맞춰 창을 제어하고 CPU 프레임 버퍼를 표시합니다. Avocet은 논리 픽셀로 기록한 그리기 명령을 C 함수에 전달합니다.

C 계층의 경계는 내부 구현이므로, FFI 기능이 늘어나 경계를 옮기더라도 공개 API는 바뀌지 않습니다. 외부 렌더링 라이브러리와 라이선스 고지는 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)에 있습니다.

## 지원 플랫폼

| OS | 최소 버전 | 창·입력 | 렌더링 | 텍스트 |
| :--- | :--- | :--- | :--- | :--- |
| Windows | Windows 10 1809 이상, x64 | Win32 | Direct3D 11 (WARP·CPU 대체) | FreeType, HarfBuzz |
| Linux | glibc 2.31 이상, x86_64 | Wayland 우선, X11 대체 | Vulkan 1.1 (CPU 대체) | FreeType, HarfBuzz, fontconfig |

ARM64와 macOS는 현재 범위에 포함하지 않습니다. 플랫폼별 코드는 `native/` 아래에만 두어 이후 추가할 수 있게 합니다.

## extern 기반 개발 전략

공개 API 전체를 먼저 `pub extern fn`으로 선언하고, 구현할 때 `extern`을 지우고 본문을 채웁니다.

```avocet
// 설계 단계 (v0.1.0): 시그니처만 존재
pub extern fn set_title(id: WindowId, title: str) -> Result<(), error.GuiError>

// 구현 단계: 시그니처는 그대로, 본문만 추가
pub fn set_title(id: WindowId, title: str) -> Result<(), error.GuiError> {
    ...
}
```

- Avocet은 `extern fn`을 문서용 메타데이터로 다룹니다. 선언은 `avocet check`와 `avocet build`를 통과하고 `avocet doc`에 포함됩니다.
- 아직 구현하지 않은 함수를 호출하면 컴파일 단계에서 `E4002 Undefined symbol`이 납니다. 실행 중에 실패하는 임시 구현은 만들지 않습니다.
- 구조체와 열거형에는 `extern` 형태가 없으므로 설계 단계에서 필드와 변형을 모두 확정합니다. 계산만 하는 값 타입(`geom`, `color`, `layout`)은 설계 단계에서 바로 구현합니다.
- `impl` 블록 안에는 `extern`을 쓸 수 없으므로, 구현이 필요한 공개 API는 모두 모듈 수준 함수로 제공합니다.
- 라이브러리 내부 코드도 `extern` 함수를 호출할 수 없으므로, 구현은 의존 관계 순서(창·이벤트 → 그리기·텍스트 → 위젯 → 앱 실행)로 진행합니다.

## API 안정성 정책

- `v0.1.0`에서 공개 API를 동결합니다. 이후 `v1.0.0`까지의 릴리스는 `extern` 선언을 구현으로 바꾸는 작업만 포함합니다.
- `avocet doc`이 출력한 공개 시그니처를 `api/gui.api`에 저장하고, CI에서 현재 출력과 비교합니다. 기존 선언의 변경과 삭제는 실패로 처리합니다.
- 추가는 다음 경우만 허용합니다. 새 함수와 새 타입, 기본값이 있는 구조체 필드, 확장 가능 열거형의 새 변형.
- 설계 결함으로 시그니처를 바꿔야 할 때는 `docs/rfcs/`에 RFC를 작성하고, 새 이름의 함수를 추가한 뒤 기존 함수는 다음 주 버전까지 유지합니다.

## 디렉터리 구조 (계획)

```text
avocet-gui/
├── Avocet.toml          # 패키지 매니페스트 (entry = src/lib.avo, exports)
├── LICENSE              # Apache License 2.0
├── README.md
├── api/gui.api          # 공개 API 스냅숏 (avocet doc 출력)
├── docs/
│   ├── milestone.md     # 마일스톤과 버전 계획
│   ├── reports/         # 공개 API 검토
│   └── rfcs/            # API 변경 제안
├── src/
│   ├── lib.avo          # gui: App, run, version
│   ├── error.avo        # 공통 오류
│   ├── geom.avo  color.avo  layout.avo  style.avo
│   ├── window.avo  event.avo  gfx.avo  text.avo  image.avo
│   ├── ui.avo  cmd.avo  anim.avo
│   ├── clipboard.avo  dialog.avo
│   └── testing.avo
├── native/              # C11 shim (CMake)
│   ├── include/avogui.h
│   ├── win32/  wayland/  x11/
│   └── render/          # D3D11, Vulkan, CPU 래스터라이저
├── examples/
│   └── design/          # 공개 API 타입 검사 예제
└── tests/               # 통합 테스트와 기준 이미지
```

## 개발 환경 설정

AVOCET GUI는 **Avocet 컴파일러**로 작성한 라이브러리(`src/`)와 **CMake로 빌드하는 네이티브 계층**(`native/`)으로 구성됩니다. 예제를 실행하거나 테스트를 수행하기 전에 아래 도구와 네이티브 라이브러리를 먼저 준비해야 합니다.

### 공통 필수 도구

| 도구 | 최소 버전 | 용도 | 확인 명령 |
| :--- | :--- | :--- | :--- |
| [Avocet CLI](https://github.com/doosik71/avocet) | `0.1.1` 개발 빌드 이상 | `.avo` 타입 검사, 테스트, AOT 빌드·실행 | `avocet --version` |
| Node.js | `24` 이상 | API 스냅숏, README·설계 예제 검사, 벤치마크 스크립트 | `node --version` |
| Git | 최신 | 저장소 복제 및 CMake `FetchContent`(LunaSVG) | `git --version` |
| CMake | `3.24` 이상 (VS 2026 사용 시 `4.x` 이상) | `native/` 공유 라이브러리(`avogui`) 빌드 | `cmake --version` |

> Avocet CLI 설치·소스 빌드 방법은 [Avocet 저장소 안내](https://github.com/doosik71/avocet)를 참고하세요.

---

### Windows (Windows 10/11, x64)

#### 1. 빌드 도구, CMake, Node.js 설치

Windows PowerShell에서 Visual Studio C++ 빌드 도구(MSVC 컴파일러·Windows SDK 포함), 최신 CMake, Node.js 24를 설치합니다. 설치 후 터미널을 다시 열거나 필요 시 재부팅하세요.

```powershell
# Visual Studio Build Tools (최신 VS 18 / 2026) + C++ 워크로드
winget install --id Microsoft.VisualStudio.BuildTools -e --source winget --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"

# CMake (VS 18 2026 제너레이터를 지원하는 최신 4.x 버전)
winget install --id Kitware.CMake -e

# Node.js 24
winget install --id OpenJS.NodeJS.24 -e
```

> - 이미 구버전 CMake가 설치되어 있으면 `winget upgrade --id Kitware.CMake -e`로 업그레이드하거나 기존 버전을 제거한 뒤 `winget install --id Kitware.CMake -e`로 다시 설치하세요.
> - Visual Studio 2022를 사용하려면 `Microsoft.VisualStudio.2022.BuildTools`를 설치해도 됩니다.

#### 2. `cmake` 경로·버전 확인 (중요)

새 터미널에서 실제 실행되는 `cmake`의 경로와 버전을 확인합니다.

```powershell
Get-Command cmake
cmake --version
```

- `"Visual Studio 18 2026"` 제너레이터는 **CMake 4.x 이상**에서만 지원됩니다.
- 최신 CMake를 다시 설치했는데도 `cmake --version`이 3.x로 나오거나 Strawberry Perl(`C:\Strawberry\c\bin\cmake.exe`) 등 다른 도구의 구버전 CMake가 먼저 잡히면 `could not create named generator Visual Studio 18 2026` 오류가 발생합니다.
- 이 경우 Windows 환경 변수 `PATH`에서 아래 경로 중 하나를 구버전 `cmake` 경로(예: `C:\Strawberry\c\bin`)보다 **위**에 배치하세요.
  - Kitware CMake (권장): `C:\Program Files\CMake\bin`
  - Visual Studio Build Tools 내장 CMake: `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin`
  - Visual Studio Community 내장 CMake: `C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin`

#### 3. vcpkg로 FreeType·HarfBuzz 설치

Windows 네이티브 빌드는 `Freetype`과 `harfbuzz`가 필요합니다. `x64-windows-static` 트리플릿으로 설치하면 별도의 외부 DLL 복사 없이 단일 `avogui.dll`을 만들 수 있습니다. (`VCPKG_ROOT` 경로는 원하는 위치로 바꿀 수 있습니다.)

```powershell
$env:VCPKG_ROOT = "D:\dev\vcpkg"
git clone https://github.com/microsoft/vcpkg $env:VCPKG_ROOT
& "$env:VCPKG_ROOT\bootstrap-vcpkg.bat"
& "$env:VCPKG_ROOT\vcpkg.exe" install freetype harfbuzz --triplet x64-windows-static
```

> 이후 새 터미널에서도 유지하려면 Windows 사용자 환경 변수에 `VCPKG_ROOT`를 등록해 두세요.

#### 4. 네이티브 라이브러리(`avogui.dll`) 빌드

저장소 루트에서 아래 명령으로 CMake 구성 및 Release 빌드를 실행합니다. (`Blend2D`와 `LunaSVG`는 첫 configure 시 CMake `FetchContent`가 자동으로 내려받아 빌드합니다.)

**PowerShell**에서 실행할 때:

```powershell
cmake --fresh -S native -B native/build/windows `
  -G "Visual Studio 18 2026" `
  -A x64 `
  "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows-static `
  '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>' `
  -DFETCHCONTENT_BASE_DIR="$((Get-Location).Path -replace '\\','/')/native/build/windows/_deps-msvc"

cmake --build native/build/windows --config Release --target avogui
```

**명령 프롬프트(`cmd.exe` / x64 Native Tools Command Prompt)**에서 실행할 때 (`cmd.exe`는 작은따옴표 `'...'`를 따옴표로 인식하지 않으므로 반드시 큰따옴표 `"..."`와 `%변수%` 문법을 사용합니다):

```bat
cmake --fresh -S native -B native/build/windows ^
  -G "Visual Studio 18 2026" ^
  -A x64 ^
  "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT:\=/%/scripts/buildsystems/vcpkg.cmake" ^
  -DVCPKG_TARGET_TRIPLET=x64-windows-static ^
  "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>" ^
  "-DFETCHCONTENT_BASE_DIR=%CD:\=/%/native/build/windows/_deps-msvc"

cmake --build native/build/windows --config Release --target avogui
```

> - `PATH`를 바꾸지 않고 실행하려면 `cmake` 대신 `"C:\Program Files\CMake\bin\cmake.exe"` 또는 VS 내장 CMake(`"C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"`)를 호출하세요.
> - Visual Studio 2022를 사용하는 경우 `-G "Visual Studio 17 2022"`로 바꾸면 됩니다. 빌드가 끝나면 `native/build/windows/lib/avogui.dll`과 `avogui.lib`가 생성됩니다.

#### 5. Avocet 빌드·실행용 MSVC 링커 환경

Windows에서 `avocet build`와 `avocet run`은 MSVC 링커(`link.exe`)를 사용합니다.
- **권장**: 시작 메뉴의 **Developer PowerShell for VS** 또는 **x64 Native Tools Command Prompt for VS**에서 실행합니다.
- 일반 `cmd`나 PowerShell에서는 실행 전에 `vcvars64.bat`을 불러와야 합니다.

```bat
"C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
avocet run examples/m7
```

---

### Linux (Ubuntu / Debian, x86_64)

#### 1. 네이티브 빌드 도구와 시스템 라이브러리 설치

```sh
sudo apt update
sudo apt install -y build-essential cmake pkg-config git curl ca-certificates \
  libwayland-dev libxkbcommon-dev libx11-dev libxrandr-dev wayland-protocols \
  libharfbuzz-dev libfreetype-dev libfontconfig1-dev libdbus-1-dev \
  libvulkan-dev glslang-tools
```

- `wayland-protocols`는 **1.31 이상**이 필요합니다. 배포판 기본 저장소가 더 오래된 경우 백포트나 최신 저장소를 사용하세요.
- `libdbus-1-dev`는 AT-SPI2 접근성 노출에 사용됩니다(없으면 접근성 D-Bus 연동 없이 빌드).
- `libvulkan-dev`와 `glslang-tools`가 없으면 자동으로 CPU(Blend2D) 렌더링 경로로 대체 빌드됩니다.
- 헤드리스 창 스모크 테스트를 실행하려면 추가로 `weston xvfb xauth`를 설치합니다.

#### 2. Node.js 24 설치

```sh
curl -fsSL https://deb.nodesource.com/setup_24.x | sudo -E bash -
sudo apt install -y nodejs
```

#### 3. 네이티브 라이브러리(`libavogui.so`) 빌드

저장소 루트에서 실행합니다.

```sh
cmake -S native -B native/build/linux -DCMAKE_BUILD_TYPE=Release
cmake --build native/build/linux --config Release --target avogui
```

빌드가 완료되면 `native/build/linux/lib/libavogui.so`가 생성됩니다.

#### 4. Wayland / X11 백엔드 선택

Linux는 Wayland 연결을 먼저 시도하고, 필수 프로토콜을 사용할 수 없으면 X11로 연결합니다. X11 경로를 직접 검사하려면 아래처럼 환경 변수를 해제합니다. [M2의 플랫폼별 동작](docs/milestone.md#m2-창과-이벤트-v011)

```sh
unset WAYLAND_DISPLAY WAYLAND_SOCKET
```

---

### 실행 옵션 및 빠른 시작

네이티브 라이브러리 빌드가 끝나면 저장소 루트에서 예제와 도구를 실행할 수 있습니다. 사용자가 만든 Avocet 패키지는 `gui` 의존성의 `[native]` 설정을 상속하며, 창과 이벤트 API는 메인 스레드에서 호출해야 합니다.

```sh
# 저수준 창·이벤트 예제 빌드 및 실행 (결과물: target/m2/)
node tools/build-m2.mjs --run

# 마일스톤 예제 실행 예시
avocet run examples/m7
```

> Windows에서 `node tools/build-m2.mjs`를 사용하려면 `PATH`의 `cmake`가 VS 18/최신 CMake를 가리키고 `native/build/windows`가 먼저 구성되어 있어야 합니다.

- **렌더러 강제 선택**: 환경 변수 `AVOCET_GUI_RENDERER`를 `gpu` 또는 `cpu`로 설정해 GPU(Direct3D 11 / Vulkan 1.1)와 CPU(Blend2D) 경로를 전환할 수 있습니다.
  - PowerShell: `$env:AVOCET_GUI_RENDERER = "cpu"; avocet run examples/m7`
  - Bash: `AVOCET_GUI_RENDERER=cpu avocet run examples/m7`

### 자주 발생하는 문제 해결

| 증상 | 원인 | 해결 방법 |
| :--- | :--- | :--- |
| `could not create named generator Visual Studio 18 2026` | 구버전 `cmake`가 설치되어 있거나 `PATH`에서 Strawberry Perl 등 구버전 CMake가 먼저 실행됨 | `Kitware.CMake`를 최신 버전(4.x+)으로 재설치·업그레이드하고 `Get-Command cmake`로 경로를 확인해 `C:\Program Files\CMake\bin`(또는 VS 18 내장 CMake)을 `PATH` 상단에 배치 |
| `Could NOT find Freetype` 또는 `harfbuzz` 오류 | vcpkg 툴체인 미지정 또는 이전 실패 캐시 잔존 | `-DCMAKE_TOOLCHAIN_FILE=.../vcpkg.cmake`, `-DVCPKG_TARGET_TRIPLET=x64-windows-static` 지정 후 `--fresh`로 재구성 |
| `avocet build` / `avocet run` 시 `link.exe` 실행 실패 | 일반 터미널에 MSVC 환경 변수 미설정 | **Developer PowerShell for VS**를 사용하거나 `vcvars64.bat` 실행 후 빌드 |
| 실행 시 `avogui.dll` / `libavogui.so` 로드 실패 | 네이티브 라이브러리 미빌드 또는 작업 디렉터리 불일치 | 저장소 루트에서 `native/build/<os>/lib/` 산출물 존재 여부 확인 후 재빌드 |

## 개발 검사

공개 API 선언, 단위 테스트, 헤드리스 스모크 테스트, 성능 회귀를 Windows와 Linux에서 검사합니다. 저장소 루트에서 먼저 네이티브 계층을 빌드한 뒤 다음 명령을 실행합니다.

```sh
avocet fmt --check src tests examples/design examples/window-events examples/m9
avocet pkg lock --check
avocet check
avocet test
avocet test tests/local_dependency
node --test tools/api-snapshot.test.mjs
node tools/api-snapshot.mjs --check
node tools/check-readme.mjs
node tools/check-design.mjs
avocet run examples/m4 -- --smoke
avocet run examples/m5 -- --smoke
avocet run examples/m6 -- --smoke
avocet run examples/m7 -- --smoke
avocet run examples/m8 -- --smoke
avocet run examples/m9 -- --smoke
node tools/run-benchmarks.mjs --ci
```

- API 스냅숏은 [`api/gui.api`](api/gui.api)에 저장합니다. 기존 항목의 변경·삭제는 검사에 실패하고 새 항목의 추가는 통과합니다. 승인된 기준 변경은 `node tools/api-snapshot.mjs --write`로 반영합니다.
- README 검사는 코드 블록을 `target/` 아래의 별도 소비자 패키지에 복사하고, 현재 `gui` 패키지에 연결해 네이티브 실행 파일을 빌드합니다.
- 설계 예제 검사는 `extern` 선언을 대체한 라이브러리 사본을 사용해 각 예제를 타입 검사합니다. [설계 예제](examples/design)
- 컴파일러 버전별 지원 여부는 `avocet test --manifest-path tests/prerequisite/Avocet.toml`로 검사합니다. [선행 조건 테스트 안내](tests/prerequisite/README.md)

## 문서

- [마일스톤과 버전 계획](docs/milestone.md)
- [M1 공개 API 검토](docs/reports/m1-api-review.md)
- [API 변경 RFC 작성 규칙](docs/rfcs/README.md)
- [Avocet 언어 명세](https://github.com/doosik71/avocet/blob/main/docs/spec/avocet-spec.ko.md)
- [Avocet 제로 코스트 FFI (RFC-0004)](https://github.com/doosik71/avocet/blob/main/docs/rfcs/0004-zero-cost-ffi.md)

## 라이선스

AVOCET GUI는 [Apache License 2.0](LICENSE)에 따라 배포됩니다.
