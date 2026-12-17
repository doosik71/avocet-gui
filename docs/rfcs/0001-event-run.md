# RFC 0001 — 상태를 전달하는 이벤트 루프

- 상태 — 승인
- 작성자 — Codex
- 관련 이슈 — Windows에서 창 테두리를 드래그하는 동안 `solid_resize`의 새 프레임이 표시되지 않음

## 문제와 목표

Win32는 창을 옮기거나 크기를 조절하는 동안 `DispatchMessageW` 안에서 전용 메시지 루프를 실행합니다. 현재 `event.wait()`와 `event.poll()`은 바깥 펌프가 반환한 뒤 공통 큐를 읽습니다. `WM_SIZE`에서 `Resized`와 `RedrawRequested`를 큐에 넣어도, `solid_resize`는 버튼을 놓은 뒤에야 처리합니다.

앱마다 메인 UI 스레드에서 하나의 활성 이벤트 루프와 하나의 논리적 디스패처를 사용합니다. Win32·Wayland·X11 백엔드는 플랫폼 메시지와 화면 표시를 담당합니다. 앱이 직접 프레임을 제출하는 저수준 API는 유지합니다. 라이브러리가 프레임을 예약하는 경로는 같은 이벤트 루프에서 `RedrawRequested`를 처리하며, 선언형 `gui.run`도 구현 시 이 경로를 재사용할 수 있습니다.

## 공개 API 변경

```avocet
pub enum RunControl<S> {
    Continue(S)
    Exit(S)
}

pub trait Handler {
    fn handle(self, current: Event) -> Result<RunControl<Self>, error.GuiError>
}

pub fn run<S: Handler>(handler: S) -> Result<S, error.GuiError>
```

`Handler`를 구현하는 앱 상태를 `event.run(initial)`에 넘깁니다. 핸들러는 큐에서 이벤트를 하나씩 순서대로 받아 `Ok(event.RunControl.Continue(next))`로 다음 상태를 전달합니다. `Ok(event.RunControl.Exit(final_state))`는 루프를 끝내고 최종 상태를 반환합니다. 핸들러 오류와 백엔드 오류는 `GuiError`로 반환합니다. 창 생성과 종료는 호출자가 관리하며, 창을 닫으라는 요청을 받으면 앱에서 종료 여부를 선택합니다.

핸들러와 창·그리기는 메인 UI 스레드에서 실행합니다. 핸들러가 창 API를 호출해 추가 이벤트가 생기면 현재 핸들러가 반환한 뒤 순서대로 처리합니다. 같은 실행에서 `event.run`을 다시 시작하거나 `event.poll`·`event.wait`로 동일 큐를 읽으면 `InvalidArgument`를 반환합니다.

## 호환성과 마이그레이션

`event.poll()`과 `event.wait(timeout)`의 시그니처와 기존 호출 방식은 유지합니다. 게임처럼 대기 기한을 이용하거나 자체 이벤트 루프를 가진 앱은 기존 API를 계속 사용할 수 있습니다. 이번 `run`은 이벤트에 반응하는 실행 경로를 제공합니다. 프레임이나 타이머 기한을 예약하는 공개 API의 설계는 후속 범위입니다.

`solid_resize`는 `Handler` 구현으로 이벤트별 상태를 갱신합니다. `Resized`에서 크기를 저장하고 이어지는 `RedrawRequested`에서 새 프레임을 제출합니다. `gui.run(app)` 선언과 기존 저수준 프레임 제출 API는 그대로 유지합니다.

## 검토한 대안

- `poll`·`wait` 삭제 후 통일은 기존 공개 시그니처를 제거하고 대기 기한에 의존하는 앱의 마이그레이션을 요구합니다. `run`을 추가하면 같은 큐를 사용하면서 기존 앱의 호출 방식을 보존할 수 있습니다.
- Win32 메시지 처리 중 C 콜백으로 직접 Avocet 함수를 호출하는 방식도 검토했습니다. 현재 컴파일러의 네이티브 함수 값에는 가변 캡처와 복합 `Event` 전달에 제약이 있습니다. 상태를 소유한 `Handler` 구현과 Win32의 메시지 펌프 전환을 사용하면 `Event`와 앱 상태를 Avocet에서 값으로 유지할 수 있습니다.
- 창 크기 조절 동작을 백엔드가 직접 재구현하면 Windows의 기본 크기 제약과 동작을 재현해야 합니다. Win32 섬유는 시스템의 크기 조절 루프를 유지하면서 같은 UI 스레드에서 앱이 이벤트를 처리할 기회를 줍니다.

## 구현과 검증

- `event.run`과 기존 수신 API는 같은 네이티브 이벤트 큐와 Avocet 디코더를 사용합니다. Wayland·X11은 기존 플랫폼 펌프를 사용합니다.
- Win32는 `event.run`이 실행되는 동안 별도 섬유에서 메시지를 펌프합니다. 크기 조절 중에는 윈도우 프로시저가 메시지 처리를 마친 지점에서 앱 섬유로 돌아갑니다. 루프가 크기 조절 도중 종료되면 시스템의 크기 조절을 취소하고 메시지 펌프 스택을 정리합니다. 섬유는 CPU 스레드를 추가하지 않습니다. [Win32 섬유 문서](https://learn.microsoft.com/en-us/windows/win32/procthread/fibers)
- `api/gui.api`에 `Handler`, `RunControl`, `run`을 기록합니다. 기존 스냅숏과 `poll`·`wait` 사용 예제를 검사합니다.
- `cmake --build native/build/windows --target avogui_event_run_test`로 숨김 창을 사용하는 회귀 테스트를 빌드합니다. `native/build/windows/lib/avogui_event_run_test.exe`는 중첩 크기 조절 중 이벤트 전달, 동기 `WM_SIZE` 수신, 종료·재시작, 기존 수신 API 복구를 검사합니다.
- Windows에서 실제 드래그 도중 새 프레임이 제출되는지, 버튼을 놓은 뒤 이벤트가 중복되지 않는지 확인합니다. Linux에서는 기존 Wayland·X11 이벤트 순서를 확인합니다.

## 검토 결과

2026-12-15에 사용자가 상태 전달형 이벤트 루프의 추가와 `solid_resize` 전환을 승인했습니다. 기존 수신 API는 유지합니다. 삭제는 대기·프레임 예약과 자체 루프 사용 사례를 대체할 수 있는지 확인한 뒤 다음 주 버전에서 별도로 판단합니다.
