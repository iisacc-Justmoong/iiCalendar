#include <iiCalendarIntegration/iiCalendarIntegration.h>
#include <iostream>
#include <stdexcept>

using namespace iiCalendarIntegration;
namespace {
int checks = 0;
#define CHECK(...) do { ++checks; if (!(__VA_ARGS__)) throw std::runtime_error(std::string(#__VA_ARGS__) + " at " + std::to_string(__LINE__)); } while (false)
template<class F> void fails(ExternalCalendarErrorCode code, F call) {
    try { call(); } catch (const ExternalCalendarError &error) { CHECK(error.code() == code); return; }
    throw std::runtime_error("expected task read error");
}

// Exercise two list pages, two task pages, undated tasks and date-only Google dates.
void google() {
    std::vector<CalendarHttpRequest> requests;
    GoogleCalendarProvider provider([] { return "fixture"; }, [&](const auto &request) {
        requests.push_back(request);
        if (request.url.find("/users/@me/lists") != std::string::npos) {
            if (request.url.find("pageToken=next") != std::string::npos)
                return CalendarHttpResponse{200, R"({"items":[{"id":"other","title":"Other"}]})"};
            return CalendarHttpResponse{200, R"({"items":[{"id":"one/a","title":"Home"}],"nextPageToken":"next"})"};
        }
        if (request.url.find("pageToken=next") != std::string::npos)
            return CalendarHttpResponse{200, R"({"items":[{"id":"two","title":"No date","status":"completed"}]})"};
        return CalendarHttpResponse{200, R"({"items":[{"id":"one","title":"Date only","notes":"note","status":"needsAction","due":"2026-11-25T00:00:00.000Z"}],"nextPageToken":"next"})"};
    });
    const auto lists = provider.allTaskLists();
    CHECK(lists.size() == 2 && lists[0].id == "one/a" && lists[1].title == "Other");
    const auto tasks = provider.tasks(lists[0]);
    CHECK(tasks.size() == 2 && tasks[0].dueDate == Date(2026, 11, 25));
    CHECK(!tasks[0].due && !tasks[0].start && tasks[0].description == "note");
    CHECK(tasks[1].completed && !tasks[1].dueDate && !tasks[1].due);
    CHECK(requests[2].url.find("one%2Fa/tasks") != std::string::npos);
    CHECK(requests[2].url.find("showHidden=true") != std::string::npos && requests[2].url.find("showAssigned=true") != std::string::npos);
}

// Graph task fields may be null and pagination must never send credentials elsewhere.
void microsoft() {
    std::vector<CalendarHttpRequest> requests;
    MicrosoftCalendarProvider provider([] { return "fixture"; }, [&](const auto &request) {
        requests.push_back(request);
        if (request.url.find("/tasks?") == std::string::npos)
            return CalendarHttpResponse{200, R"({"value":[{"id":"default","displayName":"Tasks","wellknownListName":"defaultList"},{"id":"x/y","displayName":"Other"}]})"};
        if (request.url.find("skiptoken=next") != std::string::npos)
            return CalendarHttpResponse{200, R"({"value":[{"id":"undated","title":"No date","status":"notStarted","dueDateTime":null},{"id":"formatted","@odata.etag":"v1","title":"Formatted note","body":{"contentType":"html","content":"<b>Keep this formatting</b>"}}]})"};
        return CalendarHttpResponse{200, R"({"value":[{"id":"timed","title":"Timed","status":"completed","dueDateTime":{"dateTime":"2026-11-25T10:00:00","timeZone":"Korea Standard Time"},"recurrence":{"pattern":{"type":"weekly","interval":1,"daysOfWeek":["monday","wednesday"]},"range":{"type":"noEnd","startDate":"2026-11-25"}}}],"@odata.nextLink":"https://graph.microsoft.com/v1.0/me/todo/lists/x%2Fy/tasks?$skiptoken=next"})"};
    });
    const auto lists = provider.allTaskLists();
    CHECK(lists.size() == 2 && lists[0].isDefault && !lists[1].isDefault);
    const auto tasks = provider.tasks(lists[1]);
    CHECK(tasks.size() == 3 && tasks[0].completed);
    CHECK(tasks[0].due == Instant::parse("2026-11-25T01:00:00Z") && !tasks[0].dueDate);
    CHECK(tasks[0].recurring && !tasks[0].repeat);
    CHECK(!tasks[1].due && !tasks[1].start);
    CHECK(tasks[2].readOnly);
    const auto requestCount = requests.size();
    RemoteTaskUpdate unsafeNote; unsafeNote.description = "replacement";
    fails(ExternalCalendarErrorCode::PermissionDenied, [&] { (void)provider.updateTask(lists[1], tasks[2], unsafeNote); });
    fails(ExternalCalendarErrorCode::PermissionDenied, [&] { provider.deleteTask(lists[1], tasks[2]); });
    CHECK(requests.size() == requestCount);
    MicrosoftCalendarProvider foreign([] { return "fixture"; }, [](const auto &) {
        return CalendarHttpResponse{200, R"({"value":[],"@odata.nextLink":"https://evil.example/steal"})"};
    });
    fails(ExternalCalendarErrorCode::InvalidResponse, [&] { (void)foreign.tasks({"x", "", false}); });
}

// Provider changes are conditional on the loaded task version and preserve
// fields not present in the explicit patch. No personal account is contacted.
void writes() {
    std::vector<CalendarHttpRequest> requests;
    GoogleCalendarProvider google([] { return "fixture"; }, [&](const CalendarHttpRequest &request) {
        requests.push_back(request);
        if (request.method == "DELETE") return CalendarHttpResponse{204, ""};
        return CalendarHttpResponse{200, R"({"id":"id/1","etag":"v2","title":"New","notes":"Keep","status":"completed","due":"2026-11-25T00:00:00.000Z"})"};
    });
    RemoteTask original; original.id = "id/1"; original.title = "Old"; original.description = "Keep"; original.version = "v1";
    RemoteTaskUpdate patch; patch.title = "New"; patch.completed = true;
    const auto saved = google.updateTask({"list/a", "Work"}, original, patch);
    CHECK(saved.title == "New" && saved.completed && saved.description == "Keep" && saved.version == "v2");
    CHECK(requests.size() == 1 && requests[0].method == "PATCH" && requests[0].headers.at("If-Match") == "v1");
    CHECK(requests[0].url.ends_with("/lists/list%2Fa/tasks/id%2F1"));
    CHECK(requests[0].body.find("\"notes\"") == std::string::npos);
    google.deleteTask({"list/a", "Work"}, saved);
    CHECK(requests.size() == 2 && requests[1].method == "DELETE" && requests[1].headers.at("If-Match") == "v2");
    original.version.clear();
    fails(ExternalCalendarErrorCode::Unsupported, [&] { (void)google.updateTask({"list/a", "Work"}, original, patch); });
    fails(ExternalCalendarErrorCode::Unsupported, [&] { google.deleteTask({"list/a", "Work"}, original); });
    CHECK(requests.size() == 2);
    requests.clear();
    MicrosoftCalendarProvider microsoft([] { return "fixture"; }, [&](const CalendarHttpRequest &request) {
        requests.push_back(request);
        if (request.method == "DELETE") return CalendarHttpResponse{204, ""};
        return CalendarHttpResponse{200, R"({"id":"id/1","@odata.etag":"v3","title":"New","body":{"contentType":"text","content":"Keep"},"status":"completed"})"};
    });
    original.version = "v2";
    const auto graphSaved = microsoft.updateTask({"list/a", "Work"}, original, patch);
    CHECK(graphSaved.title == "New" && graphSaved.completed && graphSaved.version == "v3");
    CHECK(requests[0].method == "PATCH" && requests[0].headers.at("If-Match") == "v2");
    microsoft.deleteTask({"list/a", "Work"}, graphSaved);
    CHECK(requests[1].method == "DELETE" && requests[1].headers.at("If-Match") == "v3");
    original.recurring = true;
    fails(ExternalCalendarErrorCode::Unsupported, [&] { (void)microsoft.updateTask({"list/a", "Work"}, original, patch); });
    fails(ExternalCalendarErrorCode::Unsupported, [&] { microsoft.deleteTask({"list/a", "Work"}, original); });
    CHECK(requests.size() == 2);
}

// Date-only and timed values have distinct provider contracts. Unsupported
// precision and recurrence must fail before any remote request is sent.
void scheduleWrites() {
    std::vector<CalendarHttpRequest> requests;
    GoogleCalendarProvider google([] { return "fixture"; }, [&](const CalendarHttpRequest &request) {
        requests.push_back(request);
        if (request.body.find("\"due\":null") != std::string::npos)
            return CalendarHttpResponse{200, R"({"id":"task","etag":"v3","title":"Task","status":"needsAction"})"};
        return CalendarHttpResponse{200, R"({"id":"task","etag":"v2","title":"Task","status":"needsAction","due":"2026-12-01T00:00:00.000Z"})"};
    });
    RemoteTask task; task.id = "task"; task.title = "Task"; task.version = "v1";
    RemoteTaskUpdate change; RemoteTaskDateUpdate due; due.date = Date(2026, 12, 1); change.due = due;
    auto saved = google.updateTask({"list", "Tasks"}, task, change);
    CHECK(saved.dueDate == Date(2026, 12, 1) && requests[0].body.find("2026-12-01") != std::string::npos);
    change.due = RemoteTaskDateUpdate{};
    saved = google.updateTask({"list", "Tasks"}, saved, change);
    CHECK(!saved.dueDate && requests[1].body.find("\"due\":null") != std::string::npos);
    RemoteTaskDateUpdate timed; timed.instant = Instant::parse("2026-12-01T10:00:00Z"); timed.zone = "UTC";
    change.due = timed;
    fails(ExternalCalendarErrorCode::Unsupported, [&] { (void)google.updateTask({"list", "Tasks"}, saved, change); });
    change.due.reset(); change.repeat = Frequency::Daily; change.confirmSeries = true;
    fails(ExternalCalendarErrorCode::Unsupported, [&] { (void)google.updateTask({"list", "Tasks"}, saved, change); });
    CHECK(requests.size() == 2);

    requests.clear();
    MicrosoftCalendarProvider microsoft([] { return "fixture"; }, [&](const CalendarHttpRequest &request) {
        requests.push_back(request);
        return CalendarHttpResponse{200, R"({"id":"task","@odata.etag":"v2","title":"Task","status":"notStarted","startDateTime":{"dateTime":"2026-12-01T00:00:00","timeZone":"UTC"},"dueDateTime":{"dateTime":"2026-12-01T10:00:00","timeZone":"UTC"},"recurrence":{"pattern":{"type":"daily","interval":1},"range":{"type":"noEnd","startDate":"2026-12-01","recurrenceTimeZone":"UTC"}}})"};
    });
    task.start = Instant::parse("2026-12-01T00:00:00Z"); task.startZone = "UTC";
    change.due = timed; change.repeat = Frequency::Daily; change.confirmSeries = true;
    saved = microsoft.updateTask({"list", "Tasks"}, task, change);
    CHECK(saved.due == timed.instant && saved.repeat == Frequency::Daily && saved.recurring);
    CHECK(requests.size() == 1 && requests[0].headers.at("If-Match") == "v1" &&
          requests[0].body.find("\"recurrence\"") != std::string::npos && requests[0].body.find("\"dueDateTime\"") != std::string::npos);
}

// A list is account-scoped and its IDs cannot collide with another list's IDs.
class Fixture final : public ExternalCalendarProvider {
public:
    explicit Fixture(std::string provider = "fixture") : provider_(std::move(provider)) {}
    int listReads = 0, writes = 0, deletes = 0;
    std::string linkedSource;
    std::string id() const override { return provider_; }
    std::vector<RemoteCalendar> calendars() override { return {}; }
    std::vector<Event> events(const RemoteCalendar &, TimeRange) override { return {}; }
    std::vector<RemoteTaskList> allTaskLists() override {
        RemoteTaskList first{"a", "A", true}, second{"b", "B"}; second.readOnly = true;
        if (!linkedSource.empty()) return {first, second, {"linked", "Linked", false, linkedSource, "Explicit source"}};
        return {first, second};
    }
    std::vector<RemoteTaskList> taskLists() override { ++listReads; return {{"a", "A", true}}; }
    void linkTaskSource(const std::string &source) override {
        if (source.empty()) { linkedSource.clear(); return; }
        if (source != "source-2") throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "source disappeared");
        linkedSource = source;
    }
    std::vector<RemoteTask> tasks(const RemoteTaskList &) override { RemoteTask task; task.id = "same"; task.title = "Test"; task.version = "v1"; task.readOnly = provider_ == "readonly-item"; return {task}; }
    RemoteTask updateTask(const RemoteTaskList &, const RemoteTask &original, const RemoteTaskUpdate &change) override {
        ++writes; auto saved = original; if (change.title) saved.title = *change.title; if (change.completed) saved.completed = *change.completed;
        saved.version = "v2"; return saved;
    }
    void deleteTask(const RemoteTaskList &, const RemoteTask &) override { ++deletes; }
private:
    std::string provider_;
};
void manager() {
    CalendarObjectManager manager;
    auto fixture = std::make_shared<Fixture>(); manager.login({"account", "fixture"}, fixture);
    const auto tasks = manager.readTasks("account");
    CHECK(tasks.size() == 2 && tasks[0].id != tasks[1].id);
    CHECK(tasks[0].accountId == "account" && tasks[0].listId == "a" && tasks[1].listTitle == "B");
    RemoteTaskUpdate change; change.completed = true;
    CHECK(tasks[1].readOnly);
    fails(ExternalCalendarErrorCode::PermissionDenied, [&] { (void)manager.updateTask("account", tasks[1], change); });
    fails(ExternalCalendarErrorCode::PermissionDenied, [&] { manager.deleteTask("account", tasks[1]); });
    CHECK(fixture->writes == 0 && fixture->deletes == 0);
    const auto saved = manager.updateTask("account", tasks[0], change);
    CHECK(saved.id == tasks[0].id && saved.completed && saved.version == "v2" && fixture->writes == 1);
    fails(ExternalCalendarErrorCode::Conflict, [&] { (void)manager.updateTask("account", tasks[0], change); });
    fails(ExternalCalendarErrorCode::Conflict, [&] { manager.deleteTask("account", tasks[0]); });
    CHECK(fixture->writes == 1 && fixture->deletes == 0);
    manager.deleteTask("account", saved);
    CHECK(fixture->deletes == 1);
    fails(ExternalCalendarErrorCode::Conflict, [&] { manager.deleteTask("account", saved); });
    manager.logout("account");
    fails(ExternalCalendarErrorCode::NotFound, [&] { (void)manager.readTasks("account"); });

    auto restricted = std::make_shared<Fixture>("readonly-item");
    manager.login({"restricted", "readonly-item"}, restricted);
    const auto restrictedTasks = manager.readTasks("restricted");
    CHECK(restrictedTasks[0].readOnly);
    fails(ExternalCalendarErrorCode::PermissionDenied, [&] { (void)manager.updateTask("restricted", restrictedTasks[0], change); });
    fails(ExternalCalendarErrorCode::PermissionDenied, [&] { manager.deleteTask("restricted", restrictedTasks[0]); });
    CHECK(restricted->writes == 0 && restricted->deletes == 0);

    auto microsoft = std::make_shared<Fixture>("microsoft");
    manager.login({"ms-account", "microsoft"}, microsoft);
    (void)manager.readTasks("ms-account");
    const auto destinations = manager.taskLists("ms-account");
    CHECK(destinations.size() == 1 && destinations[0].id == "a" && microsoft->listReads == 0);

    auto first = std::make_shared<Fixture>(), second = std::make_shared<Fixture>();
    manager.login({"first", "fixture"}, first); manager.login({"second", "fixture"}, second);
    const auto beforeLink = manager.readTasks("first");
    CHECK(beforeLink.size() == 2 && manager.readTasks("second").size() == 2);
    fails(ExternalCalendarErrorCode::NotFound, [&] { manager.linkTaskSource("first", "missing"); });
    CHECK(first->linkedSource.empty());
    manager.linkTaskSource("first", "source-2");
    fails(ExternalCalendarErrorCode::Conflict, [&] { (void)manager.updateTask("first", beforeLink[0], change); });
    CHECK(manager.readTasks("first").size() == 3 && manager.readTasks("second").size() == 2);
    manager.linkTaskSource("first", "");
    CHECK(manager.readTasks("first").size() == 2 && first->linkedSource.empty());
}
}
int main() {
    try { google(); microsoft(); manager(); writes(); scheduleWrites(); std::cout << checks << " task reading checks passed\n"; }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
