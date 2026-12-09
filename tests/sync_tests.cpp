#include <iiCalendarIntegration/Sync.h>
#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace iiCalendarIntegration;

namespace {
void check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
template<class F> void rejects(F work) {
    try { work(); } catch (const std::exception &) { return; }
    throw std::runtime_error("expected failure");
}
}

int main() {
    try {
        CalendarRegistry registry;
        Event original;
        original.id = "event-한";
        original.ownerId = "owner";
        original.title = "Meeting";
        original.schedule = TimedSchedule{{Instant(100, 42), Instant(200, 42)}, "UTC"};
        original.recurrence.frequency = Frequency::Weekly;
        original.tags = {"work"};
        auto bytes = encodeSyncEvent(original, "owner", registry);
        check(decodeSyncEvent(bytes, "owner", registry) == original, "event data changed during encoding");
        rejects([&] { (void)decodeSyncEvent(bytes, "other", registry); });
        bytes.resize(12);
        rejects([&] { (void)decodeSyncEvent(bytes, "owner", registry); });
        Event large = original; large.description = std::string(50 * 1024, 'x');
        rejects([&] { (void)encodeSyncEvent(large, "owner", registry); });

        const std::vector<CalendarSyncState> baseline{{"unchanged", 1, "r1"}, {"upload", 1, "r1"},
            {"download", 1, "r1"}, {"delete_remote", 1, "r1"}, {"delete_local", 1, "r1"},
            {"conflict", 1, "r1"}, {"both_deleted", 1, "r1"}};
        const std::vector<CalendarSyncState> current{{"unchanged", 1, "r1"}, {"upload", 2, "r1"},
            {"download", 1, "r2"}, {"delete_remote", {}, "r1"}, {"delete_local", 1, {}},
            {"conflict", 2, "r2"}, {"new_local", 1, {}}, {"new_remote", {}, "r1"}};
        const auto changes = planCalendarSync(current, baseline);
        const auto has = [&](const char *id, CalendarSyncOperation op) {
            return std::any_of(changes.begin(), changes.end(), [&](const auto &c) { return c.id == id && c.operation == op; });
        };
        check(changes.size() == 7 && has("upload", CalendarSyncOperation::Upload) &&
              has("download", CalendarSyncOperation::Download) && has("delete_remote", CalendarSyncOperation::DeleteRemote) &&
              has("delete_local", CalendarSyncOperation::DeleteLocal) && has("conflict", CalendarSyncOperation::Conflict) &&
              has("new_local", CalendarSyncOperation::Upload) && has("new_remote", CalendarSyncOperation::Download), "incorrect sync plan");
        rejects([&] { (void)planCalendarSync({{"duplicate", 1, {}}, {"duplicate", 2, {}}}, {}); });
        rejects([&] { (void)planCalendarSync({{"zero", 0, {}}}, {}); });
        std::cout << "Calendar sync contract passed\n";
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
