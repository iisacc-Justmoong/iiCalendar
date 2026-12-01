#include "AppleEvent.h"
#import <EventKit/EventKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <set>

namespace iiCalendarIntegration {
namespace {
std::string text(NSString *value) {
    const char *utf8 = value ? value.UTF8String : nullptr;
    return utf8 ? std::string(utf8) : std::string{};
}
NSString *native(const std::string &value) {
    NSString *result = [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
    if (!result) throw std::invalid_argument("Apple Calendar identifiers must be UTF-8");
    return result;
}
Instant instant(NSDate *date) {
    if (!date) throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "Apple Calendar event date missing");
    const double value = date.timeIntervalSince1970;
    // NSDate is floating point. Normalize to microseconds without claiming higher precision.
    if (!std::isfinite(value) || std::abs(value) > 8.64e12)
        throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "Apple Calendar date is out of range");
    const double whole = std::floor(value);
    auto seconds = static_cast<std::int64_t>(whole);
    auto micros = static_cast<std::uint64_t>(std::llround((value - whole) * 1'000'000));
    if (micros == 1'000'000) { ++seconds; micros = 0; }
    return Instant(seconds, micros * 1'000'000'000'000ULL);
}
NSDate *date(Instant value) {
    const double seconds = static_cast<double>(value.seconds()) + static_cast<double>(value.fraction()) / 1e18;
    if (std::abs(seconds) > 8.64e12) throw std::out_of_range("Apple Calendar query date is out of range");
    return [NSDate dateWithTimeIntervalSince1970:seconds];
}
void requireAccess() {
    const auto status = AppleCalendarProvider::authorization();
    if (status == AppleCalendarAuthorization::NotDetermined)
        throw ExternalCalendarError(ExternalCalendarErrorCode::AuthenticationRequired, "Apple Calendar full access has not been requested");
    if (status != AppleCalendarAuthorization::FullAccess)
        throw ExternalCalendarError(ExternalCalendarErrorCode::PermissionDenied, "Apple Calendar full read access is required");
}
void requireRemindersAccess() {
    const auto status = AppleCalendarProvider::remindersAuthorization();
    if (status == AppleCalendarAuthorization::NotDetermined)
        throw ExternalCalendarError(ExternalCalendarErrorCode::AuthenticationRequired, "Apple Reminders access has not been requested");
    if (status != AppleCalendarAuthorization::FullAccess)
        throw ExternalCalendarError(ExternalCalendarErrorCode::PermissionDenied, "Apple Reminders access is required");
}
std::string color(EKCalendar *calendar) {
    if (@available(macOS 10.15, iOS 4.0, *)) {
        CGColorRef original = calendar.CGColor;
        if (!original) return {};
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGColorRef converted = CGColorCreateCopyByMatchingToColorSpace(space, kCGRenderingIntentDefault, original, nullptr);
        CGColorSpaceRelease(space);
        if (!converted) return {};
        const CGFloat *components = CGColorGetComponents(converted);
        char result[8]{};
        if (CGColorGetNumberOfComponents(converted) >= 3) {
            auto channel = [](CGFloat value) { return static_cast<unsigned>(std::lround(std::clamp(static_cast<double>(value), 0.0, 1.0) * 255)); };
            std::snprintf(result, sizeof(result), "#%02X%02X%02X", channel(components[0]), channel(components[1]), channel(components[2]));
        }
        CGColorRelease(converted);
        return result;
    }
    return {};
}
}
detail::AppleTaskSourceMatch detail::classifyAppleTaskSource(const std::string &selectedId, const std::string &selectedName, int selectedType,
                                                           const std::string &candidateId, const std::string &candidateName, int candidateType) {
    if (selectedId.empty() || candidateId.empty()) return AppleTaskSourceMatch::None;
    if (selectedId == candidateId) return AppleTaskSourceMatch::Exact;
    if (!selectedName.empty() && selectedName == candidateName && selectedType == candidateType) return AppleTaskSourceMatch::Candidate;
    return AppleTaskSourceMatch::None;
}
Event detail::appleCalendarEvent(EKEvent *item, const RemoteCalendar &calendar) {
    Event event;
    const auto remoteId = text(item.calendarItemIdentifier);
    if (remoteId.empty()) throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "Apple Calendar event identifier missing");
    const auto start = instant(item.startDate), end = instant(item.endDate);
    const auto occurrence = item.occurrenceDate ? instant(item.occurrenceDate) : start;
    event.id = std::to_string(remoteId.size()) + ":" + remoteId + occurrence.toString();
    event.calendarId = calendar.id;
    event.title = text(item.title);
    event.description = text(item.notes);
    event.url = text(item.URL.absoluteString);
    event.color = calendar.color;
    event.location.name = text(item.location);
    event.busy = item.availability != EKEventAvailabilityFree;
    if (item.status == EKEventStatusTentative) event.status = EventStatus::Tentative;
    else if (item.status == EKEventStatusCanceled) event.status = EventStatus::Cancelled;
    // EventKit explicitly marks the account owner among attendees. Never infer
    // the account's response from an unmarked guest or an ambiguous list.
    std::size_t selfCount = 0;
    const char *ownResponse = nullptr;
    for (EKParticipant *person in item.attendees) {
        if (!person.isCurrentUser) continue;
        ++selfCount;
        switch (person.participantStatus) {
        case EKParticipantStatusAccepted: ownResponse = "accepted"; break;
        case EKParticipantStatusDeclined: ownResponse = "declined"; break;
        case EKParticipantStatusTentative: ownResponse = "tentative"; break;
        case EKParticipantStatusPending: ownResponse = "needsAction"; break;
        default: ownResponse = nullptr; break;
        }
    }
    if (selfCount == 1 && ownResponse) event.properties[currentUserResponseProperty] = ownResponse;
    // EKEvent.h specifies floating/all-day dates in the OS default time zone,
    // even when the event exposes another timeZone value.
    const auto zone = item.allDay || !item.timeZone ? text([NSTimeZone defaultTimeZone].name) : text(item.timeZone.name);
    if (item.allDay) {
        const TimeZone timeZone(zone);
        const auto localStart = timeZone.at(start).local;
        auto localEnd = timeZone.at(end).local.date;
        // Some EventKit records use a positive interval from midnight to later
        // on the same date for a one-day all-day event. Preserve that date in
        // the SDK's exclusive-end representation without modifying the source.
        if (localEnd == localStart.date && localStart.time == Time() && end > start) {
            localEnd = localEnd.addDays(1);
            event.properties["external.apple.allDayEndNormalized"] = "next-day";
        }
        event.schedule = AllDaySchedule{localStart.date, localEnd, zone};
    } else event.schedule = TimedSchedule{{start, end}, zone};
    if (item.creationDate) event.created = instant(item.creationDate);
    if (item.lastModifiedDate) event.updated = instant(item.lastModifiedDate);
    for (EKAlarm *alarm in item.alarms) {
        if (alarm.proximity != EKAlarmProximityNone || alarm.structuredLocation) {
            event.properties["external.remindersUnresolved"] = "true"; continue;
        }
        if (alarm.absoluteDate) {
            const auto due = instant(alarm.absoluteDate);
            if (due > start) { event.properties["external.remindersUnresolved"] = "true"; continue; }
            event.alarms.push_back({start - due, "display", {}});
        } else {
            const auto lead = -alarm.relativeOffset;
            if (!std::isfinite(lead) || lead < 0 || lead > 365.0 * 86400.0) {
                event.properties["external.remindersUnresolved"] = "true"; continue;
            }
            event.alarms.push_back({Duration::fromNanoseconds(static_cast<std::int64_t>(std::llround(lead * 1e9))), "display", {}});
        }
    }
    event.properties["external.calendarItemIdentifier"] = remoteId;
    event.properties["external.eventIdentifier"] = text(item.eventIdentifier);
    event.properties["external.occurrenceDate"] = occurrence.toString();
    event.properties["external.source"] = calendar.sourceId;
    return event;
}
RemoteTask detail::appleReminderTask(EKReminder *item) {
    if (!item) throw std::invalid_argument("Apple reminder is required");
    RemoteTask task;
    task.id = text(item.calendarItemIdentifier);
    if (task.id.empty()) throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "Apple reminder identifier missing");
    task.title = text(item.title); task.description = text(item.notes); task.completed = item.isCompleted;
    if (item.lastModifiedDate) task.version = instant(item.lastModifiedDate).toString();
    task.recurring = item.recurrenceRules.count > 0;
    if (!task.recurring) task.repeat = Frequency::None;
    else if (item.recurrenceRules.count == 1) {
        EKRecurrenceRule *rule = item.recurrenceRules.firstObject;
        if (rule.interval == 1 && !rule.recurrenceEnd && !rule.daysOfTheWeek.count && !rule.daysOfTheMonth.count &&
            !rule.monthsOfTheYear.count && !rule.weeksOfTheYear.count && !rule.daysOfTheYear.count && !rule.setPositions.count) {
            switch (rule.frequency) {
                case EKRecurrenceFrequencyDaily: task.repeat = Frequency::Daily; break;
                case EKRecurrenceFrequencyWeekly: task.repeat = Frequency::Weekly; break;
                case EKRecurrenceFrequencyMonthly: task.repeat = Frequency::Monthly; break;
                case EKRecurrenceFrequencyYearly: task.repeat = Frequency::Yearly; break;
            }
        }
    }
    const auto convert = [](NSDateComponents *parts, std::optional<Date> *dateOnly) -> std::optional<Instant> {
        if (!parts) return {};
        if (parts.year == NSDateComponentUndefined || parts.month == NSDateComponentUndefined || parts.day == NSDateComponentUndefined)
            throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "Apple reminder date is incomplete");
        const auto calendarId = parts.calendar.calendarIdentifier;
        if (calendarId && ![calendarId isEqualToString:NSCalendarIdentifierGregorian])
            throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple reminder calendar is not Gregorian");
        try {
            const Date day(static_cast<int>(parts.year), static_cast<unsigned>(parts.month), static_cast<unsigned>(parts.day));
            if (parts.hour == NSDateComponentUndefined) { if (dateOnly) *dateOnly = day; return {}; }
            const auto minute = parts.minute == NSDateComponentUndefined ? 0 : parts.minute;
            const auto second = parts.second == NSDateComponentUndefined ? 0 : parts.second;
            const auto zone = parts.timeZone ? TimeZone(text(parts.timeZone.name)) : TimeZone::system();
            return zone.resolve({day, Time(static_cast<unsigned>(parts.hour), static_cast<unsigned>(minute), static_cast<unsigned>(second))});
        } catch (const std::exception &) {
            throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "Apple reminder date could not be represented");
        }
    };
    task.start = convert(item.startDateComponents, &task.startDate);
    task.due = convert(item.dueDateComponents, &task.dueDate);
    if (task.start) task.startZone = text(item.startDateComponents.timeZone.name);
    if (task.due) task.dueZone = text(item.dueDateComponents.timeZone.name);
    return task;
}
void detail::applyAppleReminderUpdate(EKReminder *item, const RemoteTaskUpdate &change) {
    if (!item) throw std::invalid_argument("Apple reminder is required");
    const auto components = [](const RemoteTaskDateUpdate &value) -> NSDateComponents * {
        if (value.date && value.instant) throw std::invalid_argument("task date cannot contain both a date and an instant");
        if (!value.date && !value.instant) {
            if (!value.zone.empty()) throw std::invalid_argument("a cleared task date cannot have a time zone");
            return nil;
        }
        NSDateComponents *result = [NSDateComponents new];
        result.calendar = [[NSCalendar alloc] initWithCalendarIdentifier:NSCalendarIdentifierGregorian];
        if (value.date) {
            if (!value.zone.empty()) throw std::invalid_argument("a date-only task cannot have a time zone");
            result.year = value.date->year(); result.month = value.date->month(); result.day = value.date->day();
        } else {
            if (value.zone.empty() || value.instant->fraction() != 0)
                throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Reminders requires a zone and whole-second precision");
            const TimeZone zone(value.zone); const auto local = zone.at(*value.instant).local;
            try {
                if (zone.resolve(local, AmbiguousTime::Reject, MissingTime::Reject) != *value.instant)
                    throw std::invalid_argument("ambiguous reminder time");
            } catch (const std::exception &) {
                throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Reminders cannot preserve this local time");
            }
            result.timeZone = [NSTimeZone timeZoneWithName:native(value.zone)];
            if (!result.timeZone) throw std::invalid_argument("Apple Reminders time zone is unavailable");
            result.year = local.date.year(); result.month = local.date.month(); result.day = local.date.day();
            result.hour = local.time.hour(); result.minute = local.time.minute(); result.second = local.time.second();
        }
        return result;
    };
    NSDateComponents *start = change.start ? components(*change.start) : nil;
    NSDateComponents *due = change.due ? components(*change.due) : nil;
    EKRecurrenceRule *replacement = nil;
    if (change.repeat) {
        if (!change.confirmSeries) throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Recurring changes need explicit series confirmation");
        EKRecurrenceFrequency frequency;
        switch (*change.repeat) {
            case Frequency::None: break;
            case Frequency::Daily: frequency = EKRecurrenceFrequencyDaily; break;
            case Frequency::Weekly: frequency = EKRecurrenceFrequencyWeekly; break;
            case Frequency::Monthly: frequency = EKRecurrenceFrequencyMonthly; break;
            case Frequency::Yearly: frequency = EKRecurrenceFrequencyYearly; break;
            default: throw std::invalid_argument("invalid task recurrence");
        }
        if (*change.repeat != Frequency::None)
            replacement = [[EKRecurrenceRule alloc] initRecurrenceWithFrequency:frequency interval:1 end:nil];
    }
    if (change.title) item.title = native(*change.title);
    if (change.description) item.notes = native(*change.description);
    if (change.completed) item.completed = *change.completed;
    if (change.start) item.startDateComponents = start;
    if (change.due) item.dueDateComponents = due;
    if (change.repeat) item.recurrenceRules = replacement ? @[replacement] : nil;
}
void detail::applyAppleCalendarDraft(EKEvent *item, const Event &draft) {
    if (!item) throw std::invalid_argument("Apple Calendar event is required");
    if (draft.kind != EventKind::Event || draft.recurrence != RecurrenceRule{} || !draft.participants.empty() ||
        !draft.attachments.empty() || !draft.url.empty() || !draft.tags.empty() ||
        !draft.links.empty() || !draft.properties.empty() || !draft.location.address.empty() || !draft.location.uri.empty() ||
        draft.location.latitude || draft.location.longitude || draft.status != EventStatus::Confirmed || draft.priority ||
        draft.percentComplete || draft.due || draft.completed || draft.created != Instant{} || draft.updated != Instant{} ||
        !draft.color.empty() || draft.calendarSystem != "gregorian")
        throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Calendar event contains unsupported fields");
    draft.validate(CalendarRegistry());
    item.title = native(draft.title); item.notes = native(draft.description); item.location = native(draft.location.name);
    NSMutableArray<EKAlarm *> *alarms = [NSMutableArray array];
    for (const auto &alarm : draft.alarms) {
        if (alarm.action != "display" || !alarm.description.empty() || alarm.beforeStart < Duration() ||
            alarm.beforeStart.fraction() != 0 || alarm.beforeStart.seconds() > 365 * 86400)
            throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Calendar cannot represent this reminder");
        const double seconds = static_cast<double>(alarm.beforeStart.seconds()) + static_cast<double>(alarm.beforeStart.fraction()) / 1e18;
        [alarms addObject:[EKAlarm alarmWithRelativeOffset:-seconds]];
    }
    item.alarms = alarms;
    item.availability = draft.busy ? EKEventAvailabilityBusy : EKEventAvailabilityFree;
    if (const auto *timed = std::get_if<TimedSchedule>(&draft.schedule)) {
        if (timed->range.start.fraction() % 1'000'000'000'000ULL || timed->range.end.fraction() % 1'000'000'000'000ULL)
            throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Calendar cannot represent this time precision");
        item.allDay = NO; item.timeZone = [NSTimeZone timeZoneWithName:native(timed->zone)];
        if (!item.timeZone) throw std::invalid_argument("Apple Calendar time zone is unavailable");
        item.startDate = date(timed->range.start); item.endDate = date(timed->range.end);
    } else if (const auto *allDay = std::get_if<AllDaySchedule>(&draft.schedule)) {
        const auto system = TimeZone::system();
        if (TimeZone(allDay->zone).id() != system.id())
            throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple all-day events use the device time zone");
        item.allDay = YES; item.timeZone = [NSTimeZone defaultTimeZone];
        item.startDate = date(system.dayRange(allDay->start).start);
        item.endDate = date(system.dayRange(allDay->end).start);
    } else throw std::invalid_argument("event schedule is required");
}
void detail::applyAppleOccurrenceUpdate(EKEvent *item, const Event &original, const EventOccurrenceUpdate &change) {
    if (!item) throw std::invalid_argument("Apple Calendar event is required");
    auto candidate = original; candidate.title = change.title; candidate.schedule = change.schedule;
    if (change.schedule.index() != original.schedule.index())
        throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "changing all-day type is not supported");
    candidate.validate(CalendarRegistry());
    if (change.schedule != original.schedule) {
        if (const auto *timed = std::get_if<TimedSchedule>(&change.schedule)) {
            if (timed->range.start.fraction() % 1'000'000'000'000ULL || timed->range.end.fraction() % 1'000'000'000'000ULL)
                throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Calendar cannot represent this time precision");
            NSTimeZone *zone = [NSTimeZone timeZoneWithName:native(timed->zone)];
            if (!zone) throw std::invalid_argument("Apple Calendar time zone is unavailable");
            item.timeZone = zone; item.startDate = date(timed->range.start); item.endDate = date(timed->range.end);
        } else if (const auto *allDay = std::get_if<AllDaySchedule>(&change.schedule)) {
            const auto system = TimeZone::system();
            if (TimeZone(allDay->zone).id() != system.id())
                throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple all-day events use the device time zone");
            item.startDate = date(system.dayRange(allDay->start).start); item.endDate = date(system.dayRange(allDay->end).start);
        } else throw std::invalid_argument("event schedule is required");
    }
    if (change.title != original.title) item.title = native(change.title);
}
void detail::prepareAppleCalendarDraft(EKEvent *item, EKCalendar *calendar, const Event &draft) {
    if (!item || !calendar) throw std::invalid_argument("Apple Calendar destination is required");
    item.calendar = calendar;
    applyAppleCalendarDraft(item, draft);
}
void detail::applyAppleReminderDraft(EKReminder *item, const Event &draft) {
    if (!item) throw std::invalid_argument("Apple reminder is required");
    if (draft.kind != EventKind::Task || draft.recurrence != RecurrenceRule{} || !draft.participants.empty() ||
        !draft.attachments.empty() || !draft.alarms.empty() || !draft.url.empty() || !draft.tags.empty() ||
        !draft.links.empty() || !draft.properties.empty() || !draft.location.name.empty() ||
        !draft.location.address.empty() || !draft.location.uri.empty() || draft.location.latitude || draft.location.longitude ||
        draft.status != EventStatus::Confirmed || draft.priority || draft.percentComplete || draft.due || draft.completed ||
        draft.created != Instant{} || draft.updated != Instant{} || !draft.color.empty() || draft.calendarSystem != "gregorian")
        throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple reminder contains unsupported fields");
    draft.validate(CalendarRegistry());
    item.title = native(draft.title); item.notes = native(draft.description); item.alarms = nil;
    const auto zoneName = draft.zone();
    NSTimeZone *timeZone = [NSTimeZone timeZoneWithName:native(zoneName)];
    if (!timeZone) throw std::invalid_argument("Apple Reminders time zone is unavailable");
    NSCalendar *calendar = [[NSCalendar alloc] initWithCalendarIdentifier:NSCalendarIdentifierGregorian];
    calendar.timeZone = timeZone;
    auto dayComponents = [&](Date value) {
        NSDateComponents *parts = [NSDateComponents new];
        parts.calendar = calendar; parts.timeZone = timeZone;
        parts.year = value.year(); parts.month = value.month(); parts.day = value.day();
        return parts;
    };
    if (const auto *timed = std::get_if<TimedSchedule>(&draft.schedule)) {
        const TimeZone zone(zoneName);
        auto components = [&](Instant value) {
            if (value.fraction() != 0)
                throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Reminders requires whole-second times");
            const auto local = zone.at(value).local;
            if (zone.resolve(local, AmbiguousTime::Reject, MissingTime::Reject) != value)
                throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Reminders cannot represent this ambiguous time");
            NSDateComponents *parts = dayComponents(local.date);
            parts.hour = local.time.hour(); parts.minute = local.time.minute(); parts.second = local.time.second();
            return parts;
        };
        item.startDateComponents = components(timed->range.start);
        item.dueDateComponents = components(timed->range.end);
    } else if (const auto *allDay = std::get_if<AllDaySchedule>(&draft.schedule)) {
        item.startDateComponents = dayComponents(allDay->start);
        item.dueDateComponents = dayComponents(allDay->end.addDays(-1));
    } else throw std::invalid_argument("task schedule is required");
}
void detail::prepareAppleReminderDraft(EKReminder *item, EKCalendar *calendar, const Event &draft) {
    if (!item || !calendar) throw std::invalid_argument("Apple Reminders destination is required");
    item.calendar = calendar;
    applyAppleReminderDraft(item, draft);
}
struct AppleCalendarProvider::Impl {
    EKEventStore *store;
    AppleCalendarOptions options;
    std::string reminderSourceId;
    std::mutex mutex;
    explicit Impl(AppleCalendarOptions value) : store([[EKEventStore alloc] init]), options(std::move(value)) {}
    bool matches(EKCalendar *calendar) const {
        return options.sourceId.empty() || text(calendar.source.sourceIdentifier) == options.sourceId;
    }
    bool matchesReminder(EKCalendar *calendar) const {
        return matches(calendar) || (!reminderSourceId.empty() && text(calendar.source.sourceIdentifier) == reminderSourceId);
    }
};
AppleCalendarProvider::AppleCalendarProvider(AppleCalendarOptions options) : impl_(std::make_unique<Impl>(std::move(options))) {
    if (impl_->options.maximumCalendars == 0 || impl_->options.maximumEvents == 0)
        throw std::invalid_argument("Apple Calendar limits must be positive");
}
AppleCalendarProvider::~AppleCalendarProvider() = default;
bool AppleCalendarProvider::available() noexcept { return true; }
AppleCalendarAuthorization AppleCalendarProvider::authorization() {
    @autoreleasepool {
        const auto status = [EKEventStore authorizationStatusForEntityType:EKEntityTypeEvent];
        if (status == EKAuthorizationStatusNotDetermined) return AppleCalendarAuthorization::NotDetermined;
        if (status == EKAuthorizationStatusRestricted) return AppleCalendarAuthorization::Restricted;
        if (status == EKAuthorizationStatusDenied) return AppleCalendarAuthorization::Denied;
        if (@available(macOS 14.0, iOS 17.0, *)) {
            if (status == EKAuthorizationStatusWriteOnly) return AppleCalendarAuthorization::WriteOnly;
            if (status == EKAuthorizationStatusFullAccess) return AppleCalendarAuthorization::FullAccess;
        }
        // FullAccess and the legacy Authorized have the same OS enum value (3).
        if (static_cast<NSInteger>(status) == 3) return AppleCalendarAuthorization::FullAccess;
        return AppleCalendarAuthorization::Denied;
    }
}
AppleCalendarAuthorization AppleCalendarProvider::remindersAuthorization() {
    @autoreleasepool {
        const auto status = [EKEventStore authorizationStatusForEntityType:EKEntityTypeReminder];
        if (status == EKAuthorizationStatusNotDetermined) return AppleCalendarAuthorization::NotDetermined;
        if (status == EKAuthorizationStatusRestricted) return AppleCalendarAuthorization::Restricted;
        if (status == EKAuthorizationStatusDenied) return AppleCalendarAuthorization::Denied;
        if (static_cast<NSInteger>(status) == 3) return AppleCalendarAuthorization::FullAccess;
        return AppleCalendarAuthorization::Denied;
    }
}
void AppleCalendarProvider::requestAccess(std::function<void(bool)> completion) {
    if (!completion) throw std::invalid_argument("Apple Calendar access callback required");
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        auto callback = ^(BOOL granted, NSError *) { completion(granted == YES); };
        if (@available(macOS 14.0, iOS 17.0, *))
            [impl_->store requestFullAccessToEventsWithCompletion:callback];
        else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            [impl_->store requestAccessToEntityType:EKEntityTypeEvent completion:callback];
#pragma clang diagnostic pop
        }
    }
}
void AppleCalendarProvider::requestRemindersAccess(std::function<void(bool)> completion) {
    if (!completion) throw std::invalid_argument("Apple Reminders access callback required");
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        auto callback = ^(BOOL granted, NSError *) { completion(granted == YES); };
        if (@available(macOS 14.0, iOS 17.0, *))
            [impl_->store requestFullAccessToRemindersWithCompletion:callback];
        else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            [impl_->store requestAccessToEntityType:EKEntityTypeReminder completion:callback];
#pragma clang diagnostic pop
        }
    }
}
std::vector<AppleCalendarSource> AppleCalendarProvider::sources() {
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireAccess();
        [impl_->store reset];
        std::vector<AppleCalendarSource> result;
        for (EKSource *source in impl_->store.sources) {
            const auto id = text(source.sourceIdentifier);
            if (impl_->options.sourceId.empty() || impl_->options.sourceId == id)
                result.push_back({id, text(source.title), source.sourceType == EKSourceTypeCalDAV});
        }
        requireAccess();
        return result;
    }
}
std::vector<RemoteCalendar> AppleCalendarProvider::calendars() {
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireAccess();
        [impl_->store reset];
        std::vector<RemoteCalendar> result;
        bool sourceFound = impl_->options.sourceId.empty();
        for (EKSource *source in impl_->store.sources)
            if (text(source.sourceIdentifier) == impl_->options.sourceId) sourceFound = true;
        if (!sourceFound) throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Calendar source is not connected");
        for (EKCalendar *calendar in [impl_->store calendarsForEntityType:EKEntityTypeEvent]) {
            if (!impl_->matches(calendar)) continue;
            if (result.size() >= impl_->options.maximumCalendars)
                throw ExternalCalendarError(ExternalCalendarErrorCode::LimitExceeded, "Apple Calendar count limit exceeded");
            RemoteCalendar value;
            value.id = text(calendar.calendarIdentifier);
            value.title = text(calendar.title);
            value.color = color(calendar);
            value.zone = text([NSTimeZone defaultTimeZone].name);
            value.sourceId = text(calendar.source.sourceIdentifier);
            value.sourceName = text(calendar.source.title);
            value.primary = [calendar.calendarIdentifier isEqualToString:impl_->store.defaultCalendarForNewEvents.calendarIdentifier];
            value.readOnly = !calendar.allowsContentModifications;
            result.push_back(std::move(value));
        }
        requireAccess();
        return result;
    }
}
std::vector<Event> AppleCalendarProvider::events(const RemoteCalendar &calendar, TimeRange window) {
    if (window.end <= window.start) throw std::invalid_argument("event window must have positive duration");
    // EventKit silently truncates >4-year queries. A one-year limit is explicit.
    if (window.end - window.start > Duration(366 * 86400))
        throw ExternalCalendarError(ExternalCalendarErrorCode::LimitExceeded, "Apple Calendar query window exceeds 366 days");
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireAccess();
        [impl_->store reset];
        EKCalendar *target = [impl_->store calendarWithIdentifier:native(calendar.id)];
        if (!target || !impl_->matches(target) || !(target.allowedEntityTypes & EKEntityMaskEvent) ||
            (!calendar.sourceId.empty() && text(target.source.sourceIdentifier) != calendar.sourceId))
            throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Calendar is no longer connected");
        // Expand outward by a second before NSDate conversion; filter exactly below.
        NSPredicate *predicate = [impl_->store predicateForEventsWithStartDate:date(Instant(window.start.seconds()) - Duration(1))
                                      endDate:date(Instant(window.end.seconds()) + Duration(1)) calendars:@[target]];
        std::vector<Event> result;
        std::set<std::string> ids;
        const CalendarRegistry registry;
        std::size_t count = 0;
        for (EKEvent *item in [impl_->store eventsMatchingPredicate:predicate]) {
            if (++count > impl_->options.maximumEvents)
                throw ExternalCalendarError(ExternalCalendarErrorCode::LimitExceeded, "Apple Calendar event count limit exceeded");
            if (item.status == EKEventStatusCanceled) continue;
            auto event = detail::appleCalendarEvent(item, calendar);
            if (!ids.insert(event.id).second) throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "duplicate Apple Calendar occurrence");
            try { event.validate(registry); }
            catch (const std::exception &) { throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "invalid Apple Calendar event"); }
            if (event.range()->overlaps(window)) result.push_back(std::move(event));
        }
        requireAccess();
        return result;
    }
}
Event AppleCalendarProvider::createEvent(const RemoteCalendar &calendar, const Event &draft) {
    if (calendar.id.empty()) throw std::invalid_argument("calendar id is required");
    if (calendar.readOnly) throw ExternalCalendarError(ExternalCalendarErrorCode::PermissionDenied, "Apple Calendar is read-only");
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireAccess();
        [impl_->store reset];
        EKCalendar *target = [impl_->store calendarWithIdentifier:native(calendar.id)];
        if (!target || !impl_->matches(target) || !(target.allowedEntityTypes & EKEntityMaskEvent) ||
            (!calendar.sourceId.empty() && text(target.source.sourceIdentifier) != calendar.sourceId))
            throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Calendar is no longer connected");
        if (!target.allowsContentModifications)
            throw ExternalCalendarError(ExternalCalendarErrorCode::PermissionDenied, "Apple Calendar is read-only");
        EKEvent *item = [EKEvent eventWithEventStore:impl_->store];
        detail::prepareAppleCalendarDraft(item, target, draft);
        const auto availability = draft.busy ? EKEventAvailabilityBusy : EKEventAvailabilityFree;
        if (item.availability != availability)
            throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Calendar cannot preserve the requested availability");
        NSError *error = nil;
        if (![impl_->store saveEvent:item span:EKSpanThisEvent commit:YES error:&error])
            throw ExternalCalendarError(ExternalCalendarErrorCode::Transport, "Apple Calendar could not save the event");
        auto saved = detail::appleCalendarEvent(item, calendar);
        if (item.availability != availability || saved.alarms != draft.alarms || saved.properties.contains("external.remindersUnresolved"))
            throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "Apple Calendar returned unexpected event settings");
        return saved;
    }
}
Event AppleCalendarProvider::updateOccurrence(const RemoteCalendar &calendar, const Event &original, const EventOccurrenceUpdate &change) {
    if (calendar.id.empty() || original.id.empty() || !original.range()) throw std::invalid_argument("calendar and occurrence are required");
    if (calendar.readOnly) throw ExternalCalendarError(ExternalCalendarErrorCode::PermissionDenied, "Apple Calendar is read-only");
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireAccess(); [impl_->store reset];
        EKCalendar *target = [impl_->store calendarWithIdentifier:native(calendar.id)];
        if (!target || !impl_->matches(target) || !(target.allowedEntityTypes & EKEntityMaskEvent) ||
            (!calendar.sourceId.empty() && text(target.source.sourceIdentifier) != calendar.sourceId))
            throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Calendar is no longer connected");
        if (!target.allowsContentModifications) throw ExternalCalendarError(ExternalCalendarErrorCode::PermissionDenied, "Apple Calendar is read-only");
        // EventKit's identifier lookup returns the first occurrence of a series.
        // Query near this occurrence's current start and match its original ID.
        const auto start = original.range()->start;
        NSPredicate *predicate = [impl_->store predicateForEventsWithStartDate:date(Instant(start.seconds()) - Duration(1))
            endDate:date(Instant(start.seconds()) + Duration(1)) calendars:@[target]];
        EKEvent *matched = nil;
        for (EKEvent *item in [impl_->store eventsMatchingPredicate:predicate]) {
            auto current = detail::appleCalendarEvent(item, calendar);
            if (current.id != original.id) continue;
            if (matched) throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "ambiguous Apple Calendar occurrence");
            if (current.schedule != original.schedule || current.title != original.title ||
                (original.updated != Instant{} && current.updated != original.updated))
                throw ExternalCalendarError(ExternalCalendarErrorCode::Conflict, "Apple Calendar event changed");
            matched = item;
        }
        if (!matched) throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Calendar occurrence is unavailable");
        detail::applyAppleOccurrenceUpdate(matched, original, change);
        NSError *error = nil;
        if (![impl_->store saveEvent:matched span:EKSpanThisEvent commit:YES error:&error])
            throw ExternalCalendarError(ExternalCalendarErrorCode::Transport, "Apple Calendar could not save the occurrence");
        return detail::appleCalendarEvent(matched, calendar);
    }
}
void AppleCalendarProvider::deleteOccurrence(const RemoteCalendar &calendar, const Event &original) {
    if (calendar.id.empty() || original.id.empty() || !original.range()) throw std::invalid_argument("calendar and occurrence are required");
    if (calendar.readOnly) throw ExternalCalendarError(ExternalCalendarErrorCode::PermissionDenied, "Apple Calendar is read-only");
    if (original.updated == Instant{}) throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Calendar did not provide a modification date");
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireAccess(); [impl_->store reset];
        EKCalendar *target = [impl_->store calendarWithIdentifier:native(calendar.id)];
        if (!target || !impl_->matches(target) || !(target.allowedEntityTypes & EKEntityMaskEvent) ||
            (!calendar.sourceId.empty() && text(target.source.sourceIdentifier) != calendar.sourceId))
            throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Calendar is no longer connected");
        if (!target.allowsContentModifications) throw ExternalCalendarError(ExternalCalendarErrorCode::PermissionDenied, "Apple Calendar is read-only");
        const auto start = original.range()->start;
        NSPredicate *predicate = [impl_->store predicateForEventsWithStartDate:date(Instant(start.seconds()) - Duration(1))
            endDate:date(Instant(start.seconds()) + Duration(1)) calendars:@[target]];
        EKEvent *matched = nil;
        for (EKEvent *item in [impl_->store eventsMatchingPredicate:predicate]) {
            const auto current = detail::appleCalendarEvent(item, calendar);
            if (current.id != original.id) continue;
            if (matched) throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "ambiguous Apple Calendar occurrence");
            if (current.schedule != original.schedule || current.title != original.title || current.updated != original.updated)
                throw ExternalCalendarError(ExternalCalendarErrorCode::Conflict, "Apple Calendar event changed");
            matched = item;
        }
        if (!matched) throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Calendar occurrence is unavailable");
        NSError *error = nil;
        if (![impl_->store removeEvent:matched span:EKSpanThisEvent commit:YES error:&error])
            throw ExternalCalendarError(ExternalCalendarErrorCode::Transport, "Apple Calendar could not delete the occurrence");
    }
}
std::vector<RemoteTaskList> AppleCalendarProvider::taskLists() {
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireRemindersAccess();
        [impl_->store reset];
        EKCalendar *defaultList = [impl_->store defaultCalendarForNewReminders];
        EKSource *selected = impl_->options.sourceId.empty() ? nil : [impl_->store sourceWithIdentifier:native(impl_->options.sourceId)];
        if (!impl_->options.sourceId.empty() && !selected)
            throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Calendar source is no longer connected");
        std::vector<RemoteTaskList> exact, candidates;
        for (EKCalendar *list in [impl_->store calendarsForEntityType:EKEntityTypeReminder]) {
            const auto sourceId = text(list.source.sourceIdentifier), sourceName = text(list.source.title);
            if (sourceId.empty()) continue;
            if (exact.size() + candidates.size() >= impl_->options.maximumCalendars)
                throw ExternalCalendarError(ExternalCalendarErrorCode::LimitExceeded, "Apple Reminders list limit exceeded");
            const bool unverified = !impl_->matchesReminder(list);
            RemoteTaskList value{text(list.calendarIdentifier), text(list.title),
                !unverified && list.allowsContentModifications && defaultList && [list.calendarIdentifier isEqualToString:defaultList.calendarIdentifier],
                sourceId, sourceName, unverified, !list.allowsContentModifications};
            (unverified ? candidates : exact).push_back(std::move(value));
        }
        requireRemindersAccess();
        exact.insert(exact.end(), std::make_move_iterator(candidates.begin()), std::make_move_iterator(candidates.end()));
        return exact;
    }
}
void AppleCalendarProvider::linkTaskSource(const std::string &sourceId) {
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        if (sourceId.empty()) { impl_->reminderSourceId.clear(); return; }
        requireRemindersAccess(); [impl_->store reset];
        EKSource *source = [impl_->store sourceWithIdentifier:native(sourceId)];
        if (!source) throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Reminders source is unavailable");
        bool found = false;
        for (EKCalendar *list in [impl_->store calendarsForEntityType:EKEntityTypeReminder])
            if (text(list.source.sourceIdentifier) == sourceId) { found = true; break; }
        if (!found) throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Reminders source has no lists");
        requireRemindersAccess();
        impl_->reminderSourceId = sourceId;
    }
}
std::vector<RemoteTaskList> AppleCalendarProvider::allTaskLists() {
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireRemindersAccess(); [impl_->store reset];
        EKSource *selected = impl_->options.sourceId.empty() ? nil : [impl_->store sourceWithIdentifier:native(impl_->options.sourceId)];
        if (!impl_->options.sourceId.empty() && !selected)
            throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Calendar source is no longer connected");
        EKCalendar *defaultList = [impl_->store defaultCalendarForNewReminders];
        std::vector<RemoteTaskList> result; bool hasCandidate = false;
        for (EKCalendar *list in [impl_->store calendarsForEntityType:EKEntityTypeReminder]) {
            const auto sourceId = text(list.source.sourceIdentifier);
            if (!impl_->matchesReminder(list)) {
                if (!sourceId.empty()) hasCandidate = true;
                continue;
            }
            if (result.size() >= impl_->options.maximumCalendars)
                throw ExternalCalendarError(ExternalCalendarErrorCode::LimitExceeded, "Apple Reminders list limit exceeded");
            result.push_back({text(list.calendarIdentifier), text(list.title), defaultList && [list.calendarIdentifier isEqualToString:defaultList.calendarIdentifier],
                              sourceId, text(list.source.title), false, !list.allowsContentModifications});
        }
        if (result.empty() && hasCandidate)
            throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Reminders source cannot be verified against this calendar account");
        requireRemindersAccess(); return result;
    }
}
std::vector<RemoteTask> AppleCalendarProvider::tasks(const RemoteTaskList &list) {
    if (list.id.empty() || list.requiresConfirmation) throw std::invalid_argument("verified reminder list is required");
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireRemindersAccess(); [impl_->store reset];
        EKCalendar *target = [impl_->store calendarWithIdentifier:native(list.id)];
        if (!target || !impl_->matchesReminder(target) || !(target.allowedEntityTypes & EKEntityMaskReminder) ||
            (!list.sourceId.empty() && list.sourceId != text(target.source.sourceIdentifier)))
            throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Reminders list is no longer connected");
        // EventKit finishes asynchronously; the completion owns its state even
        // after timeout/cancellation, so a late callback cannot access the caller.
        struct Fetch { std::mutex mutex; std::condition_variable changed; bool done = false; NSArray<EKReminder *> *items = nil; };
        auto state = std::make_shared<Fetch>();
        NSPredicate *predicate = [impl_->store predicateForRemindersInCalendars:@[target]];
        NSObject *token = [impl_->store fetchRemindersMatchingPredicate:predicate completion:^(NSArray<EKReminder *> *items) {
            std::lock_guard guard(state->mutex); state->items = items; state->done = true; state->changed.notify_one();
        }];
        {
            std::unique_lock guard(state->mutex);
            if (!state->changed.wait_for(guard, std::chrono::seconds(30), [&] { return state->done; })) {
                guard.unlock(); [impl_->store cancelFetchRequest:token];
                throw ExternalCalendarError(ExternalCalendarErrorCode::Transport, "Apple Reminders lookup timed out");
            }
        }
        if (!state->items) throw ExternalCalendarError(ExternalCalendarErrorCode::Transport, "Apple Reminders lookup failed");
        std::vector<RemoteTask> result; std::set<std::string> ids;
        for (EKReminder *item in state->items) {
            if (result.size() >= impl_->options.maximumEvents)
                throw ExternalCalendarError(ExternalCalendarErrorCode::LimitExceeded, "Apple Reminders task limit exceeded");
            auto task = detail::appleReminderTask(item);
            if (!ids.insert(task.id).second)
                throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "duplicate Apple reminder identifier");
            result.push_back(std::move(task));
        }
        requireRemindersAccess(); return result;
    }
}
namespace {
// Resolve a reminder only in the selected, verified source. The caller holds
// the provider mutex and owns the event store for the entire operation.
EKReminder *checkedReminder(EKEventStore *store, const AppleCalendarOptions &options, const std::string &linkedSource,
                            const RemoteTaskList &list, const RemoteTask &original, bool allowRecurring) {
    if (list.id.empty() || original.id.empty() || list.requiresConfirmation)
        throw std::invalid_argument("verified reminder list and task are required");
    if (original.version.empty()) throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Reminders did not provide a modification date");
    if (original.recurring && !allowRecurring) throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Recurring reminder changes need a confirmed scope");
    EKCalendarItem *item = [store calendarItemWithIdentifier:native(original.id)];
    if (![item isKindOfClass:[EKReminder class]]) throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple reminder is unavailable");
    EKReminder *reminder = (EKReminder *)item;
    const auto sourceId = text(reminder.calendar.source.sourceIdentifier);
    if (text(reminder.calendar.calendarIdentifier) != list.id || (!options.sourceId.empty() && sourceId != options.sourceId && sourceId != linkedSource) ||
        (!list.sourceId.empty() && sourceId != list.sourceId))
        throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple reminder source changed");
    if (!reminder.calendar.allowsContentModifications)
        throw ExternalCalendarError(ExternalCalendarErrorCode::PermissionDenied, "Apple Reminders list is read-only");
    const auto current = detail::appleReminderTask(reminder);
    if (current.version != original.version || current.title != original.title || current.description != original.description ||
        current.completed != original.completed || current.recurring != original.recurring || current.repeat != original.repeat ||
        current.start != original.start || current.startDate != original.startDate || current.startZone != original.startZone ||
        current.due != original.due || current.dueDate != original.dueDate || current.dueZone != original.dueZone)
        throw ExternalCalendarError(ExternalCalendarErrorCode::Conflict, "Apple reminder changed");
    return reminder;
}
}
RemoteTask AppleCalendarProvider::updateTask(const RemoteTaskList &list, const RemoteTask &original, const RemoteTaskUpdate &change) {
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireRemindersAccess(); [impl_->store reset];
        EKReminder *item = checkedReminder(impl_->store, impl_->options, impl_->reminderSourceId, list, original, change.confirmSeries);
        detail::applyAppleReminderUpdate(item, change);
        NSError *error = nil;
        if (![impl_->store saveReminder:item commit:YES error:&error])
            throw ExternalCalendarError(ExternalCalendarErrorCode::Transport, "Apple Reminders could not save the task");
        return detail::appleReminderTask(item);
    }
}
void AppleCalendarProvider::deleteTask(const RemoteTaskList &list, const RemoteTask &original) {
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireRemindersAccess(); [impl_->store reset];
        EKReminder *item = checkedReminder(impl_->store, impl_->options, impl_->reminderSourceId, list, original, false);
        NSError *error = nil;
        if (![impl_->store removeReminder:item commit:YES error:&error])
            throw ExternalCalendarError(ExternalCalendarErrorCode::Transport, "Apple Reminders could not delete the task");
    }
}
Event AppleCalendarProvider::createTask(const RemoteTaskList &list, const Event &draft, bool confirmUnverifiedSource) {
    if (list.id.empty()) throw std::invalid_argument("reminder list id is required");
    if (list.requiresConfirmation && !confirmUnverifiedSource)
        throw ExternalCalendarError(ExternalCalendarErrorCode::Unsupported, "Apple Reminders source requires explicit confirmation");
    std::lock_guard lock(impl_->mutex);
    @autoreleasepool {
        requireRemindersAccess();
        [impl_->store reset];
        EKCalendar *target = [impl_->store calendarWithIdentifier:native(list.id)];
        if (!target || !(target.allowedEntityTypes & EKEntityMaskReminder))
            throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Reminders list is no longer connected");
        if (!impl_->matchesReminder(target)) {
            EKSource *selected = [impl_->store sourceWithIdentifier:native(impl_->options.sourceId)];
            if (!selected || !list.requiresConfirmation || list.sourceId != text(target.source.sourceIdentifier))
                throw ExternalCalendarError(ExternalCalendarErrorCode::NotFound, "Apple Reminders source is no longer available");
        }
        if (!target.allowsContentModifications)
            throw ExternalCalendarError(ExternalCalendarErrorCode::PermissionDenied, "Apple Reminders list is read-only");
        EKReminder *item = [EKReminder reminderWithEventStore:impl_->store];
        detail::prepareAppleReminderDraft(item, target, draft);
        NSError *error = nil;
        if (![impl_->store saveReminder:item commit:YES error:&error])
            throw ExternalCalendarError(ExternalCalendarErrorCode::Transport, "Apple Reminders could not save the task");
        Event saved = draft; saved.id = text(item.calendarItemIdentifier);
        if (saved.id.empty()) throw ExternalCalendarError(ExternalCalendarErrorCode::InvalidResponse, "Apple Reminders task identity unavailable");
        return saved;
    }
}
} // namespace iiCalendarIntegration
