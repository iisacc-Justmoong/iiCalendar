#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace iiCalendarIntegration::detail {
// Normalize only documented response values. Unknown or missing provider data
// stays absent; this pure conversion owns no state and performs no I/O.
inline std::optional<std::string> currentUserResponse(std::string_view value) {
    if (value == "accepted" || value == "declined") return std::string(value);
    if (value == "tentative" || value == "tentativelyAccepted") return std::string("tentative");
    if (value == "needsAction" || value == "notResponded") return std::string("needsAction");
    return std::nullopt;
}
}
