# M6 GPU 렌더링 및 성능 측정 보고서 (`v0.1.5`)

이 문서는 [마일스톤 M6](../milestone.md#m6-gpu-렌더링과-성능-v015)의 GPU 렌더러(Direct3D 11 / Vulkan 1.1), 렌더러 선택(`AVOCET_GUI_RENDERER`), CPU–GPU 픽셀 일치성, 그리고 [성능 목표](../milestone.md#성능-목표) 측정 결과를 기록합니다.

## 아키텍처 요약

- **플랫폼 독립 GPU 백엔드 인터페이스** ([`native/render/renderer_backend.h`](../../native/render/renderer_backend.h)): `struct ag_gpu_backend` vtable로 창 스왑체인, 오프스크린 리드백, 텍스처 캐시 조회를 추상화해 향후 다른 GPU 백엔드를 추가할 수 있도록 유지합니다.
- **Direct3D 11 하이브리드 배칭 렌더러** ([`native/render/d3d11/d3d11_renderer.cpp`](../../native/render/d3d11/d3d11_renderer.cpp)): 하드웨어 D3D11 장치를 우선 생성하고 불가 시 WARP(`d3d11-warp`)로 자동 전환합니다. 사전 컴파일된 DXBC 셰이더(`quad_vs_dxbc.h`, `quad_ps_dxbc.h`)로 사각형·SDF 둥근 사각형·선형/방사 그라디언트·텍스처 쿼드·레이어(`PushLayer`)·시저 클립·2D 아핀 변환을 인스턴스 배칭으로 그립니다.
- **Vulkan 1.1 렌더러 + CPU 자동 대체** ([`native/render/vulkan/vulkan_renderer.cpp`](../../native/render/vulkan/vulkan_renderer.cpp)): `libvulkan.so.1`을 `dlopen`으로 동적 로드하며, Linux에서 Vulkan 1.1 또는 GPU/서피스 초기화에 실패하면 자동으로 Blend2D CPU 렌더러로 전환합니다. OpenGL ES 3는 M6 범위에서 제외하기로 결정했습니다.
- **렌더러 강제 선택**: 환경 변수 `AVOCET_GUI_RENDERER`에 `cpu` 또는 `gpu`를 지정할 수 있습니다(미지정 시 GPU 우선, 불가 시 CPU 대체).
- **성능 최적화**:
  - 연속 단색 사각형·둥근 사각형 FFI 배칭 (`ag_renderer_fill_rects_batch`, [`src/gfx.avo`](../../src/gfx.avo))
  - 프레임 간 명령 해시 비교 기반 동일 프레임 스킵 및 변경 영역(dirty rect) 부분 재그리기 ([`native/render/renderer.cpp`](../../native/render/renderer.cpp))
  - GPU LRU 텍스처 캐시(텍스트·이미지·경로·그라디언트 램프) 및 텍스트 측정 캐시 ([`native/render/text.cpp`](../../native/render/text.cpp))
  - 키 지정 노드 경로 할당 생략·뷰포트 밖 자식 조기 컬링·리프 빠른 경로 ([`src/ui.avo`](../../src/ui.avo))

## 측정 환경

- **OS**: Windows 11 x64 (`10.0.26300`)
- **네이티브 빌드**: MSVC Visual Studio 18 Release (`avogui.dll`, Blend2D 0.21.2, FreeType, HarfBuzz, LunaSVG)
- **Avocet 컴파일러**: `avocet 0.1.1` (Cranelift AOT 빌드)
  - 참고: `avocet build --release`(LLVM 백엔드)는 현재 `examples/m6`에서 런타임 어설션/스택 오버플로가 발생해(컴파일러 쪽 코드 생성 제약), Avocet 쪽 바이너리는 Cranelift AOT, 네이티브 라이브러리는 Release 빌드로 측정했습니다.

## CPU vs Direct3D 11 픽셀 일치성

`native\build\windows\lib\avogui_event_run_test.exe`에서 동일 오프스크린 장면(배칭 사각형, 둥근 사각형, 선형 그라디언트, 클립, `PushLayer(0.5)` 겹침 합성, RGBA 이미지)을 `AVOCET_GUI_RENDERER=cpu`와 `AVOCET_GUI_RENDERER=gpu`(`d3d11`)로 렌더링해 전 픽셀(`256x192`, 49,152픽셀) 비교:

| 지표 | 측정값 | 허용 기준 | 판정 |
| :--- | :--- | :--- | :--- |
| 평균 채널 절대 오차 (`mean_abs_diff`) | `0.164 / 255` (`0.064%`) | `< 1.0 / 255` | 통과 |
| 오차 > `4/255` 픽셀 비율 (둥근 모서리 AA 경계) | `91 / 49,152` (`0.185%`) | `< 2.0%` | 통과 |
| 최대 단일 경계 픽셀 차 (`max_diff`) | `63 / 255` (모서리 AA) | — | 기록 |

## 성능 목표 대비 측정 결과

측정 명령:
- `target\m6\m6_gpu_perf.exe --bench` (`AVOCET_GUI_RENDERER=gpu` / `cpu`)
- `target\m6\window-events.exe --smoke` Peak Working Set(RSS) 측정

| 항목 | 목표 | GPU (`d3d11`) | CPU (`blend2d`) | 상태 |
| :--- | :--- | :--- | :--- | :--- |
| 시작 시간 (첫 프레임 표시, README 동등 장면) | 200 ms 이하 | **192 ms** | 6 ms | 달성 |
| 입력이 없을 때 다시 그리기 | 0회 | **0회** | 0회 | 달성 |
| README 동등 예제 메모리 사용 (Peak RSS) | 60 MB 이하 | **51.68 MB** | 16.34 MB | 달성 |
| 노드 1,000개 화면에서 1노드 변경 프레임 CPU 시간 | 2 ms 이하 (Release) | **3.270 ms** (`layout 1.920` + `present 1.350`) | 7.130 ms (`layout 1.990` + `present 5.140`) | GPU `present` 3.8× 향상; Avocet Release LLVM 수정 후 재측정 필요 |
| 10만 행 가상화 `table` 스크롤 | 주사율 유지 | — | — | M7 범위 |

### 분석 노트

- D3D11 GPU 경로는 1,000노드 변경 시 `present` 시간을 `5.140 ms` → `1.350 ms`로 **약 3.8배 단축**했습니다.
- 전체 프레임 시간(`3.270 ms`) 중 `1.920 ms`는 Avocet 디버그(Cranelift) 코드의 선언형 트리 재생성·레이아웃 단계에서 발생합니다. Avocet `--release`(LLVM) 코드 생성이 안정화되면 2 ms 이하 달성이 예상되며, 컴파일러 갱신 후 재측정합니다.

## 미검증 항목 (환경 제약)

- **Linux Vulkan 1.1 빌드 및 런타임**: 현재 Windows 호스트 환경 제약으로 `native/render/vulkan/vulkan_renderer.cpp` 및 `glslangValidator` SPIR-V 컴파일 경로는 로컬에서 빌드·실행하지 못했습니다. Linux 환경(또는 CI)에서 Vulkan 1.1 하드웨어·소프트웨어(lavapipe) 및 CPU 자동 대체 경로를 검증해야 합니다.
