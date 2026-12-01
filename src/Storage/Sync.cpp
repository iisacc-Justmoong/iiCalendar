#include <iiCalendarIntegration/Sync.h>
#include "Codec.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <map>
#include <stdexcept>

namespace iiCalendarIntegration {
namespace {
void validateSyncEvent(const Event &event, std::string_view owner, const CalendarRegistry &calendars) {
    if (owner.empty() || event.ownerId != owner || event.id.empty() || event.id.size() > 256 ||
        std::any_of(event.id.begin(), event.id.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        throw std::invalid_argument("invalid sync event owner or id");
    event.validate(calendars);
    // The web account validates UTF-8 for the codec's identity/text prefix.
    for (const auto *value : {&event.id, &event.calendarId, &event.calendarSystem, &event.title,
                              &event.description, &event.url, &event.color, &event.ownerId}) {
        try { (void)nlohmann::json(*value).dump(); }
        catch (...) { throw std::invalid_argument("invalid sync event text encoding"); }
    }
}
void insertStates(std::map<std::string, CalendarSyncState> &out, const std::vector<CalendarSyncState> &states) {
    for (const auto &state : states) {
        if (state.id.empty() || (state.localRevision && *state.localRevision == 0) ||
            (state.remoteRevision && state.remoteRevision->empty()) || !out.emplace(state.id, state).second)
            throw std::invalid_argument("invalid or duplicate calendar sync state");
    }
}
} // namespace

std::vector<std::byte> encodeSyncEvent(const Event &event, std::string_view owner, const CalendarRegistry &calendars) {
    validateSyncEvent(event, owner, calendars);
    auto bytes = detail::encode(event);
    if (bytes.size() > maximumSyncEventBytes) throw std::length_error("sync event exceeds account limit");
    return bytes;
}
Event decodeSyncEvent(std::span<const std::byte> bytes, std::string_view owner, const CalendarRegistry &calendars) {
    if (bytes.size() > maximumSyncEventBytes) throw std::length_error("sync event exceeds account limit");
    auto event = detail::decode(bytes);
    validateSyncEvent(event, owner, calendars);
    return event;
}
std::vector<CalendarSyncChange> planCalendarSync(const std::vector<CalendarSyncState> &current,
                                                  const std::vector<CalendarSyncState> &baseline) {
    std::map<std::string, CalendarSyncState> now, before;
    insertStates(now, current);
    insertStates(before, baseline);
    for (const auto &[id, state] : before) { (void)state; now.try_emplace(id, CalendarSyncState{id, {}, {}}); }
    std::vector<CalendarSyncChange> changes;
    for (const auto &[id, state] : now) {
        const auto found = before.find(id);
        const auto previous = found == before.end() ? CalendarSyncState{id, {}, {}} : found->second;
        const bool localChanged = state.localRevision != previous.localRevision;
        const bool remoteChanged = state.remoteRevision != previous.remoteRevision;
        if ((!localChanged && !remoteChanged) || (!state.localRevision && !state.remoteRevision)) continue;
        CalendarSyncOperation operation;
        if (localChanged && remoteChanged) operation = CalendarSyncOperation::Conflict;
        else if (localChanged) operation = state.localRevision ? CalendarSyncOperation::Upload : CalendarSyncOperation::DeleteRemote;
        else operation = state.remoteRevision ? CalendarSyncOperation::Download : CalendarSyncOperation::DeleteLocal;
        changes.push_back({id, operation});
    }
    return changes;
}
} // namespace iiCalendarIntegration
