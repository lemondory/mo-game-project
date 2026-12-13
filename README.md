# C++ MO Game Project

**파티 단위 던전 플레이를 위한 C++ 권위 서버와 Axmol 기반 2D 클라이언트를 만드는 게임 서버 포트폴리오 프로젝트입니다.**

엔진 독립 서버의 상태 소유권과 동시 실행 구조를 직접 설계하고, 부하·응답성·정합성을 측정으로 검증합니다.

## 지금 개발하는 부분

현재는 **게임 입력을 받기 전에 연결이 지켜야 할 절차를 처리하는 서버 세션과 실제 소켓 연결**까지 구현했습니다. 게임 실행 단위인 Room과 연결 관리 단위인 Session은 별개입니다.

```text
바이트 수신 → 프레임 복원 → 메시지 해석 → 세션 상태 확인 → 게임 명령 변환 → Room 실행
  구현됨       구현됨        구현됨          구현됨           이후 연동       기반 구현됨
```

메모리 loopback과 선택 빌드의 실제 로컬 소켓으로 `Handshake → 승인 ACK → Ping/Pong → 종료`를 검증합니다. 현재는 게임과 무관하게 정할 수 있는 네트워크 기반을 먼저 보완하고 있습니다. 연결 수락·접속과 송신 완료·정상 종료, 세션 종료 이벤트 연동은 두 저장소의 develop에 PR로 통합했습니다. 이어서 다중 연결 호스트·부하 검증·Protobuf 패킷·구조화 로그를 PR #4~#8로 develop에 통합했습니다. 계정 인증과 전투 판정은 아직 구현하지 않았습니다.

네트워크 송수신은 별도 저장소인 [cpp-network](https://github.com/lemondory/cpp-network)에서 standalone Asio 기반으로 개발합니다. 바이트 송수신·대기량 제한·즉시 종료를 담당하며, 이 저장소의 `server/net/`이 그 위에 게임 세션을 연결합니다. [cpp-db](https://github.com/lemondory/cpp-db)는 드라이버 선택 전의 프로젝트 구조만 준비했습니다.

## 프로젝트 목표

> 마을 → 파티 구성 → 던전 입장 → 전투·목표 수행 → 보상 → 마을 복귀

- **플레이 흐름 구현:** 서버가 이동·공격·피격·쿨다운·보상을 검증하는 MO 액션 RPG를 구현합니다.
- **부하 편차에 대응:** 여러 던전을 병렬 실행하면서 특정 던전의 과부하와 서버 전체의 포화를 구분해 대응합니다.
- **재현 가능한 검증:** Axmol 샘플로 플레이를 확인하고, UI 없는 콘솔 클라이언트로 실제 프로토콜의 부하와 응답성을 측정합니다.

## 확정한 게임·클라이언트 방향

2026-11-28 결정: **Axmol 클라이언트 + 엔진 독립 C++ 권위 서버**, **방 단위 2D 횡스크롤 액션 MO**로 진행합니다. 던파처럼 바닥의 앞뒤 이동과 점프가 있는 전투 방식을 참고하며, 첫 시제품의 범위는 아래로 제한합니다. Axmol 클라이언트 프로젝트는 아직 생성하지 않았습니다.

| 항목 | 첫 시제품 범위 |
| --- | --- |
| 플레이 | 2개 클라이언트가 같은 방에 접속해 이동·공격·피격을 확인 |
| 콘텐츠 | 캐릭터 1종, 기본 공격 1개, 스킬 1개, 몬스터 1종, 방 1개 |
| 표현 | 임시 이미지와 단순 효과로 조작감·판정·동기화를 먼저 검증 |
| 좌표 | 바닥 위치 `(x, y)`와 점프 높이 `h`를 분리하고, 화면 좌표는 클라이언트에서 계산 |
| 권한 | 서버가 위치·공격 가능 여부·적중·피해·쿨다운을 확정; 클라이언트는 입력과 표현·예측·보정 담당 |
| 초기 플랫폼 | 개발 환경인 macOS·Windows 데스크톱부터 검증; 모바일·웹은 후속 범위 |

공통 C++ 모듈은 패킷·직렬화·식별자와 엔진에 독립적인 계산을 공유합니다. Axmol의 Scene·Sprite·렌더링·애니메이션 객체는 클라이언트 안에 둡니다. 같은 C++ 코드를 사용해도 플랫폼 간 결과가 자동으로 같아지는 것은 아니므로 이동·판정은 고정 tick과 정수 단위를 정의하고 테스트 벡터로 검증합니다. 좌표 단위·tick rate·공격 데이터 형식은 시제품 설계에서 확정합니다.

콘텐츠는 화면 표현과 서버 판정 데이터를 구분합니다. 공격 판정 영역·시작 및 종료 tick·경직·넉백은 공통 데이터로 관리하고, 서버 판정을 클라이언트 애니메이션 이벤트에 의존시키지 않습니다. 맵·판정 영역·애니메이션 타이밍 편집 도구의 선택도 초기 연결 시제품에서 작업량을 확인합니다.

Axmol은 [공식 안정 LTS 계열](https://axmol.dev/)을 기준으로 선택하고 클라이언트 착수 시 정확한 버전·커밋을 고정합니다. [공식 확장 목록](https://github.com/axmolengine/axmol/wiki/Extensions)의 애니메이션·UI 도구는 필요와 라이선스를 확인한 뒤 선택합니다. 이 결정은 엔진이나 외부 에셋 설치 완료를 의미하지 않습니다.

진행 순서는 **공통 네트워크 보완 → Axmol 연결 시제품 → 2인 전투 시제품**입니다.

| 일감 | 예정 브랜치 | 완료 기준 |
| --- | --- | --- |
| 구조화 로그 | `feature/structured-logging` | 연결·협상·종료 이벤트, 비동기 JSONL 출력, 큐 상한·유실·출력 실패 집계 |
| 호스트 정상 종료 | `feature/network-graceful-shutdown` | 신규 수락 중단, 수락한 송신의 기한 내 drain, 시간 초과·즉시 취소·중복 요청 검증 |
| 접속·입력 속도 제한 | `feature/network-rate-limits` | 접속·메시지·바이트 속도의 상한과 초과 정책, 정상 연결의 응답 및 자원 반환 검증 |
| 네트워크 검증·통합 | 위 기능별 develop PR | 최신 코드의 플랫폼 CI, 실제 자원 사용 추적·확장 부하, 문서와 통합 상태 확인 |
| Axmol 연결 시제품 | `feature/axmol-client-bootstrap` | 고정 엔진 버전으로 macOS·Windows 빌드, 공통 패킷을 사용한 접속·Handshake·Ping/Pong·종료 |
| 2D 전투 기반 | `feature/side-scroll-combat` | 바닥 좌표·높이, 이동·공격·피격·경직을 엔진 없이 검증 |
| 2인 동기화 시제품 | `feature/axmol-combat-sync` | 두 클라이언트의 같은 방 플레이, 지연 조건에서 입력·예측·보정 및 서버 판정 확인 |

각 일감은 develop을 기준으로 분기하고 PR로 통합합니다. 전투 transport는 현재 TCP를 기준선으로 검증한 뒤 지연·단절 측정으로 확정합니다.

## 개발 방향

기능 개수보다 **경계의 정확성과 측정 가능성**을 우선합니다.

| 원칙 | 의미 |
| --- | --- |
| 상태 소유권을 먼저 정의한다 | 모든 상태에 유일한 변경 주체를 둡니다. 네트워크 콜백에서 게임 상태를 직접 바꾸지 않고 명령과 완료 이벤트로만 연결합니다. |
| 의존성보다 계약을 먼저 검증한다 | transport·DB에 독립적인 실행·종료·소유권 계약을 동시성으로 검증한 뒤 외부 라이브러리를 선택합니다. |
| 측정으로 설계를 고른다 | 평균이 아니라 p99·p99.9 분포와 실패율을 봅니다. 두 설계를 같은 조건에서 돌려 비교합니다. |
| 제안과 결정을 구분한다 | 실험 전 가정치를 확정 사양처럼 쓰지 않습니다. |

## 목표 아키텍처

전투의 권위 상태는 **엔진 독립 C++ 서버**가 소유합니다. Axmol은 입력·화면 표현·예측과 보정을 담당합니다. 마을·파티·영속 데이터 처리와 던전 시뮬레이션은 책임을 분리하며, 배포 단위는 검증 결과에 따라 확장합니다.

```mermaid
flowchart LR
    Client[Axmol 2D 클라이언트] --> Control[마을 · 파티 · 입장 조정]
    Bot[콘솔 부하 클라이언트] --> Control
    Control -->|던전 할당| Runtime[C++ 던전 Room runtime]
    Client -->|전투 입력 · 상태 동기화| Runtime
    Bot -->|동일 전투 프로토콜| Runtime
    Runtime -->|결과 비동기 전달| Persistence[보상 · 영속 데이터 처리]
```

| 설계 주제 | 접근 방식 |
| --- | --- |
| 상태 소유권 | 같은 Room의 상태 변경은 한 번에 하나의 실행 흐름만 담당합니다. |
| 실행 예약 | Room을 특정 스레드에 영구 고정하지 않고 공유 worker 풀에서 실행합니다. |
| 과부하 제어 | 명령 큐 크기와 한 번의 실행량을 제한합니다. 단일 Room의 계산 비용과 노드 수용량은 별도로 관리합니다. |
| 비동기 경계 | 네트워크 I/O·DB 대기가 시뮬레이션을 막지 않도록 명령과 완료 이벤트로 연결합니다. |
| 콘텐츠 제작 | 공통 원본에서 서버·클라이언트 데이터를 생성하고 schema·참조·버전을 검증합니다. |
| 성능 검증 | tick 지연, 입력 응답 p99, 큐 포화, 종료·장애 시 정합성을 확인합니다. |

## 현재 구현 범위

기본 빌드는 C++20·CMake·표준 스레드 라이브러리와 Protobuf 34.0 C++ 생성기·런타임을 사용합니다. 실제 소켓 연결은 선택 빌드이며 cpp-network와 standalone Asio를 고정 커밋으로 사용합니다.

**[Room runtime](server/runtime/room_runtime.cpp)** — transport·DB·게임 규칙에 독립적인 실행 기반입니다.

- **단일 실행권:** 같은 Room의 명령과 tick은 동시에 실행되지 않습니다. 대신 Room을 스레드에 고정하지 않아, 먼저 비는 worker가 준비된 Room을 가져가 실행합니다.
- **명령 큐 상한:** Room마다 대기 명령 수에 상한이 있습니다. 가득 차면 새 명령을 받지 않고 호출자에게 `full`을 반환합니다. 재시도할지 포기할지는 호출자가 정하며, 서버가 명령을 임의로 지우지 않습니다.
- **generation handle:** 종료된 Room의 slot을 재사용할 때 세대 번호를 올립니다. 이전 세대의 handle로 도착한 명령은 `stale_handle`로 거절해, 끝난 Room에 보낸 입력이 같은 자리에 새로 만든 Room에 적용되는 것을 막습니다.
- **실행 예산:** 한 번의 실행에서 처리할 명령 수와 시간에 상한을 둡니다. 상한에 닿으면 남은 명령을 큐 뒤로 보내고 실행권을 넘깁니다. 명령이 몰린 Room 하나가 다른 Room의 실행 순서를 막지 않습니다.
- **tick 예약:** dt를 고정해 논리 시간을 전진시킵니다. 기한을 넘긴 tick은 한 번의 실행에서 한 번만 보충하고, 연속으로 밀리면 다음 보충을 뒤로 미룹니다. 밀린 tick을 한꺼번에 몰아서 실행하지 않습니다.
- **종료와 예외:** 종료 요청이 오면 아직 실행하지 않은 대기 명령을 폐기하고 그 개수를 `discarded`로 집계해 드러냅니다. 게임 로직에서 던진 예외는 해당 Room만 실패 종료시키고 다른 Room의 실행에는 영향을 주지 않습니다.

**[측정 계층](server/runtime/latency_histogram.hpp)** — Room별로 ready 대기, 입력 대기, tick 지연, tick 실행 시간, slice 실행 시간의 분포를 기록합니다. 최댓값 하나만 보면 p99 같은 상위 분위수를 알 수 없기 때문입니다. 실행 중 메모리를 할당하지 않는 고정 크기 히스토그램이며 버킷 오차는 6.25% 이하입니다.

**[측정 하네스](server/apps/room-runtime-bench/main.cpp)** — 서버 응답과 무관하게 정해진 시각에 입력을 보내는 부하 생성기입니다. 응답을 받고 나서 다음 입력을 보내면 서버가 느려질 때 부하도 같이 줄어 과부하가 지표에 드러나지 않습니다. 비싼 Room을 어느 worker에 배치할지 지정해 편향 부하를 재현하고, 정상 Room과 과부하 Room을 나눠서 보고합니다.

**실행 모델 비교 스위치** — 공유 큐(채택 모델)와 스레드 고정 배치(비교 기준)를 같은 실행 계약 위에서 대조합니다.

`room-runtime-demo`는 합성 명령과 tick을 처리하는 프로세스 내부 실행 예제입니다.

**[프로토콜](shared/protocol/)과 [transport](shared/transport/)** — 서로 의존하지 않는 두 라이브러리로 나눴습니다. 프로토콜은 메시지를 바이트로 바꾸는 일만 하고 소켓을 모릅니다. transport는 연결과 프레임 경계만 다루고 메시지 의미를 모릅니다. 그래서 전송 라이브러리를 바꿔도 메시지 정의는 그대로고, 부하 봇은 이 둘만 링크해 서버 코드 없이 붙습니다.

- **경계 검사:** 길이 접두사와 메시지 ID를 검사한 뒤 Protobuf를 파싱합니다. 잘린 필드·누락된 필수 값·크기 및 재귀 깊이 초과를 거절합니다. 알 수 없는 Protobuf 필드는 제한 안에서 허용합니다.
- **공통 스키마:** `shared/protocol/schema/game.proto`에서 C++ 직렬화 코드를 생성합니다. 엔진 독립 DTO와 생성 타입의 변환은 `packet.cpp`에 두고 상호 운용 검사로 검증합니다.
- **enum 거절:** 생성된 enum 검증과 애플리케이션의 허용 범위를 함께 확인하고, 정의하지 않은 상태를 거절합니다.
- **소수를 보내지 않음:** 위치·각도는 정수로 양자화해 보냅니다. NaN은 모든 비교가 거짓이라 범위 검증을 그냥 통과하고, 부동소수 연산 차이로 서버 판정과 클라이언트 예측이 갈릴 수 있습니다.
- **강타입 식별자:** 세션·엔티티·파티 id가 모두 64비트 정수라, 하나를 다른 자리에 넘기면 컴파일은 통과하고 오동작합니다. 타입을 나눠 컴파일 에러로 만듭니다.
- **고정 리틀엔디안:** 구조체를 그대로 복사하지 않습니다. 패딩과 호스트 바이트 순서가 전송 형식에 새어 들어가면 다른 기기에서 다르게 읽힙니다.
- **프레이밍:** TCP는 바이트만 전달하므로 한 번 읽기에 프레임 절반이 오거나 세 개 반이 옵니다. 길이 접두사로 경계를 복원하고, 한도를 넘는 길이를 선언하면 다음 경계를 알 수 없으므로 연결을 끊습니다. **경계 복원이지 무결성 검증이 아닙니다** — payload 바이트가 유실되면 프레이밍만으로는 잡히지 않고, 그건 인증 암호화 계층의 몫입니다.
- **양방향 역압:** 송신 버퍼와 수신 버퍼 모두에 상한이 있습니다. 송신만 제한하면 읽지 않는 상대의 수신 버퍼로 옮겨 쌓일 뿐이라, 한 연결이 노드 전체의 메모리를 먹습니다. 수신이 가득 차면 읽기를 멈추고, 그 정체가 송신 측 `would_block`으로 돌아옵니다.
- **loopback transport:** 소켓과 스레드 없이 메모리로 주고받는 구현입니다. 테스트가 바이트를 언제 몇 개씩 옮길지 직접 정하므로 재조립 버그가 100번에 한 번이 아니라 매번 드러납니다. 나중에 문제가 생겼을 때 프로토콜 버그인지 소켓 버그인지 가르는 기준이기도 합니다.

버전은 연결 시 handshake에서 한 번만 협상합니다. 패킷마다 버전을 실으면 한 연결 안에서 바뀌지도 않는 값에 대역폭을 계속 쓰게 됩니다.

**[서버 세션](server/session/session.cpp)** — 연결마다 버전·build를 확인하고 허용되는 메시지와 종료 시점을 결정합니다. 현재는 정확한 버전/build 일치만 허용하며, 연결 협상 성공은 계정 인증 성공을 뜻하지 않습니다.

- Header+body 전체 패킷을 읽어 잘린 필드·모르는 ID·잔여 바이트를 거절합니다.
- 승인 ACK가 송신 경로에 수락된 후 Active가 됩니다. 송신 공간이 없으면 응답 한 개만 보관하고 입력 처리를 멈춥니다. 송신 수락과 원격 수신은 구분합니다.
- handshake·idle·송신 정체·거절 종료의 기한을 검사하며, 이전 연결·작업의 늦은 이벤트를 토큰으로 무효화합니다.
- core는 프로토콜에만 의존합니다. driver가 시간·frame·송신 결과·종료 이벤트를 직렬로 전달하고, 소켓과 Room을 조립하는 책임은 별도로 둡니다.

`session-demo`는 이 흐름을 loopback 위에서 출력하는 실행 예제입니다. 전투 입력의 시퀀스 검증은 이후 단계입니다.

**[소켓 세션](server/net/socket_session.cpp)** — 위 세션을 cpp-network의 실제 TCP 연결에 붙입니다. 기본 빌드에는 포함되지 않으며 `MO_BUILD_SOCKET_SESSION=ON`일 때만 빌드합니다.

- 연결의 수신·송신 처리와 세션 타이머를 하나의 strand에서 실행해 잠금 없이 직렬화합니다. 소켓 타입을 strand 실행기로 제한해 다른 실행 문맥이 끼어들지 못하게 합니다.
- 세션이 입력을 받을 수 없거나 수신 버퍼 여유가 한 번 읽기 크기보다 작으면 다음 읽기를 허용하지 않습니다. 송신이 막히면 입력 처리도 멈춰 연결별 송수신 대기량을 제한합니다. 이 상한은 프로세스 전체 메모리나 다른 연결의 응답성을 보장하지 않으며, 아래 SocketHost가 연결 수와 전체 논리적 버퍼 예약량을 제한합니다. 프로세스 전체 메모리와 CPU 사용량 상한은 별도 측정 대상입니다.
- 한 번에 처리할 프레임 수와 시간에 상한을 두고, 남은 프레임은 다음 차례로 넘깁니다.
- 거절 ACK를 수락하면 cpp-network의 `close_after_flush`로 로컬 쓰기를 끝내고 종료합니다. 종료 완료 이벤트가 세션을 마무리하므로 송신 대기량을 주기적으로 조회하지 않습니다. 세션의 기존 종료 기한과 즉시 취소 정책은 유지합니다.
- 로컬 송신 수락량과 전체 쓰기 성공량을 각각 집계합니다. 쓰기 완료는 원격 수신·처리 확인을 의미하지 않습니다.

`socket-session-demo`는 localhost의 실제 소켓으로 Handshake·Ping·Pong을 주고받는 예제입니다.

**[다중 연결 호스트](server/net/socket_host.hpp)** — cpp-network Listener와 SocketSession을 조립합니다. 소켓 선택 빌드에서 `mo::socket_host` 타깃을 링크해 사용합니다.

- `HostConfig`의 `max_connections`와 `max_buffer_bytes`를 함께 적용합니다. 세션 하나에 `send_bytes + receive_buffer_bytes + receive_chunk + 최대 출력 패킷 + 최대 출력 프레임`을 예약하고, 연결 한도와 버퍼 예산이 허용하는 세션 수 중 작은 쪽까지만 수락합니다. 동시 송수신으로 상한을 넘는 상황을 막기 위해, 실제 사용량보다 보수적인 예약량을 씁니다.
- 이 값은 **논리적 버퍼 상한**입니다. 컨테이너 여유 공간, 객체·대기열 메타데이터, 커널 소켓 버퍼 및 프로세스 전체 메모리를 포함하지 않습니다. 송신 항목 수는 세션별 `send_messages`와 연결 수로 별도 제한됩니다.
- 상한에 도달하면 accept를 중단합니다. 커널 backlog에서 TCP 연결이 성립해도 아직 세션 등록이나 handshake 승인을 받은 것은 아닙니다. 세션 종료 통지를 받으면 등록을 제거하고 예약량을 반환한 다음 수락을 재개합니다. Listener에서 호스트로 전달 중인 소켓도 최대 한 개입니다.
- 호스트의 등록·해제와 콜백은 한 strand에서 직렬 실행하고, 세션마다 별도 strand를 사용합니다. ID는 호스트 수명 안에서 재사용하지 않으며 세대 토큰도 동일한 고유 값으로 부여합니다. 호스트 재시작을 넘어서는 영속 ID는 아닙니다.
- `stats()`는 일관된 스냅샷으로 활성·누적 연결 수, 수락 중단 횟수와 예약량 최고치를 제공합니다. 이는 연결별 순간 버퍼 사용량이나 지연의 측정값이 아닙니다.
- `close()`는 수락을 멈추고 모든 세션을 **즉시 취소**합니다. 송신 drain은 보장하지 않습니다. Listener와 등록된 모든 세션의 종료 통지를 받은 뒤 `on_closed`를 한 번 호출합니다. 취소 완료 핸들러까지 회수하도록 실행 문맥을 계속 실행해야 합니다.
- 파괴도 종료를 요청하며, 작업이 진행되는 동안 내부 상태를 유지합니다. 콜백의 소유권 순환은 만들지 않습니다. 세션 종료 콜백에서 예외가 발생하면 전체 호스트를 종료하고 원인을 반환합니다.

호스트 검사는 여러 클라이언트의 ID·응답 분리, 연결 수·버퍼 예산에 따른 수락 중단·재개, timeout·거절·잘못된 입력 뒤 용량 반환, 전체 종료, 객체·실행 문맥 수명, 콜백 예외, 잘못된 설정, 동시 종료와 4개 worker에서 반복 접속·해제를 다룹니다. 아래 부하 실행기로 지속 부하와 장애 상황을 재현합니다. 검사 시간과 연결 수를 넘어서는 서비스 수용량은 별도 측정 대상입니다.

송신 대기열 수락·로컬 쓰기 완료·클라이언트 처리 완료는 서로 다릅니다. 현재 송신 기한은 세션 응답이 로컬 송신 대기열에 수락되지 못한 시간을 제한합니다. 응답을 읽지 않는 상대가 일정 시간 안에 반드시 이 기한을 넘는다고 가정하지 않습니다. 게임 상태 처리 지연을 판단할 확인 응답과 재동기화 정책은 snapshot 설계 때 정의합니다.

이동·전투·snapshot 메시지와 양자화 스케일은 아직 없습니다. 첫 시제품 범위는 위와 같이 정했으며, 필요한 필드·범위·정밀도는 2D 전투 기반 설계에서 확정합니다. 배포 후에도 바꿀 수 있지만 규약 버전 갱신과 클라이언트 갱신 또는 호환 처리가 필요합니다. 현재 세션은 서로 다른 버전을 거절하며 구버전 변환 기능은 없습니다.

### 검증

기본 빌드는 [GitHub Actions](https://github.com/lemondory/mo-game-project/actions/runs/37212801519)에서 macOS·Ubuntu·Windows의 Debug/Release와 Linux ASan·TSan, 8개 구성 모두 **CTest 39개를 통과**했습니다. 로컬에서도 macOS Debug·Release·ASan+UBSan·TSan과 Ubuntu 24.04 컨테이너의 GCC 13.3 Debug 구성에서 같은 39개를 통과했고, 작업 깨우기 검사는 macOS Debug와 Linux Debug에서 각각 30회 연속 통과했습니다.

소켓 세션 검사는 10개를 추가해 전체 49개이며, 2026-11-21 로컬 macOS Debug·Release·ASan+UBSan·TSan에서 각각 모두 통과했습니다. 같은 날 고정 의존성 cpp-network의 독립 Debug 테스트 10개도 통과했습니다. 응답을 읽지 않는 클라이언트 검사에서는 실제 요청 처리·송신 정체·대기량 상한·종료 완료를 확인합니다. 커널 버퍼가 특정 시간 안에 차야 한다는 가정은 제거했고, 송신 제한 시간의 정책은 기존 가상 시간 검사로 유지합니다.

초기 소켓 통합 커밋 `278f8ae`는 2026-11-21 [원격 검증](https://github.com/lemondory/mo-game-project/actions/runs/44768364610)에서 macOS·Ubuntu·Windows Debug/Release와 Linux ASan·TSan의 **8개 구성 모두 CTest 49개를 통과**했습니다. 첫 Windows 검사에서는 즉시 종료를 EOF로만 가정한 테스트가 실패했습니다. 서버 종료를 기다릴 때만 연결 리셋도 허용하도록 수정했고, 응답 교환과 거절 ACK 전달·EOF 검사는 유지했습니다. 당시 의존성 cpp-network `75f8f7d`도 [독립 CI 8개 구성](https://github.com/lemondory/cpp-network/actions/runs/44767756982)이 모두 통과했습니다.

종료 이벤트 연동 커밋 `078e3ec`은 cpp-network `66792b0`을 사용해 2026-11-21~22 로컬 macOS Debug·Release·ASan+UBSan·TSan에서 각각 **CTest 49개를 통과**했습니다. 2026-11-22 [원격 소켓 통합 CI](https://github.com/lemondory/mo-game-project/actions/runs/45032390514)도 macOS·Ubuntu·Windows Debug/Release와 Linux ASan·TSan의 8개 구성에서 각각 49개를 통과했습니다. 거절 ACK 검사는 종료 기한을 30초로 설정하고 5초 안에 ACK·쓰기 완료 집계·EOF·종료 통지를 확인해, 기한 만료를 기다리지 않고 완료 이벤트로 끝나는지 검사합니다. 당시 고정한 `6f4af48`은 같은 네트워크 코드에 원격 검증 문서만 추가한 커밋입니다.

다중 연결 호스트는 2026-11-26 로컬 macOS Debug·Release·ASan+UBSan·TSan에서 각각 **CTest 59개를 통과**했습니다. 기존 49개에 호스트 검사 10개를 추가했습니다. 2026-12-12 [원격 소켓 통합 CI](https://github.com/lemondory/mo-game-project/actions/runs/48996282462)의 8개 구성에서도 모두 통과했습니다.

부하 검증 브랜치는 로컬 macOS Debug·Release·ASan+UBSan·TSan에서 각각 **CTest 63개를 통과**했습니다. 호스트까지의 기존 59개에 부하 시나리오 4개를 추가했습니다. 첫 원격 CI에서는 Windows의 `churn`·`burst`가 실패했습니다. Windows의 1ms 대기가 약 15ms로 늘어나 부하 생성기가 매 차례 새 Ping을 만들었고, 일시 연결이 미응답 0개 상태에 도달하지 못해 교체되지 않은 것이 원인이었습니다. 서버의 접속(약 0.3ms)·협상(약 4ms)은 정상이었습니다. 일시 연결이 첫 응답 뒤 새 요청을 만들지 않도록 고치고 접속·협상 지연을 보고서에 추가한 뒤, 2026-12-13 [원격 소켓 통합 CI](https://github.com/lemondory/mo-game-project/actions/runs/49101027591)의 8개 구성에서 모두 통과했습니다.

cpp-network 고정 커밋은 `4488edb`로 올렸습니다. 이전 Listener는 accept 오류 한 번에 수락을 영구히 멈췄고, 호스트는 이를 `listener_error`로 받아 서버 전체를 종료했습니다. 이제 연결 하나만의 실패는 즉시, 파일 기술자 고갈(EMFILE 등)은 10ms~1s 간격으로 재시도하며, 복구할 수 없는 오류에서만 Listener가 종료됩니다. cpp-network는 기술자 한도를 실제로 소진하는 검사를 포함해 원격 8개 구성에서 각각 33개 검사를 통과했고, 이 게임 저장소의 소켓 통합 검사는 바뀌지 않았습니다.

이 결과는 기능·오류 검사이며 실제 네트워크 성능이나 서비스 준비 상태의 검증은 아닙니다.

검증 대상은 실제로 실패할 수 있는 경계입니다.

| 검증 | 확인하는 것 |
| --- | --- |
| 다중 producer | 스레드 6개가 명령 12,000개를 보낼 때 수락 수와 적용 수, ID 집합이 일치하는가 |
| 단일 실행권 | 같은 Room의 명령과 tick이 겹쳐 실행되는 순간이 한 번도 없는가 |
| 병렬 진행 | 서로 다른 Room은 동시에 실행되는가 |
| 실행 순서 | 명령이 몰린 Room이 다른 Room의 차례를 독점하지 않는가 |
| 세션 협상 | handshake 전에 Ping을 거절하고, 버전/build가 맞아야 승인하는가 |
| 응답 정체·종료 | ACK를 중복 생성하지 않고 보류하며, drain 기한과 늦은 완료 이벤트를 처리하는가 |
| 세션 시간 | 가짜 시간으로 기한 경계, idle 갱신, 오래된 timer 거절을 재현하는가 |
| wakeup 유실 | 실행이 끝나는 순간 도착한 명령이 아무도 깨우지 않은 채 큐에 남지 않는가 |
| 수명 | 큐가 가득 찬 상태로 종료할 때 폐기 수가 맞는가, slot 재사용 후 이전 handle이 거절되는가 |
| 종료 경쟁 | 여러 스레드가 동시에 종료를 호출해도 집계가 어긋나지 않는가 |
| tick | 고정 dt와 연속된 tick 번호를 유지하면서 밀린 tick의 보충을 제한하는가 |
| 예외 격리 | 한 Room의 예외가 다른 Room의 실행에 번지지 않는가 |
| 측정 계약 | 히스토그램 버킷 경계와 분위수가 정확한가, 표본 수가 실행 횟수와 일치하는가 |
| 하네스 회계 | Room 여러 개를 동시에 돌린 뒤 수락·처리·폐기 수의 합이 맞는가 |
| 전송 형식 | 다른 기기에서도 같은 바이트로 읽히는가 (고정 리틀엔디안) |
| 잘린 입력 | 메시지를 어느 길이에서 잘라도 거절하는가 |
| 알 수 없는 값 | 모르는 메시지 id와 상태 값을 추측하지 않고 거절하는가 |
| 프레임 재조립 | 바이트를 한 개씩 흘려보내도 보낸 프레임이 그대로 복원되는가 |
| 과대 프레임 | 한도를 넘는 길이 선언에 버퍼를 키우지 않고 연결을 끊는가 |
| 역압 | 읽지 않는 상대 때문에 송신 버퍼가 무한히 자라지 않는가 |
| 무결성 한계 | 프레이밍이 payload 유실을 못 잡는다는 사실이 코드와 일치하는가 |
| 수신 버퍼 상한 | 읽지 않는 상대에게 계속 보내도 수신 측 메모리가 자라지 않는가 |
| enum 전수 검사 | 0~255 모든 값 중 선언한 것만 통과하는가 |
| 양자화 | NaN·무한대·int64 경계 초과를 거절하고, 각도가 wrap 후에도 복원되는가 |

### 측정 결과: 실행 모델 비교

Room 64개 / worker 4개 / 60 Hz / 12초. 비싼 Room 4개(8배 비용)를 고정 배치 모델의 한 worker로 몰았을 때, **영향을 받지 않아야 할 정상 Room**의 tick 지연입니다.

| 실행 모델 | p50 | p90 | p99 | 입력 처리 지연 p99 | 기한 초과 Room |
| --- | --- | --- | --- | --- | --- |
| 공유 worker 풀 | 0.035 ms | 1.2 ms | 1.5 ms | 1.7 ms | 0 |
| 스레드 고정 배치 | 0.043 ms | 1245 ms | 3932 ms | 23.6 ms | 16 |

균일 부하에서는 두 모델이 사실상 같았습니다(tick 지연 p99 0.083 ms 대 0.119 ms). 공유 풀은 균일 부하에서 손해 없이 편향 부하에서만 이득이었습니다. 다만 한 worker의 수요가 1코어를 넘으면 스케줄링으로 해결되지 않고, 전체가 포화하면 공유 풀도 같은 결과가 됩니다.

> 합성 비용 모델, 개발 머신(macOS, Apple silicon 14코어), 단일 실행 기준입니다. 전투·직렬화 비용과 네트워크 구간이 빠져 있어 서비스 수용량 수치가 아닙니다.

## 프로젝트 구조

```text
mo-game-project/
  CMakeLists.txt
  CMakePresets.json         # macOS/Windows/Linux 구성과 sanitizer 프리셋
  cmake/                    # 공통 빌드·toolchain 확인·외부 라이브러리 고정 커밋
  shared/
    protocol/               # 메시지 정의와 바이트 변환 (소켓 의존 없음)
    transport/              # 프레이밍·연결·loopback (메시지 의미 모름)
  server/
    runtime/                # Room 실행기, 명령 큐, 지연 히스토그램
    session/                # 연결 상태·협상·기한·제한된 응답, socket 의존 없음
    net/                    # TCP 세션·다중 연결 호스트 (선택 빌드)
    apps/
      room-runtime-demo/    # 프로세스 내부 실행 예제
      room-runtime-bench/   # 부하·지연 측정 하네스
      session-demo/         # loopback handshake·Ping/Pong 흐름 출력
      socket-session-demo/  # localhost 실제 소켓 handshake·Ping/Pong
      network-load-check/   # 느린 수신자·접속 폭주·끊김·지속 부하 검증
  tests/                    # 동시성·수명·측정 계약 검증
  third-party/              # 로컬 의존성 공간, 게임 Git에서 제외
    cpp-network/            # 독립 저장소, 내부에도 third-party/ 사용
    cpp-db/                 # 독립 저장소, 아직 DB 드라이버 없음
```

예정 구조입니다.

```text
  server/
    apps/edge-control/      # 계정·파티·입장 조정
    apps/world-worker/      # 마을·던전 실행 노드
    domain/                 # party, entry, run 정책
    persistence/            # transaction, 원장, outbox
  shared/
    core/                   # ID, clock, 공통 오류
    simulation/             # 엔진 독립 전투·목표
  clients/unreal/           # Axmol 샘플 클라이언트
  tools/load-client/        # 실제 프로토콜 부하 발생기
  data/ schemas/            # 버전 관리되는 던전·스킬·충돌 데이터
```

의존 방향을 빌드에서 강제합니다. `mo_protocol`과 `mo_transport`는 서로에게도, Room 실행기에도 의존하지 않습니다. 조립은 서버 앱과 봇이 합니다. `simulation`은 transport·DB·Axmol 헤더에 의존하지 않습니다. 네트워크 DTO와 시뮬레이션 명령은 경계에서 변환합니다. 서버와 Axmol 클라이언트는 CMake 기반으로 구성하되 독립적으로 빌드합니다. 서버 빌드가 클라이언트 엔진 설치를 요구하지 않도록 경계를 유지합니다.

## 빌드

macOS에서 C++20을 지원하는 Apple Clang과 CMake 3.25 이상을 설치한 뒤 실행합니다.

```sh
# 먼저 아래 Protobuf 준비 절차로 같은 버전의 생성기와 런타임을 설치합니다.
cmake --preset macos-debug
cmake --build --preset macos-debug
ctest --preset macos-debug
./out/build/macos-debug/room-runtime-demo
./out/build/macos-debug/session-demo
```

`cmake/CheckToolchain.cmake`가 구성 단계에서 C++20 컴파일과 링크를 확인합니다. Windows는 `windows-msvc` 구성에 `windows-debug`/`windows-release` 빌드, Linux는 `linux-debug`/`linux-release`를 사용합니다.

실행 중 버그를 잡는 sanitizer 구성도 함께 준비했습니다.

| 프리셋 | 도구 | 잡는 문제 |
| --- | --- | --- |
| `macos-asan` | AddressSanitizer + UndefinedBehaviorSanitizer | 버퍼 오버런, 해제 후 사용, 메모리 누수, 정의되지 않은 동작 |
| `macos-tsan` | ThreadSanitizer | 두 스레드가 동기화 없이 같은 메모리에 접근하는 데이터 레이스 |

멀티스레드 코드의 데이터 레이스는 일반 테스트에서 우연히 통과하는 경우가 많습니다. ThreadSanitizer는 충돌이 실제로 발생하지 않아도 동기화가 빠진 접근 자체를 찾아내므로, Room 실행기를 만드는 동안 상시로 돌립니다.

실행 모델의 지연 분포를 비교하려면 Release 빌드의 측정 하네스를 사용합니다.

```sh
cmake --build --preset macos-release
./out/build/macos-release/room-runtime-bench --help

# 편향 부하: 비싼 Room을 고정 배치 모델의 한 worker로 집중
./out/build/macos-release/room-runtime-bench \
  --rooms 64 --workers 4 --duration-ms 12000 \
  --tick-hz 60 --input-hz 30 --tick-cost-us 500 --command-cost-us 100 \
  --hot-rooms 4 --hot-multiplier 8 --hot-layout collide \
  --placement shared --json report.json
```

`--placement`를 `shared`와 `fixed`로 바꿔 실행하면 위 비교 결과를 재현할 수 있습니다.

### Protobuf 준비 (기본 빌드에도 필요)

[의존성 manifest](cmake/protobuf-dependency.json)에 Protobuf 34.0과 Abseil 커밋을 고정했습니다. 이미 설치한 패키지는 `protoc --version`이 `libprotoc 34.0`, CMake 패키지 버전이 `34.0.0`이어야 합니다. CMake는 생성기와 런타임의 버전이 다르면 구성을 거절하고, 자동 다운로드하지 않습니다. 새 버전 도입 시 manifest·생성기·런타임을 함께 변경합니다.

패키지가 없다면 저장소 루트에서 아래처럼 별도 경로에 준비합니다. 기존 소스 디렉터리가 있으면 덮어쓰지 말고 커밋을 확인합니다. Windows는 Debug와 Release마다 별도 설치 경로를 쓰고 `--config`를 맞춥니다. 아래는 macOS/Linux의 Debug 예시입니다.

```sh
pb_rev() { python3 -c 'import json,sys; d=json.load(open("cmake/protobuf-dependency.json")); print(d["commit"] if sys.argv[1]=="protobuf" else d["abseil"]["commit"])' "$1"; }
git clone https://github.com/protocolbuffers/protobuf.git third-party/protobuf
git -C third-party/protobuf checkout "$(pb_rev protobuf)"
git clone https://github.com/abseil/abseil-cpp.git third-party/abseil
git -C third-party/abseil checkout "$(pb_rev abseil)"
cmake -S third-party/protobuf -B out/protobuf-build \
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_STANDARD=20 \
  -DCMAKE_INSTALL_PREFIX="$PWD/out/protobuf-install" \
  -Dprotobuf_BUILD_TESTS=OFF -Dprotobuf_BUILD_SHARED_LIBS=OFF \
  -Dprotobuf_MSVC_STATIC_RUNTIME=OFF -Dprotobuf_WITH_ZLIB=OFF \
  -DABSL_PROPAGATE_CXX_STD=ON -Dprotobuf_FORCE_FETCH_DEPENDENCIES=ON \
  -DFETCHCONTENT_SOURCE_DIR_ABSL="$PWD/third-party/abseil"
cmake --build out/protobuf-build --config Debug --parallel 4
cmake --install out/protobuf-build --config Debug
cmake --preset macos-debug -DCMAKE_PREFIX_PATH="$PWD/out/protobuf-install"
```

`protobuf_FORCE_FETCH_DEPENDENCIES`는 시스템 Abseil 대신 지정한 소스를 사용하기 위한 옵션이며, `FETCHCONTENT_SOURCE_DIR_ABSL`로 이미 받은 소스를 전달합니다. CI의 [공통 준비 단계](.github/actions/setup-protobuf/action.yml)도 같은 커밋과 옵션을 사용합니다. 생성 파일 `game.pb.cc/.h`는 빌드 디렉터리에만 생성합니다. 게임 코드와 생성된 코드는 sanitizer 대상이지만, 미리 빌드한 Protobuf·Abseil 내부는 이 검사에서 계측하지 않습니다.

### 소켓 세션 통합 빌드 (선택)

현재 브랜치의 cpp-network 고정 커밋 `4488edb`는 원격 `develop`에 통합돼 있습니다. 아래 원격 clone 절차로 준비하거나, 기존 로컬 worktree에서는 다음과 같이 구성합니다.

```sh
# out/game-network-load에서 실행. 기존 작업 트리는 유지합니다.
cmake --preset macos-debug -B ../game-load-debug -DMO_BUILD_SOCKET_SESSION=ON \
  -DMO_CPP_NETWORK_SOURCE_DIR="$PWD/../network-develop" \
  -DCPP_NETWORK_ASIO_ROOT="$PWD/../../third-party/cpp-network/third-party/asio"
cmake --build ../game-load-debug --parallel 4
ctest --test-dir ../game-load-debug --output-on-failure --no-tests=error
```

실제 TCP 소켓으로 세션을 검증할 때만 필요합니다. 기본 빌드는 아래 준비 없이 동작합니다. 외부 라이브러리는 자동으로 내려받지 않습니다. [cmake/network-dependencies.json](cmake/network-dependencies.json)의 cpp-network 커밋과 로컬 HEAD가 다르면 구성을 거절하며, Asio는 헤더의 버전을 검사합니다. 자동 검사는 두 저장소 모두 기록된 커밋을 가져옵니다. 로컬 작업 트리의 수정 여부까지 강제하지는 않습니다.

아래 clone 절차는 처음 준비할 때만 사용합니다. 이미 저장소가 있다면 변경 사항을 보존하고 필요한 커밋이 준비되었는지 확인합니다. cpp-network의 고정 커밋은 원격에 먼저 푸시되어 있어야 합니다.

```sh
rev() { python3 -c "import json,sys; print(json.load(open('cmake/network-dependencies.json'))[sys.argv[1]]['commit'])" "$1"; }

git clone https://github.com/lemondory/cpp-network.git third-party/cpp-network
git -C third-party/cpp-network checkout "$(rev cpp-network)"
git clone https://github.com/chriskohlhoff/asio.git third-party/cpp-network/third-party/asio
git -C third-party/cpp-network/third-party/asio checkout "$(rev asio)"

cmake --preset macos-debug -B out/socket-macos-debug -DMO_BUILD_SOCKET_SESSION=ON
cmake --build out/socket-macos-debug
ctest --test-dir out/socket-macos-debug --output-on-failure --no-tests=error
./out/socket-macos-debug/socket-session-demo
```

라이브러리를 올릴 때는 하위 저장소에서 새 커밋을 만든 뒤 manifest의 커밋을 함께 바꿉니다. CMake는 로컬 작업을 덮어쓰지 않도록 하위 저장소를 되돌리지 않습니다. `third-party/`는 게임 저장소에서 제외되며, [cpp-db](https://github.com/lemondory/cpp-db)는 아직 게임 빌드에 쓰이지 않습니다.

## 진행 계획

| 단계 | 내용 | 상태 |
| --- | --- | --- |
| P0 | 기술 위험 확인: transport 후보 실험, Axmol 연동 가능성, 플랫폼 빌드 | 플랫폼 빌드 CI 통과, Asio TCP 경로 구현. Axmol 연동·최종 전투 transport 검증 남음 |
| P1 | 런타임과 측정 기반: Room 실행기, 지연 분포, session 소유권, 부하 발생기 | 실행기·세션·소켓·다중 연결·부하 검사·Protobuf 패킷·구조화 로그 구현, 원격 8개 구성 검증과 develop 통합 완료. 호스트 정상 종료·속도 제한 남음 |
| P2 | UI 없이 끝까지 플레이: 파티·입장·전투·보상 영속화를 콘솔로 완주 | 미착수 |
| P3 | 부하와 장애를 포함한 수평 확장: Directory·lease·배치·drain·노드 장애 | 미착수 |
| P4 | Axmol 샘플 완성: 예측·보정·재접속 UX와 클라이언트 지표 | 미착수 |
| P5 | 서비스 준비: fuzz·soak·인증·배포·복구 runbook과 출시 게이트 | 미착수 |

게임 입력을 연결하기 전에 공통 네트워크 작업을 다음 순서로 진행합니다. 선행 기능은 플랫폼 CI를 확인하고 2026-11-26 develop에 PR을 통한 fast-forward로 통합했습니다. 커밋 SHA와 고정 의존성을 보존했으며 새 구간에 merge commit은 없습니다. 큰 작업별 브랜치와 worktree를 유지하고, main 승격·버전 태그·배포는 별도 단계입니다.

| 작업 | 저장소·브랜치 | 상태 |
| --- | --- | --- |
| 연결 수락·접속 | cpp-network / [PR #1](https://github.com/lemondory/cpp-network/pull/1) | develop 통합, 원격 8개 구성 각각 21개 통과 |
| 송신 완료·기한이 있는 종료 | cpp-network / [PR #2](https://github.com/lemondory/cpp-network/pull/2) | develop 통합, 원격 8개 구성 각각 31개 및 일반 빌드의 설치 소비자 2개 통과 |
| 수락 오류 복구 | cpp-network / [PR #3](https://github.com/lemondory/cpp-network/pull/3), [PR #4](https://github.com/lemondory/cpp-network/pull/4) | develop 통합, 원격 8개 구성 각각 33개 및 설치 소비자 2개 통과(Windows는 기술자 소진 검사 제외) |
| 소켓 세션·종료 이벤트 연결 | 게임 / [PR #2](https://github.com/lemondory/mo-game-project/pull/2), [PR #3](https://github.com/lemondory/mo-game-project/pull/3) | develop 통합, 원격 8개 구성 각각 49개 검사 통과 |
| 다중 연결 관리 | 게임 / [PR #4](https://github.com/lemondory/mo-game-project/pull/4) | develop 통합, 원격 8개 구성 각각 59개 검사 통과 |
| 다중 연결 검증 | 게임 / [PR #5](https://github.com/lemondory/mo-game-project/pull/5) | develop 통합, 원격 8개 구성 각각 63개 검사 통과 |
| Protobuf 네트워크 검사 | 게임 / [PR #7](https://github.com/lemondory/mo-game-project/pull/7) | develop 통합, 원격 8개 구성 각각 소켓 75개·기본 45개 검사 통과 |
| 구조화 로그 | 게임 / [PR #8](https://github.com/lemondory/mo-game-project/pull/8) | develop 통합, 원격 8개 구성 각각 소켓 85개·기본 51개 검사 통과 |
| 호스트 정상 종료 | 게임 / feature/network-graceful-shutdown (예정) | 서버 전체 drain과 공통 종료 기한 보완 |
| 접속·입력 속도 제한 | 게임 / feature/network-rate-limits (예정) | 요청량에 따른 CPU 점유 제한 정책과 검증 |

네트워크 보완·검증 이후 Axmol 연결 시제품을 만들고, 확정한 첫 전투 범위의 이동·공격 입력과 상태 동기화를 설계해 게임 명령을 Room에 연결합니다.

### 다중 연결 부하 검증

[network-load-check](server/apps/network-load-check/main.cpp)는 localhost에 실제 호스트와 클라이언트를 띄웁니다. 소켓 선택 빌드에 포함되며, CTest에 제어 패킷 검사 네 개와 snapshot 검사 네 개가 포함됩니다. CTest는 빌드 디렉터리에 `network-load-<시나리오>.json`을 남기고 소켓 CI는 이를 산출물로 보관합니다.

| 시나리오 | 재현·검증 범위 |
| --- | --- |
| `isolation` | 절반은 정상 요청, 절반은 handshake 후 수신 중단. 느린 연결의 실제 프레임 처리·송신 대기와 모든 정상 연결의 응답 진행을 함께 확인 |
| `burst` | 연결 한도를 채운 뒤 한도의 두 배인 추가 클라이언트가 동시에 접속. TCP backlog와 세션 승인을 구분하고, 용량 반환 뒤 모든 대기 클라이언트의 응답을 확인 |
| `churn` | 정상 연결을 유지하며 나머지를 반복 접속·종료. 일부는 불완전 프레임을 보낸 뒤 끊어 서버의 invalid_packet 종료 경로도 확인 |
| `soak` | 한도만큼 연결을 유지하며 지정한 시간 동안 정상 요청을 지속 전송 |

정상 클라이언트는 응답과 독립적인 10ms 간격으로 요청을 시도합니다. 부하 생성기가 밀리거나 연결별 미응답 요청 128개·출력 버퍼 한도에 도달하면 `skipped`로 집계하고 밀린 요청을 무한히 쌓지 않습니다. 느린 클라이언트의 출력도 한 번에 Ping 256개로 제한합니다. 접속·처리·종료 대기에는 기한이 있습니다.

검사는 연결 수·전체 예약량·개별 송수신 최고치, 응답 순서·누락, 종료 통지 횟수 및 최종 활성 연결·예약량 0을 판정합니다. 처리량이나 특정 p99 지연을 통과 기준으로 삼지는 않습니다. 작은 송신 큐로 `would_block` 경로를 재현하며, 특정 시각에 커널 버퍼까지 가득 찬다고 가정하지 않습니다.

```sh
# 위 소켓 빌드와 같은 의존성을 지정해 Release로 구성
cmake --preset macos-release -B ../game-load-release -DMO_BUILD_SOCKET_SESSION=ON \
  -DMO_CPP_NETWORK_SOURCE_DIR="$PWD/../network-develop" \
  -DCPP_NETWORK_ASIO_ROOT="$PWD/../../third-party/cpp-network/third-party/asio"
cmake --build ../game-load-release --parallel 4
ctest --test-dir ../game-load-release -L network_load --output-on-failure
mkdir -p ../network-load-results
../game-load-release/network-load-check --scenario soak --duration-ms 120000 \
  --connections 32 --workers 4 --json ../network-load-results/soak.json
```

`--scenario`는 위 네 가지이며, `--duration-ms`는 500~600000, `--connections`는 4~256, `--workers`는 1~16입니다. `--snapshot-entities`는 0(기존 Ping/Pong) 또는 1~256이며 기본값은 0입니다. 나머지 기본값은 soak·1000ms·8연결·4worker입니다. 실행 환경의 파일·소켓 한도도 충분해야 합니다.

`duration_ms`는 부하 단계의 실제 시간이며 요청·응답 집계에는 준비와 마무리 단계도 포함됩니다. 전체 응답 수를 이 시간으로 나눈 값을 처리량으로 해석하면 안 됩니다.

JSON의 `scheduled = sent + skipped`, `sent = responses`, `cancelled = 0`을 검증합니다. `sent`는 부하 생성기에 수락한 정상 요청 수이며, 실제 응답으로 전달을 확인합니다. `response_latency_*`는 전송한 요청의 예약 시각부터 응답까지로, 건너뛴 요청은 포함하지 않습니다. 분위수는 히스토그램 버킷 상한이며 `latency_overflows`도 함께 기록합니다. `slow_written_bytes`와 느린 세션의 프레임·송신 대기 수치는 정상 응답 지표에서 분리합니다.

Protobuf 전환 전(v1)의 로컬 Release 확장 실행 결과는 다음과 같습니다. worker는 4개, 서버의 세션별 송신 큐는 22바이트·1항목으로 설정해 역압 경로를 자주 통과시켰습니다. 원본 JSON은 로컬 `out/network-load-results/`에 보관합니다.

| 시나리오 | 부하 시간 | 최대 활성 연결 | 전송 요청 / 응답 | 생성 단계 건너뜀 | 수락 / 종료 연결 |
| --- | --- | --- | --- | --- | --- |
| isolation | 10초 | 16 | 8,001 / 8,001 | 7 | 16 / 16 |
| burst | 5초 | 32 | 8,080 / 8,080 | 0 | 96 / 96 |
| churn | 10.001초 | 16 | 23,627 / 23,627 | 0 | 15,616 / 15,616 |
| soak | 120초 | 32 | 383,932 / 383,932 | 100 | 32 / 32 |

모든 실행에서 최종 활성 연결과 예약량은 0이었습니다. isolation의 느린 세션에서는 172,460개 프레임 처리와 송신 대기 170,122회를 관측하면서 정상 요청 8,001개가 모두 응답됐습니다. churn은 15,600회 교체 중 불완전 프레임에 의한 종료 7,800회를 확인했습니다. 이 수치는 해당 로컬 실행의 결과이며 재실행 시 달라집니다.

이 실행은 같은 프로세스의 localhost 검사입니다. `max_buffer_bytes`와 보고하는 예약량은 논리적 버퍼 상한이며 RSS나 커널 메모리 상한이 아닙니다. 실제 망의 지연·손실과 수시간 이상의 서비스 부하는 별도 검증이 필요합니다.

### Protobuf v2와 스냅샷 검사

패킷 형식은 **`u32 LE payload 길이 | u16 LE 메시지 ID | Protobuf 본문`**입니다. 길이는 ID와 본문을 포함하며 길이 접두사 자체는 제외합니다. `wire_version=2`이고 이전 v1 고정 배치와 호환되지 않습니다. 클라이언트와 서버를 함께 갱신해야 합니다. 유효한 v2 Handshake의 버전 불일치는 거절 ACK로 알리지만, v1 본문은 형식 오류로 종료될 수 있습니다.

| ID | 메시지 | 방향·용도 |
| --- | --- | --- |
| 1 / 2 | Handshake / HandshakeAck | 버전·빌드 협상과 결과 |
| 3 / 4 | Ping / Pong | 왕복 응답 검사 |
| 5 | StateSnapshot | 서버 → 클라이언트, tick·처리 입력 번호·개체 목록 |
| 0xF001 | SnapshotProbe | 클라이언트 → 서버, 합성 snapshot 요청 전용 |

제어 패킷은 ID를 포함해 32바이트, snapshot은 16KiB, 개체 목록은 256개, Protobuf 재귀 깊이는 16으로 제한합니다. 빈 snapshot은 유효하며 probe 요청 개수는 1~256입니다. 필수 값은 proto3 `optional`의 존재 여부로 확인하므로 0과 누락을 구분합니다. 개체 ID 중복·0, 정의되지 않은 상태, 좌표·높이·HP 범위 오류를 거절합니다. 반복 개수는 생성 parser가 개체를 할당하기 전에 검사합니다. 향후 필드 삭제 시 번호를 `reserved`로 남기고 재사용하지 않습니다.

`session::Config::enable_snapshot_probe`는 기본 `false`입니다. 네트워크 검사에서만 켜며, 수신 버퍼를 최대 프레임+수신 chunk 이상, 송신 큐를 최대 프레임 이상으로 설정해야 합니다. 호스트 버퍼 예약량에도 이 최대 크기를 반영합니다. 이 예약량에는 Protobuf/DTO의 일시적 파싱·인코딩 객체와 allocator overhead, 커널 메모리는 포함하지 않습니다.

합성 응답의 tick·처리 입력 번호는 요청 번호를 그대로 사용합니다. 개체의 바닥 좌표·점프 높이·HP는 전송 검사용이며 실제 게임 상태·입력 처리·단위가 아닙니다. 이 경로는 계정 인증이나 전투 프로토콜을 구현한 것이 아닙니다.

```sh
# 소켓 선택 빌드 뒤 실행 (build 경로는 사용하는 구성에 맞게 변경)
ctest --test-dir out/socket-macos-debug --output-on-failure
./out/socket-macos-debug/network-load-check --scenario soak \
  --snapshot-entities 256 --duration-ms 30000 --connections 16 --workers 4 \
  --json snapshot-soak.json
./out/socket-macos-debug/network-load-check --scenario isolation \
  --snapshot-entities 256 --duration-ms 10000 --connections 16 --workers 4
```

JSON의 `snapshot_packet_bytes`는 관측한 snapshot 패킷 최대 크기(ID 포함, 길이 접두사 제외), `snapshot_entities`는 요청 개수입니다. 제어 모드는 둘 다 0입니다. 크기별 왕복 검사, 생성 타입과 DTO 상호 운용, 필수 값·잘못된 enum·깊은 입력·과다 반복 거절, 실제 TCP 분할·합쳐짐·역압·기본 비활성화·종료를 자동 검사합니다.

2026-11-29 로컬 macOS Debug·Release·ASan+UBSan·TSan에서 각각 **75개 검사 통과**. 고정 Protobuf·Abseil 소스에서 CI와 같은 옵션으로 정적 라이브러리를 빌드한 구성도 별도로 검사했습니다. 2026-12-13 [원격 소켓 통합 CI](https://github.com/lemondory/mo-game-project/actions/runs/49101214058)의 8개 구성에서 각각 75개, [기본 빌드 CI](https://github.com/lemondory/mo-game-project/actions/runs/49101208424)의 8개 구성에서 각각 45개를 통과했습니다. Windows·Linux의 Protobuf 준비 단계도 이 실행에서 확인했습니다.

Release 확장 실행은 4worker, 최대 16연결, 256개 개체(6,090바이트 패킷, 접두사 포함 6,094바이트)로 진행했습니다. JSON과 검사 로그는 로컬 `out/protobuf-network-results/`에 보관합니다.

| 시나리오 | 부하 시간 | 정상 요청 / 응답 | 건너뜀 / 취소 | 정상 응답 p99 |
| --- | --- | --- | --- | --- |
| soak | 30초 | 48,016 / 48,016 | 0 / 0 | 4.863ms |
| isolation (정상 8 + 느린 8) | 10초 | 8,008 / 8,008 | 0 / 0 | 4.607ms |

두 실행 모두 최종 활성 연결·버퍼 예약량은 0입니다. isolation의 느린 연결에서 송신 대기 624회를 관측하면서 정상 연결은 응답을 계속 받았습니다. 같은 프로세스의 localhost 측정이며 실제 망·수시간 부하 성능을 보장하지 않습니다. 프로토콜 상한은 합성 데이터와 별개로 최댓값 좌표·높이·HP를 가진 256개 개체(7,444바이트)의 왕복으로도 검사했습니다.

### 구조화 로그

[mo::logging](server/observability/log.hpp)은 네트워크·Protobuf에 의존하지 않는 공통 로그 모듈입니다. 현재 이벤트 연결은 소켓 어댑터에 두며 세션 코어와 Room 실행기는 로그 출력을 호출하지 않습니다. `SocketConfig::logger`에 앱이 소유하는 logger를 주입합니다. 기본값은 미설정이며, `socket-session-demo`는 표준 로그 스트림(`std::clog`)으로, 부하 실행기는 `--log-file`을 지정했을 때 파일로 출력합니다.

| 이벤트 | 시점·내용 |
| --- | --- |
| `host_started` | 수락 시작 |
| `connection_accepted` | 수락한 소켓의 세션 구동 시작, host·session·generation 식별자 |
| `handshake_accepted` | 승인 ACK의 로컬 송신 큐 수락 후 활성 상태 전환. 상대 수신 확인은 아님 |
| `handshake_rejected` | 버전·빌드 불일치로 거절 결정. ACK 전송 완료와 별개 |
| `session_closed` | 전송 계층 종료 통지, 세션·transport 종료 사유, 오류 category/code, 누적 프레임·바이트·송신 대기 횟수 |
| `host_stopping` / `host_closed` | 종료 시작 / listener와 모든 세션 정리 완료, 수락·종료·수락 중단 횟수와 활성 연결·예약량 |

로그는 JSONL(한 줄에 JSON 객체 하나), `schema=1` 형식입니다. `timestamp_us`는 큐 수락 시 Unix 시각이며 시계 보정으로 역행할 수 있습니다. `run_id`는 프로세스 ID·생성 시각·프로세스 내 logger 번호를 조합하고, `sequence`는 해당 logger가 수락한 순서입니다. 같은 파일에 여러 실행을 append해도 `run_id + host_id + session_id + generation`으로 흐름을 구분합니다. 여러 머신의 중앙 수집에서는 배포 노드 식별자를 수집기에서 추가해야 합니다.

`debug/info/warning/error/off` 최소 수준을 설정할 수 있습니다. 정상 수락·종료는 info, 규약 거절·잘못된 패킷·시간 초과는 warning, 전송 또는 호스트 오류는 error입니다. event·reason·error category는 최대 48바이트의 ASCII 식별자이며 긴 값은 잘림 표시(`truncated`), 비 ASCII 바이트는 `?` 치환 정책을 사용합니다. JSON의 따옴표·제어 문자는 escape합니다. 자유 형식 메시지·패킷 본문·nonce·주소·계정 정보는 기록하지 않습니다.

반복되는 Ping·Pong·snapshot과 송신 대기는 건별로 출력하지 않습니다. 종료 시 누적 통계로 남겨 패킷 수에 비례한 로그 증가를 막습니다. 잘못된 접속이 대량 발생하는 상황의 접속·입력 속도 제한은 다음 별도 일감입니다.

**큐와 실패 정책:** 생성 시 고정 크기 Record 큐를 할당합니다(기본 1,024개, 허용 1~65,536개). 생산자는 큐 갱신의 짧은 mutex 구간만 통과하고 동적 할당·JSON 변환·출력 I/O·큐 공간 대기를 하지 않습니다. lock-free나 실시간 실행을 보장하는 구조는 아닙니다. 큐가 가득 차면 중요도와 관계없이 새 로그를 버립니다. 수락한 로그는 전용 worker 하나가 순서대로 출력하며, sink 예외나 실패를 네트워크로 전파하거나 재시도하지 않습니다.

`stats()`로 `accepted`, `written`, `write_failed`, `flush_failed`, `filtered`, `dropped_full`, `dropped_closed`, `queued`, `peak_queued`를 확인합니다. 실행 중 각 카운터는 개별 스냅샷이며, 생산자와 logger 종료 후에는 `accepted = written + write_failed`, `queued = 0`입니다. 종료 뒤의 `write`도 `dropped_closed`로 집계합니다. 오류 집계 자체를 같은 logger에 다시 넣지 않아 재귀적인 로그 폭주를 피합니다. 이 큐는 호스트의 네트워크 버퍼 예약량과 별도이며 진행 중 출력 한 개·JSON 문자열·stream 내부 버퍼도 별도입니다.

**종료와 소유권:** 앱이 logger를 소유한 채 호스트 종료 통지와 I/O worker 정리를 먼저 마친 뒤, 네트워크 worker 밖에서 `logger.close()`를 호출합니다. close는 새 로그를 거절하고 이미 수락한 로그를 출력·flush한 다음 worker를 join하며, 중복·동시 호출도 지원합니다. 느리거나 멈춘 sink의 I/O는 안전하게 강제 취소할 수 없으므로 close의 완료 기한은 보장하지 않습니다. sink 내부에서 close를 호출하면 안 됩니다. logger 파괴와 공개 함수 호출을 겹치지 않게 하고, 빌린 stream은 logger보다 오래 유지해야 합니다.

파일 sink는 append하며 매 레코드의 flush를 worker에서 수행합니다. flush는 디스크 영속화(fsync) 보장이 아닙니다. 파일 열기 실패는 앱 시작 단계에서 예외로 알리고, 실행 중 출력 실패는 카운터로 드러냅니다. 중앙 수집·검색·보관 정책과 파일 rotation은 배포 단계에서 구성합니다. 현재 직접 파일 출력은 외부 rotation에 맞춰 파일을 다시 여는 기능이 없으므로, 운영 수집에는 stdout/stderr sink 또는 수집기용 sink를 사용합니다.

```sh
# 소켓 선택 빌드 후 실행. 경로는 자신의 빌드 디렉터리에 맞춥니다.
./out/socket-macos-debug/socket-session-demo
./out/socket-macos-debug/network-load-check --scenario churn \
  --snapshot-entities 256 --duration-ms 5000 --connections 16 --workers 4 \
  --log-file network-events.jsonl --json network-report.json
ctest --test-dir out/socket-macos-debug -R 'logging|socket_session.demo' --output-on-failure
```

부하 결과 JSON은 `logs_accepted`, `logs_written`, `logs_dropped`, `log_write_failures`, `log_flush_failures`도 기록합니다. `passed`는 네트워크 정합성 판정이므로 로그 상태는 별도로 확인합니다. 로그를 켠 부하 검사는 CI에 포함되며 `.jsonl`도 산출물로 보관합니다. 단위 검사는 escape·append·수준 필터·포화·출력 예외·종료 flush 실패·동시 생산/종료를, TCP 검사는 생명주기 순서·식별자·거절/시간 초과 사유·느리거나 실패하는 sink의 격리를 확인합니다.

2026-12-13 [원격 소켓 통합 CI](https://github.com/lemondory/mo-game-project/actions/runs/49101214067)의 8개 구성에서 각각 85개, [기본 빌드 CI](https://github.com/lemondory/mo-game-project/actions/runs/49101214074)의 8개 구성에서 각각 51개를 통과했습니다. 로그 출력은 부하 검사와 함께 Windows·Linux·macOS에서 실행됩니다.

## 아직 확정하지 않은 것

확정된 것은 엔진 독립 C++ 서버 + Axmol 기반 2D 클라이언트, 방 단위 횡스크롤 액션 MO 방향과 개발 환경입니다. 아래는 측정·결정 전의 제안입니다.

- 전투 입력·snapshot의 최종 전송 방식(TCP 유지 / UDP 기반 GameNetworkingSockets). 직렬화는 Protobuf로 시작하며, 연결 협상과 합성 snapshot은 cpp-network(standalone Asio, TCP)로 검증합니다
- 첫 시제품은 2인으로 검증합니다. 최종 파티 정원(4인 PvE 후보), tick rate(30/60 Hz 대조 예정), snapshot 주기는 측정 후 결정합니다
- 영속 계층(PostgreSQL 제안), 장애 시 던전 중단·입장 자원 복구 정책
- Room 실행기의 최종 구현 — 공유 worker 풀을 기준으로 후보를 비교할 예정

<!-- ACK(Acknowledgment): 확인 응답. handshake: 연결 규약을 확인하는 접속 협상. -->
<!-- TCP(Transmission Control Protocol): 순서 있는 신뢰성 바이트 스트림 전송 규약. -->
<!-- snapshot(스냅샷): 특정 시점의 게임 상태 데이터. strand: 처리를 한 번에 하나씩 실행하는 Asio 실행 수단. -->
<!-- ASan(AddressSanitizer): 메모리 오류 검사. UBSan(UndefinedBehaviorSanitizer): 정의되지 않은 동작 검사. -->
<!-- TSan(ThreadSanitizer): 스레드 간 데이터 경합 검사. CI(Continuous Integration): 변경마다 수행하는 자동 빌드·검사. -->
