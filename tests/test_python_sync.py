import unittest
import iicalendarintegration as cal


class CalendarSyncTest(unittest.TestCase):
    def test_event_codec_and_conflict_plan(self):
        event = cal.Event()
        event.id = "event"
        event.owner_id = "owner"
        event.title = "Meeting"
        payload = cal.encode_sync_event(event, "owner")
        self.assertEqual(cal.decode_sync_event(payload, "owner").title, "Meeting")
        with self.assertRaises(ValueError):
            cal.decode_sync_event(payload, "other")
        current = cal.CalendarSyncState("event", 2, "r2")
        base = cal.CalendarSyncState("event", 1, "r1")
        changes = cal.plan_calendar_sync([current], [base])
        self.assertEqual(changes[0].operation, cal.CalendarSyncOperation.Conflict)


if __name__ == "__main__":
    unittest.main()
