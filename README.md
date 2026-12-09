# iiCalendarIntegration

[Windows build and execution](docs/WindowsBuildAndRun.md)

The installed consumer test uses the same build configuration as the SDK. This
keeps the MSVC runtime and iterator ABI consistent for Debug and Release builds;
consumer build failures include compiler and linker output in the test log.

Package version: **0.3.0**. `RemoteCalendar` and `RemoteTask` include provider
metadata; rebuild native consumers against this version before switching the shared library.
The 2026-10-19 patch-release report records the former package.


C++23-based Qt non-dependent calendar SDK. It provides high-precision time, international calendar and timezone, schedule, to-do, activity, SQLite index, and data models for screen display. It does not reference the UI framework.

Public headers and implementations are grouped by responsibility under `src/`. Include `<iiCalendarIntegration>` and use the `iiCalendarIntegration` namespace. The renamed CMake package exports `iiCalendarIntegration::iiCalendarIntegration`. Python users import `iicalendarintegration`. Rebuild consumers of the former `iiCalendar` package. Existing connection documents retain their account identities.

When a provider can verify the connected account's invitation response, it is
available in `Event.properties` under `currentUserResponseProperty` (Python:
`CURRENT_USER_RESPONSE_PROPERTY`). Missing data remains unknown; responses
belonging to another attendee or an unverified shared-calendar owner are not
treated as the connected account's response. Microsoft calendars must explicitly
indicate they are not shared before their default-calendar response is used.

Verified Google video entry points and Microsoft online-meeting join URLs are
available in `Event.links["conference"]`. Ordinary event page URLs remain
separate; malformed or conflicting meeting addresses are not promoted to a
conference link. The existing Python `Event.links` mapping exposes the same data.

Connected event deletion and task title, notes, completion and deletion use the
selected account and its last complete snapshot. Google and Microsoft writes
carry the provider version in `If-Match`; an absent version is rejected. Device
Reminders are read from the matching EventKit source and an explicitly linked
source ID. Apple and Microsoft support date and basic recurrence edits with
explicit series confirmation. Google Tasks exposes only a scheduled date; it
does not expose task time, start date or recurrence editing. Google and Microsoft
event creation accepts explicit guest addresses; EventKit does not create guests.
Microsoft tasks with non-plain-text notes are read-only to preserve their contents.
The SDK maps supported display alarms and reports unresolved provider reminders.

```sh
python3 -B scripts/bootstrap_icu.py
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel 6
ctest --test-dir build --output-on-failure \
  -E '^iiCalendarIntegration\.(installed_consumer|external_apple)$'
cmake --install build --prefix "$HOME/.local/SDK/iiCalendarIntegration"
```

If ICU already exists, specify `-DICU_ROOT=/path/to/icu` without bootstrap. The required dependencies are SQLite 3.37+, ICU 69+, and a C++23 compiler. Bootstrap validates the official ICU 78.3 archive, retains sources and libraries in `resources/dependencies/`, and removes its temporary build after completion. Network download is performed only during explicit bootstrap execution. The example target is opt-in with `-DIICALENDARINTEGRATION_BUILD_EXAMPLES=ON`. `install.sh` uses `build/` and the normal user SDK prefix; set `IICALENDARINTEGRATION_VALIDATE_INTEGRATION=1` to run the installed-consumer and Apple authorization tests. See [BuildLayout.md](docs/BuildLayout.md).

```cmake
find_package(iiCalendarIntegration 0.3 CONFIG REQUIRED)
target_link_libraries(MyApplication PRIVATE iiCalendarIntegration::iiCalendarIntegration)
```

Installation consumers require SQLite and ICU development package or `ICU_ROOT`. The top-level SDK installer is auto-discovered via CMakeLists.txt. To update the actual user installation on the host, use the SDK installer's `--only iiCalendarIntegration` and the desired prefix.

The specific supported scope, time scales, recurrence rules, and storage contracts are recorded in [design documentation](docs/Design.md); the scope of tests and platform verification is recorded in [verification documentation](docs/Validation.md).

`Store` can also use an already-open `std::shared_ptr<sqlite3>` supplied by the
application. The application supplies a deleter that closes the connection and
must give the store exclusive use of that connection for its lifetime. This
permits application-owned connection setup; `Store::inMemory()` opens an
in-memory database without creating a file. For persistent databases and
account documents, the separately configured [file-provider consumer](examples/file-provider)
shows application-owned composition with iiFileProvider. The former `Store(path)`
and account `saveConnections(path)` / `loadConnections(path)` members have been
removed: applications must migrate to the consumer adapter or supply their own
connection and document I/O. Rebuild existing consumers against the new API.

## Accounts and external calendars

`CalendarAccountManager` connects Google, Microsoft/Outlook, device-managed
Apple and custom providers in a host-owned workspace, with an optional
authenticated iisacc session for existing integrations.
It manages account-scoped snapshots, enable/disable, disconnect,
credential-free connection restoration, expiry and stale-session isolation.
Pass an initial window to a connector or call `synchronize` to publish the
calendar list and all occurrences for that window together.
`updateOccurrenceIfUnchanged` and Python's `update_occurrence_if_unchanged`
require the account-scoped event snapshot captured by the caller. A refreshed
or missing occurrence fails with `Conflict` before a provider write begins;
provider version checks still apply to changes outside the local snapshot.
Google and Microsoft occurrence edits are rejected before sending a request if
the provider did not supply an event version for conditional writing.
The native library remains Qt-free. A header-only adapter reads verified
iiAccountManager 0.2.9+ session bindings and their effective credential expiry.
See [Accounts](docs/Accounts.md) for the public API and complete host wiring.
The account-SDK integration test is configured separately from
`examples/iisacc-bridge`; iiCalendarIntegration's own CMake does not find or link that SDK.
The calendar library itself does not link iiFileProvider Native.

The host owns OAuth, token refresh and secure credential custody. The SDK
resolves/pins Google and Microsoft account identity, performs calendar reads and
validates bounded snapshots. Apple uses the OS EventKit accounts and requires
explicit full-access authorization. Default HTTPS uses libcurl 7.85+; with
`-DIICALENDARINTEGRATION_WITH_CURL=OFF`, inject `CalendarHttpGet`.

`CalendarObjectManager` remains the lower-level provider-object primitive used
by the account facade. Its calendar/event formats, refresh rules and platform
authorization contract are in [External calendars](docs/ExternalCalendars.md).

The optional `iicalendarintegration` Python account API, build requirements and examples are documented in [Accounts.md](docs/Accounts.md#python-account-api-contract).

## License

SPDX-License-Identifier: Apache-2.0

iiCalendarIntegration is an iiSDK module licensed under the
[Apache License, Version 2.0](LICENSE) (SPDX `Apache-2.0`).
The copyright notice is `Copyright (c) 2026 iisacc`. Attribution for this
distribution is in [NOTICE](NOTICE). The Korean statement of the same policy
is [docs/License.md](docs/License.md).

Third-party and vendored code, libraries, fonts, tools, and model weights
keep their original licenses.

The installed CMake package exposes iiSDKCore Contracts as a public dependency.

## Source header layout

Public headers and implementations live together under `src/`, grouped by chronology, events, storage, presentation, integrations and security. See [source layout](docs/SourceLayout.md).
There is no separate authored `include/` tree. The module provides the
`<iiCalendarIntegration>` entry. Installation places only public
headers in the package include directory. Generated export headers belong to
`build/`, not to the authored source tree.

Validate this layout from the SDK workspace with
`python3 -B tests/test_source_header_layout.py`. Reconfigure, build, run CTest,
and verify a staged installed consumer after changing source/header paths.

<!-- workspace-docs:readme:start -->
## Documentation entry points

- Human overview: this English `README.md`.
- Agent instructions: [AGENT.md](AGENT.md).
- Human documentation: [documentation index](docs/README.md).
- Structured agent documentation: [agent index](docs/agent-index.json).
<!-- workspace-docs:readme:end -->

---
수정: Codex (GPT-6) · 2026-12-10 00:08 KST · 모듈 이름과 라이선스 충돌 및 공통 기반 의존성 동기화

## 작성·변경 기록

- 변경: Codex | 2026-12-10T00:08:33+09:00 | 모듈 이름과 라이선스 충돌 및 공통 기반 의존성 동기화.
