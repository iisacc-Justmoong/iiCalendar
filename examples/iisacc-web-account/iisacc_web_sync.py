"""Host-side orchestration of the account calendar's explicit sync interfaces.

The caller owns authentication, transport, stable local snapshots, Store writes
and durable baseline storage. This function performs no ambient file or network
access. Callbacks must raise on failures; no failed operation is retried here.
"""
import base64

import iicalendarintegration as calendar


def synchronize_once(owner, local, baseline, transport, apply_local, remember):
    """Synchronize snapshots, returning conflicts before any writes.

    ``local`` maps event IDs to (Store revision, Event); ``baseline`` maps IDs
    to the last committed (local revision, remote revision). ``transport`` calls
    the authenticated accountCalendar GraphQL mutation and returns its value.
    ``apply_local`` atomically compares the expected local revision before a put
    or deletion. ``remember`` durably records each successful pair, deleting it
    when both revisions are None. The host serializes concurrent local writers.
    """
    remote = {}
    after = None
    snapshot_revision = None
    cursors = set()
    while True:
        page = transport({"operation": "listEvents", "after": after, "expectedRevision": snapshot_revision})
        revision = page["eventsRevision"]
        if not isinstance(revision, str) or not revision or (snapshot_revision is not None and revision != snapshot_revision):
            raise ValueError("invalid calendar inventory revision")
        snapshot_revision = revision
        for entry in page["events"]:
            event_id, version = entry["id"], entry["revision"]
            if not isinstance(event_id, str) or not event_id or event_id in remote or not isinstance(version, str) or not version:
                raise ValueError("invalid calendar inventory")
            remote[event_id] = version
        if len(remote) > 5000:
            raise ValueError("calendar inventory exceeds the account limit")
        after = page["next"]
        if after is None:
            break
        if not isinstance(after, str) or not after or after in cursors:
            raise ValueError("invalid calendar inventory cursor")
        cursors.add(after)

    current = [calendar.CalendarSyncState(key, local[key][0] if key in local else None, remote.get(key))
               for key in sorted(set(local) | set(remote))]
    previous = [calendar.CalendarSyncState(key, pair[0], pair[1]) for key, pair in sorted(baseline.items())]
    changes = calendar.plan_calendar_sync(current, previous)
    conflicts = [change for change in changes if change.operation == calendar.CalendarSyncOperation.Conflict]
    if conflicts:
        return conflicts

    # Validate all outgoing and incoming payloads before the first mutation.
    uploads, downloads = {}, {}
    for change in changes:
        if change.operation == calendar.CalendarSyncOperation.Upload:
            event = local[change.id][1]
            if event.id != change.id:
                raise ValueError("local calendar event identity mismatch")
            uploads[change.id] = base64.b64encode(calendar.encode_sync_event(event, owner)).decode("ascii")
        elif change.operation == calendar.CalendarSyncOperation.Download:
            result = transport({"operation": "getEvent", "id": change.id, "expectedRevision": remote[change.id]})
            if result["id"] != change.id or result["eventRevision"] != remote[change.id]:
                raise ValueError("remote calendar event identity mismatch")
            event = calendar.decode_sync_event(base64.b64decode(result["payload"], validate=True), owner)
            if event.id != change.id:
                raise ValueError("remote calendar payload identity mismatch")
            downloads[change.id] = event

    for change in changes:
        event_id = change.id
        local_revision = local[event_id][0] if event_id in local else None
        remote_revision = remote.get(event_id)
        if change.operation == calendar.CalendarSyncOperation.Upload:
            result = transport({"operation": "putEvent", "id": event_id, "expectedRevision": remote_revision,
                                "expectedEventsRevision": snapshot_revision, "payload": uploads[event_id]})
            if result["id"] != event_id:
                raise ValueError("calendar write identity mismatch")
            remote_revision = result["eventRevision"]
            snapshot_revision = result["eventsRevision"]
            if not isinstance(remote_revision, str) or not remote_revision or not isinstance(snapshot_revision, str) or not snapshot_revision:
                raise ValueError("invalid calendar write revision")
        elif change.operation == calendar.CalendarSyncOperation.DeleteRemote:
            result = transport({"operation": "deleteEvent", "id": event_id, "expectedRevision": remote_revision,
                                "expectedEventsRevision": snapshot_revision})
            if result["id"] != event_id or result["deleted"] is not True:
                raise ValueError("remote calendar deletion was not confirmed")
            remote_revision = None
            snapshot_revision = result["eventsRevision"]
            if not isinstance(snapshot_revision, str) or not snapshot_revision:
                raise ValueError("invalid calendar deletion revision")
        elif change.operation == calendar.CalendarSyncOperation.Download:
            local_revision = apply_local("put", event_id, downloads[event_id], local_revision)
            if not isinstance(local_revision, int) or isinstance(local_revision, bool) or local_revision <= 0:
                raise ValueError("invalid local calendar revision")
        elif change.operation == calendar.CalendarSyncOperation.DeleteLocal:
            # A remote creation during enumeration must not look like deletion.
            transport({"operation": "listEvents", "after": None, "expectedRevision": snapshot_revision})
            local_revision = apply_local("delete", event_id, None, local_revision)
            if local_revision is not None:
                raise ValueError("local calendar deletion was not confirmed")
        remember(event_id, local_revision, remote_revision)

    for event_id in set(baseline) - set(local) - set(remote):
        remember(event_id, None, None)
    return []
