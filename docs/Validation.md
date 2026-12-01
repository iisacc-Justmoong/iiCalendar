# 검증

> 아래 과거 `build/` 설치 경로와 로그는 당시 검증 기록이다. 현재 테스트의 임시 설치·빌드 경계는 [BuildLayout.md](BuildLayout.md)를 따른다.

## Python 계정 API (2026-11-19)

선택형 pybind11 확장을 macOS arm64에서 빌드하고, Python 테스트에서 모의
Google·Microsoft·사용자 제공 연결, 일정 조회, 자격 증명 없는 복원, 오류 코드,
콜백 수명과 동시 작업 공간 교체를 확인한다. 격리 설치된 모듈에서도 동일한
검사를 실행한다. 실제 계정 인증과 Apple 권한 대화상자는 실행하지 않는다.

## 범용 계정 작업 공간 (2026-11-19)

범용 작업 공간에서 모의 Google·Microsoft 및 사용자 제공 공급자를 연결하고,
소유자 격리, 문서 복원, 작업 공간 교체 중 요청 폐기와 기존 iisacc 호환 경로를
검사한다. 설치 소비자는 직접 사용하는 SQLite를 명시적으로 링크한다. 이 검사는
실제 OAuth 계정 인증이나 운영 서비스와의 동기화를 검증하지 않는다.

## SDK 독립 경계와 메모리 저장소 (2026-10-28)

macOS arm64에서 iiAccountManager와 iiFileProvider 검색을 비활성화해 본체를
구성·빌드하고, CTest 14/14를 통과했다. 계정 세션·토큰 교체·타 계정 거부,
SHA-256의 빈 입력·`abc`·다중 블록 표준 벡터, 메모리 SQLite 연결의 소유권과
기존 캘린더 도메인 계약이 포함된다. Apple 권한/네이티브 검사와 설치 소비자
실행은 이 검사에서 제외했다. 검사의 기존 60초 제한은 유지했다.

별도 파일 소비자는 격리 설치된 iiCalendarIntegration와 iiFileProvider Native 0.9.0을
연결해 파일 데이터베이스 회귀와 계정 문서 저장·복원 검사 2/2를 재시도에서
통과했다. 첫 시도에서는 두 검사 모두 기존 60초 제한에 걸렸으며, 파일 계정
검사 중 수집한 표본은 테스트 본문 이전의 `_dyld_start`만 보였다. 원인은
확정하지 않았다. 재시도의 소요 시간은 각각 35.71초와 10.46초였다. 설치된
라이브러리의 미해결 심볼에는 iiFileProvider·iiAccountManager가 없었고,
두 SDK와 Qt 검색을 차단한 별도 설치 소비자는 빌드만 확인했다.
새 패키지에 다시 링크한 계정 SDK 브리지는 첫 시도에서 기존 30초 제한에
걸렸고, 같은 조건의 재시도에서는 23.43초에 통과했다. 원인은 확인되지 않았다.

## 주입된 SQLite 연결의 저장 계약 (2026-10-28)

macOS arm64에서 연결 주입 구현을 전체 빌드한 후 계정 SDK 경계, 기존 계정
저장, 기존 파일 저장, 주입된 메모리 저장의 CTest 4개가 통과했다. 메모리
검사는 일정 생성·조회·삭제, Store 파괴 이후 호출자가 보유한 연결의 수명,
null 연결·레지스트리 거부 및 다른 데이터베이스의 보존을 확인했다. 파일
저장과 계정 저장은 iiFileProvider가 `resources/`에 만든 임시 디렉터리에서
실행했다. 기존 60초 제한을 유지했으며 실제 계정·앱 실행은 수행하지 않았다.
이 검사는 파일 제공자 의존성을 분리하기 전의 중간 구성에 대한 기록이다.

## 계정 브리지의 독립 소비자 검증 (2026-10-28)

계정 SDK 검색을 비활성화한 macOS arm64 구성에서 전체 빌드를 마쳤다.
계정 경계 검사와 계정 저장 검사 2개가 통과했으며, 저장 검사는 기존 60초
제한 안에서 54개 조건을 확인했다. 별도로 구성한 소비자는 설치된
iiAccountManager 0.2.10, iiFileProvider Native 0.9.0 및 격리된 iiCalendarIntegration
패키지를 조합해 합성 로컬 로그인·실효 만료·로그아웃 검사 1개를 기존 30초
제한 안에서 통과했다. 실제 계정이나 외부 서비스를 사용하지 않았다.
Qt와 계정 SDK 검색을 끈 설치 소비자는 컴파일했으며 실행하지 않았다.
이 검사는 파일 제공자 의존성을 분리하기 전의 중간 구성에 대한 기록이다.

## iisacc 필수 계정과 외부 계정 연결 (2026-10-16, 0.2.0)

macOS arm64 Debug에서 Qt 검색을 비활성화한 네이티브 빌드와 libcurl OFF 빌드를
검증했다. 각 구성은 계정·Microsoft Graph·기존 도메인·외부 제공자·설치 소비자를
포함한 CTest 15/15이다. 계정 계약 검사 52개와 Microsoft 제공자 검사 29개가
포함된다. 설치 소비자는 Qt6와 iiAccountManager 검색을 명시적으로 금지하고,
설치된 공개 헤더·정적 라이브러리·CMake export만으로 새 계정 API를 빌드·실행한다.

- 검증: accounts; 범위: iisacc 인증 필수, 기본 계정 보호, 선택적 userId, 소유자·제공자별 ID 격리, 동일 세션 갱신, 계정 전환·만료·로그아웃 정리, 연결 비활성화·복원, 다른 소유자의 문서 거부
- 검증: 계정 자격; 범위: Google OIDC·Microsoft Graph 프로필 조회, 새 토큰의 원래 외부 계정 바인딩, 다른 계정 토큰 거부, rate-limit 시 기존 데이터 보존, 인증 오류 시 해당 계정만 정리
- 검증: 늦은 응답; 범위: 소유자 교체, 같은 외부 ID의 연결 교체, 제공자 시작 중 비활성화·즉시 재활성화 뒤 이전 요청의 데이터 재게시 차단
- 검증: 연결 저장; 범위: iiFileProvider를 통한 파일 저장·읽기, iisacc origin/subject 귀속, 토큰·앱 세션 ID 제외, 복원 후 제공자 재연결 필요
- 검증: external_microsoft; 범위: 목록 페이지·헤더·ID 인코딩, 반복 회차·소수초·시간대·종일 일정·DST 25시간·알림 변환, 취소 제외, HTTP 오류 분류, 중복·상한·반복/외부 페이지·헤더 주입 거부
- 검증: iisacc_bridge; 범위: 실제 iiAccountManager 0.2.9와 합성 loopback 로그인 서비스, 표시용 프로필 비인증, 검증된 세션·실효 만료 전달, 외부 연결 소유자 바인딩, clear() 후 정리

인증 브리지 검사는 Qt가 있는 별도 호스트 구성 `build/accounts-bridge`에서 1/1을
실행한다. 네이티브 라이브러리의 Qt 의존성을 추가하는 구성이 아니다.
iiAccountManager 자체의 모델·응답 계약 2/2와 네트워크의 새 실효 만료·기존 로컬 만료
회귀 검사도 통과했다. 서버 세션보다 짧은 쿠키 만료를 네이티브 소비자에게 전달하며,
미인증·만료 상태는 유효하지 않은 `QDateTime`을 반환한다.

```sh
cmake -S . -B build/accounts -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON -DCMAKE_PREFIX_PATH=/path/to/iiFileProvider
cmake --build build/accounts --parallel 6
ctest --test-dir build/accounts --output-on-failure
cmake -S . -B build/accounts-no-curl -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON -DIICALENDARINTEGRATION_WITH_CURL=OFF \
  -DCMAKE_PREFIX_PATH=/path/to/iiFileProvider
cmake --build build/accounts-no-curl --parallel 6
ctest --test-dir build/accounts-no-curl --output-on-failure
# Real account-SDK integration is a separate consumer project.
cmake -S examples/iisacc-bridge -B build/accounts-bridge \
  '-DCMAKE_PREFIX_PATH=/path/to/iiCalendarIntegration;/path/to/iiFileProvider;/path/to/iiAccountManager;/path/to/Qt'
cmake --build build/accounts-bridge --target iiCalendarIntegrationIisaccBridgeTests --parallel 6
ctest --test-dir build/accounts-bridge -R '^iiCalendarIntegration.iisacc_bridge$' --output-on-failure
```

이전 `IICALENDARINTEGRATION_TEST_IISACC_BRIDGE=ON` 설정은 명시적으로 실패하고 위의
별도 소비자 구성을 안내한다. 계정 검사에서 생성하는 임시 저장물은
`resources/`의 제공자 소유 임시 디렉터리에 두고 검사 후 정리한다.

구현 전 계정 계약 실패는 `build/accounts-tdd-red.log`, 즉시 재활성화 경합의 회귀 실패는
`build/accounts-toggle-tdd-red.log`이다. 최종 빌드·검사 로그는 `build/accounts-build.log`,
`build/accounts-tests.log`, `build/accounts-no-curl-*.log`, `build/accounts-bridge-*.log`이며,
각 빌드 디렉터리의 JUnit XML에도 결과를 보존한다. 계정 SDK의 근거는 해당 모듈의
`build/calendar-bridge-build.log`, `build/calendar-bridge-model-tests.xml`,
`build/calendar-bridge-network-tests.log`이다. SDK 설치 산출물은 Workspace의 `build/`
아래에 두었다.

`build/accounts-ownership.json`의 SDK/Product 파일 생성 경로 감사는 런타임 소스
2,470개에서 우회 생성 0건·읽기 실패 0건이다. 새 연결 프로필도 iiFileProvider를
거쳐 생성한다.

외부 서비스 응답과 iisacc 로그인은 합성 fixture이다. 실제 Google/Microsoft OAuth,
운영 iisacc 로그인, Apple 캘린더 권한 승인·실계정 일정 읽기는 수행하지 않았다.
Apple의 실제 권한 상태 API·네이티브 변환 검사는 기존처럼 포함하지만 권한을 요청하지
않는다. Windows/Linux/Android/iOS/WASM 빌드·실행 결과를 의미하지 않는다.
외부 계정 인증 UI·토큰 발급·보안 저장소는 호스트가 소유한다.

## 외부 캘린더 객체 관리자 (2026-10-02)

macOS arm64 Release 빌드에 관리자·Google·Apple EventKit 제공자와 네이티브 변환 검사를 추가했다.
CTest 13/13이 통과했다. 기존 8개 도메인·외부 4개 묶음·설치 소비자 1개로 구성되며
최종 컴파일 경고는 없었다. 아래 로그에 실제 결과를 기록한다.

- 묶음: external_manager; 검증: 로그인 즉시 목록 조회, 계정 간 동일 원격 ID 격리, Event/Store/dayDetails 연결, 기간 캐시 교체, 실패 보존, 인증 거부 정리, 캘린더 삭제 반영, 상한, 중복/반복 원본 거부, Busy, 로그아웃/재로그인 중 늦은 완료 차단
- 묶음: external_google; 검증: 다중 페이지와 페이지 토큰 인코딩, 시간/종일·시간대·참석자·반복 회차 메타데이터 변환, 취소 제외, 401/403/429 분류, 반복 페이지·페이지/객체/응답 상한, 토큰 부재/헤더 주입 거부, 혼합 날짜 거부, 소수초 기간 확대와 정확한 필터링, 지역 시각 입력
- 묶음: external_apple; 검증: 실제 EventKit 권한 상태 API 호출, 읽기 권한을 요청하지 않고 366일 초과 범위 거부
- 묶음: external_apple_codec; 검증: OS 계정을 읽지 않는 Objective-C 선택자 fixture와 실제 NSDate/NSTimeZone으로 메타데이터·회차 ID·음수 epoch 마이크로초·종일 날짜의 OS 기본 시간대·뉴욕 DST 25시간·취소 상태·누락 값 변환 확인
- 묶음: installed_consumer; 검증: build/install의 공개 헤더·정적 라이브러리·CMake export만 사용해 사용자 제공자·관리자·Google 제공자·Apple 네이티브/대체 구현을 별도 프로젝트에서 빌드/실행

```sh
cmake -S . -B build -DIICALENDARINTEGRATION_WITH_CURL=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
# 네트워크가 필요한 명시적 확인이며 CTest 자동 실행에는 포함하지 않는다.
./build/iiCalendarIntegrationHttpsSmoke
```

구현 전 미해결 심벌은 `build/external-tdd-red.log`, 최종 구성·빌드·CTest 결과는
`build/external-configure.log`, `build/external-build.log`, `build/external-ctest.log`에 기록한다.
libcurl OFF 구성에서 호스트 전송 주입과 설치 소비자 결과는 `build/external-no-curl-*.log`에 기록한다.
Apple 제공자의 iOS arm64/iOS 17 API 구문 검사는 `build/external-ios-syntax.log`, 비 Apple 대체 구현의
호스트 컴파일은 `build/external-no-apple-build.log`에 기록한다. iOS 전체 링크·배포·기기 실행 결과는 아니다.

`iiCalendarIntegrationHttpsSmoke`는 비밀이 아닌 의도적으로 잘못된 fixture 토큰으로 Google 서버의 401 응답을
받아 실제 TLS/HTTPS 경로를 검증한다. 로그인한 Google 계정의 데이터 조회 성공을 증명하지 않는다.
Google 응답 데이터 검사는 주입된 결정적 fixture이며, Apple 실제 계정 목록·일정 조회는 이 테스트에서
수행하지 않는다. 해당 런타임 검증에는 호출 앱의 OAuth 토큰 및 EventKit full-access 권한·호스트 설정이
필요하다. 로그인 UI와 앱 실행 경로 연결은 이 SDK 변경의 검증 범위에 포함하지 않는다.

## 기존 핵심 모듈

2026-09-19 macOS arm64 최종 실행에서 CTest 9/9가 통과했다. 8개 도메인 묶음의 명시적
검사는 532개였고, 나머지 1개 묶음은 설치·외부 소비자 빌드·실행 검증이다. 최종 컴파일 로그에
경고가 없었다. OS가 보고한 벽시계 분해능은 1 µs였다. 이는 UTC 절대 정확도가 아니다.
ICU bootstrap 스크립트의 해시 확인·구성·정적 빌드·설치도 성공했으며, SDK 일괄 설치기
`--dry-run --only iiCalendarIntegration`에서 로컬 상위 모듈 의존성 없이 발견되었다.

CTest 8개 도메인 묶음과 설치 소비자 1개로 구성된다. assert를 사용하지 않아 Release에서도
검사가 제거되지 않는다. DB·빌드·설치 산출물은 build/ 아래에 둔다.

- 묶음: Precision; 검증: 음수 epoch, 18자리 왕복, carry/borrow, overflow, 윤년·ISO 주차, 극단 연도
- 묶음: 달력; 검증: 등록된 모든 역법 왕복, 율리우스력, 페르시아 신년, 불기, 잘못된 날짜
- 묶음: zones; 검증: 서울, 뉴욕 gap/fold, 23/25시간 날, 사모아 생략일, OS 시간대
- 묶음: events; 검증: 일정·종일·할 일, 좌표, 완료율, 우선순위, 반복 불변조건
- 묶음: 재발; 검증: DST, 월말, 주별 요일, 마지막 요일, 제외·추가 회차, 상한, 원본 fold 시점
- 묶음: 스토리지; 검증: 전체 메타데이터·재개방·attosecond 경계·태그·인덱스 계획·수정 충돌
- 묶음: 스토리지; 검증: DB 트리거 실패 후 롤백, 독립 연결 동시 수정, 손상 payload 거부
- 묶음: 정밀/저장; 검증: 전역 로케일과 무관한 소수초, 누적 payload 크기 상한 및 기존 레코드 보존
- 묶음: views; 검증: 42셀 월, 윤년, 각 뷰, 음력 월, 일별 집계와 파일 중복 제거
- 묶음: 시계; 검증: 실제 OS 시각·분해능·단조 시계·관측 구간
- 묶음: installed_consumer; 검증: build/install 설치 후 별도 CMake 프로젝트에서 find_package·링크·DB 사용

```sh
python3 scripts/bootstrap_icu.py --jobs 4
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel 6
ctest --test-dir build --output-on-failure
./build/iiCalendarIntegrationExample
```

구현 전 계약 테스트의 미해결 심벌 실패는 build/tdd-red.log에 기록했다.
최종 로그는 build/configure.log, build/build.log, build/ctest.log이다.
예제는 2026-09-19 서울 날짜의 일정 1개·할 일 1개·파일 1개와 소수 18자리를 출력한다.

실행 검증 환경은 macOS arm64, Apple Clang 21, ICU 78.3, OS 제공 SQLite이다.
Linux/Android POSIX 시계 분기 및 Windows 분기는 코드에 포함되지만 대상 운영체제 빌드·실행을
검증한 결과는 아니다. iOS/Android/Windows 배포에는 대상 ABI의 ICU·SQLite가 필요하다.
WebAssembly 브라우저 시계·파일시스템 어댑터는 제공하지 않는다.

시계 검사는 하드웨어에서 attosecond 정확도를 인증하지 않는다. 관측 음력·국가별 시각 정책은
사용한 ICU/tzdb 데이터의 범위를 따른다.

## iiCalendarIntegration 패키지와 계정 동기화 (2026-11-20)

macOS arm64에서 동적 SDK와 Python 확장을 빌드하고 CTest 27건을 통과했다.
별도 설치 소비자는 새 CMake 패키지와 C++ 모듈 헤더를 사용한다. 계정 시험은
기존 연결 문서의 복원, 계정 전체 스냅샷 교체와 실패 시 보존, 권한 거부 시 정리,
연결 해제 또는 작업 공간 폐기 중 시작하거나 완료되는 조회의 거부를 검사한다.
공급자 응답은 모의 데이터이며 사용자 계정 인증은 실행하지 않았다.

## 계정별 이벤트와 작업 생성 (2026-11-25)

macOS arm64의 `build/`에서 동적 라이브러리와 Python 확장을 빌드하고 CTest
27개를 통과했다. 여기에는 별도로 실행한 설치 소비자와 EventKit 권한 상태
검사가 포함된다. Google·Microsoft HTTP 모의 응답은 선택한 캘린더와 기본
작업 목록, 요청 필드, 불필요한 재조회 방지 및 실패 처리를 검사한다.
Apple Objective-C fixture는 대상 지정 시 필드가 초기화되는 상황, 종일 날짜와
일광절약시간 전환, 원본 후보 분류를 검사한다. 관리자 시험은 미확인 원본의
명시적 승인 여부를 검사한다.

실제 Daymark 개발 빌드에서 iCloud 이벤트 생성과 Apple Calendar의 표시,
선택한 후보 목록으로의 작업 생성과 Reminders의 마감 시각 표시를 확인했다.
캘린더와 미리 알림의 원본 식별자가 달라 후보 원본이 같은 계정인지는 입증하지
못했다. Google·Microsoft의 등록된 데스크톱 OAuth 클라이언트가 없어 실제
로그인·쓰기·동기화는 검증하지 않았다. 다른 플랫폼에서는 실행하지 않았다.

## 외부 작업 조회와 복원 주체 확인 (2026-11-25)

macOS arm64의 전체 CTest 28개가 통과했다. 모의 HTTP 응답은 Google 및
Microsoft 작업 목록과 페이지, 날짜 없는 작업, Google의 날짜 전용 필드,
Microsoft의 시간대가 포함된 마감 시각 및 비신뢰 페이지 주소 거부를 검사했다.
계정 관리자와 Python 시험은 저장된 주체와 다른 인증을 일정 조회 전에 거절하는지
확인했다. Microsoft의 기본 목록은 작업 조회 결과에서 재사용한다. 실제 공급자
계정이나 OAuth 클라이언트를 사용한 검증은 포함되지 않는다.

## 2026-11-26: 단일 발생 건 수정

macOS arm64에서 `build/` 전체 빌드와 CTest 28개가 통과했다. 합성 Google·Microsoft
전송은 발생 건 식별자, 부분 PATCH, 버전 충돌 및 실패 시 이전 스냅샷 유지를
검사했다. EventKit 변환 픽스처는 제목·시간 변경 시 알림과 메모의 보존을 검사했다.
Python 사용자 정의 공급자 콜백과 SQLite 묶음 쓰기 실패의 전체 롤백도 검사했다.
실제 외부 계정이나 서비스, Windows·Linux 실행 결과는 이 검증에 포함되지 않는다.

같은 소스의 macOS SDK는 iiSDKBuilder의 `--project-build-directory` 경로로도
빌드와 개발용 스테이징이 성공했다. 이후 전체 CTest에서는 27개가 통과하고
SHA-256 검사 하나가 60초 제한으로 시간 초과됐다. 해당 검사를 단독 재실행해
0.02초에 통과했다. 앞선 전체 CTest 두 번은 각각 28개 모두 통과했다.

## 2026-11-28: 계정 본인의 초대 응답

macOS arm64에서 iiSDKBuilder의 라이브러리 `--project-build-directory` 경로로
기존 `build/`의 C++ 라이브러리와 Python 확장을 빌드했다. 실제 EventKit 권한
조회와 설치 소비자 검사를 제외한 CTest 26개가 모두 통과했다. 합성 Google과
Microsoft 응답, EventKit 객체 대역 및 Python 시험은 기본 캘린더의 명시적
응답, 공유 캘린더와 다른 참석자의 응답을 구분하는지 검사했다. 중복된 본인
표시와 누락된 참석자 식별자는 본인 여부를 추정하거나 임의 ID를 만들지 않는다.
Microsoft는 기본 캘린더라도 공유 여부가 true이거나 누락되면 응답을 알 수
없다고 처리한다. `RemoteCalendar`의 선택적 공유 여부는 C++와 Python에 노출한다.
이 필드로 네이티브 ABI가 바뀌어 SDK 소스 버전을 0.3.0으로 올렸으며 소비자는
공유 라이브러리와 함께 다시 빌드해야 한다.
목록 갱신 중 기본·공유 상태가 바뀌면 기존 일정 스냅샷은 유지하고
응답 메타데이터와 이전 조회 범위를 무효화하는지도 검사했다.

실제 운영체제 권한, 계정이나 네트워크 공급자를 사용하지 않았고 사용자 SDK
설치본을 교체하지 않았다. Windows·Linux 빌드와 실제 공급자 데이터에 대한
검증은 수행하지 않았다.

## 2026-11-28: 확인된 회의 참가 주소

iiSDKBuilder의 라이브러리 경로로 `build/` 전체를 빌드하고 실권한 조회와 별도
설치 소비자 검사를 제외한 CTest 26개가 통과했다. 합성 Google·Microsoft 응답에서
회의 참가 주소와 일정 웹 페이지를 구분하고 잘못되거나 서로 상충하는 참가 주소를
제외하는지 검사했다. 실제 공급자 서비스나 계정, Windows·Linux 빌드 및 GUI는
검증하지 않았고 사용자 SDK 설치본은 변경하지 않았다.

## 2026-11-28: 일정 편집 스냅샷 충돌

iiSDKBuilder의 라이브러리 직접 경로로 기존 `build/`의 C++ 라이브러리와 Python
확장을 빌드했다. 실제 EventKit 권한 조회와 별도 설치 소비자 검사를 제외한
CTest 26개가 통과했다. 모의 제공자를 이용해 편집을 연 뒤 새 스냅샷이 도착하면
조건부 쓰기가 충돌을 반환하고 제공자에 쓰지 않는지, 현재 스냅샷은 저장되는지
C++와 Python에서 검사했다. 모의 Google·Microsoft 응답의 버전 식별자가 없거나
빈 경우 수정 요청이 전송되지 않는지도 검사했다. 실제 계정과 제공자에 쓰는 동작, Windows·Linux
빌드와 실행은 검증하지 않았고 사용자 SDK 설치본은 변경하지 않았다.

## 2026-11-28: 연결 작업·삭제·초대와 알림

iiSDKBuilder의 라이브러리 경로로 고정 `build/`를 빌드하고 실제 EventKit 권한
조회와 별도 설치 소비자를 제외한 CTest 26개가 통과했다. 모의 Google·Microsoft
전송에서 일정 한 회차의 삭제, 작업 제목·메모·완료와 삭제의 버전 조건, 누락된
버전과 반복·읽기 전용 작업의 거부, 참석자 주소와 지원되는 알림 필드를 확인했다.
서식 있는 Microsoft 작업 메모를 읽기 전용으로 보존하고 항목별 읽기 전용 상태가
목록 갱신 과정에서 지워지지 않는지도 검사했다.
Python 시험은 조건부 일정 삭제와 작업 수정·삭제를 같은 모의 전송으로 확인했다.
EventKit 변환 시험은 실제 계정을 열지 않고 미리 알림의 날짜·완료 상태와 일정
알림의 생성·변환을 검사했다.

실제 EventKit 권한, Google·Microsoft 계정, 외부 초대 전달과 Windows·Linux는
검증하지 않았다. EventKit 검사와 변경은 원자적이지 않으며 Microsoft의 일정 삭제
문서에는 `If-Match` 경합 보장이 명시되어 있지 않다. 사용자의 SDK 설치본은
교체하지 않았다.

## 2026-11-28: 미리 알림 원본과 작업 일정 편집

iiSDKBuilder로 고정 `build/`의 라이브러리와 Python 확장을 빌드했다. 실제 EventKit
권한 조회와 별도 설치 소비자 검사를 제외한 CTest 26개가 통과했다. 합성 계정별
원본 연결·해제와 스냅샷 무효화, 날짜만 있는 값과 시간대가 있는 값, 반복 변경
확인, Google의 지원하지 않는 입력 거부와 Microsoft 요청 본문을 검사했다. EventKit
변환 시험은 반복 규칙과 서머타임의 모호한 시각 거부를 개인 계정 접근 없이 검사했다.
Python API의 날짜·반복 값과 미지원 원본 연결의 실패도 검사했다.

실제 EventKit 미리 알림, Google·Microsoft 계정과 원격 반복 동작, Windows·Linux는
검증하지 않았다. Google Tasks API는 날짜만 노출하며 시작 시각과 반복 편집은
지원하지 않는다. EventKit의 조회와 변경은 원자적이지 않다. 사용자 SDK 설치본은
교체하지 않았다.
