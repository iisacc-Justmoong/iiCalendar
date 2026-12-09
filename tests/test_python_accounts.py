"""Behavioral tests for the native Python calendar-account facade."""
import gc
import json
import threading
import unittest
import iicalendarintegration as cal


class AccountTests(unittest.TestCase):
    def setUp(self):
        self.manager = cal.CalendarAccountManager()
        self.manager.set_workspace(cal.CalendarWorkspaceIdentity("example.app", "owner", "device"))

    def test_task_date_and_series_python_contract(self):
        due = cal.RemoteTaskDateUpdate(); due.date = cal.Date(2026, 12, 5)
        change = cal.RemoteTaskUpdate(); change.due = due; change.repeat = cal.Frequency.Weekly; change.confirm_series = True
        self.assertEqual(change.due.date.to_string(), "2026-12-05")
        self.assertEqual(change.repeat, cal.Frequency.Weekly)
        self.assertTrue(change.confirm_series)
        def calendars():
            item = cal.RemoteCalendar(); item.id = "calendar"; return [item]
        account = self.manager.connect_custom(cal.ExternalAccount("user", "custom", "Custom"), calendars, lambda *_: [])
        with self.assertRaises(cal.CalendarError) as error:
            self.manager.link_task_source(account.id, "unverified")
        self.assertEqual(error.exception.code, cal.ExternalCalendarErrorCode.Unsupported)

    def test_google_conditional_task_and_event_mutations(self):
        requests = []
        def get(request):
            requests.append(request)
            if "userinfo" in request.url:
                return cal.CalendarHttpResponse(200, '{"sub":"user","name":"User"}')
            if request.method == "DELETE":
                return cal.CalendarHttpResponse(204, "")
            if request.method == "PATCH":
                return cal.CalendarHttpResponse(200, '{"id":"task","etag":"v2","title":"Changed","status":"completed"}')
            if "/users/@me/lists" in request.url:
                return cal.CalendarHttpResponse(200, '{"items":[{"id":"list","title":"Tasks"}]}')
            if "tasks.googleapis.com" in request.url:
                return cal.CalendarHttpResponse(200, '{"items":[{"id":"task","etag":"v1","title":"Original","status":"needsAction"}]}')
            if "/events" in request.url:
                return cal.CalendarHttpResponse(200, '{"items":[{"id":"event","etag":"e1","summary":"Meeting","start":{"dateTime":"2026-10-10T10:00:00Z"},"end":{"dateTime":"2026-10-10T11:00:00Z"}}]}')
            return cal.CalendarHttpResponse(200, '{"items":[{"id":"work","summary":"Work","timeZone":"UTC","accessRole":"owner"}]}')
        window = cal.TimeRange(cal.Instant.parse("2026-10-01T00:00:00Z"), cal.Instant.parse("2026-11-01T00:00:00Z"))
        account = self.manager.connect_google(lambda: "fixture", get, initial_window=window)
        task = self.manager.read_tasks(account.id)[0]
        change = cal.RemoteTaskUpdate(); change.title = "Changed"; change.completed = True
        saved = self.manager.update_task(account.id, task, change)
        self.assertEqual((saved.title, saved.completed, saved.version), ("Changed", True, "v2"))
        self.manager.delete_task(account.id, saved)
        calendar = self.manager.calendars(account.id)[0]; event = calendar.events[0]
        self.manager.delete_occurrence_if_unchanged(account.id, calendar.id, event.id, event)
        writes = [request for request in requests if request.method != "GET"]
        self.assertEqual([request.method for request in writes], ["PATCH", "DELETE", "DELETE"])
        self.assertEqual([request.headers["If-Match"] for request in writes], ["v1", "v2", "e1"])

    def test_google_lifecycle_and_restoration(self):
        tokens = ["test-token"]
        seen = []
        def get(request):
            seen.append(request.url)
            self.assertEqual(request.headers["Authorization"], "Bearer " + tokens[0])
            if "userinfo" in request.url:
                return cal.CalendarHttpResponse(200, '{"sub":"user","name":"User"}')
            if "/events" in request.url:
                return cal.CalendarHttpResponse(200, '{"items":[{"id":"e1","summary":"Meeting","start":{"dateTime":"2026-10-10T10:00:00Z"},"end":{"dateTime":"2026-10-10T11:00:00Z"},"attendees":[{"self":true,"responseStatus":"declined"}]}]}')
            return cal.CalendarHttpResponse(200, '{"items":[{"id":"work","summary":"Work","timeZone":"UTC","primary":true}]}')
        window = cal.TimeRange(cal.Instant.parse("2026-10-01T00:00:00Z"), cal.Instant.parse("2026-11-01T00:00:00Z"))
        account = self.manager.connect_google(lambda: tokens[0], get, initial_window=window)
        self.assertEqual(account.subject, "user")
        obj = self.manager.calendars(account.id)[0]
        self.assertEqual(len(seen), 3)  # profile, one calendar list, one event page
        self.manager.synchronize(account.id, window)
        event = self.manager.calendar(obj.id).events[0]
        self.assertEqual((event.title, event.owner_id), ("Meeting", "owner"))
        self.assertEqual(event.properties[cal.CURRENT_USER_RESPONSE_PROPERTY], "declined")
        self.assertNotIn("iisacc.subject", event.properties)
        doc = self.manager.connection_document()
        self.assertNotIn(tokens[0], doc)
        restored = cal.CalendarAccountManager()
        restored.set_workspace(cal.CalendarWorkspaceIdentity("example.app", "owner", "device"))
        restored.restore_connections(doc)
        self.assertEqual(restored.accounts()[0].state, cal.CalendarAccountState.AuthenticationRequired)
        with self.assertRaises(cal.CalendarError) as raised:
            restored.refresh(account.id)
        self.assertEqual(raised.exception.code, cal.ExternalCalendarErrorCode.AuthenticationRequired)
        other = cal.CalendarAccountManager()
        other.set_workspace(cal.CalendarWorkspaceIdentity("example.app", "other", "device"))
        with self.assertRaises(cal.CalendarError) as raised:
            other.restore_connections(doc)
        self.assertEqual(raised.exception.code, cal.ExternalCalendarErrorCode.PermissionDenied)
        self.manager.set_enabled(account.id, False)
        self.assertFalse(self.manager.calendars(account.id))
        self.assertTrue(self.manager.disconnect(account.id))

    def test_microsoft_and_callback_lifetime(self):
        calendar = cal.RemoteCalendar()
        self.assertIsNone(calendar.shared_with_user)
        calendar.shared_with_user = True
        self.assertTrue(calendar.shared_with_user)
        class Source:
            def token(self): return "microsoft-token"
            def get(self, request):
                if "$select=id" in request.url:
                    return cal.CalendarHttpResponse(200, '{"id":"ms","displayName":"MS"}')
                return cal.CalendarHttpResponse(200, '{"value":[{"id":"work","name":"Work"}]}')
        source = Source()
        account = self.manager.connect_microsoft(source.token, source.get)
        del source
        gc.collect()
        self.manager.refresh(account.id)
        self.assertEqual(self.manager.calendars(account.id)[0].remote.title, "Work")
        self.manager.set_workspace(None)
        self.assertFalse(self.manager.workspace_open())
        self.assertEqual(self.manager.accounts(), [])

    def test_custom_provider(self):
        calls = []
        def calendars():
            calls.append("calendars")
            item = cal.RemoteCalendar()
            item.id, item.title = "custom", "Personal"
            return [item]
        def events(remote, window):
            item = cal.Event()
            item.id, item.title = "event", "Custom event"
            participant = cal.Participant()
            participant.id, participant.name = "guest", "Guest"
            item.participants = [participant]
            item.properties = {"source": "custom"}
            item.schedule = cal.TimedSchedule(window, "UTC")
            return [item]
        account = self.manager.connect_custom(cal.ExternalAccount("user", "custom", "Custom"), calendars, events)
        obj = self.manager.calendars(account.id)[0]
        window = cal.TimeRange(cal.Instant.parse("2026-10-01T00:00:00Z"), cal.Instant.parse("2026-11-01T00:00:00Z"))
        self.manager.load_events(account.id, obj.id, window)
        event = self.manager.calendar(obj.id).events[0]
        self.assertEqual(event.title, "Custom event")
        self.assertEqual(event.participants[0].name, "Guest")
        self.assertEqual(event.properties["source"], "custom")
        self.assertEqual(calls, ["calendars"])

    def test_custom_provider_creation(self):
        calls = []
        def calendars():
            item = cal.RemoteCalendar()
            item.id, item.title, item.read_only = "calendar", "Work", False
            return [item]
        def write_event(remote, draft):
            calls.append(("event", remote.id))
            draft.id = "created-event"
            return draft
        def lists():
            item = cal.RemoteTaskList()
            item.id, item.title, item.is_default = "tasks", "Tasks", True
            candidate = cal.RemoteTaskList()
            candidate.id, candidate.title, candidate.source_id = "candidate", "Tasks", "other-source"
            candidate.source_name, candidate.requires_confirmation = "iCloud", True
            return [item, candidate]
        def write_task(task_list, draft):
            calls.append(("task", task_list.id))
            draft.id = "created-task"
            return draft
        window = cal.TimeRange(cal.Instant.parse("2026-10-01T00:00:00Z"), cal.Instant.parse("2026-11-01T00:00:00Z"))
        account = self.manager.connect_custom(cal.ExternalAccount("user", "custom", "Custom"), calendars, lambda *_: [],
                                              window, write_event, lists, write_task)
        calendar = self.manager.calendars(account.id)[0]
        draft = cal.Event(); draft.calendar_id = calendar.id; draft.title = "One"; draft.schedule = cal.TimedSchedule(window, "UTC")
        created = self.manager.create_event(account.id, calendar.id, draft)
        self.assertEqual(created.owner_id, "owner")
        task_list = self.manager.task_lists(account.id)[0]
        draft.kind = cal.EventKind.Task
        task = self.manager.create_task(account.id, calendar.id, task_list.id, draft)
        self.assertEqual(task.owner_id, "owner")
        candidate = self.manager.task_lists(account.id)[1]
        with self.assertRaises(cal.CalendarError) as raised:
            self.manager.create_task(account.id, calendar.id, candidate.id, draft)
        self.assertEqual(raised.exception.code, cal.ExternalCalendarErrorCode.Unsupported)
        self.manager.create_task(account.id, calendar.id, candidate.id, draft, confirm_unverified_source=True)
        self.assertEqual(calls, [("event", "calendar"), ("task", "tasks"), ("task", "candidate")])

    def test_custom_provider_occurrence_update(self):
        def calendars():
            item = cal.RemoteCalendar(); item.id = "calendar"; item.read_only = False
            return [item]
        def events(remote, window):
            item = cal.Event(); item.id = "instance"; item.title = "Original"
            item.schedule = cal.TimedSchedule(window, "UTC")
            return [item]
        def update(remote, original, change):
            original.title = change.title
            original.schedule = change.schedule
            return original
        window = cal.TimeRange(cal.Instant.parse("2026-10-01T00:00:00Z"), cal.Instant.parse("2026-10-02T00:00:00Z"))
        account = self.manager.connect_custom(cal.ExternalAccount("user", "custom", "Custom"), calendars, events,
                                              initial_window=window, update_occurrence=update)
        obj = self.manager.calendars(account.id)[0]
        change = cal.EventOccurrenceUpdate(); change.title = "Changed"; change.schedule = obj.events[0].schedule
        saved = self.manager.update_occurrence(account.id, obj.id, obj.events[0].id, change)
        self.assertEqual(saved.title, "Changed")
        self.assertEqual(self.manager.calendars(account.id)[0].events[0].title, "Changed")

    def test_occurrence_update_rejects_stale_snapshot(self):
        title = ["Original"]
        writes = []
        def calendars():
            item = cal.RemoteCalendar(); item.id = "calendar"; item.read_only = False
            return [item]
        def events(remote, window):
            item = cal.Event(); item.id = "instance"; item.title = title[0]
            item.schedule = cal.TimedSchedule(window, "UTC")
            return [item]
        def update(remote, original, change):
            writes.append(original.title)
            original.title = change.title
            original.schedule = change.schedule
            return original
        window = cal.TimeRange(cal.Instant.parse("2026-10-01T00:00:00Z"), cal.Instant.parse("2026-10-02T00:00:00Z"))
        account = self.manager.connect_custom(cal.ExternalAccount("user", "custom", "Custom"), calendars, events,
                                              initial_window=window, update_occurrence=update)
        obj = self.manager.calendars(account.id)[0]
        original = obj.events[0]
        change = cal.EventOccurrenceUpdate(); change.title = "Edited"; change.schedule = original.schedule
        title[0] = "Changed elsewhere"
        self.manager.synchronize(account.id, window)
        with self.assertRaises(cal.CalendarError) as raised:
            self.manager.update_occurrence_if_unchanged(account.id, obj.id, original.id, original, change)
        self.assertEqual(raised.exception.code, cal.ExternalCalendarErrorCode.Conflict)
        self.assertEqual(writes, [])
        latest = self.manager.calendars(account.id)[0].events[0]
        saved = self.manager.update_occurrence_if_unchanged(account.id, obj.id, latest.id, latest, change)
        self.assertEqual(saved.title, "Edited")
        self.assertEqual(writes, ["Changed elsewhere"])

    def test_google_creation_transport(self):
        seen = []
        def transport(request):
            seen.append((request.method, request.url))
            if "userinfo" in request.url:
                return cal.CalendarHttpResponse(200, '{"sub":"user","name":"User"}')
            if request.method == "POST" and "tasks.googleapis.com" in request.url:
                body = json.loads(request.body)
                return cal.CalendarHttpResponse(200, json.dumps({"id": "task", "title": body["title"], "due": body["due"]}))
            if request.method == "POST":
                body = json.loads(request.body)
                return cal.CalendarHttpResponse(200, json.dumps({"id": "created", **body}))
            if "/events" in request.url:
                return cal.CalendarHttpResponse(200, '{"items":[]}')
            return cal.CalendarHttpResponse(200, '{"items":[{"id":"work","summary":"Work","accessRole":"owner"}]}')
        window = cal.TimeRange(cal.Instant.parse("2026-10-01T00:00:00Z"), cal.Instant.parse("2026-11-01T00:00:00Z"))
        account = self.manager.connect_google(lambda: "token", transport, initial_window=window)
        calendar = self.manager.calendars(account.id)[0]
        draft = cal.Event(); draft.calendar_id = calendar.id; draft.title = "Meeting"; draft.schedule = cal.TimedSchedule(window, "UTC")
        self.manager.create_event(account.id, calendar.id, draft)
        draft.kind = cal.EventKind.Task
        task_list = self.manager.task_lists(account.id)[0]
        self.manager.create_task(account.id, calendar.id, task_list.id, draft)
        self.assertEqual([method for method, _ in seen], ["GET", "GET", "GET", "POST", "POST"])

    def test_workspace_change_retires_inflight_callback(self):
        entered, release = threading.Event(), threading.Event()
        results = []
        def calendars():
            entered.set()
            if not release.wait(5):
                raise TimeoutError("test callback was not released")
            return []
        def connect():
            try:
                self.manager.connect_custom(cal.ExternalAccount("user", "custom", "Custom"), calendars, lambda *_: [])
            except cal.CalendarError as error:
                results.append(error.code)
        worker = threading.Thread(target=connect)
        worker.start()
        try:
            self.assertTrue(entered.wait(5))
            self.manager.set_workspace(cal.CalendarWorkspaceIdentity("example.app", "new-owner", "device"))
        finally:
            release.set()
            worker.join(5)
        self.assertFalse(worker.is_alive())
        self.assertEqual(results, [cal.ExternalCalendarErrorCode.StaleSession])
        self.assertEqual(self.manager.accounts(), [])

    def test_read_google_tasks_from_multiple_lists(self):
        def get(request):
            if "userinfo" in request.url:
                return cal.CalendarHttpResponse(200, '{"sub":"user"}')
            if "/users/@me/lists" in request.url:
                return cal.CalendarHttpResponse(200, '{"items":[{"id":"list","title":"List"}]}')
            if "tasks.googleapis.com" in request.url:
                return cal.CalendarHttpResponse(200, '{"items":[{"id":"task","title":"Task","due":"2026-11-25T00:00:00Z"},{"id":"undated","status":"completed"}]}')
            return cal.CalendarHttpResponse(200, '{"items":[]}')
        account = self.manager.connect_google(lambda: "token", get)
        tasks = self.manager.read_tasks(account.id)
        self.assertEqual(len(tasks), 2)
        self.assertEqual(tasks[0].list_id, "list")
        self.assertEqual(tasks[0].due_date.to_string(), "2026-11-25")
        self.assertIsNone(tasks[0].due)
        self.assertTrue(tasks[1].completed)
        self.assertIsNone(tasks[1].due_date)

    def test_restore_rejects_wrong_subject_before_calendar_reads(self):
        requests = []
        def get(request):
            requests.append(request.url)
            return cal.CalendarHttpResponse(200, '{"sub":"different"}')
        with self.assertRaises(cal.CalendarError) as raised:
            self.manager.connect_google_for_subject("expected", lambda: "token", get)
        self.assertEqual(raised.exception.code, cal.ExternalCalendarErrorCode.AuthenticationRequired)
        self.assertEqual(len(requests), 1)
        self.assertIn("userinfo", requests[0])

    def test_callback_errors_are_not_silent(self):
        def broken(): raise RuntimeError("secret callback error")
        with self.assertRaises(cal.CalendarError) as raised:
            self.manager.connect_google(broken)
        self.assertNotIn("secret callback error", str(raised.exception))


if __name__ == "__main__":
    unittest.main()
