#pragma once
#include "ExternalCalendar.h"

namespace iiCalendarIntegration::detail {
// Convert explicit display alarms to whole-minute provider values. Reject an
// unrepresentable request before network I/O instead of silently changing it.
inline std::vector<int> displayAlarmMinutes(const std::vector<Alarm> &alarms, std::size_t maximum, int maximumMinutes) {
    if (alarms.size() > maximum) throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Too many display alarms for this provider");
    std::vector<int> result;
    for (const auto &alarm : alarms) {
        if (alarm.action != "display" || !alarm.description.empty() || alarm.beforeStart < Duration() || alarm.beforeStart.fraction() != 0 ||
            alarm.beforeStart.seconds() % 60 != 0 || alarm.beforeStart.seconds() / 60 > maximumMinutes)
            throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "This reminder cannot be represented by the provider");
        result.push_back(static_cast<int>(alarm.beforeStart.seconds() / 60));
    }
    return result;
}
} // namespace iiCalendarIntegration::detail
