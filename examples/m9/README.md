# M9 안정화 검증 및 회귀 벤치마크 예제

M9 마일스톤의 최종 안정화 항목(`gui.version()`, `cmd.after`, `ui.spinner`, M1 7개 설계 예제 워크플로우 검증, 10만 행 가상화 `table` 스크롤 벤치마크)을 실행 가능한 네이티브 앱과 헤드리스 스모크·벤치마크 모드로 제공합니다.

## 실행 방법

```sh
# 1. 네이티브 라이브러리 빌드 (저장소 루트에서)
cmake -S native -B native/build/linux -DCMAKE_BUILD_TYPE=Release
cmake --build native/build/linux --config Release

# 2. 헤드리스 스모크 테스트 (10개 항목 검증)
avocet run examples/m9 -- --smoke

# 3. 10만 행 가상화 표 스크롤 및 메모리 벤치마크
avocet run examples/m9 -- --bench

# 4. 대화형 데모 창 실행
avocet run examples/m9
```
