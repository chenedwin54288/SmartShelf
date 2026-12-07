import base64
import binascii
import hmac
import json
import os
from pathlib import Path

from inventory import CURRENT, ROW_IDS, aws_client, decode, encode

PAGE = (Path(__file__).parent / "dashboard.html").read_text(encoding="utf-8")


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
    return response(404, "Page not found.")
