import base64
import binascii
import hmac
import json
import os
from pathlib import Path
from time import time

from detection import STATE, describe_mode, finish_request, get_request, read_record, start_request, valid_id
from inventory import CURRENT, ROW_IDS, aws_client, decode, encode
from photos import get_image, get_test_photo, list_photos, test_photo_partition, valid_photo_key

PAGE = (Path(__file__).parent / "dashboard.html").read_text(encoding="utf-8")
PHOTO_HISTORY_ROUTE = "GET /rows/{row_id}/photos"
PHOTO_IMAGE_ROUTE = "GET /rows/{row_id}/photos/{photo_key}/image"
TEST_MODE_ROUTE = "GET /rows/{row_id}/tests"
START_TEST_ROUTE = "POST /rows/{row_id}/tests"
TEST_REQUEST_ROUTE = "GET /rows/{row_id}/tests/{request_id}"


def authorized(event):
    headers = event.get("headers") or {}
    authorization = next((value for name, value in headers.items()
                          if name.lower() == "authorization"), "")
    scheme, _, token = authorization.partition(" ")
    if scheme.lower() != "basic":
        return False
    try:
        credentials = base64.b64decode(token, validate=True)
    except (ValueError, binascii.Error):
        return False
    expected = ("viewer:" + os.environ["DASHBOARD_PASSWORD"]).encode("utf-8")
    return hmac.compare_digest(credentials, expected)


def response(code, body, content_type="text/plain; charset=utf-8", extra_headers=None):
    return {
        "statusCode": code,
        "headers": {
            "Content-Type": content_type,
            "Cache-Control": "no-store",
            "X-Content-Type-Options": "nosniff",
            **(extra_headers or {}),
        },
        "body": body,
    }


def get_rows(db, table):
    rows = []
    for row_id in ROW_IDS:
        result = db.get_item(
            TableName=table,
            Key=encode({"row_id": row_id, "record": CURRENT}),
            ConsistentRead=True,
        ).get("Item")
        snapshot = decode(result) if result else {}
        rows.append({
            "row_id": row_id,
            "product": snapshot.get("product"),
            "count": snapshot.get("count", 0),
            "alert": snapshot.get("alert", "none"),
            "updated_at": snapshot.get("updated_at"),
        })
    return rows


def json_response(status, body):
    return response(status, json.dumps(body), "application/json")


def photo_response(event):
    params = event.get("pathParameters") or {}
    row_id = params.get("row_id")
    if row_id not in ROW_IDS:
        return response(404, "Row not found.")

    query = event.get("queryStringParameters") or {}
    kind = query.get("kind")
    if kind not in (None, "test"):
        return response(400, "Invalid photo kind.")
    test = kind == "test"
    now = int(time())
    if event["routeKey"] == PHOTO_HISTORY_ROUTE:
        cursor = query.get("cursor")
        if cursor is not None and not valid_photo_key(cursor):
            return response(400, "Invalid photo history cursor.")
        entries, next_cursor = list_photos(aws_client("dynamodb"), os.environ["PHOTO_TABLE"],
                                          row_id, now, cursor, detection=test)
        return json_response(200, {"photos": entries, "next_cursor": next_cursor, "server_time": now})

    photo_key = params.get("photo_key")
    if valid_photo_key(photo_key):
        partition = test_photo_partition(row_id) if test else row_id
        jpeg = get_image(aws_client("dynamodb"), os.environ["PHOTO_TABLE"], partition, photo_key, now)
        if jpeg is not None:
            result = response(200, base64.b64encode(jpeg).decode("ascii"), "image/jpeg")
            result["isBase64Encoded"] = True
            return result
    return response(404, "Photo not found.")


def test_response(event):
    params = event.get("pathParameters") or {}
    row_id = params.get("row_id")
    if row_id not in ROW_IDS:
        return json_response(404, {"error": "row_not_found"})

    route = event["routeKey"]
    now = int(time())
    db = aws_client("dynamodb")
    table = os.environ["DETECTION_TABLE"]
    if route == TEST_MODE_ROUTE:
        return json_response(200, describe_mode(read_record(db, table, row_id, STATE), now))
    if route == TEST_REQUEST_ROUTE:
        request_id = params.get("request_id")
        result = get_request(db, table, row_id, request_id, now) if valid_id(request_id) else None
        if result is None:
            return json_response(404, {"error": "request_not_found"})
        if result["photo_key"]:
            result["photo"] = get_test_photo(db, os.environ["PHOTO_TABLE"], row_id, result["photo_key"], now)
        result["server_time"] = now
        return json_response(200, result)

    headers = {name.lower(): value for name, value in (event.get("headers") or {}).items()}
    # A cross-origin form cannot set this header. The API has no CORS grant.
    if headers.get("x-smartshelf-action") != "detect":
        return json_response(403, {"error": "invalid_action"})
    request, error = start_request(db, table, row_id, now)
    if error:
        return json_response(409, {"error": error})

    try:
        aws_client("iot-data").publish(topic=f"smartshelf/{row_id}/detect/request", qos=1, retain=False,
                                       payload=json.dumps(request, separators=(",", ":")).encode())
    except Exception as exc:
        print(f"SmartShelf Test publish failed for {row_id} ({type(exc).__name__})")
        finish_request(db, table, row_id, request["request_id"], request["boot_id"], int(time()),
                       error="publish_failed")
        return json_response(502, {"error": "publish_failed"})
    return json_response(202, {"request_id": request["request_id"], "deadline": request["deadline"]})


def handler(event, _context):
    if not authorized(event):
        return response(401, "Sign in to view SmartShelf.", extra_headers={
            "WWW-Authenticate": 'Basic realm="SmartShelf", charset="UTF-8"',
        })
    if event["routeKey"] == "GET /":
        return response(200, PAGE, "text/html; charset=utf-8")
    if event["routeKey"] == "GET /rows":
        rows = get_rows(aws_client("dynamodb"), os.environ["INVENTORY_TABLE"])
        return response(200, json.dumps({"rows": rows}), "application/json")
    if event["routeKey"] in (PHOTO_HISTORY_ROUTE, PHOTO_IMAGE_ROUTE):
        return photo_response(event)
    if event["routeKey"] in (TEST_MODE_ROUTE, START_TEST_ROUTE, TEST_REQUEST_ROUTE):
        return test_response(event)
    return response(404, "Page not found.")
