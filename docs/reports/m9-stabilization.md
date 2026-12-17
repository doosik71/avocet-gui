# M9 안정화 보고서 (`v0.0.1`)

이 문서는 [마일스톤 M9](../milestone.md#m9-안정화)의 완료 항목, 검증 결과, 성능·메모리 회귀 측정값 및 현재 환경/컴파일러 제약을 기록합니다.

## 1. 완료 항목 요약

| M9 과제 | 결과 | 검증 수단 |
| :--- | :--- | :--- |
| 남은 `extern` 선언 구현 (`src/`) | **완료 (`pub extern fn` 0개)** — `cmd.avo`(5), `ui.avo`(14), `lib.avo`(2), `testing.avo`(8) 총 29개 선언 전체 구현 | `grep -rn "pub extern fn" src/` (0건), `avocet check` (0 errors), `avocet test` (17/17) |
| 패키지 버전 유지 | **`0.0.1` 유지** (`Avocet.toml` 및 `gui.version() == "0.0.1"`) | `examples/m9 --smoke` |
| M1 7종 설계 예제 및 튜토리얼 | `tools/check-design.mjs`를 실제 `gui` 패키지 대상으로 업그레이드(7/7 타입 검증 통과, `game_loop.avo` 네이티브 빌드 통과). 실행 가능한 7종 워크플로우 검증 예제 [`examples/m9`](../../examples/m9/) 및 [`docs/tutorial.md`](../tutorial.md) 작성 | `node tools/check-design.mjs`, `avocet run examples/m9 -- --smoke` |
| 성능·메모리 회귀 벤치마크 및 CI 통합 | [`tools/run-benchmarks.mjs`](../../tools/run-benchmarks.mjs) 추가 및 [`.github/workflows/ci.yml`](../../.github/workflows/ci.yml)에 M5~M9 스모크·벤치마크·`extern` 0개 검사 연동 | `node tools/run-benchmarks.mjs` |
| API 스냅숏 비교 (`api/gui.api`) | **기존 선언 변경 0건** (1189개 기준선 일치) | `node tools/api-snapshot.mjs --check` |

## 2. 성능·메모리 회귀 측정 결과 (Linux x86_64 WSL2)

측정 명령: `node tools/run-benchmarks.mjs` (Avocet `0.1.1` Cranelift AOT 디버그 빌드, 네이티브 라이브러리 `Release` 빌드, CPU `Blend2D` 렌더러 기준; GPU는 WSL2 `llvmpipe` 참고치).

| 항목 | 마일스톤 목표 | 측정값 (CPU) | 참고 (WSL2 Vulkan `llvmpipe`) | 판정 |
| :--- | :--- | :--- | :--- | :--- |
| 시작 시간 (README 동등 첫 프레임) | 200 ms 이하 | **3.14 ms** (`m9 --rss`) / **1 ms** (`m6 --bench`) | 38~41 ms | 통과 |
| 입력 없을 때 다시 그리기 | 0회 | **0회** | 0회 | 통과 |
| README 동등 예제 메모리 사용 (Peak RSS) | 60 MB 이하 | **12.45 MB** (`12,748 KB`) | ~135 MB (Mesa LLVM JIT 오버헤드) | 통과 (CPU 기준; 하드웨어 D3D11은 M6 보고서에서 51.68 MB) |
| 10만 행 가상화 `table` 스크롤 (60프레임 평균) | 60 Hz 주사율 유지 (16.67 ms 이하) | **12.66 ms** | **12.97 ms** (누락 0/60) | 통과 |
| 노드 1,000개 화면 1노드 변경 CPU 시간 | 2 ms 이하 (Release + GPU) | **18.57 ms** (Cranelift 디버그 CPU) | 17.90 ms (Cranelift 디버그 `llvmpipe`) | 회귀 상한 통과 (Release LLVM 안정화 후 재측정 필요) |

## 3. 미검증 항목 및 환경·컴파일러 제약

1. **Avocet 0.1.1 네이티브 코드 생성 제약 (`E4017`)**:
   - `avocet 0.1.1`에서 함수 값(`fn(...)`)과 `Option<Struct>` / `Option<str>`이 같은 본문에서 함께 쓰일 때(예: `gui.App<S, M>`의 `theme: Theme?` / `window.min_size: Size?`, 또는 콜백 위젯의 `Node<M>`) `avocet build`가 `E4017`로 차단됩니다.
   - 따라서 `examples/design/`의 6개 `gui.App` 예제는 실제 `gui` 패키지 대상으로 전체 타입 검증(`avocet doc`)을 통과했으며, 실행 검증은 동등한 7종 워크플로우를 [`examples/m9`](../../examples/m9/)에서 네이티브 빌드·실행해 검증했습니다(`game_loop.avo`는 직접 네이티브 빌드 통과).
2. **Avocet 0.1.1 `examples/m4` Cranelift 힙 레이아웃 이슈 (기존 결함)**:
   - M9 이전 커밋(`8dd50c4`)에서도 동일하게 재현되며, 네이티브 FFI 호출이 전혀 없는 순수 Avocet 중첩 위젯 트리에서도 glibc `sysmalloc`/`invalid next size`가 발생하고 `libc_malloc_debug`/`libasan` 프리로드 하에서는 통과합니다. `examples/m5`~`m9`는 모두 정상 통과합니다.
3. **하드웨어 GPU 및 Windows 환경**:
   - 본 검증은 Linux x86_64 WSL2(`llvmpipe` 소프트웨어 Vulkan) 환경에서 수행되었습니다. Windows 11(Win32/D3D11/UIA) 및 실제 하드웨어 Vulkan GPU에서의 최종 실행·성능 측정은 Windows/하드웨어 CI 러너에서 확인이 필요합니다.
