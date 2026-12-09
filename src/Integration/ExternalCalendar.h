#pragma once
#include <iiCalendarIntegration/Event.h>
#include <functional>
#include <mutex>
#include <stdexcept>

namespace iiCalendarIntegration {
// Optional Event::properties key for a response verified as belonging to the
// connected account. Absence means unknown or inapplicable, never a decline.
// Providers own the snapshot and never change the invitation through this key.
inline constexpr char currentUserResponseProperty[] = "external.currentUserResponse";
enum class ExternalCalendarErrorCode {
    AuthenticationRequired, PermissionDenied, RateLimited, Transport, InvalidResponse,
    NotFound, LimitExceeded, Busy, StaleSession, Unsupported, Conflict
};
class ExternalCalendarError : public std::runtime_error {
  public:
    ExternalCalendarError(ExternalCalendarErrorCode code, const std::string &message);
    ExternalCalendarErrorCode code() const noexcept { return code_; }
  private:
    ExternalCalendarErrorCode code_;
};
struct ExternalAccount {
    std::string id, providerId, displayName; // Stable login identity, never an access token.
    bool operator==(const ExternalAccount &) const = default;
};
struct RemoteCalendar {
    std::string id, title, description, color;
    std::string zone = "UTC";
    std::string sourceId{}, sourceName{};
    bool primary = false, readOnly = true;
    // A provider may explicitly identify a calendar shared by another owner.
    // Unknown remains null; consumers must not infer ownership from its name.
    std::optional<bool> sharedWithUser;
};
// A writable task collection. isDefault identifies the account's recognized
// default; an unverified same-named device source is explicitly marked below.
struct RemoteTaskList {
    std::string id, title;
    bool isDefault = false;
    // An unverified same-named source is a candidate, not an account match.
    // The caller must obtain explicit confirmation before creating there.
    std::string sourceId{}, sourceName{};
    bool requiresConfirmation = false;
    bool readOnly = false;
};
// A provider task is independent of any calendar. Dates and instants remain
// separate so a date-only task never acquires a fabricated local time.
struct RemoteTask {
    std::string id, remoteId, accountId, listId, listTitle, title, description, version;
    bool completed = false;
    bool recurring = false, sharedAssignment = false, readOnly = false;
    std::optional<Date> dueDate;
    std::optional<Instant> start, due;
    // Date-only starts and authored zones remain distinct from absolute times.
    std::optional<Date> startDate;
    std::string startZone, dueZone;
    // nullopt means the provider's pattern is unknown or too complex to summarize.
    std::optional<Frequency> repeat;
    bool operator==(const RemoteTask &) const = default;
};
// Exactly one value sets a date or time; neither clears it. A timed value
// requires an explicit IANA zone. The caller owns the value and its lifetime.
struct RemoteTaskDateUpdate {
    std::optional<Date> date;
    std::optional<Instant> instant;
    std::string zone;
    bool operator==(const RemoteTaskDateUpdate &) const = default;
};
// Only supplied fields are changed; omitted fields stay under provider control.
struct RemoteTaskUpdate {
    std::optional<std::string> title, description;
    std::optional<bool> completed;
    std::optional<RemoteTaskDateUpdate> start, due;
    // None removes recurrence. Any replacement needs explicit series consent.
    std::optional<Frequency> repeat;
    bool confirmSeries = false;
};
// The only mutable fields for one occurrence. The caller owns this value; no
// provider may infer permission to alter reminders, participants, or recurrence.
struct EventOccurrenceUpdate {
    std::string title;
    Schedule schedule;
};
// Providers return complete, bounded snapshots and expanded occurrences, not recurrence masters.
// Event.id is the provider's occurrence ID; the manager adds account/calendar namespaces.
class ExternalCalendarProvider {
  public:
    virtual ~ExternalCalendarProvider() = default;
    virtual std::string id() const = 0;
    virtual std::vector<RemoteCalendar> calendars() = 0;
    virtual std::vector<Event> events(const RemoteCalendar &calendar, TimeRange window) = 0;
    // Create one event in this provider's calendar. Existing read-only provider
    // implementations inherit an explicit Unsupported result.
    virtual Event createEvent(const RemoteCalendar &calendar, const Event &draft);
    // Update one loaded occurrence; inherited implementations reject writes.
    // The original identifies the occurrence and carries its provider version.
    virtual Event updateOccurrence(const RemoteCalendar &calendar, const Event &original, const EventOccurrenceUpdate &change);
    // Delete exactly the loaded occurrence. Providers must reject absent
    // versions when their conditional-write mechanism requires one.
    virtual void deleteOccurrence(const RemoteCalendar &calendar, const Event &original);
    // Enumerate writable task destinations for this account. Read-only custom
    // providers inherit an explicit Unsupported result.
    virtual std::vector<RemoteTaskList> taskLists();
    // Enumerate collections for reading, including non-default collections.
    // Existing providers may inherit their creation-destination enumeration.
    virtual std::vector<RemoteTaskList> allTaskLists();
    // Explicitly link one task source to this attachment. The caller obtains
    // user consent first; an empty identifier disconnects the extra source.
    virtual void linkTaskSource(const std::string &sourceId);
    // Return all tasks in one provider-owned list as an owning snapshot.
    virtual std::vector<RemoteTask> tasks(const RemoteTaskList &list);
    virtual RemoteTask updateTask(const RemoteTaskList &list, const RemoteTask &original, const RemoteTaskUpdate &change);
    virtual void deleteTask(const RemoteTaskList &list, const RemoteTask &original);
    // Create a task in a previously resolved list; it is not an event snapshot.
    virtual Event createTask(const RemoteTaskList &list, const Event &draft, bool confirmUnverifiedSource = false);
};
struct CalendarObject {
    std::string id, accountId, providerId;
    RemoteCalendar remote;
    std::vector<Event> events;
    std::optional<TimeRange> loadedWindow;
};
enum class ExternalAccountState { Loading, Ready, Failed, AuthenticationRequired };
struct ExternalAccountSnapshot {
    ExternalAccount account;
    ExternalAccountState state = ExternalAccountState::Loading;
    std::optional<ExternalCalendarErrorCode> error;
};
struct ExternalCalendarLimits {
    std::size_t maximumCalendars = 1000, maximumEvents = 10000;
    // Total retained events in one account-wide snapshot.
    std::size_t maximumSnapshotEvents = 100000;
};
class CalendarAccountManager;
// Run synchronous provider operations on an application worker.
// Reads return owning copies. Logout/relogin invalidate in-flight results.
class CalendarObjectManager {
  public:
    explicit CalendarObjectManager(ExternalCalendarLimits limits = {});
    ~CalendarObjectManager();
    CalendarObjectManager(const CalendarObjectManager &) = delete;
    CalendarObjectManager &operator=(const CalendarObjectManager &) = delete;
    // Supply a window to publish the initial calendar list and events together.
    void login(ExternalAccount account, std::shared_ptr<ExternalCalendarProvider> provider,
               std::optional<TimeRange> window = {});
    void refresh(const std::string &accountId);
    // Replace the whole account snapshot once the list and every requested calendar succeed.
    void synchronize(const std::string &accountId, TimeRange window);
    void loadEvents(const std::string &accountId, const std::string &calendarId, TimeRange window);
    // Create in the already-loaded account/calendar without refreshing the list.
    // Call on a worker. A transport failure can leave the remote outcome unknown.
    Event createEvent(const std::string &accountId, const std::string &calendarId, Event draft);
    // Worker-only: commit the provider result to the snapshot only after success.
    Event updateOccurrence(const std::string &accountId, const std::string &calendarId,
                           const std::string &eventId, const EventOccurrenceUpdate &change);
    // Publish the deletion to the owning snapshot only after provider success.
    void deleteOccurrence(const std::string &accountId, const std::string &calendarId, const std::string &eventId);
    // Resolve this account's task lists, reusing the cached list where possible.
    [[nodiscard]] std::vector<RemoteTaskList> taskLists(const std::string &accountId);
    // Read all lists and tasks atomically on a worker; no partial result is returned.
    [[nodiscard]] std::vector<RemoteTask> readTasks(const std::string &accountId);
    // Replace an explicitly approved source and invalidate this account's task snapshot.
    void linkTaskSource(const std::string &accountId, const std::string &sourceId);
    // The expected account/list-scoped snapshot must still match the last
    // complete read; mutations are committed to the snapshot only on success.
    [[nodiscard]] RemoteTask updateTask(const std::string &accountId, const RemoteTask &expected, const RemoteTaskUpdate &change);
    void deleteTask(const std::string &accountId, const RemoteTask &expected);
    // Create a task in a previously resolved list of the selected account.
    // The returned task is not added to the calendar event snapshot.
    Event createTask(const std::string &accountId, const std::string &calendarId,
                     const std::string &taskListId, Event draft, bool confirmUnverifiedSource = false);
    bool logout(const std::string &accountId);
    std::vector<ExternalAccountSnapshot> accounts() const;
    std::vector<CalendarObject> calendars(const std::optional<std::string> &accountId = {}) const;
    std::optional<CalendarObject> calendar(const std::string &id) const;
  private:
    friend class CalendarAccountManager;
    // The account facade permanently closes an attachment when it replaces it.
    void retire();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The injected transport must handle GET, DELETE and JSON POST/PATCH without following
// redirects. Bodies and authorization headers must not be logged.
struct CalendarHttpRequest {
    std::string url;
    std::map<std::string, std::string> headers;
    std::string method = "GET", body{};
};
struct CalendarHttpResponse { int status = 0; std::string body; };
using CalendarHttpGet = std::function<CalendarHttpResponse(const CalendarHttpRequest &)>;
// The host owns OAuth and secure token storage. This callback supplies a current
// access token for ONE account; invoked for each request/page. Reading and
// writing require the corresponding provider-specific delegated scopes.
using CalendarAccessToken = std::function<std::string()>;
struct GoogleCalendarOptions {
    std::size_t maximumPages = 100, maximumCalendars = 1000, maximumEvents = 10000;
};
class GoogleCalendarProvider final : public ExternalCalendarProvider {
  public:
    explicit GoogleCalendarProvider(CalendarAccessToken token, CalendarHttpGet get = {},
                                    GoogleCalendarOptions options = {});
    std::string id() const override { return "google"; }
    std::vector<RemoteCalendar> calendars() override;
    std::vector<Event> events(const RemoteCalendar &calendar, TimeRange window) override;
    Event createEvent(const RemoteCalendar &calendar, const Event &draft) override;
    Event updateOccurrence(const RemoteCalendar &calendar, const Event &original, const EventOccurrenceUpdate &change) override;
    void deleteOccurrence(const RemoteCalendar &calendar, const Event &original) override;
    std::vector<RemoteTaskList> taskLists() override;
    std::vector<RemoteTaskList> allTaskLists() override;
    std::vector<RemoteTask> tasks(const RemoteTaskList &list) override;
    RemoteTask updateTask(const RemoteTaskList &list, const RemoteTask &original, const RemoteTaskUpdate &change) override;
    void deleteTask(const RemoteTaskList &list, const RemoteTask &original) override;
    Event createTask(const RemoteTaskList &list, const Event &draft, bool confirmUnverifiedSource = false) override;
  private:
    CalendarAccessToken token_;
    CalendarHttpGet get_;
    GoogleCalendarOptions options_;
    CalendarHttpResponse request(const std::string &url, const std::string &method = "GET", const std::string &body = {}, const std::string &etag = {});
};

struct MicrosoftCalendarOptions {
    std::size_t maximumPages = 100, maximumCalendars = 1000, maximumEvents = 10000;
};
// Microsoft Graph delegated calendar/task access, immutable-ID projections,
// bounded pagination, and already-expanded calendarView occurrences.
class MicrosoftCalendarProvider final : public ExternalCalendarProvider {
public:
    explicit MicrosoftCalendarProvider(CalendarAccessToken token, CalendarHttpGet get = {}, MicrosoftCalendarOptions options = {});
    std::string id() const override { return "microsoft"; }
    std::vector<RemoteCalendar> calendars() override;
    std::vector<Event> events(const RemoteCalendar &calendar, TimeRange window) override;
    Event createEvent(const RemoteCalendar &calendar, const Event &draft) override;
    Event updateOccurrence(const RemoteCalendar &calendar, const Event &original, const EventOccurrenceUpdate &change) override;
    void deleteOccurrence(const RemoteCalendar &calendar, const Event &original) override;
    std::vector<RemoteTaskList> taskLists() override;
    std::vector<RemoteTaskList> allTaskLists() override;
    std::vector<RemoteTask> tasks(const RemoteTaskList &list) override;
    RemoteTask updateTask(const RemoteTaskList &list, const RemoteTask &original, const RemoteTaskUpdate &change) override;
    void deleteTask(const RemoteTaskList &list, const RemoteTask &original) override;
    Event createTask(const RemoteTaskList &list, const Event &draft, bool confirmUnverifiedSource = false) override;
private:
    CalendarAccessToken token_;
    CalendarHttpGet get_;
    MicrosoftCalendarOptions options_;
    CalendarHttpResponse request(const std::string &url, const std::string &method = "GET", const std::string &body = {}, const std::string &etag = {});
};

enum class AppleCalendarAuthorization { NotDetermined, FullAccess, Denied, Restricted, WriteOnly };
struct AppleCalendarSource {
    std::string id, title;
    // EventKit uses this type for both iCloud and other CalDAV sources.
    bool calDav = false;
};
struct AppleCalendarOptions {
    std::string sourceId; // Empty means all device sources, including iCloud/Google/Exchange.
    std::size_t maximumCalendars = 1000, maximumEvents = 10000;
};
class AppleCalendarProvider final : public ExternalCalendarProvider {
  public:
    explicit AppleCalendarProvider(AppleCalendarOptions options = {});
    ~AppleCalendarProvider() override;
    std::string id() const override { return "apple"; }
    static bool available() noexcept;
    static AppleCalendarAuthorization authorization();
    // Reminders require a separate explicit operating-system permission.
    static AppleCalendarAuthorization remindersAuthorization();
    // Explicit host action; callback may run on an OS queue. The host supplies
    // Info.plist usage descriptions/entitlements and manages callback lifetime.
    void requestAccess(std::function<void(bool)> completion);
    void requestRemindersAccess(std::function<void(bool)> completion);
    std::vector<AppleCalendarSource> sources();
    std::vector<RemoteCalendar> calendars() override;
    std::vector<Event> events(const RemoteCalendar &calendar, TimeRange window) override;
    Event createEvent(const RemoteCalendar &calendar, const Event &draft) override;
    Event updateOccurrence(const RemoteCalendar &calendar, const Event &original, const EventOccurrenceUpdate &change) override;
    void deleteOccurrence(const RemoteCalendar &calendar, const Event &original) override;
    std::vector<RemoteTaskList> taskLists() override;
    // Read only lists whose EventKit source identity matches this account;
    // similarly named candidate sources require separate confirmation.
    std::vector<RemoteTaskList> allTaskLists() override;
    void linkTaskSource(const std::string &sourceId) override;
    std::vector<RemoteTask> tasks(const RemoteTaskList &list) override;
    RemoteTask updateTask(const RemoteTaskList &list, const RemoteTask &original, const RemoteTaskUpdate &change) override;
    void deleteTask(const RemoteTaskList &list, const RemoteTask &original) override;
    Event createTask(const RemoteTaskList &list, const Event &draft, bool confirmUnverifiedSource = false) override;
  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace iiCalendarIntegration
