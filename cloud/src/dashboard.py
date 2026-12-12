import base64
import binascii
import hmac
import json
import os
from pathlib import Path
from time import time

from inventory import CURRENT, ROW_IDS, aws_client, decode, encode
from photos import get_image, list_photos, valid_photo_key

PAGE = (Path(__file__).parent / "dashboard.html").read_text(encoding="utf-8")
PHOTO_HISTORY_ROUTE = "GET /rows/{row_id}/photos"
PHOTO_IMAGE_ROUTE = "GET /rows/{row_id}/photos/{photo_key}/image"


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


def photo_response(event):
    params = event.get("pathParameters") or {}
    row_id = params.get("row_id")
    if row_id not in ROW_IDS:
        return response(404, "Row not found.")

    now = int(time())
    if event["routeKey"] == PHOTO_HISTORY_ROUTE:
        cursor = (event.get("queryStringParameters") or {}).get("cursor")
        if cursor is not None and not valid_photo_key(cursor):
            return response(400, "Invalid photo history cursor.")
        entries, next_cursor = list_photos(aws_client("dynamodb"), os.environ["PHOTO_TABLE"],
                                          row_id, now, cursor)
        body = {"photos": entries, "next_cursor": next_cursor, "server_time": now}
        return response(200, json.dumps(body), "application/json")

    photo_key = params.get("photo_key")
    if valid_photo_key(photo_key):
        jpeg = get_image(aws_client("dynamodb"), os.environ["PHOTO_TABLE"], row_id, photo_key, now)
        if jpeg is not None:
            result = response(200, base64.b64encode(jpeg).decode("ascii"), "image/jpeg")
            result["isBase64Encoded"] = True
            return result
    return response(404, "Photo not found.")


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
    return response(404, "Page not found.")
