#pragma once
#include "ExternalCalendar.h"
#include <algorithm>
#include <set>
#include <string_view>

namespace iiCalendarIntegration::detail {
// Validate an explicitly supplied invitation before any provider I/O. This
// accepts a conservative ASCII mailbox subset; it never invents an address
// from a display name or silently drops an unsupported participant.
inline void validateInvitation(const std::vector<Participant> &participants) {
    if (participants.size() > 100)
        throw ExternalCalendarError(ExternalCalendarErrorCode::LimitExceeded, "Too many invitees");
    std::set<std::string> seen;
    for (const auto &person : participants) {
        const auto &address = person.address;
        const auto at = address.find('@');
        const auto allowed = [](char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                   std::string_view(".!#$%&'*+-/=?^_`{|}~@").find(ch) != std::string_view::npos;
        };
        if (address.size() > 254 || at == std::string::npos || at == 0 || at + 1 == address.size() ||
            address.find('@', at + 1) != std::string::npos || address.front() == '.' || address[at - 1] == '.' ||
            address[at + 1] == '.' || address.back() == '.' || address.find("..") != std::string::npos ||
            !std::all_of(address.begin(), address.end(), allowed) || person.role == ParticipantRole::Organizer ||
            person.response != Participation::NeedsAction)
            throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "A valid email address is required for each new invitee");
        for (std::size_t i = at + 1; i < address.size(); ++i) {
            const char ch = address[i];
            const bool alphanumeric = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
            if ((!alphanumeric && ch != '.' && ch != '-') ||
                (ch == '-' && (i == at + 1 || i + 1 == address.size() || address[i - 1] == '.' || address[i + 1] == '.')))
                throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "A valid email domain is required for each new invitee");
        }
        std::string folded = address;
        std::transform(folded.begin(), folded.end(), folded.begin(), [](unsigned char ch) {
            return static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
        });
        if (!seen.insert(std::move(folded)).second)
            throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "An invitee address was repeated");
    }
}
} // namespace iiCalendarIntegration::detail
