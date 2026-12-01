#pragma once
#include <iiCalendarIntegration/Event.h>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace iiCalendarIntegration {
// One event is bounded independently of the account's aggregate storage quota.
// The binary format is versioned and shared with the Store codec; it contains
// no credential or transport state. The caller supplies the authenticated
// owner and calendar registry; no account, filesystem or network is accessed.
inline constexpr std::size_t maximumSyncEventBytes = 48 * 1024;
[[nodiscard]] std::vector<std::byte> encodeSyncEvent(const Event &event, std::string_view owner,
                                                     const CalendarRegistry &calendars);
[[nodiscard]] Event decodeSyncEvent(std::span<const std::byte> bytes, std::string_view owner,
                                    const CalendarRegistry &calendars);

// A caller-owned snapshot. Local revisions belong to Store; remote revisions
// are opaque service tokens. Empty optionals mean that side has no event.
struct CalendarSyncState {
    std::string id;
    std::optional<std::uint64_t> localRevision;
    std::optional<std::string> remoteRevision;
};
enum class CalendarSyncOperation { Upload, Download, DeleteRemote, DeleteLocal, Conflict };
// An owning instruction for the host orchestrator; Conflict has no side effect.
struct CalendarSyncChange {
    std::string id;
    CalendarSyncOperation operation;
};

// Compare complete caller-supplied snapshots and their last successful common
// baseline. Simultaneous edits are returned as conflicts, never overwritten.
// This pure function performs no I/O or mutation and is safe across threads.
// Duplicate IDs, empty IDs, zero local revisions or empty remote tokens fail.
[[nodiscard]] std::vector<CalendarSyncChange> planCalendarSync(
    const std::vector<CalendarSyncState> &current, const std::vector<CalendarSyncState> &baseline);
} // namespace iiCalendarIntegration
