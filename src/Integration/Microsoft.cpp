#include "Http.h"
#include "CurrentUserResponse.h"
#include "ConferenceLink.h"
#include "Invitation.h"
#include "DisplayAlarms.h"
#include "../Chronology/Icu.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <set>

namespace iiCalendarIntegration {
namespace {
using Json = nlohmann::json;
using Code = ExternalCalendarErrorCode;
const std::string endpoint = "https://graph.microsoft.com/v1.0";
constexpr std::size_t maximumBody = 16 * 1024 * 1024;
[[noreturn]] void fail(Code code, const char *message) { throw ExternalCalendarError(code, message); }
std::string encode(const std::string &value) {
    constexpr char hex[] = "0123456789ABCDEF"; std::string result;
    for (const char raw : value) {
        const auto c = static_cast<unsigned char>(raw);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') result += char(c);
        else { result += '%'; result += hex[c >> 4]; result += hex[c & 15]; }
    }
    return result;
}
Json decode(const CalendarHttpResponse &response) {
    if (response.body.size() > maximumBody) fail(Code::LimitExceeded, "Microsoft Calendar response exceeds limit");
    return Json::parse(response.body, [](int depth, Json::parse_event_t, Json &) {
        if (depth > 32) throw std::invalid_argument("JSON depth"); return true;
    });
}
const Json &items(const Json &page) {
    if (!page.is_object() || page.contains("error") || !page.at("value").is_array()) throw std::invalid_argument("collection");
    return page.at("value");
}
std::string next(const Json &page, const std::string &path) {
    if (!page.contains("@odata.nextLink")) return {};
    const auto url = page.at("@odata.nextLink").get<std::string>();
    if (!url.empty() && (!url.starts_with(endpoint + path + '?') || url.find_first_of("\r\n\\#") != std::string::npos || url.find('\0') != std::string::npos))
        throw std::invalid_argument("untrusted pagination URL");
    return url;
}
std::string ianaZone(const std::string &zone) {
    try { return TimeZone(zone).id(); } catch (const std::exception &) {}
    const auto input = icu::UnicodeString::fromUTF8(zone); std::array<UChar, 256> output{}; UErrorCode status = U_ZERO_ERROR;
    const auto count = ucal_getTimeZoneIDForWindowsID(input.getBuffer(), input.length(), "001", output.data(), static_cast<int32_t>(output.size()), &status);
    detail::icuCheck(status);
    if (count <= 0 || count >= static_cast<int32_t>(output.size())) throw std::invalid_argument("unknown Graph time zone");
    return TimeZone(detail::utf8(icu::UnicodeString(output.data(), count))).id();
}
// Graph's all-day dates need a Windows time zone and local midnight boundaries.
std::string windowsZone(const std::string &zone) {
    const auto input = icu::UnicodeString::fromUTF8(TimeZone(zone).id());
    std::array<UChar, 256> output{}; UErrorCode status = U_ZERO_ERROR;
    const auto count = ucal_getWindowsTimeZoneID(input.getBuffer(), input.length(), output.data(), static_cast<int32_t>(output.size()), &status);
    detail::icuCheck(status);
    if (count <= 0 || count >= static_cast<int32_t>(output.size())) throw std::invalid_argument("unsupported Graph time zone");
    return detail::utf8(icu::UnicodeString(output.data(), count));
}
// Graph accepts at most seven fractional second digits; do not round user data.
std::string utcDateTime(Instant instant) {
    if (instant.fraction() % 100'000'000'000ULL != 0)
        throw ExternalCalendarError(Code::Unsupported, "Microsoft Calendar cannot represent this time precision");
    auto result = instant.toString(); result.pop_back(); return result;
}
// Preserve the authored zone while rejecting ambiguous wall times or mappings
// whose Windows-zone rules differ from the supplied IANA zone at this instant.
std::string graphLocalDateTime(Instant instant, const TimeZone &zone, const std::string &windows) {
    (void)utcDateTime(instant);
    const auto local = zone.at(instant).local;
    try {
        if (zone.resolve(local, AmbiguousTime::Reject, MissingTime::Reject) != instant ||
            TimeZone(ianaZone(windows)).at(instant).local != local)
            fail(Code::Unsupported, "Microsoft Calendar cannot preserve this time zone");
    } catch (const ExternalCalendarError &) { throw; }
    catch (...) { fail(Code::Unsupported, "Microsoft Calendar cannot preserve this time zone"); }
    return local.date.toString() + "T" + local.time.toString();
}
struct GraphTime { Instant instant; std::string zone; };
GraphTime time(const Json &value) {
    const auto dateTime = value.at("dateTime").get<std::string>();
    const auto separator = dateTime.find('T'); if (separator == std::string::npos) throw std::invalid_argument("dateTime");
    const auto zone = ianaZone(value.at("timeZone").get<std::string>());
    if (dateTime.find_first_of("Z+-", separator + 1) != std::string::npos) return {Instant::parse(dateTime), zone};
    return {TimeZone(zone).resolve({Date::parse(dateTime.substr(0, separator)), Time::parse(dateTime.substr(separator + 1))}), zone};
}
std::string text(const Json &value, const char *key) {
    return value.contains(key) && !value.at(key).is_null() ? value.at(key).get<std::string>() : std::string();
}
// A Graph task body can contain HTML that the plain-text editor cannot round-trip.
// Keep the item read-only in that case so an edit cannot replace its original data.
void taskBody(const Json &item, RemoteTask &task) {
    if (!item.contains("body") || item.at("body").is_null()) return;
    const auto &body = item.at("body");
    if (!body.is_object() || !body.contains("contentType") || !body.at("contentType").is_string() ||
        body.at("contentType") != "text" || !body.contains("content") ||
        !(body.at("content").is_string() || body.at("content").is_null())) {
        task.readOnly = true;
        return;
    }
    task.description = text(body, "content");
}
// Preserve the provider's authored zone for any schedule that can be edited.
void taskSchedule(const Json &item, RemoteTask &task) {
    if (item.contains("startDateTime")) {
        task.start.reset(); task.startDate.reset(); task.startZone.clear();
        if (!item.at("startDateTime").is_null()) {
            const auto value = time(item.at("startDateTime")); task.start = value.instant; task.startZone = value.zone;
        }
    }
    if (item.contains("dueDateTime")) {
        task.due.reset(); task.dueDate.reset(); task.dueZone.clear();
        if (!item.at("dueDateTime").is_null()) {
            const auto value = time(item.at("dueDateTime")); task.due = value.instant; task.dueZone = value.zone;
        }
    }
    if (!item.contains("recurrence")) return;
    task.recurring = !item.at("recurrence").is_null(); task.repeat.reset();
    if (!task.recurring) { task.repeat = Frequency::None; return; }
    const auto &recurrence = item.at("recurrence");
    if (!recurrence.is_object() || !recurrence.contains("pattern") || !recurrence.contains("range")) return;
    const auto &pattern = recurrence.at("pattern"), &range = recurrence.at("range");
    if (!pattern.is_object() || !range.is_object() || pattern.value("interval", 0) != 1 || range.value("type", std::string()) != "noEnd") return;
    const auto type = pattern.value("type", std::string());
    if (type == "daily") { task.repeat = Frequency::Daily; return; }
    if (!range.contains("startDate") || !range.at("startDate").is_string()) return;
    const auto start = Date::parse(range.at("startDate").get<std::string>());
    static const std::array<const char *, 7> weekdays{"monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday"};
    if (type == "weekly" && pattern.contains("daysOfWeek") && pattern.at("daysOfWeek").is_array() &&
        pattern.at("daysOfWeek").size() == 1 && pattern.at("daysOfWeek")[0] == weekdays.at(start.weekday() - 1)) task.repeat = Frequency::Weekly;
    else if (type == "absoluteMonthly" && pattern.value("dayOfMonth", 0) == static_cast<int>(start.day())) task.repeat = Frequency::Monthly;
    else if (type == "absoluteYearly" && pattern.value("dayOfMonth", 0) == static_cast<int>(start.day()) &&
             pattern.value("month", 0) == static_cast<int>(start.month())) task.repeat = Frequency::Yearly;
}
Json taskDateUpdate(const RemoteTaskDateUpdate &value) {
    if (value.date || (value.instant && value.zone.empty()))
        fail(Code::Unsupported, "Microsoft To Do requires a time and explicit time zone");
    if (!value.instant) {
        if (!value.zone.empty()) throw std::invalid_argument("cleared task date has a time zone");
        return nullptr;
    }
    const TimeZone zone(value.zone); const auto windows = windowsZone(zone.id());
    return {{"dateTime", graphLocalDateTime(*value.instant, zone, windows)}, {"timeZone", windows}};
}
Json taskRepeat(Frequency frequency, Instant anchor, const std::string &zoneId) {
    const TimeZone zone(zoneId); const auto local = zone.at(anchor).local.date;
    const auto windows = windowsZone(zone.id());
    Json pattern{{"interval", 1}};
    static const std::array<const char *, 7> weekdays{"monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday"};
    switch (frequency) {
        case Frequency::Daily: pattern["type"] = "daily"; break;
        case Frequency::Weekly:
            pattern["type"] = "weekly"; pattern["daysOfWeek"] = Json::array({weekdays.at(local.weekday() - 1)});
            pattern["firstDayOfWeek"] = "monday"; break;
        case Frequency::Monthly: pattern["type"] = "absoluteMonthly"; pattern["dayOfMonth"] = local.day(); break;
        case Frequency::Yearly: pattern["type"] = "absoluteYearly"; pattern["dayOfMonth"] = local.day(); pattern["month"] = local.month(); break;
        default: throw std::invalid_argument("invalid task recurrence");
    }
    return {{"pattern", pattern}, {"range", {{"type", "noEnd"}, {"startDate", local.toString()}, {"recurrenceTimeZone", windows}}}};
}
Event event(const Json &item, const RemoteCalendar &calendar) {
    Event result; result.id = item.at("id").get<std::string>(); if (result.id.empty()) throw std::invalid_argument("id");
    const auto type = item.value("type", std::string("singleInstance"));
    if (type != "singleInstance" && type != "occurrence" && type != "exception") throw std::invalid_argument("unexpanded recurrence master");
    result.calendarId = calendar.id; result.title = text(item, "subject"); result.url = text(item, "webLink"); result.color = calendar.color;
    if(item.contains("onlineMeeting") && item.at("onlineMeeting").is_object()) {
        const auto& meeting=item.at("onlineMeeting");
        if(meeting.contains("joinUrl") && meeting.at("joinUrl").is_string()) {
            const auto link=meeting.at("joinUrl").get<std::string>();
            if(detail::conferenceWebLink(link))result.links["conference"]=link;
        }
    }
    result.description = text(item, "bodyPreview");
    if (item.contains("body") && item.at("body").is_object() && item.at("body").value("contentType", std::string()) == "text")
        result.description = text(item.at("body"), "content");
    const auto start = time(item.at("start")), end = time(item.at("end"));
    const auto originalZone = text(item, "originalStartTimeZone");
    const auto zone = originalZone.empty() ? start.zone : ianaZone(originalZone);
    if (item.value("isAllDay", false)) {
        const auto first = TimeZone(zone).at(start.instant).local, last = TimeZone(zone).at(end.instant).local;
        if (first.time != Time() || last.time != Time() || last.date <= first.date) throw std::invalid_argument("all-day boundaries");
        result.schedule = AllDaySchedule{first.date, last.date, zone};
    } else result.schedule = TimedSchedule{{start.instant, end.instant}, zone};
    const auto showAs = item.value("showAs", std::string("busy")); result.busy = showAs != "free";
    result.status = item.value("isCancelled", false) ? EventStatus::Cancelled : showAs == "tentative" ? EventStatus::Tentative : EventStatus::Confirmed;
    const auto sensitivity = item.value("sensitivity", std::string("normal"));
    result.visibility = sensitivity == "confidential" ? Visibility::Confidential : sensitivity == "normal" ? Visibility::Public : Visibility::Private;
    // A shared calendar may describe its owner's response instead of the
    // connected account's. Restrict the account response to the default calendar.
    if (calendar.primary && calendar.sharedWithUser == false && item.contains("responseStatus") && item.at("responseStatus").is_object()) {
        const auto &status = item.at("responseStatus");
        if (status.contains("response") && status.at("response").is_string())
            if (const auto own = detail::currentUserResponse(status.at("response").get<std::string>()))
                result.properties[currentUserResponseProperty] = *own;
    }
    if (item.contains("createdDateTime")) result.created = Instant::parse(item.at("createdDateTime").get<std::string>());
    if (item.contains("lastModifiedDateTime")) result.updated = Instant::parse(item.at("lastModifiedDateTime").get<std::string>());
    if (item.contains("location") && item.at("location").is_object()) result.location.name = text(item.at("location"), "displayName");
    if (item.contains("categories")) result.tags = item.at("categories").get<std::vector<std::string>>();
    if (item.contains("attendees")) for (const auto &attendee : item.at("attendees")) {
        Participant person; const auto &address = attendee.at("emailAddress");
        person.address = text(address, "address"); person.id = person.address; person.name = text(address, "name");
        const auto role = attendee.value("type", std::string("required")); person.role = role == "optional" ? ParticipantRole::Optional : role == "resource" ? ParticipantRole::Resource : ParticipantRole::Required;
        const auto response = attendee.value("status", Json::object()).value("response", std::string());
        person.response = response == "accepted" ? Participation::Accepted : response == "tentativelyAccepted" ? Participation::Tentative
            : response == "declined" ? Participation::Declined : Participation::NeedsAction;
        result.participants.push_back(std::move(person));
    }
    if (item.contains("organizer") && item.at("organizer").contains("emailAddress")) {
        const auto &address = item.at("organizer").at("emailAddress");
        Participant person; person.address = text(address, "address"); person.id = person.address; person.name = text(address, "name"); person.role = ParticipantRole::Organizer;
        result.participants.push_back(std::move(person));
    }
    for (const auto *key : {"iCalUId", "seriesMasterId", "originalStartTimeZone", "originalEndTimeZone", "type", "@odata.etag"})
        if (item.contains(key) && item.at(key).is_string()) result.properties[std::string("microsoft.") + key] = item.at(key).get<std::string>();
    if (item.value("isReminderOn", false)) {
        const auto minutes = item.value("reminderMinutesBeforeStart", std::int64_t(0));
        if (minutes < 0 || minutes > 525600) throw std::invalid_argument("reminder");
        result.alarms.push_back({Duration(minutes * 60), "display", {}});
    }
    result.validate(CalendarRegistry()); return result;
}
template<class Work> auto objects(Work work) {
    try { return work(); }
    catch (const ExternalCalendarError &) { throw; }
    catch (...) { fail(Code::InvalidResponse, "invalid Microsoft Calendar response"); }
}
}
MicrosoftCalendarProvider::MicrosoftCalendarProvider(CalendarAccessToken token, CalendarHttpGet get, MicrosoftCalendarOptions options)
    : token_(std::move(token)), get_(get ? std::move(get) : detail::defaultCalendarHttpGet()), options_(options) {
    if (!token_ || !options_.maximumPages || !options_.maximumCalendars || !options_.maximumEvents)
        throw std::invalid_argument("Microsoft Calendar requires a token callback and positive limits");
}
CalendarHttpResponse MicrosoftCalendarProvider::request(const std::string &url, const std::string &method, const std::string &body, const std::string &etag) {
    std::string token;
    try { token = token_(); }
    catch (const ExternalCalendarError &e) { fail(e.code(), "Microsoft Calendar credential is unavailable"); }
    catch (...) { fail(Code::AuthenticationRequired, "Microsoft Calendar token is unavailable"); }
    if (token.empty() || token.size() > 16384 || token.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~+/=") != std::string::npos)
        fail(Code::AuthenticationRequired, "Microsoft Calendar token is invalid");
    CalendarHttpResponse result;
    auto headers = std::map<std::string, std::string>{{"Authorization", "Bearer " + token}, {"Accept", "application/json"},
        {"Prefer", "outlook.timezone=\"UTC\", IdType=\"ImmutableId\""}};
    if (method == "POST" || method == "PATCH") headers.emplace("Content-Type", "application/json");
    if (!etag.empty()) {
        if (etag.size() > 4096 || etag.find_first_of("\r\n") != std::string::npos) throw std::invalid_argument("invalid calendar version");
        headers.emplace("If-Match", etag);
    }
    try { result = get_({url, std::move(headers), method, body}); }
    catch (...) { fail(Code::Transport, "Microsoft Calendar HTTPS request failed"); }
    if (result.status == 401) fail(Code::AuthenticationRequired, "Microsoft Calendar authentication is required");
    if (result.status == 403) fail(Code::PermissionDenied, "Microsoft Calendar read permission is required");
    if (result.status == 412) fail(Code::Conflict, "Microsoft Calendar event changed");
    if (result.status == 404) fail(Code::NotFound, "Microsoft Calendar was not found");
    if (result.status == 429) fail(Code::RateLimited, "Microsoft Calendar request was rate limited");
    if (result.status != 200 && !(method == "POST" && result.status == 201) && !(method == "DELETE" && result.status == 204)) fail(Code::Transport, "Microsoft Calendar HTTPS request failed");
    return result;
}
Event MicrosoftCalendarProvider::createEvent(const RemoteCalendar &calendar, const Event &draft) {
    if (calendar.id.empty()) throw std::invalid_argument("calendar id is required");
    if (calendar.readOnly) fail(Code::PermissionDenied, "Microsoft Calendar is read-only");
    if (draft.kind != EventKind::Event || draft.recurrence != RecurrenceRule{} ||
        !draft.attachments.empty() || !draft.url.empty() || !draft.tags.empty() ||
        !draft.links.empty() || !draft.properties.empty() || !draft.location.address.empty() || !draft.location.uri.empty() ||
        draft.location.latitude || draft.location.longitude || draft.status != EventStatus::Confirmed || draft.priority ||
        draft.percentComplete || draft.due || draft.completed || draft.created != Instant{} || draft.updated != Instant{} ||
        !draft.color.empty() || draft.calendarSystem != "gregorian")
        fail(Code::Unsupported, "Microsoft Calendar event contains unsupported fields");
    detail::validateInvitation(draft.participants);
    const auto alarms = detail::displayAlarmMinutes(draft.alarms, 1, 525600);
    draft.validate(CalendarRegistry());
    Json body{{"subject", draft.title}, {"body", {{"contentType", "text"}, {"content", draft.description}}},
              {"location", {{"displayName", draft.location.name}}}, {"showAs", draft.busy ? "busy" : "free"},
              {"sensitivity", draft.visibility == Visibility::Public ? "normal" : draft.visibility == Visibility::Confidential ? "confidential" : "private"},
              {"isReminderOn", false}};
    if (!alarms.empty()) { body["isReminderOn"] = true; body["reminderMinutesBeforeStart"] = alarms.front(); }
    if (!draft.participants.empty()) {
        body["attendees"] = Json::array();
        for (const auto &person : draft.participants) {
            const auto role = person.role == ParticipantRole::Optional ? "optional" : person.role == ParticipantRole::Resource ? "resource" : "required";
            Json address{{"address", person.address}};
            if (!person.name.empty()) address["name"] = person.name;
            body["attendees"].push_back({{"emailAddress", std::move(address)}, {"type", role}});
        }
    }
    if (const auto *timed = std::get_if<TimedSchedule>(&draft.schedule)) {
        const TimeZone zone(timed->zone); const auto windows = windowsZone(timed->zone);
        body["start"] = {{"dateTime", graphLocalDateTime(timed->range.start, zone, windows)}, {"timeZone", windows}};
        body["end"] = {{"dateTime", graphLocalDateTime(timed->range.end, zone, windows)}, {"timeZone", windows}};
        body["isAllDay"] = false;
    } else if (const auto *allDay = std::get_if<AllDaySchedule>(&draft.schedule)) {
        const auto zone = windowsZone(allDay->zone);
        body["start"] = {{"dateTime", allDay->start.toString() + "T00:00:00"}, {"timeZone", zone}};
        body["end"] = {{"dateTime", allDay->end.toString() + "T00:00:00"}, {"timeZone", zone}};
        body["isAllDay"] = true;
    } else throw std::invalid_argument("event schedule is required");
    const auto response = request(endpoint + "/me/calendars/" + encode(calendar.id) + "/events", "POST", body.dump());
    return objects([&] { return event(decode(response), calendar); });
}
Event MicrosoftCalendarProvider::updateOccurrence(const RemoteCalendar &calendar, const Event &original, const EventOccurrenceUpdate &change) {
    if (calendar.id.empty() || original.id.empty()) throw std::invalid_argument("calendar and occurrence are required");
    if (calendar.readOnly) fail(Code::PermissionDenied, "Microsoft Calendar is read-only");
    auto candidate = original; candidate.title = change.title; candidate.schedule = change.schedule;
    if (candidate.schedule.index() != original.schedule.index()) fail(Code::Unsupported, "changing all-day type is not supported");
    candidate.validate(CalendarRegistry());
    Json body = Json::object();
    if (change.title != original.title) body["subject"] = change.title;
    if (change.schedule != original.schedule) {
        if (const auto *timed = std::get_if<TimedSchedule>(&change.schedule)) {
            const TimeZone zone(timed->zone); const auto windows = windowsZone(timed->zone);
            body["start"] = {{"dateTime", graphLocalDateTime(timed->range.start, zone, windows)}, {"timeZone", windows}};
            body["end"] = {{"dateTime", graphLocalDateTime(timed->range.end, zone, windows)}, {"timeZone", windows}};
        } else if (const auto *allDay = std::get_if<AllDaySchedule>(&change.schedule)) {
            const auto zone = windowsZone(allDay->zone);
            body["start"] = {{"dateTime", allDay->start.toString() + "T00:00:00"}, {"timeZone", zone}};
            body["end"] = {{"dateTime", allDay->end.toString() + "T00:00:00"}, {"timeZone", zone}};
        } else throw std::invalid_argument("event schedule is required");
    }
    if (body.empty()) return original;
    const auto version = original.properties.find("microsoft.@odata.etag");
    if (version == original.properties.end() || version->second.empty())
        fail(Code::Unsupported, "Microsoft Calendar did not provide an event version");
    const auto response = request(endpoint + "/me/calendars/" + encode(calendar.id) + "/events/" + encode(original.id),
                                  "PATCH", body.dump(), version->second);
    auto saved = objects([&] { return event(decode(response), calendar); });
    if (saved.id != original.id) fail(Code::InvalidResponse, "Microsoft Calendar returned a different occurrence");
    return saved;
}
void MicrosoftCalendarProvider::deleteOccurrence(const RemoteCalendar &calendar, const Event &original) {
    if (calendar.id.empty() || original.id.empty()) throw std::invalid_argument("calendar and occurrence are required");
    if (calendar.readOnly) fail(Code::PermissionDenied, "Microsoft Calendar is read-only");
    const auto version = original.properties.find("microsoft.@odata.etag");
    if (version == original.properties.end() || version->second.empty()) fail(Code::Unsupported, "Microsoft Calendar did not provide an event version");
    (void)request(endpoint + "/me/calendars/" + encode(calendar.id) + "/events/" + encode(original.id), "DELETE", {}, version->second);
}
std::vector<RemoteTaskList> MicrosoftCalendarProvider::taskLists() {
    auto result = allTaskLists();
    std::erase_if(result, [](const auto &list) { return !list.isDefault; });
    if (result.size() != 1) fail(Code::NotFound, "Microsoft default task list is unavailable");
    return result;
}
std::vector<RemoteTaskList> MicrosoftCalendarProvider::allTaskLists() {
    return objects([&] {
        const std::string path = "/me/todo/lists";
        auto url = endpoint + path + "?$select=id,displayName,wellknownListName&$top=200";
        std::set<std::string> pages, ids;
        std::vector<RemoteTaskList> result;
        for (std::size_t page = 0; !url.empty(); ++page) {
            if (page >= options_.maximumPages) fail(Code::LimitExceeded, "Microsoft task list page limit exceeded");
            if (!pages.insert(url).second) throw std::invalid_argument("repeated task list page");
            const auto data = decode(request(url));
            for (const auto &item : items(data)) {
                const auto id = text(item, "id");
                if (id.empty() || !ids.insert(id).second) throw std::invalid_argument("task list identity");
                if (ids.size() > options_.maximumCalendars) fail(Code::LimitExceeded, "Microsoft task list limit exceeded");
                result.push_back({id, text(item, "displayName"), item.value("wellknownListName", std::string()) == "defaultList"});
            }
            url = next(data, path);
        }
        if (std::count_if(result.begin(), result.end(), [](const auto &list) { return list.isDefault; }) > 1)
            throw std::invalid_argument("duplicate default task list");
        return result;
    });
}
std::vector<RemoteTask> MicrosoftCalendarProvider::tasks(const RemoteTaskList &list) {
    if (list.id.empty()) throw std::invalid_argument("task list id is required");
    return objects([&] {
        const auto path = "/me/todo/lists/" + encode(list.id) + "/tasks";
        auto url = endpoint + path + "?$top=200";
        std::set<std::string> pages, ids; std::vector<RemoteTask> result;
        for (std::size_t page = 0; !url.empty(); ++page) {
            if (page >= options_.maximumPages) fail(Code::LimitExceeded, "Microsoft task page limit exceeded");
            if (!pages.insert(url).second) throw std::invalid_argument("repeated task page");
            const auto data = decode(request(url));
            for (const auto &item : items(data)) {
                if (result.size() >= options_.maximumEvents) fail(Code::LimitExceeded, "Microsoft task count limit exceeded");
                RemoteTask task; task.id = text(item, "id");
                if (task.id.empty() || !ids.insert(task.id).second) throw std::invalid_argument("task identity");
                task.title = text(item, "title"); task.completed = text(item, "status") == "completed";
                task.version = text(item, "@odata.etag");
                taskBody(item, task);
                taskSchedule(item, task);
                result.push_back(std::move(task));
            }
            url = next(data, path);
        }
        return result;
    });
}
RemoteTask MicrosoftCalendarProvider::updateTask(const RemoteTaskList &list, const RemoteTask &original, const RemoteTaskUpdate &change) {
    if (list.id.empty() || original.id.empty()) throw std::invalid_argument("task list and task are required");
    if (list.readOnly || original.readOnly) fail(Code::PermissionDenied, "Microsoft To Do task is read-only");
    if (original.version.empty()) fail(Code::Unsupported, "Microsoft To Do did not provide a task version");
    if ((original.recurring || change.repeat) && !change.confirmSeries) fail(Code::Unsupported, "Recurring task changes need a confirmed scope");
    Json body = Json::object();
    if (change.title) body["title"] = *change.title;
    if (change.description) body["body"] = {{"contentType", "text"}, {"content", *change.description}};
    if (change.completed) body["status"] = *change.completed ? "completed" : "notStarted";
    if (change.start) body["startDateTime"] = taskDateUpdate(*change.start);
    if (change.due) body["dueDateTime"] = taskDateUpdate(*change.due);
    if (change.repeat) {
        if (*change.repeat == Frequency::None) body["recurrence"] = nullptr;
        else {
            const auto start = change.start ? change.start->instant : original.start;
            const auto due = change.due ? change.due->instant : original.due;
            const auto anchor = start ? start : due;
            const auto zone = start ? (change.start ? change.start->zone : original.startZone) :
                                      (change.due ? change.due->zone : original.dueZone);
            if (!anchor || zone.empty()) fail(Code::Unsupported, "A dated task is required for Microsoft recurrence");
            body["recurrence"] = taskRepeat(*change.repeat, *anchor, zone);
        }
    }
    if (body.empty()) return original;
    const auto response = request(endpoint + "/me/todo/lists/" + encode(list.id) + "/tasks/" + encode(original.id), "PATCH", body.dump(), original.version);
    return objects([&] {
        const auto item = decode(response); RemoteTask task = original;
        if (text(item, "id") != original.id) throw std::invalid_argument("task identity");
        task.version = text(item, "@odata.etag"); task.title = text(item, "title");
        taskBody(item, task);
        taskSchedule(item, task);
        task.completed = text(item, "status") == "completed";
        if ((change.title && task.title != *change.title) || (change.description && task.description != *change.description) ||
            (change.completed && task.completed != *change.completed) ||
            (change.start && (!item.contains("startDateTime") || task.start != change.start->instant)) ||
            (change.due && (!item.contains("dueDateTime") || task.due != change.due->instant)) ||
            (change.repeat && (!item.contains("recurrence") || task.repeat != change.repeat)))
            throw std::invalid_argument("task update was not confirmed");
        return task;
    });
}
void MicrosoftCalendarProvider::deleteTask(const RemoteTaskList &list, const RemoteTask &original) {
    if (list.id.empty() || original.id.empty()) throw std::invalid_argument("task list and task are required");
    if (list.readOnly || original.readOnly) fail(Code::PermissionDenied, "Microsoft To Do task is read-only");
    if (original.version.empty()) fail(Code::Unsupported, "Microsoft To Do did not provide a task version");
    if (original.recurring) fail(Code::Unsupported, "Recurring task deletion needs a confirmed scope");
    (void)request(endpoint + "/me/todo/lists/" + encode(list.id) + "/tasks/" + encode(original.id), "DELETE", {}, original.version);
}
Event MicrosoftCalendarProvider::createTask(const RemoteTaskList &list, const Event &draft, bool) {
    if (list.id.empty() || !list.isDefault) fail(Code::NotFound, "Microsoft default task list is required");
    if (draft.kind != EventKind::Task || draft.recurrence != RecurrenceRule{} || !draft.participants.empty() ||
        !draft.attachments.empty() || !draft.alarms.empty() || !draft.url.empty() || !draft.tags.empty() ||
        !draft.links.empty() || !draft.properties.empty() || !draft.location.name.empty() ||
        !draft.location.address.empty() || !draft.location.uri.empty() || draft.location.latitude || draft.location.longitude ||
        draft.status != EventStatus::Confirmed || draft.priority || draft.percentComplete || draft.due || draft.completed ||
        draft.created != Instant{} || draft.updated != Instant{} || !draft.color.empty() || draft.calendarSystem != "gregorian")
        fail(Code::Unsupported, "Microsoft To Do task contains unsupported fields");
    draft.validate(CalendarRegistry());
    const auto *timed = std::get_if<TimedSchedule>(&draft.schedule);
    if (!timed) fail(Code::Unsupported, "Microsoft To Do date-only tasks are not supported yet");
    const TimeZone zone(timed->zone); const auto windows = windowsZone(timed->zone);
    const Json body{{"title", draft.title}, {"body", {{"contentType", "text"}, {"content", draft.description}}},
        {"startDateTime", {{"dateTime", graphLocalDateTime(timed->range.start, zone, windows)}, {"timeZone", windows}}},
        {"dueDateTime", {{"dateTime", graphLocalDateTime(timed->range.end, zone, windows)}, {"timeZone", windows}}}};
    const auto response = request(endpoint + "/me/todo/lists/" + encode(list.id) + "/tasks", "POST", body.dump());
    return objects([&] {
        const auto item = decode(response);
        Event saved; saved.id = item.at("id").get<std::string>(); saved.title = item.at("title").get<std::string>();
        if (saved.id.empty()) throw std::invalid_argument("task id");
        if (item.contains("body") && item.at("body").is_object() && item.at("body").value("contentType", std::string()) == "text")
            saved.description = text(item.at("body"), "content");
        saved.kind = EventKind::Task;
        saved.schedule = TimedSchedule{{time(item.at("startDateTime")).instant, time(item.at("dueDateTime")).instant}, timed->zone};
        saved.validate(CalendarRegistry());
        return saved;
    });
}
std::vector<RemoteCalendar> MicrosoftCalendarProvider::calendars() {
    return objects([&] {
        const std::string path = "/me/calendars"; std::string url = endpoint + path + "?$top=200";
        std::set<std::string> pages, ids; std::vector<RemoteCalendar> result;
        for (std::size_t page = 0; !url.empty(); ++page) {
            if (page >= options_.maximumPages) fail(Code::LimitExceeded, "Microsoft Calendar page limit exceeded");
            if (!pages.insert(url).second) throw std::invalid_argument("repeated page");
            const auto data = decode(request(url));
            for (const auto &item : items(data)) {
                if (result.size() == options_.maximumCalendars) fail(Code::LimitExceeded, "Microsoft Calendar count limit exceeded");
                RemoteCalendar value; value.id = item.at("id").get<std::string>(); value.title = text(item, "name");
                if (value.id.empty() || !ids.insert(value.id).second) throw std::invalid_argument("calendar identity");
                value.color = text(item, "hexColor"); if (value.color.empty()) value.color = text(item, "color");
                value.primary = item.value("isDefaultCalendar", false); value.readOnly = !item.value("canEdit", false);
                if (item.contains("isSharedWithMe") && item.at("isSharedWithMe").is_boolean())
                    value.sharedWithUser = item.at("isSharedWithMe").get<bool>();
                if (item.contains("owner") && item.at("owner").is_object()) { value.sourceId = text(item.at("owner"), "address"); value.sourceName = text(item.at("owner"), "name"); }
                result.push_back(std::move(value));
            }
            url = next(data, path);
        }
        return result;
    });
}
std::vector<Event> MicrosoftCalendarProvider::events(const RemoteCalendar &calendar, TimeRange window) {
    if (calendar.id.empty() || window.end <= window.start) throw std::invalid_argument("Microsoft Calendar requires a calendar and positive time window");
    return objects([&] {
        const auto path = "/me/calendars/" + encode(calendar.id) + "/calendarView";
        const auto end = window.end.fraction() ? Instant(window.end.seconds()) + Duration(1) : window.end;
        auto url = endpoint + path + "?startDateTime=" + encode(Instant(window.start.seconds()).toString())
            + "&endDateTime=" + encode(end.toString()) + "&$top=200";
        std::set<std::string> pages, ids; std::vector<Event> result; std::size_t total = 0;
        for (std::size_t page = 0; !url.empty(); ++page) {
            if (page >= options_.maximumPages) fail(Code::LimitExceeded, "Microsoft Calendar page limit exceeded");
            if (!pages.insert(url).second) throw std::invalid_argument("repeated page");
            const auto data = decode(request(url));
            for (const auto &item : items(data)) {
                if (++total > options_.maximumEvents) fail(Code::LimitExceeded, "Microsoft Calendar event limit exceeded");
                auto value = event(item, calendar);
                if (!ids.insert(value.id).second) throw std::invalid_argument("duplicate event");
                if (value.status != EventStatus::Cancelled && value.range()->overlaps(window)) result.push_back(std::move(value));
            }
            url = next(data, path);
        }
        return result;
    });
}
} // namespace iiCalendarIntegration
