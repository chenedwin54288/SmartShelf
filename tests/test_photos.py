import base64
import json
import os
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

from test_inventory import inventory

import dashboard
import photos

NOW = 1765500000
JPEG = b"\xff\xd8fixture\xff\xd9"
CAPTURE_ID = "0123456789abcdef0123456789abcdef"


def photo_event(row="row-1", jpeg=JPEG, **changes):
    metadata = dict(schema_version=1, capture_id=CAPTURE_ID, captured_at=NOW,
                    revision=4, reasons=["periodic"], alert="none", jpeg_bytes=len(jpeg))
    metadata.update(changes)
    payload = base64.b64encode(json.dumps(metadata).encode() + b"\n" + jpeg).decode()
    return {"source_row": row, "payload": payload}


class DuplicatePhoto(Exception):
    pass


class PhotoIngestTests(unittest.TestCase):
    def test_preserves_firmware_jpeg_and_sets_expiry_from_capture(self):
        item = photos.photo_from_event(photo_event(captured_at=NOW - 30), NOW)
        self.assertEqual(item["row_id"], {"S": "row-1"})
        self.assertEqual(item["jpeg"], {"B": JPEG})
        self.assertEqual(item["expires_at"], {"N": str(NOW - 30 + 86400)})
        self.assertEqual(item["photo_key"], {"S": f"{NOW - 30:010d}-{CAPTURE_ID}"})

        error_only = photos.photo_from_event(photo_event(
            jpeg=b"", revision=0, reasons=["camera_error"], error="camera_capture"), NOW)
        self.assertNotIn("jpeg", error_only)
        self.assertEqual(error_only["error"], {"S": "camera_capture"})

        maximum_jpeg = b"\xff\xd8" + bytes(photos.MAX_JPEG_BYTES - 4) + b"\xff\xd9"
        self.assertEqual(photos.photo_from_event(photo_event(jpeg=maximum_jpeg), NOW)["jpeg"],
                         {"B": maximum_jpeg})

    def test_rejects_bad_envelopes_and_expired_captures(self):
        bad_events = [
            photo_event("row-4"), {"source_row": "row-1", "payload": "+?"},
            photo_event(schema_version=True), photo_event(captured_at=NOW + 61),
            photo_event(captured_at=NOW - 86400), photo_event(revision=-1),
            photo_event(reasons=["periodic", "periodic"]), photo_event(reasons=[{}]),
            photo_event(jpeg_bytes=len(JPEG) + 1), photo_event(jpeg=b"truncated"),
            photo_event(jpeg=b""), photo_event(jpeg=bytes(photos.MAX_JPEG_BYTES + 1)),
            photo_event(error="x" * photos.MAX_METADATA_BYTES),
        ]
        for event in bad_events:
            with self.subTest(event_size=len(event.get("payload", ""))):
                self.assertIsNone(photos.photo_from_event(event, NOW))
        self.assertIsNotNone(photos.photo_from_event(photo_event(captured_at=NOW - 86399), NOW))

    def test_duplicate_delivery_leaves_the_original_item(self):
        db = Mock()
        db.exceptions = SimpleNamespace(ConditionalCheckFailedException=DuplicatePhoto)
        db.put_item.side_effect = [{}, DuplicatePhoto]
        with patch.object(photos, "aws_client", return_value=db), patch.object(photos, "time", return_value=NOW):
            with patch.dict(os.environ, {"PHOTO_TABLE": "fixture-photos"}):
                photos.ingest(photo_event(), None)
                photos.ingest(photo_event(), None)
        first, second = (call.kwargs for call in db.put_item.call_args_list)
        self.assertEqual(first, second)
        self.assertEqual(first["ConditionExpression"], "attribute_not_exists(photo_key)")


class PhotoApiTests(unittest.TestCase):
    def setUp(self):
        self.db = Mock()
        self.enterContext(patch.object(dashboard, "aws_client", return_value=self.db))
        self.enterContext(patch.object(dashboard, "time", return_value=NOW))
        self.enterContext(patch.dict(os.environ, {"PHOTO_TABLE": "fixture-photos",
                                                  "DASHBOARD_PASSWORD": "fixture-password"}))
        self.key = f"{NOW:010d}-{CAPTURE_ID}"

    def request(self, route, row="row-1", key=None, cursor=None, authorized=True):
        event = {"routeKey": route, "pathParameters": {"row_id": row, "photo_key": key}}
        if cursor is not None:
            event["queryStringParameters"] = {"cursor": cursor}
        if authorized:
            credentials = base64.b64encode(b"viewer:fixture-password").decode()
            event["headers"] = {"Authorization": "Basic " + credentials}
        return dashboard.handler(event, None)

    def test_images_and_history_require_dashboard_login(self):
        for route in (dashboard.PHOTO_HISTORY_ROUTE, dashboard.PHOTO_IMAGE_ROUTE):
            self.assertEqual(self.request(route, authorized=False)["statusCode"], 401)
        self.assertEqual(self.db.mock_calls, [])

    def test_history_is_row_scoped_paginated_and_omits_jpeg_bytes(self):
        item = photos.photo_from_event(photo_event(), NOW)
        entry = {key: item[key] for key in photos.HISTORY_FIELDS if key in item}
        self.db.query.return_value = {
            "Items": [entry], "LastEvaluatedKey": inventory.encode({"row_id": "row-1", "photo_key": self.key}),
        }

        response = self.request(dashboard.PHOTO_HISTORY_ROUTE, cursor=self.key)
        self.assertEqual(response["statusCode"], 200)
        body = json.loads(response["body"])
        self.assertEqual(body["next_cursor"], self.key)
        self.assertEqual(body["server_time"], NOW)
        self.assertTrue(body["photos"][0]["has_image"])
        self.assertEqual(body["photos"][0]["reasons"], ["periodic"])
        self.assertNotIn("jpeg", body["photos"][0])
        self.assertNotIn("jpeg_bytes", body["photos"][0])

        query = self.db.query.call_args.kwargs
        self.assertEqual(query["ExpressionAttributeValues"][":row"], {"S": "row-1"})
        self.assertEqual(query["ExclusiveStartKey"], inventory.encode({"row_id": "row-1", "photo_key": self.key}))
        self.assertFalse(query["ScanIndexForward"])
        self.assertEqual(query["Limit"], 20)
        self.assertEqual(query["KeyConditionExpression"], "row_id = :row AND photo_key > :cutoff")

    def test_serves_the_matching_jpeg_only_until_expiry(self):
        item = photos.photo_from_event(photo_event(), NOW)
        self.db.get_item.side_effect = lambda **query: {
            "Item": item if query["Key"] == inventory.encode({"row_id": "row-1", "photo_key": self.key}) else None,
        }
        with patch.object(dashboard, "time", return_value=NOW + 86399):
            response = self.request(dashboard.PHOTO_IMAGE_ROUTE, key=self.key)
        self.assertEqual(response["statusCode"], 200)
        self.assertEqual(response["headers"]["Content-Type"], "image/jpeg")
        self.assertEqual(response["headers"]["Cache-Control"], "no-store")
        self.assertTrue(response["isBase64Encoded"])
        self.assertEqual(base64.b64decode(response["body"]), JPEG)
        self.assertEqual(self.request(dashboard.PHOTO_IMAGE_ROUTE, row="row-2", key=self.key)["statusCode"], 404)
        with patch.object(dashboard, "time", return_value=NOW + 86400):
            self.assertEqual(self.request(dashboard.PHOTO_IMAGE_ROUTE, key=self.key)["statusCode"], 404)
            history = self.request(dashboard.PHOTO_HISTORY_ROUTE, cursor=self.key)
        self.assertEqual(json.loads(history["body"])["photos"], [])
        self.db.query.assert_not_called()

    def test_no_image_and_invalid_paths(self):
        self.db.get_item.return_value = {"Item": {"expires_at": {"N": str(NOW + 86400)}}}
        self.assertEqual(self.request(dashboard.PHOTO_IMAGE_ROUTE, key=self.key)["statusCode"], 404)
        self.assertEqual(self.request(dashboard.PHOTO_HISTORY_ROUTE, row="row-9")["statusCode"], 404)
        self.assertEqual(self.request(dashboard.PHOTO_HISTORY_ROUTE, cursor="invalid")["statusCode"], 400)


class PhotoCleanupTests(unittest.TestCase):
    def test_purges_due_rows_and_retries_unprocessed_keys(self):
        db = Mock()
        key = inventory.encode({"row_id": "row-1", "photo_key": f"{NOW - 86400:010d}-{CAPTURE_ID}"})
        delete = {"fixture-photos": [{"DeleteRequest": {"Key": key}}]}
        test_key = {**key, "row_id": {"S": "test#row-1"}}
        test_delete = {"fixture-photos": [{"DeleteRequest": {"Key": test_key}}]}
        db.query.side_effect = [{"Items": [key]}, {"Items": []}, {"Items": []}, {"Items": []},
                                {"Items": [test_key]}, {"Items": []}, {"Items": []}, {"Items": []}]
        db.batch_write_item.side_effect = [{"UnprocessedItems": delete}, {}, {}]
        with patch.object(photos, "aws_client", return_value=db), patch.object(photos, "time", return_value=NOW):
            with patch.dict(os.environ, {"PHOTO_TABLE": "fixture-photos"}), patch.object(photos, "sleep") as backoff:
                photos.purge(None, None)
        backoff.assert_called_once_with(0.05)
        self.assertEqual([call.kwargs["RequestItems"] for call in db.batch_write_item.call_args_list],
                         [delete, delete, test_delete])
        queries = [call.kwargs for call in db.query.call_args_list]
        self.assertEqual([query["ExpressionAttributeValues"][":row"]["S"] for query in queries],
                         ["row-1", "row-1", "row-2", "row-3", "test#row-1", "test#row-1", "test#row-2", "test#row-3"])
        self.assertEqual(queries[0]["ExpressionAttributeValues"][":cutoff"], {"S": photos.expired_key(NOW)})
        self.assertTrue(all(query["KeyConditionExpression"] == "row_id = :row AND photo_key <= :cutoff"
                            for query in queries))
