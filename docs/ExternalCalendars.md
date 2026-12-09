# 외부 캘린더 객체 관리자

조회한 온라인 회의 주소는 `Event.links["conference"]`로 전달한다. Google의
명시적인 비디오 `conferenceData.entryPoints` 또는 `hangoutLink`와 Microsoft의
`onlineMeeting.joinUrl`만 회의 주소로 해석하며, 일정 웹 페이지를 가리키는
`htmlLink`와 `webLink`는 기존 `Event.url`로 유지한다. 유효하지 않은 주소나
여러 개의 상충하는 비디오 주소는 회의 링크로 노출하지 않는다. EventKit의
일반 URL만으로는 회의 여부를 추정하지 않는다. 이 메타데이터는 읽기 전용으로
제공하며 외부 일정에 회의를 생성하거나 변경한다는 뜻은 아니다.

`CalendarAccountManager::updateOccurrenceIfUnchanged`는 편집을 시작할 때 받은
계정 범위 일정 스냅샷을 비교한 뒤 같은 계정 작업 잠금 안에서 한 발생 건만
수정한다. 스냅샷이 바뀌거나 사라졌으면 제공자에 쓰기 전에 `Conflict`를 반환하고
기존 조회 결과를 유지한다. 이후 실제 원격 변경은 제공자의 버전 검사에 맡긴다.
Python에서도 `update_occurrence_if_unchanged`로 같은 계약을 제공한다.
Google과 Microsoft의 일정 수정에는 공급자의 버전 식별자가 필요하다. 해당 값이
없으면 무조건 쓰기를 보내지 않고 지원되지 않는 오류를 반환한다.

애플리케이션의 계정 연결은 [Accounts.md](Accounts.md)의 `CalendarAccountManager`를 사용한다.
이 계층은 호스트가 여는 범용 작업 공간 또는 선택적인 검증된 iisacc 세션에서
Google·Microsoft·Apple 계정을 연결한다. 공급자 자격 증명과 OAuth는 호스트가 관리한다.
아래 `CalendarObjectManager` 예제는 이 계층이 사용하는 하위 제공자·객체 조회 계약이다.

`CalendarObjectManager`는 외부 로그인 계정의 캘린더 목록과 일정 객체를 관리한다.
`GoogleCalendarProvider`와 `AppleCalendarProvider`가 실제 조회를 담당한다. 공개 API는
`src/Integration/ExternalCalendar.h`에 있으며 Qt·LVRS·Society·iiAccountManager를 참조하지 않는다.
`login`에 최초 조회 구간을 주거나 `synchronize`를 부르면 목록과 구간 내 일정을
모두 검증한 뒤 계정 스냅샷을 교체한다. 구간을 생략한 `login`과 `refresh`는 목록을
조회하며, `loadEvents`는 한 캘린더의 일정만 갱신한다.

## 로그인 후 Google 캘린더 불러오기

호출 애플리케이션이 OAuth 로그인을 완료하고 `calendar.readonly` 범위의 access token을 얻은 뒤
관리자에 로그인 계정과 제공자를 등록한다. 토큰 콜백은 **같은 한 계정**의 현재 토큰을 반환해야 한다.
계정 ID는 관리자의 모든 제공자 사이에서 유일한 값으로 지정한다. 표시 이름이나 토큰을 ID로 쓰지 않는다.

```cpp
#include <iiCalendarIntegration/iiCalendarIntegration.h>

void loadGoogleCalendar(iiCalendarIntegration::CalendarObjectManager &manager,
                        iiCalendarIntegration::CalendarAccessToken currentToken) {
    auto provider = std::make_shared<iiCalendarIntegration::GoogleCalendarProvider>(currentToken);
    // login()은 바로 캘린더 목록을 조회한다. 애플리케이션 작업 스레드에서 호출한다.
    manager.login({"google:stable-account-subject", "google", "업무 계정"}, provider);

    const auto objects = manager.calendars("google:stable-account-subject");
    for (const auto &object : objects) {
        manager.loadEvents(object.accountId, object.id,
            {iiCalendarIntegration::Instant::parse("2026-10-01T00:00:00Z"),
             iiCalendarIntegration::Instant::parse("2026-11-01T00:00:00Z")});
    }
    const auto loaded = manager.calendars("google:stable-account-subject");
    // loaded의 각 CalendarObject.events를 UI나 Store에 전달한다.
}
```

토큰 발급·로그인 화면·갱신·Keychain 등 보안 저장은 호출 애플리케이션의 책임이다.
SDK는 토큰을 관리자 객체, Event, SQLite, 오류 메시지에 기록하지 않는다. 토큰 콜백은 매 요청/페이지마다
호출된다. 만료된 토큰을 자동 재로그인하거나 무한 재시도하지 않는다.

Google은 `calendarList.list`와 `events.list`를 호출하고 마지막 페이지까지 완료한 뒤 결과를 반환한다.
반복 일정은 `singleEvents=true`로 원격 회차를 펼치며, 취소·삭제된 회차를 제외한다.
일정의 제목·설명·URL·장소·시간대·종일 범위·생성/수정 시각·busy·공개 범위·참석자·첨부파일과
원격 ID·ETag·반복 원본 정보를 보존한다. Google 전용 모든 필드를 완전하게 보존하는 모델은 아니다.
Google이 조회 조건의 소수초를 무시하므로 요청 범위를 초 단위로 바깥쪽으로 넓히고 결과를 원래
정밀 범위로 다시 필터링한다. 종일 일정의 종료 날짜는 제외 경계이다.

기본 HTTPS는 libcurl 7.85+를 사용한다. 인증서·호스트를 검증하고 리다이렉트를 따라가지 않는다.
연결 제한은 10초, 개별 HTTP 요청 제한은 30초, 응답 제한은 16 MiB이다. 로그아웃은 진행 중인
HTTP 연결을 강제로 종료하지 않지만 그 결과가 관리자에 다시 반영되는 것을 차단한다.

`IICALENDARINTEGRATION_WITH_CURL=OFF`로 빌드하면 Google 제공자 생성 시 `CalendarHttpGet`을 주입한다.
iOS·tvOS·watchOS·visionOS에서는 기본 OFF이다. 주입 전송은 요청의 인증 헤더를 Google 외의 서버로
전달하지 않고 동일한 TLS·응답 상한·리다이렉트 정책을 지켜야 한다. 전송을 주입하지 않으면 첫 조회에
`Unsupported`를 반환한다. 커스텀 전송을 사용해도 Google 응답 변환과 페이지 처리는 SDK가 담당한다.

## Apple 캘린더 불러오기

macOS/iOS의 `AppleCalendarProvider`는 EventKit을 사용한다. 기기의 시스템 설정에 로그인하여 연결된
iCloud·Google·Exchange·CalDAV·로컬 캘린더를 읽는다. `Sign in with Apple`의 identity token을
캘린더 데이터 접근 토큰으로 사용하지 않는다. Apple 계정의 로그인과 원격 동기화는 운영체제가 관리한다.

```cpp
auto provider = std::make_shared<iiCalendarIntegration::AppleCalendarProvider>();
if (iiCalendarIntegration::AppleCalendarProvider::authorization() ==
    iiCalendarIntegration::AppleCalendarAuthorization::FullAccess) {
    manager.login({"apple:device-calendars", "apple", "기기 캘린더"}, provider);
    // 이후 manager.loadEvents(accountId, object.id, window)를 작업 스레드에서 호출한다.
}
```

읽기 접근이 아직 허용되지 않았다면 호스트가 `provider->requestAccess(completion)`를 호출하고,
성공 콜백에서 애플리케이션 작업 스레드로 이동하여 `login()`한다. 콜백은 OS 큐에서 실행될 수 있다.
콜백에서 사용하는 manager·애플리케이션 객체의 수명은 호스트가 보장해야 한다. SDK의 조회나
테스트가 자동으로 OS 권한 대화상자를 띄우지는 않는다.

- macOS 14+/iOS 17+: `NSCalendarsFullAccessUsageDescription`와 full access가 필요하다.
- 이전 OS 지원 시 `NSCalendarsUsageDescription`도 포함한다. 런타임 API는 버전에 따라 선택한다.
- sandboxed macOS 앱은 `com.apple.security.personal-information.calendars` entitlement가 필요하다.
- write-only 권한으로는 기존 캘린더를 읽을 수 없다.

`sources()`로 기기의 계정 소스 목록을 얻고 `AppleCalendarOptions.sourceId`를 지정하면 한 소스만
조회한다. 빈 sourceId는 모든 기기 소스를 조회한다. 없는 소스/캘린더를 다른 계정으로 대체하지 않는다.
EventKit이 이미 원격 반복을 펼친 결과를 사용하고, 원본 객체 ID와 회차 시각으로 회차 ID를 구성한다.
SDK가 EventKit의 원격 서버 동기화 완료 시점을 보장하지는 않는다. 명시적 `refresh()`/`loadEvents()`로
현재 OS 저장소를 다시 읽는다.

Apple 조회 범위는 한 번에 366일 이하이다. EventKit의 4년 초과 조회가 조용히 잘리는 동작을 피하기 위해
긴 범위를 오류로 반환한다. `NSDate`의 부동소수점 시각을 마이크로초 단위로 정규화하며 원본보다 높은
시간 정확도를 주장하지 않는다. EventKit의 종일/floating 날짜는 OS 기본 시간대로 해석하여 날짜가
밀리지 않도록 한다. Apple 제공자는 일정의 제목·메모·URL·장소·색상·시간대·종일 범위·
생성/수정 시각·busy·상태·원격 식별자와 지원되는 알림을 변환한다. Apple 참석자·첨부파일 및 위치 기반 알림의 전체 매핑은 포함하지 않는다.
macOS/iOS 이외의 플랫폼에서는 `available()==false`이며 조회 시 `Unsupported`를 반환한다.

## 객체 수명·조회·실패 계약

제공자가 연결된 계정 본인의 초대 응답을 명시적으로 식별할 수 있을 때에만
일정의 `properties["external.currentUserResponse"]`에 `accepted`, `declined`,
`tentative`, `needsAction` 중 하나를 기록한다. 이 키가 없으면 응답이 알려지지
않았거나 해당되지 않는 것이다. 다른 참석자의 응답이나 이름·메일의 유사성으로
계정 본인의 응답을 추정하지 않는다. Google의 `self`는 일정이 속한 캘린더의
복사본을 뜻하므로 계정의 기본 캘린더에 한해 사용한다. Microsoft의 일정 응답은
기본 캘린더이면서 `isSharedWithMe`가 명시적으로 false일 때만 사용한다. 공유 여부가
누락되면 알 수 없음으로 둔다. 이 공급자 확인 값은 `RemoteCalendar::sharedWithUser`
및 Python의 `shared_with_user`에 선택적 불리언으로 노출한다. EventKit은 계정
소유자로 표시된 참석자만 사용한다.
중복된 본인 표시나 인식하지 못한 응답은 알 수 없는 상태로 둔다. 이 데이터는
공급자 스냅샷이며 C++의 `Event::properties`와 Python의 `Event.properties`에서
같은 키로 읽을 수 있다. 요청에 응답하거나 원격 일정을 수정하지 않는다.
키 이름은 C++의 `currentUserResponseProperty`와 Python의
`CURRENT_USER_RESPONSE_PROPERTY` 상수로도 제공한다.
목록 새로 고침에서 기본 캘린더나 공유 여부가 바뀌면 기존 일정은 보존하되
이전에 확인한 응답 속성과 조회 완료 범위를 지워 새 응답을 다시 확인한다.

- API/객체: `login(account, provider)`; 계약: 계정을 등록하고 캘린더 목록을 즉시 조회한다. 같은 account.id의 재로그인은 기존 세션과 캐시를 교체한다.
- API/객체: `refresh(accountId)`; 계약: 전체 캘린더 목록을 교체한다. 남은 동일 캘린더의 일정 캐시는 보존하고 사라진 캘린더는 제거한다. 시간대/소스가 바뀌면 일정 캐시도 제거한다.
- API/객체: `loadEvents(accountId, object.id, window)`; 계약: 양수 길이의 시작 포함·종료 제외 기간을 조회한다. 성공 시 해당 캘린더의 일정과 loadedWindow를 **최신 조회 하나**로 교체한다. 여러 기간을 무제한 누적하지 않는다.
- API/객체: `calendars(accountId)` / `calendar(id)`; 계약: 참조 수명에 의존하지 않는 소유 복사본을 반환한다. 객체의 remote.id는 원격 ID, object.id는 관리자 ID이다.
- API/객체: `accounts()`; 계약: Loading/Ready/Failed/AuthenticationRequired 상태와 오류 코드를 반환한다. 실패를 빈 성공으로 처리하지 않는다.
- API/객체: `logout(accountId)`; 계약: 계정과 캘린더·일정 캐시 및 제공자에 대한 관리자 참조를 제거한다. 이미 반환된 복사본이나 호스트가 별도 저장한 객체는 호스트가 정리한다.

관리자 ID는 제공자·계정·원격 캘린더·원격 일정 ID를 길이 접두사로 구분하여 만든다.
서로 다른 계정/캘린더의 동일 원격 ID가 Store의 전역 Event ID에서도 충돌하지 않는다.
Event의 calendarId는 관리자 캘린더 ID, ownerId는 로그인 계정 ID이다. 원격 ID는 `external.*` 속성에도
남는다. revision은 0으로 반환하고 실제 저장 시 Store가 관리한다.

모든 페이지·객체 검증이 성공한 뒤에만 해당 스냅샷을 교체한다. 전송 실패·잘못된 응답·상한 초과 때
이전 스냅샷은 보존하며 상태는 Failed이다. Google의 429 및 rate-limit 사유의 403은 RateLimited로
분류하고 캐시를 보존한다. 재시도 시점은 호스트가 정한다. 인증/읽기 권한이 거부되면 그 계정의 캐시를 제거하고
AuthenticationRequired 상태로 전환한다. 다른 계정에는 영향을 주지 않는다. 같은 계정의 중복 요청은
Busy 오류이다. 다른 계정은 별도 제공자를 통해 병행 조회할 수 있다. 로그아웃·재로그인 전의 완료는
StaleSession 오류이며 새 세션에 결과를 반영하지 않는다. manager/provider 파괴는 진행 중 호출이 끝난
후 수행해야 한다. Google 제공자 하나를 여러 계정에 공유하지 않는다.

기본 제한은 계정별 캘린더 1,000개·캘린더별 일정 10,000개이며 Google은 최대 100페이지이다.
모든 제공자는 완전한 스냅샷을 반환하고 반복 회차를 미리 펼쳐야 한다. 빈 ID·중복 ID·유효하지 않은
시간대·일정·반복 원본을 거부한다. 잘린 결과를 완전한 스냅샷으로 반환하지 않는다.
추가 외부 서비스는 `ExternalCalendarProvider` 인터페이스만 구현한다.

## Store 및 표시 모델에 연결

```cpp
const auto object = manager.calendar(calendarId).value();
for (const auto &event : object.events) store.put(event);
const auto details = iiCalendarIntegration::dayDetails(store, iiCalendarIntegration::Date(2026, 10, 2),
                                           iiCalendarIntegration::TimeZone("Asia/Seoul"));
```

관리자는 메모리 내 조회 객체를 관리하며 Store를 자동 수정하지 않는다. 위 코드는 명시적 upsert 예제이다.
재조회에서 사라진 원격 일정의 영구 저장소 삭제나 로그아웃 후 저장소 정리는 호출 애플리케이션의 책임이다.
loadedWindow 밖을 완전한 원격 일정 목록으로 간주하지 않는다. 웹훅, 증분 syncToken,
독립 iCloud CalDAV 로그인 클라이언트 및 OAuth 로그인 UI는 이 API에 포함하지 않는다.

## 1차 자료

- [Google calendarList.list](https://developers.google.com/workspace/calendar/api/v3/reference/calendarList/list)
- [Google events.list: 반복 확장·페이지·조회 시각](https://developers.google.com/workspace/calendar/api/v3/reference/events/list)
- [Google API 오류와 403/429 호출량 제한](https://developers.google.com/workspace/calendar/api/guides/errors)
- [Apple EventKit 저장소 접근](https://developer.apple.com/documentation/eventkit/accessing-the-event-store)
- [Apple 캘린더 접근 수준 및 구버전 API](https://developer.apple.com/documentation/eventkit/accessing-calendar-using-eventkit-and-eventkitui)
- [libcurl 리다이렉트 정책](https://curl.se/libcurl/c/CURLOPT_FOLLOWLOCATION.html)

Apple 조회 API·식별자·4년 범위 한계는 설치된 Apple SDK의 `EKEventStore.h`, `EKEvent.h`,
`EKCalendarItem.h`도 대조했다. JSON 의존성의 버전·공식 해시·라이선스는
`ThirdParty/nlohmann/README.md`에 기록했다.

## 새 이벤트와 작업 쓰기

관리자는 선택한 계정과 캘린더가 현재 연결되어 있고 쓰기 가능한지 확인한 다음
공급자에 새 이벤트를 한 번 요청한다. Google은 선택한 Calendar ID에, Microsoft는
선택한 Graph Calendar ID에 POST하며 Apple은 선택한 EventKit 원본과 캘린더의
쓰기 권한을 다시 확인한다. 기본 전송은 HTTPS와 요청·응답 크기 제한을 적용하고
리다이렉트와 자동 재시도를 하지 않는다.

작업은 해당 계정의 별도 목록에 저장한다. Google은 `@default`를 사용하며 제목과
메모, 입력한 종료 날짜를 예정일로 보존한다. `due`는 마감일이 아니며 시작 날짜와
모든 시각은 저장되지 않으므로 호스트는 사용자에게 미리 알려야 한다. Microsoft는 Graph To Do의 `defaultList`를 찾아
시간이 포함된 시작·마감을 기록한다. Outlook의 날짜만 있는 작업은 현재 거부한다.
Apple은 미리 알림 권한을 별도로 요청하고 선택 원본의 쓰기 가능한 목록을 우선한다.
목록이 없으면 이름·종류가 같은 다른 원본의 목록을 미확인 후보로 반환하며
호스트의 명시적 계정 확인 없이 그 후보에 저장할 수 없다.

현재 외부 쓰기는 지원되지 않는 반복, 첨부, 링크, 태그와 구조화된 장소 등의
필드를 조용히 버리지 않고 저장 전에 `Unsupported`로 거부한다. 작업은
장소도 지원하지 않는다. Microsoft 시간대는 Windows 시간대로 변환하며 변환
후의 시각이 다르거나 로컬 시각이 모호하면 거부한다. Apple 종일 이벤트는 기기
시간대만 허용하고 미리 알림의 시간은 초 단위와 모호하지 않은 로컬 시각을
요구한다. 실제 제공자와 운영체제의 권한 및 기능 제한이 별도로 적용된다.
EventKit은 대상 캘린더를 먼저 지정한 뒤 가용 상태와 지원되는 알림을 적용한다.
저장 전에 요청한 가용 상태를 유지할 수 없으면 거부한다. 저장 응답에서 값이
바뀌거나 요청한 알림과 다른 경우에는 생성 결과가 불명확하다고 보고하며 재시도하지 않는다.

EventKit이 종일 일정을 시작일 자정부터 같은 날의 이후 시각까지의 양수 구간으로
반환하면 표시 모델에서는 종료일을 다음 날로 보정한다. 이 보정은 원본을 수정하지
않으며 `external.apple.allDayEndNormalized` 속성으로 표시한다. 역순이거나 다른
모호한 구간은 계속 거부한다.

## 기존 발생 건의 제한적 수정 계약

호스트는 현재 스냅샷에 포함된 발생 건의 식별자와 제목·시작·종료만 전달한다.
제공자는 해당 발생 건 하나를 갱신하고 다른 속성이나 반복 시리즈를 변경하지 않는다.
읽기 전용 캘린더, 다른 계정의 식별자, 사라진 발생 건은 요청 전에 거부한다.
실패하거나 계정이 교체되면 기존 스냅샷은 유지하며 성공 응답이 확인된 경우에만
해당 발생 건을 교체한다. 네트워크 실패는 원격 저장 여부를 보장하지 않는다.

Google과 Microsoft는 수정된 제목 또는 시간 필드만 PATCH하고 버전 정보가 있으면
`If-Match`로 충돌을 검사한다. EventKit은 선택한 발생 건을 조회해
`EKSpanThisEvent`로 저장한다. Python은 `EventOccurrenceUpdate`,
`CalendarAccountManager.update_occurrence`와 사용자 정의 공급자의
`update_occurrence` 콜백을 제공한다. Google·Microsoft·기기 계정은 이 변경의
합성 전송과 네이티브 변환 검사로 검증하며 실제 계정 동기화는 별도 검증 대상이다.

`ExternalCalendarProvider`에 가상 수정 메서드가 추가되었으므로 이 버전의 공유
라이브러리와 사용자 정의 공급자를 함께 사용하는 기존 소비자는 다시 빌드해야 한다.

## 연결 항목 변경과 알림

`deleteOccurrenceIfUnchanged`는 계정 범위의 원본 스냅샷을 비교한 뒤 선택한
일정 발생 건 하나를 삭제하고 성공이 확인된 경우에만 캐시에서 제거한다. Google과
Microsoft는 비어 있지 않은 버전과 `If-Match`를 요구한다. EventKit은 수정 시각과
현재 항목을 비교해 `EKSpanThisEvent`로 삭제하지만 조회와 저장 사이를 원자적으로
묶지 못한다. Microsoft 이벤트 삭제 문서는 조건부 삭제의 보장을 명시하지 않으므로
실제 서비스에서 해당 헤더의 경합 동작을 확인하기 전까지 이를 보장하지 않는다.
네트워크 오류 후 원격 결과는 불명확할 수 있으며 호출자는 계정에서 확인해야 한다.

`readTasks`는 계정과 목록 범위의 전체 스냅샷을 보존한다. `updateTask`와
`deleteTask`는 그 스냅샷과 일치하는 항목만 변경하며 명시된 필드만 수정한다.
Google·Microsoft는 버전이 없으면 요청을 보내지 않는다. EventKit은 선택하거나
명시적으로 연결한 미리 알림 원본을 읽고 수정 시각을 확인한다. Google의 할당된 작업을
삭제하면 원본도 삭제될 수 있으므로 호출자는 확인 전에 사용자에게 알려야 한다.
Microsoft 작업의 메모가 HTML 등 일반 텍스트로 보존할 수 없는 형식이면 원문이
덮어써지지 않도록 해당 작업을 읽기 전용으로 취급한다.
Python은 `RemoteTaskUpdate`, `update_task`, `delete_task`,
`delete_occurrence_if_unchanged`를 노출한다.

기기 캘린더 원본과 다른 미리 알림 원본은 이름으로 연결하지 않는다. 사용자가
원본을 선택해 승인하면 계정 범위의 불투명 원본 식별자를 전달하며, 제공자는 그
식별자가 현재 기기에 존재하는지 확인한 뒤 해당 목록을 조회한다. 원본 교체는
이전 작업 스냅샷을 무효화하고 다른 계정에 영향을 주지 않는다.

연결 작업의 시작과 기한은 날짜만 있는 값, 시간대가 명시된 시각, 지우기를
구별해 전달한다. 반복 변경은 사용자가 전체 시리즈의 변경을 확인한 경우에만
적용한다. 제공자가 표현할 수 없는 시간이나 반복은 전송 전에 거부한다.

Google 이벤트는 이메일 주소로 참석자를 전달하고 초대 알림을 요청하며 Microsoft도
참석자를 전달한다. EventKit은 초대받는 사람을 생성하지 못하므로 거부한다. Google과
Microsoft의 지원 가능한 표시 알림, EventKit의 상대 또는 시작 전 절대 알림을 읽는다.
Google 기본 알림이 응답에 없거나 EventKit 알림을 표현할 수 없으면
`external.remindersUnresolved` 속성으로 알린다. 이벤트 생성은 제공자가 표현할 수 있는
표시 알림만 허용한다. 실제 제공자 계정과 운영체제 알림 전달은 별도 검증 대상이다.
