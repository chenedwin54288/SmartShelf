import base64
from contextlib import ExitStack
import json
import os
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

from test_photos import CAPTURE_ID, JPEG, NOW, dashboard, inventory, photos

import detection

BOOT_ID = "a" * 32
BOX = {"label": "cake", "confidence": 0.88, "x": 16, "y": 8, "width": 8, "height": 16}
TEST_STATE = dict(boot_id=BOOT_ID, reported_at=NOW * 1000, mode="test", camera_ready=1, request_sequence=3)


def detection_event(jpeg=JPEG, row="row-2", **changes):
    metadata = dict(schema_version=1, request_id=CAPTURE_ID, boot_id=BOOT_ID, jpeg_bytes=len(jpeg),
                    captured_at=NOW, image_width=240, image_height=240, model_width=160, model_height=160,
                    inference_ms=67, detections_truncated=False, detections=[BOX])
    metadata.update(changes)
    return {"source_row": row, "payload": base64.b64encode(json.dumps(metadata).encode() + b"\n" + jpeg).decode()}


class ConditionalCheckFailed(Exception):
    pass


class TransactionCanceled(Exception):
    def __init__(self, code):
        self.response = {"CancellationReasons": [{"Code": code}]}


class DetectionTests(unittest.TestCase):
    def setUp(self):
        self.db = Mock()
        self.db.exceptions = SimpleNamespace(ConditionalCheckFailedException=ConditionalCheckFailed,
                                             TransactionCanceledException=TransactionCanceled)
        self.db.get_item.return_value = {"Item": inventory.encode(TEST_STATE)}
        self.iot = Mock()
        stack = ExitStack()
        self.addCleanup(stack.close)
        stack.enter_context(patch.object(dashboard, "aws_client", side_effect={"dynamodb": self.db,
                                                                              "iot-data": self.iot}.get))
        stack.enter_context(patch.object(dashboard, "time", return_value=NOW))
        stack.enter_context(patch.dict(os.environ, {"DETECTION_TABLE": "detect", "PHOTO_TABLE": "photos",
                                                 "DASHBOARD_PASSWORD": "fixture-password"}))

    def request(self, route=dashboard.START_TEST_ROUTE, action="detect", authenticated=True):
        headers = {"X-SmartShelf-Action": action}
        if authenticated:
            headers["Authorization"] = "Basic " + base64.b64encode(b"viewer:fixture-password").decode()
        return dashboard.handler({"routeKey": route, "headers": headers,
                                  "pathParameters": {"row_id": "row-2", "request_id": CAPTURE_ID}}, None)

    def test_only_authenticated_explicit_actions_start_test(self):
        for route in (dashboard.TEST_MODE_ROUTE, dashboard.START_TEST_ROUTE, dashboard.TEST_REQUEST_ROUTE):
            self.assertEqual(self.request(route, authenticated=False)["statusCode"], 401)
        self.assertEqual(self.request(action="")["statusCode"], 403)
        self.db.transact_write_items.assert_not_called()
        self.iot.publish.assert_not_called()

    def test_publish_after_reserving_a_request_for_only_its_row_and_boot(self):
        response = self.request()
        self.assertEqual(response["statusCode"], 202)
        request = json.loads(response["body"])
        command = self.iot.publish.call_args.kwargs
        self.assertEqual(command["topic"], "smartshelf/row-2/detect/request")
        self.assertFalse(command["retain"])
        self.assertEqual(command["qos"], 1)
        self.assertEqual(json.loads(command["payload"]), {**request, "boot_id": BOOT_ID, "sequence": 4,
                                                          "schema_version": 1})
        self.assertEqual(request["deadline"], NOW + 30)
        self.assertTrue(detection.valid_id(request["request_id"]))
        claim, job = self.db.transact_write_items.call_args.kwargs["TransactItems"]
        self.assertEqual(inventory.decode(claim["Update"]["Key"]), {"row_id": "row-2", "record": "state"})
        self.assertEqual(inventory.decode(job["Put"]["Item"])["status"], "pending")
        self.assertIn("active_deadline <= :now", claim["Update"]["ConditionExpression"])

    def test_refuses_non_ready_stale_running_and_busy_modes(self):
        for changes, error in (({"mode": "running"}, "unavailable"), ({"camera_ready": 0}, "unavailable"),
                               ({"reported_at": (NOW - 75) * 1000}, "unavailable"),
                               ({"active_deadline": NOW + 1, "active_boot": BOOT_ID}, "busy")):
            with self.subTest(changes=changes):
                self.db.get_item.return_value = {"Item": inventory.encode({**TEST_STATE, **changes})}
                response = self.request()
                self.assertEqual(response["statusCode"], 409)
                self.assertEqual(json.loads(response["body"])["error"], error)
        self.db.transact_write_items.assert_not_called()
        self.iot.publish.assert_not_called()

    def test_mode_uses_the_topic_row_and_ignores_older_reports(self):
        report = dict(source_row="row-2", schema_version=1, boot_id=BOOT_ID, mode="test",
                      camera_ready=True, reported_at=NOW * 1000)
        self.db.update_item.side_effect = [{}, ConditionalCheckFailed]
        detection.store_mode(self.db, "detect", report)
        detection.store_mode(self.db, "detect", {**report, "reported_at": report["reported_at"] - 1})
        detection.store_mode(self.db, "detect", {**report, "source_row": "row-4"})
        self.assertEqual(self.db.update_item.call_count, 2)
        write = self.db.update_item.call_args.kwargs
        self.assertEqual(write["Key"], detection.key("row-2", "state"))
        self.assertIn("reported_at < :reported", write["ConditionExpression"])
        self.assertEqual(write["ExpressionAttributeValues"][":ready"], {"N": "1"})

    def test_concurrent_reservation_and_duplicate_completion(self):
        self.db.transact_write_items.side_effect = TransactionCanceled("ConditionalCheckFailed")
        self.assertEqual(self.request()["statusCode"], 409)
        self.iot.publish.assert_not_called()
        detection.ingest_result(self.db, "detect", "photos", detection_event(), NOW)
        lease, result, photo = self.db.transact_write_items.call_args.kwargs["TransactItems"]
        self.assertIn("boot_id=:boot AND active_request=:id", lease["Update"]["ConditionExpression"])
        self.assertIn("deadline > :now", result["Update"]["ConditionExpression"])
        self.assertEqual(photo["Put"]["ConditionExpression"], "attribute_not_exists(photo_key)")

    def test_failed_publish_releases_the_request(self):
        self.iot.publish.side_effect = ConnectionError
        with patch("builtins.print"):
            response = self.request()
        self.assertEqual(response["statusCode"], 502)
        self.assertEqual(self.db.transact_write_items.call_count, 2)
        lease, result = self.db.transact_write_items.call_args.kwargs["TransactItems"]
        self.assertIn("REMOVE active_request", lease["Update"]["UpdateExpression"])
        self.assertEqual(result["Update"]["ExpressionAttributeValues"][":error"], {"S": "publish_failed"})

    def test_distinguishes_expired_request_and_reboot(self):
        job = dict(status="pending", expires_at=NOW + 86400, deadline=NOW + 30, boot_id=BOOT_ID)
        for state, now, status in ((TEST_STATE, NOW, "pending"), (TEST_STATE, NOW + 30, "timed_out"),
                                   ({**TEST_STATE, "boot_id": "b" * 32}, NOW, "cancelled")):
            self.db.get_item.side_effect = [{"Item": inventory.encode(job)}, {"Item": inventory.encode(state)}]
            self.assertEqual(detection.get_request(self.db, "detect", "row-2", CAPTURE_ID, now)["status"], status)

    def test_result_keeps_exact_jpeg_and_metadata_in_separate_history(self):
        detection.ingest_result(self.db, "detect", "photos", detection_event(), NOW)
        lease, result, photo = self.db.transact_write_items.call_args.kwargs["TransactItems"]
        item = photo["Put"]["Item"]
        self.assertEqual(item["row_id"], {"S": "test#row-2"})
        self.assertEqual(item["jpeg"], {"B": JPEG})
        self.assertEqual(item["expires_at"], {"N": str(NOW + 86400)})
        self.assertEqual(json.loads(item["overlay"]["S"])["detections"], [BOX])
        self.assertEqual([update["Update"]["TableName"] for update in (lease, result)], ["detect", "detect"])

        metadata = {name: value for name, value in item.items() if name not in ("jpeg", "row_id")}
        job = dict(status="succeeded", photo_key=item["photo_key"]["S"], expires_at=NOW + 86400,
                   deadline=NOW + 30, boot_id=BOOT_ID)
        self.db.get_item.side_effect = [{"Item": inventory.encode(job)}, {"Item": metadata}]
        response = json.loads(self.request(dashboard.TEST_REQUEST_ROUTE)["body"])
        self.assertEqual(response["photo"]["overlay"]["detections"], [BOX])
        self.assertEqual(response["photo"]["photo_key"], job["photo_key"])
        self.assertEqual(self.db.get_item.call_args.kwargs["Key"]["row_id"], {"S": "test#row-2"})
        self.assertIsNone(photos.get_test_photo(self.db, "photos", "row-2", job["photo_key"], NOW + 86400))

    def test_result_errors_are_reported_without_photos_and_bad_metadata_is_rejected(self):
        events = (detection_event(detections=[{**BOX, "x": 159}]), detection_event(row="row-9"),
                  detection_event(detections=[{**BOX, "confidence": float("nan")}]),
                  detection_event(jpeg=b""))
        for event in events:
            detection.ingest_result(self.db, "detect", "photos", event, NOW)
        self.db.transact_write_items.assert_not_called()

        detection.ingest_result(self.db, "detect", "photos", detection_event(jpeg=b"", error="camera_capture"), NOW)
        _, result = self.db.transact_write_items.call_args.kwargs["TransactItems"]
        self.assertEqual(result["Update"]["ExpressionAttributeValues"][":error"], {"S": "camera_capture"})
