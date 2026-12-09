#include <iiCalendarIntegration/iiCalendarIntegration.h>
#include <nlohmann/json.hpp>
#include <iostream>

using namespace iiCalendarIntegration;
using Json = nlohmann::json;
namespace {
int checks = 0;
#define CHECK(...) do { ++checks; if (!(__VA_ARGS__)) throw std::runtime_error(std::string(#__VA_ARGS__) + " at " + std::to_string(__LINE__)); } while (false)
template<class F> void fails(ExternalCalendarErrorCode code, F call) {
    try { call(); } catch (const ExternalCalendarError &e) { CHECK(e.code() == code); return; }
    throw std::runtime_error("expected Graph error");
}
CalendarHttpResponse response(const Json &value) { return {200, value.dump()}; }
Json event(std::string id = "event") {
    return {{"id", id}, {"subject", "Work"}, {"type", "occurrence"}, {"originalStartTimeZone", "Korea Standard Time"},
        {"start", {{"dateTime", "2026-10-02T00:00:00.1234567"}, {"timeZone", "UTC"}}},
        {"end", {{"dateTime", "2026-10-02T01:00:00.1234567"}, {"timeZone", "UTC"}}},
        {"bodyPreview", "plain text"}, {"showAs", "tentative"}, {"sensitivity", "private"},
        {"seriesMasterId", "series"}, {"categories", {"Work"}}, {"isReminderOn", true}, {"reminderMinutesBeforeStart", 15}};
}
void tests() {
    std::vector<CalendarHttpRequest> requests;
    auto get = [&](const CalendarHttpRequest &request) {
        requests.push_back(request);
        CHECK(request.headers.at("Authorization") == "Bearer fixture-token");
        CHECK(request.headers.at("Prefer").find("ImmutableId") != std::string::npos);
        if (request.url.find("/todo/lists") != std::string::npos) {
            if (request.method == "POST") return CalendarHttpResponse{201, Json{{"id", "task-id"}, {"title", "Meeting"},
                {"startDateTime", {{"dateTime", "2026-10-02T00:00:00"}, {"timeZone", "UTC"}}},
                {"dueDateTime", {{"dateTime", "2026-10-02T01:00:00"}, {"timeZone", "UTC"}}}}.dump()};
            return response({{"value", Json::array({{{"id", "tasks/id"}, {"displayName", "Tasks"}, {"wellknownListName", "defaultList"}}})}});
        }
        if (request.method == "PATCH") { auto saved = event(); saved["subject"] = "Changed"; return response(saved); }
        if (request.method == "POST") return CalendarHttpResponse{201, event("created").dump()};
        if (request.url.find("calendarView") == std::string::npos) {
            if (request.url.find("skiptoken") != std::string::npos) return response({{"value", Json::array({{{"id", "second"}, {"name", "Personal"}}})}});
            return response({{"value", Json::array({{{"id", "a/b ?"}, {"name", "Work"}, {"isDefaultCalendar", true}, {"isSharedWithMe", false}, {"canEdit", true}}})},
                {"@odata.nextLink", "https://graph.microsoft.com/v1.0/me/calendars?$skiptoken=next"}});
        }
        auto allDay = event("all-day"); allDay["isAllDay"] = true;allDay["onlineMeeting"]={{"joinUrl","javascript:alert(1)"}};
        allDay["start"]["dateTime"] = "2026-10-01T15:00:00"; allDay["end"]["dateTime"] = "2026-10-02T15:00:00";
        auto cancelled = event("cancelled"); cancelled["isCancelled"] = true;
        auto timed = event(); timed["responseStatus"] = {{"response", "declined"}};
        timed["webLink"]="https://calendar.example/event";timed["onlineMeeting"]={{"joinUrl","https://meet.example/room"}};
        allDay["attendees"] = Json::array({{{"emailAddress", {{"address", "other@example.test"}}}, {"status", {{"response", "declined"}}}}});
        return response({{"value", Json::array({timed, allDay, cancelled})}});
    };
    MicrosoftCalendarProvider provider([] { return "fixture-token"; }, get);
    const auto calendars = provider.calendars(); CHECK(calendars.size() == 2 && calendars[0].primary && !calendars[0].readOnly && calendars[0].sharedWithUser == false);
    const TimeRange window{Instant::parse("2026-10-01T00:00:00Z"), Instant::parse("2026-10-04T00:00:00Z")};
    Event draft; draft.id = "draft"; draft.title = "Meeting"; draft.description = "Notes";
    draft.schedule = TimedSchedule{{Instant::parse("2026-10-02T00:00:00Z"), Instant::parse("2026-10-02T01:00:00Z")}, "UTC"};
    requests.clear(); const auto created = provider.createEvent(calendars[0], draft);
    CHECK(requests.size() == 1 && requests[0].method == "POST" && created.id == "created");
    CHECK(requests[0].url == "https://graph.microsoft.com/v1.0/me/calendars/a%2Fb%20%3F/events");
    const auto sent = Json::parse(requests[0].body);
    CHECK(sent.at("subject") == "Meeting" && sent.at("body").at("content") == "Notes");
    CHECK(sent.at("start").at("dateTime") == "2026-10-02T00:00:00" && sent.at("start").at("timeZone") == "UTC");
    requests.clear(); draft.alarms.push_back({Duration(600)});
    (void)provider.createEvent(calendars[0], draft);
    CHECK(Json::parse(requests[0].body).at("isReminderOn") == true && Json::parse(requests[0].body).at("reminderMinutesBeforeStart") == 10);
    draft.alarms.clear();
    requests.clear(); draft.participants = {{.id = "guest", .name = "Guest", .address = "guest@example.test"}};
    (void)provider.createEvent(calendars[0], draft);
    CHECK(requests.size() == 1 && Json::parse(requests[0].body).at("attendees")[0].at("emailAddress").at("address") == "guest@example.test");
    requests.clear(); draft.participants[0].address = "not-an-address";
    fails(ExternalCalendarErrorCode::Unsupported, [&] { (void)provider.createEvent(calendars[0], draft); });
    CHECK(requests.empty()); draft.participants.clear();
    draft.schedule = TimedSchedule{{Instant::parse("2026-10-02T00:00:00Z"), Instant::parse("2026-10-02T01:00:00Z")}, "Asia/Seoul"};
    requests.clear(); (void)provider.createEvent(calendars[0], draft);
    const auto zoned = Json::parse(requests[0].body);
    CHECK(zoned.at("start").at("dateTime") == "2026-10-02T09:00:00");
    CHECK(zoned.at("start").at("timeZone") == "Korea Standard Time");
    requests.clear();
    draft.schedule = TimedSchedule{{Instant::parse("2026-11-01T05:30:00Z"), Instant::parse("2026-11-01T06:30:00Z")}, "America/New_York"};
    fails(ExternalCalendarErrorCode::Unsupported, [&] { (void)provider.createEvent(calendars[0], draft); });
    CHECK(requests.empty());
    draft.schedule = TimedSchedule{{Instant::parse("2026-10-02T00:00:00Z"), Instant::parse("2026-10-02T01:00:00Z")}, "UTC"};
    requests.clear(); auto lists = provider.taskLists();
    CHECK(requests.size() == 1 && lists.size() == 1 && lists[0].isDefault);
    draft.kind = EventKind::Task; requests.clear();
    const auto createdTask = provider.createTask(lists[0], draft);
    CHECK(requests.size() == 1 && requests[0].method == "POST" && createdTask.kind == EventKind::Task);
    CHECK(requests[0].url == "https://graph.microsoft.com/v1.0/me/todo/lists/tasks%2Fid/tasks");
    CHECK(Json::parse(requests[0].body).at("dueDateTime").at("dateTime") == "2026-10-02T01:00:00");
    const auto events = provider.events(calendars[0], window); CHECK(events.size() == 2);
    CHECK(events[0].url == "https://calendar.example/event" && events[0].links.at("conference") == "https://meet.example/room");
    CHECK(!events[1].links.contains("conference"));
    CHECK(events[0].properties.at("external.currentUserResponse") == "declined");
    CHECK(!events[1].properties.contains("external.currentUserResponse"));
    CHECK(requests.back().url.find("a%2Fb%20%3F/calendarView") != std::string::npos);
    auto instance = events[0]; instance.properties["microsoft.@odata.etag"] = "version-1";
    requests.clear();
    MicrosoftCalendarProvider deleting([] { return "fixture-token"; }, [&](const auto &request) {
        requests.push_back(request); return CalendarHttpResponse{204, ""};
    });
    deleting.deleteOccurrence(calendars[0], instance);
    CHECK(requests.size() == 1 && requests[0].method == "DELETE" && requests[0].headers.at("If-Match") == "version-1");
    CHECK(requests[0].url.ends_with("/events/event"));
    auto unversionedDelete = instance; unversionedDelete.properties.erase("microsoft.@odata.etag");
    fails(ExternalCalendarErrorCode::Unsupported, [&] { deleting.deleteOccurrence(calendars[0], unversionedDelete); });
    CHECK(requests.size() == 1);
    EventOccurrenceUpdate change{"Changed", instance.schedule};
    requests.clear();
    CHECK(provider.updateOccurrence(calendars[0], instance, change).title == "Changed");
    CHECK(requests.size() == 1 && requests[0].method == "PATCH" && requests[0].url.ends_with("/events/event"));
    CHECK(requests[0].headers.at("If-Match") == "version-1");
    const auto patch = Json::parse(requests[0].body);
    CHECK(patch.size() == 1 && patch.contains("subject"));
    auto unversioned = instance; unversioned.properties.erase("microsoft.@odata.etag");
    const auto beforeUnversioned = requests.size();
    fails(ExternalCalendarErrorCode::Unsupported, [&] { (void)provider.updateOccurrence(calendars[0], unversioned, change); });
    unversioned.properties["microsoft.@odata.etag"] = "";
    fails(ExternalCalendarErrorCode::Unsupported, [&] { (void)provider.updateOccurrence(calendars[0], unversioned, change); });
    CHECK(requests.size() == beforeUnversioned);
    MicrosoftCalendarProvider conflict([] { return "fixture-token"; }, [](const auto &) { return CalendarHttpResponse{412, ""}; });
    fails(ExternalCalendarErrorCode::Conflict, [&] { conflict.updateOccurrence(calendars[0], instance, change); });
    CHECK(events[0].zone() == "Asia/Seoul" && events[0].status == EventStatus::Tentative);
    CHECK(events[0].range()->start.fraction() == 123456700000000000ULL);
    CHECK(events[0].alarms[0].beforeStart == Duration(900));
    CHECK(std::get<AllDaySchedule>(events[1].schedule).start == Date(2026, 10, 2));
    CHECK(std::get<AllDaySchedule>(events[1].schedule).end == Date(2026, 10, 3));
    const auto shared = provider.events(calendars[1], window);
    CHECK(!shared[0].properties.contains("external.currentUserResponse"));
    auto sharedDefault = calendars[0]; sharedDefault.sharedWithUser = true;
    CHECK(!provider.events(sharedDefault, window)[0].properties.contains("external.currentUserResponse"));
    sharedDefault.sharedWithUser.reset();
    CHECK(!provider.events(sharedDefault, window)[0].properties.contains("external.currentUserResponse"));
    for (const auto [status, code] : {std::pair{401, ExternalCalendarErrorCode::AuthenticationRequired}, {403, ExternalCalendarErrorCode::PermissionDenied},
             {404, ExternalCalendarErrorCode::NotFound}, {429, ExternalCalendarErrorCode::RateLimited}, {503, ExternalCalendarErrorCode::Transport}}) {
        MicrosoftCalendarProvider failing([] { return "fixture-token"; }, [=](auto &) { return CalendarHttpResponse{status, "private upstream failure"}; });
        fails(code, [&] { (void)failing.calendars(); });
    }
    unsigned calls = 0;
    MicrosoftCalendarProvider foreign([] { return "fixture-token"; }, [&](auto &) {
        ++calls; return response({{"value", Json::array()}, {"@odata.nextLink", "https://attacker.example/steal"}});
    });
    fails(ExternalCalendarErrorCode::InvalidResponse, [&] { (void)foreign.calendars(); }); CHECK(calls == 1);
    MicrosoftCalendarProvider repeated([] { return "fixture-token"; }, [&](const auto &request) {
        return response({{"value", Json::array()}, {"@odata.nextLink", request.url}});
    });
    fails(ExternalCalendarErrorCode::InvalidResponse, [&] { (void)repeated.calendars(); });
    MicrosoftCalendarProvider duplicate([] { return "fixture-token"; }, [&](auto &) {
        return response({{"value", Json::array({{{"id", "same"}}, {{"id", "same"}}})}});
    });
    fails(ExternalCalendarErrorCode::InvalidResponse, [&] { (void)duplicate.calendars(); });
    MicrosoftCalendarProvider limited([] { return "fixture-token"; }, get, {1, 1000, 10000});
    fails(ExternalCalendarErrorCode::LimitExceeded, [&] { (void)limited.calendars(); });
    MicrosoftCalendarProvider master([] { return "fixture-token"; }, [&](auto &) {
        auto value = event(); value["type"] = "seriesMaster"; return response({{"value", Json::array({value})}});
    });
    fails(ExternalCalendarErrorCode::InvalidResponse, [&] { (void)master.events(calendars[0], window); });
    MicrosoftCalendarProvider injected([] { return "token\r\nInjected: header"; }, get);
    fails(ExternalCalendarErrorCode::AuthenticationRequired, [&] { (void)injected.calendars(); });
    // Graph presents a 25-hour all-day span through UTC across US DST ending.
    MicrosoftCalendarProvider dst([] { return "fixture-token"; }, [&](auto &) {
        auto value = event(); value["isAllDay"] = true; value["originalStartTimeZone"] = "Pacific Standard Time";
        value["start"]["dateTime"] = "2026-11-01T07:00:00"; value["end"]["dateTime"] = "2026-11-02T08:00:00";
        return response({{"value", Json::array({value})}});
    });
    const auto fall = dst.events(calendars[0], {Instant::parse("2026-11-01T00:00:00Z"), Instant::parse("2026-11-03T00:00:00Z")});
    CHECK(fall.size() == 1 && fall[0].range()->end - fall[0].range()->start == Duration(25 * 3600));
}
}
int main() { try { tests(); std::cout << checks << " Microsoft Calendar checks passed\n"; } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; } }
