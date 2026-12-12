import base64
import json
import os
import re
from time import sleep, time

from inventory import ALERTS, ROW_IDS, aws_client, decode, encode

RETENTION_SECONDS = 24 * 60 * 60
MAX_CLOCK_LEAD_SECONDS = 60
MAX_JPEG_BYTES = 56 * 1024
MAX_METADATA_BYTES = 4 * 1024
MAX_ENCODED_BYTES = 4 * ((MAX_JPEG_BYTES + MAX_METADATA_BYTES + 3) // 3)
HISTORY_PAGE_SIZE = 20
DELETE_BATCH_SIZE = 25
DELETE_BATCHES_PER_ROW = 40
CAPTURE_ID = re.compile(r"[0-9a-f]{32}")
PHOTO_KEY = re.compile(r"[0-9]{10}-[0-9a-f]{32}")
REASONS = ("periodic", "misplaced", "review_required", "low_stock", "camera_error")
ERRORS = ("camera_capture", "image_decode", "inference", "frame_too_large", "image_memory",
          "camera_error")
HISTORY_FIELDS = ("photo_key", "captured_at", "expires_at", "revision", "reasons", "alert",
                  "error", "jpeg_bytes")


def valid_photo_key(value):
    return isinstance(value, str) and PHOTO_KEY.fullmatch(value) is not None


def photo_from_event(event, now):
    row_id = event.get("source_row")
    payload = event.get("payload")
    if row_id not in ROW_IDS or not isinstance(payload, str) or len(payload) > MAX_ENCODED_BYTES:
        return None

    try:
        header, separator, jpeg = base64.b64decode(payload, validate=True).partition(b"\n")
        if not separator or len(header) > MAX_METADATA_BYTES or len(jpeg) > MAX_JPEG_BYTES:
            return None
        metadata = json.loads(header)
    except (ValueError, RecursionError):
        return None

    if not isinstance(metadata, dict) or type(metadata.get("schema_version")) is not int:
        return None
    capture_id = metadata.get("capture_id")
    captured_at = metadata.get("captured_at")
    revision = metadata.get("revision")
    reasons = metadata.get("reasons")
    alert = metadata.get("alert")
    error = metadata.get("error")
    jpeg_bytes = metadata.get("jpeg_bytes")
    if (
        metadata["schema_version"] != 1
        or not isinstance(capture_id, str) or not CAPTURE_ID.fullmatch(capture_id)
        or type(captured_at) is not int or not 0 < captured_at <= 0xFFFFFFFF
        or captured_at > now + MAX_CLOCK_LEAD_SECONDS
        or now >= captured_at + RETENTION_SECONDS
        or type(revision) is not int or not 0 <= revision <= 0xFFFFFFFF
        or not isinstance(reasons, list) or not 1 <= len(reasons) <= len(REASONS)
        or any(reason not in REASONS for reason in reasons) or len(set(reasons)) != len(reasons)
        or alert not in ALERTS or (error is not None and error not in ERRORS)
        or type(jpeg_bytes) is not int or jpeg_bytes != len(jpeg)
    ):
        return None
    if jpeg:
        if not jpeg.startswith(b"\xff\xd8") or not jpeg.endswith(b"\xff\xd9"):
            return None
    elif error is None:
        return None

    photo = {
        "row_id": row_id,
        "photo_key": f"{captured_at:010d}-{capture_id}",
        "captured_at": captured_at,
        "expires_at": captured_at + RETENTION_SECONDS,
        "revision": revision,
        "alert": alert,
        "jpeg_bytes": jpeg_bytes,
    }
    item = encode(photo)
    item["reasons"] = {"L": [{"S": reason} for reason in reasons]}
    if error is not None:
        item["error"] = {"S": error}
    if jpeg:
        item["jpeg"] = {"B": jpeg}
    return item


def ingest(event, _context):
    item = photo_from_event(event, int(time()))
    if item is None:
        print("Rejected invalid SmartShelf photo")
        return

    db = aws_client("dynamodb")
    try:
        db.put_item(
            TableName=os.environ["PHOTO_TABLE"],
            Item=item,
            ConditionExpression="attribute_not_exists(photo_key)",
        )
    except db.exceptions.ConditionalCheckFailedException:
        return


def expired_key(now):
    return f"{now - RETENTION_SECONDS:010d}-" + "f" * 32


def list_photos(db, table, row_id, now, cursor=None):
    cutoff = expired_key(now)
    if cursor is not None and cursor <= cutoff:
        return [], None

    query = {
        "TableName": table,
        "KeyConditionExpression": "row_id = :row AND photo_key > :cutoff",
        "ExpressionAttributeValues": encode({":row": row_id, ":cutoff": cutoff}),
        "ProjectionExpression": ", ".join(f"#{field}" for field in HISTORY_FIELDS),
        "ExpressionAttributeNames": {f"#{field}": field for field in HISTORY_FIELDS},
        "ScanIndexForward": False,
        "ConsistentRead": True,
        "Limit": HISTORY_PAGE_SIZE,
    }
    if cursor is not None:
        query["ExclusiveStartKey"] = encode({"row_id": row_id, "photo_key": cursor})
    page = db.query(**query)

    entries = []
    for item in page["Items"]:
        entry = decode({key: value for key, value in item.items() if key != "reasons"})
        if entry["expires_at"] <= now:
            continue
        entry["reasons"] = [reason["S"] for reason in item["reasons"]["L"]]
        entry["has_image"] = entry.pop("jpeg_bytes") > 0
        entries.append(entry)
    last_key = page.get("LastEvaluatedKey")
    return entries, last_key["photo_key"]["S"] if last_key else None


def get_image(db, table, row_id, photo_key, now):
    if photo_key <= expired_key(now):
        return None
    item = db.get_item(
        TableName=table,
        Key=encode({"row_id": row_id, "photo_key": photo_key}),
        ProjectionExpression="expires_at, jpeg",
        ConsistentRead=True,
    ).get("Item")
    if not item or int(item["expires_at"]["N"]) <= now:
        return None
    return item.get("jpeg", {}).get("B")


def delete_batch(db, table, keys):
    pending = {table: [{"DeleteRequest": {"Key": key}} for key in keys]}
    for delay in (0, 0.05, 0.1, 0.2):
        if delay:
            sleep(delay)
        pending = db.batch_write_item(RequestItems=pending).get("UnprocessedItems", {})
        if not pending.get(table):
            return True
    return False


def purge(_event, _context):
    db = aws_client("dynamodb")
    table = os.environ["PHOTO_TABLE"]
    cutoff = expired_key(int(time()))
    for row_id in ROW_IDS:
        for _ in range(DELETE_BATCHES_PER_ROW):
            keys = db.query(
                TableName=table,
                KeyConditionExpression="row_id = :row AND photo_key <= :cutoff",
                ExpressionAttributeValues=encode({":row": row_id, ":cutoff": cutoff}),
                ProjectionExpression="row_id, photo_key",
                ConsistentRead=True,
                Limit=DELETE_BATCH_SIZE,
            )["Items"]
            if not keys:
                break
            if not delete_batch(db, table, keys):
                print(f"SmartShelf photo cleanup will retry pending deletions for {row_id}")
                break
