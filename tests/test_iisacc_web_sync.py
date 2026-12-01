import base64
from pathlib import Path
import sys
import unittest

import iicalendarintegration as cal

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "examples/iisacc-web-account"))
from iisacc_web_sync import synchronize_once


class AccountService:
    def __init__(self):
        self.events = {}
        self.sequence = 0
        self.revision = "empty"

    def call(self, request):
        operation = request["operation"]
        if operation == "listEvents":
            if request["expectedRevision"] is not None and request["expectedRevision"] != self.revision:
                raise RuntimeError("calendar_list_changed")
            return {"eventsRevision": self.revision, "next": None,
                    "events": [{"id": key, "revision": item[0]} for key, item in sorted(self.events.items())]}
        key = request["id"]
        current = self.events.get(key)
        version = current[0] if current else None
        if request.get("expectedEventsRevision", self.revision) != self.revision:
            raise RuntimeError("calendar_list_changed")
        if request["expectedRevision"] != version:
            raise RuntimeError("calendar_event_conflict")
        if operation == "getEvent":
            return {"id": key, "eventRevision": version, "payload": current[1]}
        if operation == "putEvent" and current and current[1] == request["payload"]:
            return {"id": key, "eventRevision": version, "eventsRevision": self.revision,
                    "calendar": {"revision": "independent-calendar-revision"}}
        self.sequence += 1
        self.revision = f"revision-{self.sequence}"
        if operation == "putEvent":
            base64.b64decode(request["payload"], validate=True)
            self.events[key] = (self.revision, request["payload"])
            return {"id": key, "eventRevision": self.revision, "eventsRevision": self.revision,
                    "calendar": {"revision": self.revision}}
        if operation == "deleteEvent":
            del self.events[key]
            return {"id": key, "deleted": True, "eventsRevision": self.revision,
                    "calendar": {"revision": self.revision}}
        raise RuntimeError("unsupported")


class Device:
    def __init__(self, service):
        self.service, self.events, self.baseline = service, {}, {}
        self.serial = 0

    def put(self, title):
        event = cal.Event()
        event.id, event.owner_id, event.title = "event", "owner", title
        self.serial += 1
        self.events[event.id] = (self.serial, event)

    def apply(self, operation, event_id, event, expected):
        current = self.events.get(event_id)
        if (current[0] if current else None) != expected:
            raise RuntimeError("local_conflict")
        if operation == "put":
            self.serial += 1
            self.events[event_id] = (self.serial, event)
            return self.serial
        del self.events[event_id]
        return None

    def remember(self, event_id, local, remote):
        if local is None and remote is None:
            self.baseline.pop(event_id, None)
        else:
            self.baseline[event_id] = (local, remote)

    def sync(self):
        return synchronize_once("owner", dict(self.events), dict(self.baseline), self.service.call, self.apply, self.remember)


class IisaccWebSyncTest(unittest.TestCase):
    def test_two_devices_update_delete_and_detect_simultaneous_edits(self):
        service = AccountService()
        first, second = Device(service), Device(service)
        first.put("Original")
        self.assertFalse(first.sync())
        self.assertFalse(second.sync())
        self.assertEqual(second.events["event"][1].title, "Original")
        first.put("Remote edit")
        first.sync()
        second.sync()
        self.assertEqual(second.events["event"][1].title, "Remote edit")
        first.put("First edit")
        second.put("Second edit")
        first.sync()
        conflicts = second.sync()
        self.assertEqual([(c.id, c.operation) for c in conflicts], [("event", cal.CalendarSyncOperation.Conflict)])
        self.assertEqual(second.events["event"][1].title, "Second edit")
        self.assertEqual(cal.decode_sync_event(base64.b64decode(service.events["event"][1]), "owner").title, "First edit")

    def test_remote_delete_removes_unchanged_second_copy(self):
        service = AccountService()
        first, second = Device(service), Device(service)
        first.put("Original")
        first.sync()
        second.sync()
        del first.events["event"]
        first.sync()
        second.sync()
        self.assertNotIn("event", second.events)
        self.assertNotIn("event", second.baseline)

    def test_concurrent_inventory_change_cannot_be_hidden_by_an_upload(self):
        service = AccountService()
        device = Device(service)
        device.put("Local")
        first_read = True

        def racing_transport(request):
            nonlocal first_read
            result = service.call(request)
            if first_read and request["operation"] == "listEvents":
                first_read = False
                service.sequence += 1
                service.revision = f"revision-{service.sequence}"
                service.events["other"] = (service.revision, "AA==")
            return result

        with self.assertRaisesRegex(RuntimeError, "calendar_list_changed"):
            synchronize_once("owner", dict(device.events), {}, racing_transport, device.apply, device.remember)
        self.assertNotIn("event", service.events)
        self.assertFalse(device.baseline)

    def test_wrong_write_identity_is_not_recorded_as_synchronized(self):
        service = AccountService()
        device = Device(service)
        device.put("Local")

        def malformed_transport(request):
            result = service.call(request)
            if request["operation"] == "putEvent":
                result["id"] = "different"
            return result

        with self.assertRaisesRegex(ValueError, "identity"):
            synchronize_once("owner", dict(device.events), {}, malformed_transport, device.apply, device.remember)
        self.assertFalse(device.baseline)

    def test_unchanged_upload_keeps_its_event_revision_separate_from_inventory(self):
        service = AccountService()
        device = Device(service)
        device.put("Same")
        device.sync()
        remote_revision = device.baseline["event"][1]
        device.put("Same")
        device.sync()
        self.assertEqual(device.baseline["event"][1], remote_revision)


if __name__ == "__main__":
    unittest.main()
