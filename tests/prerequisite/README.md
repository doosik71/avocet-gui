# Avocet 컴파일러 선행 조건 테스트

[마일스톤의 Avocet 선행 조건](../../docs/milestone.md#avocet-선행-조건)을 `gui_prerequisite` 패키지에서 검사합니다. 저장소 루트에서 다음 명령으로 P1~P7을 실행합니다.

```sh
avocet test --manifest-path tests/prerequisite/Avocet.toml
```

Avocet, CMake, 호스트 C 컴파일러가 필요합니다. Windows에서는 MSVC x64 개발자 셸에서 실행합니다. 검사할 컴파일러는 `PATH`의 `avocet`을 사용하며, 다른 실행 파일을 검사하려면 `AVOCET` 환경 변수에 그 경로를 지정합니다.

패키지의 테스트는 각 프로브를 별도 Avocet 프로세스로 실행하므로 한 파일의 컴파일 오류가 다른 프로브 실행을 막지 않습니다. P6·P7은 C 테스트 라이브러리 빌드를 공유합니다. C 빌드나 스칼라 FFI 대조 검사에 실패해 실행할 수 없는 항목은 `SKIP`으로 표시합니다. 모든 검사가 통과하면 종료 코드는 `0`입니다. 빌드 산출물과 실패 로그는 `tests/prerequisite/target/`에 저장됩니다.

`--filter P1`을 추가하면 P1만 실행합니다. 기존 `node tools/test-prerequisites.mjs` 명령으로도 같은 패키지를 실행할 수 있습니다.

아래 명령은 기능을 개별적으로 확인할 때 사용합니다.

## P1–P5 언어 기능

| ID | 실행 명령 | 확인할 동작 |
| --- | --- | --- |
| P1 | `avocet test tests/prerequisite/src/p1_expected_type.avo` | 타입 주석과 반환 타입에서 가져온 기대 타입으로 다른 모듈의 위젯 호출과 중첩 리스트 원소의 메시지 타입을 추론한다. |
| P2 | `avocet test tests/prerequisite/src/p2_indirect_call.avo` | 열거형 페이로드와 구조체 필드를 간접 호출에서 올바르게 전달한다. |
| P3 | `avocet test tests/prerequisite/src/p3_function_fields.avo` | 제네릭 `App<S, M>`의 `update`와 `view`를 호출해서 메시지를 처리하고 상태와 화면 값을 갱신한다. |
| P4 | `avocet test tests/prerequisite/src/p4_module_defaults.avo` | 다른 모듈의 `button<M>(label, message, props)`에서 생략한 props에는 기본값, 명시한 props에는 지정한 값이 들어간다. |
| P5 | `avocet test tests/prerequisite/src/p5_list_field_default.avo` | 제네릭 노드의 빈 자식 리스트와 일반 구조체의 비어 있지 않은 리스트가 필드 기본값으로 초기화된다. |

`avocet test`는 JIT에서 실행합니다. 같은 명령에서 `test`를 `run`으로 바꾸면 네이티브 실행 파일에서도 같은 검증을 수행합니다. 항목을 하나씩 실행하면 앞 항목에서 컴파일 오류가 나더라도 뒤 항목을 확인할 수 있습니다.

## P6·P7용 C 라이브러리 빌드

CMake와 호스트의 C 컴파일러가 필요합니다. Windows에서는 MSVC x64 개발자 셸을 사용합니다. 아래 중 사용하는 셸에 맞는 명령으로 테스트 패키지를 복사하면 빌드 출력과 잠금 파일이 `target/` 아래에 생성됩니다.

```powershell
New-Item -ItemType Directory -Path target/avocet-features -Force | Out-Null
Copy-Item tests/prerequisite/p6_manifest_link/* target/avocet-features -Recurse -Force
```

```sh
mkdir -p target/avocet-features
cp -R tests/prerequisite/p6_manifest_link/. target/avocet-features/
```

```sh
cmake -S target/avocet-features/binding/native -B target/avocet-features/binding/native/build -DCMAKE_BUILD_TYPE=Release
cmake --build target/avocet-features/binding/native/build --config Release
```

### P6 의존 패키지의 네이티브 링크

```sh
avocet run target/avocet-features/app
```

앱을 실행했을 때 의존 패키지의 `[native]`에 선언한 헤더 경로, 라이브러리 경로, 정적 라이브러리 이름이 적용되어 C 함수의 반환값 `42`를 검증해야 합니다. 이 명령은 `-I`, `-L`, `-l` 없이 실행합니다.

### P7 C FFI

다음 명령은 `target/avocet-features`에서 실행합니다. 첫 명령은 같은 C 라이브러리의 스칼라 호출을 검증하므로 헤더 및 라이브러리 탐색이 되는지 먼저 확인할 수 있습니다.

```sh
cd target/avocet-features
avocet test binding/src/lib.avo -I binding/native/include -L binding/native/build/lib -l avocet_gui_feature_ffi
avocet test ../../tests/prerequisite/src/p7_ffi_list.avo -I binding/native/include -L binding/native/build/lib -l avocet_gui_feature_ffi
avocet test ../../tests/prerequisite/src/p7_ffi_struct_value.avo -I binding/native/include -L binding/native/build/lib -l avocet_gui_feature_ffi
avocet test ../../tests/prerequisite/src/p7_ffi_retained_callback.avo -I binding/native/include -L binding/native/build/lib -l avocet_gui_feature_ffi
```

- 리스트는 C에서 읽고 수정한 값, 수정 전 공유본, 빈 리스트를 검사합니다.
- 구조체는 C에서 값으로 반환받고, 다시 C에 값으로 넘겨 좌표를 바꿉니다.
- 보관 콜백은 계획된 `ffi.callback`과 `ffi.Callback<F>`를 사용합니다. C에서 등록 함수가 반환된 뒤 같은 스레드에서 두 번 호출하고, 캡처한 리스트로 계산한 값을 확인합니다.

P7의 네이티브 실행을 확인하려면 각 P7 명령에서 `test`를 `run`으로, `-l avocet_gui_feature_ffi`를 `-l avocet_gui_feature_link`로 바꿉니다.
