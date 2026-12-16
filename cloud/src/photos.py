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


def test_photo_partition(row_id):
    return f"test#{row_id}"


def unpack_photo(payload):
    if not isinstance(payload, str) or len(payload) > MAX_ENCODED_BYTES:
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
    if metadata["schema_version"] != 1 or type(metadata.get("jpeg_bytes")) is not int:
        return None
    if metadata["jpeg_bytes"] != len(jpeg):
        return None
    if jpeg and not (jpeg.startswith(b"\xff\xd8") and jpeg.endswith(b"\xff\xd9")):
        return None
    return metadata, jpeg


def valid_capture_time(captured_at, now):
    return (type(captured_at) is int and 0 < captured_at <= 0xFFFFFFFF
            and now - RETENTION_SECONDS < captured_at <= now + MAX_CLOCK_LEAD_SECONDS)


def parse_capture(event, now):
    if not isinstance(event, dict):
        return None
    row_id = event.get("source_row")
    parsed = unpack_photo(event.get("payload"))
    if row_id not in ROW_IDS or parsed is None:
        return None
    metadata, jpeg = parsed
    capture_id = metadata.get("capture_id")
    captured_at = metadata.get("captured_at")
    revision = metadata.get("revision")
    reasons = metadata.get("reasons")
    alert = metadata.get("alert")
    error = metadata.get("error")
    if (
        not isinstance(capture_id, str) or not CAPTURE_ID.fullmatch(capture_id)
        or ("ack_channel" in metadata and metadata["ack_channel"] != "shared")
        or not valid_capture_time(captured_at, now)
        or type(revision) is not int or not 0 <= revision <= 0xFFFFFFFF
        or not isinstance(reasons, list) or not 1 <= len(reasons) <= len(REASONS)
        or any(reason not in REASONS for reason in reasons) or len(set(reasons)) != len(reasons)
        or alert not in ALERTS or (error is not None and error not in ERRORS)
        or (not jpeg and error is None)
    ):
        return None
    photo = {
        "row_id": row_id,
        "photo_key": f"{captured_at:010d}-{capture_id}",
        "captured_at": captured_at,
        "expires_at": captured_at + RETENTION_SECONDS,
        "revision": revision,
        "alert": alert,
        "jpeg_bytes": len(jpeg),
    }
    item = encode(photo)
    item["reasons"] = {"L": [{"S": reason} for reason in reasons]}
    if error is not None:
        item["error"] = {"S": error}
    if jpeg:
        item["jpeg"] = {"B": jpeg}
    # The reply route is a transport choice. It must not change the stored capture.
    if metadata.get("ack_channel") == "shared":
        return item, f"smartshelf/{row_id}/ack", b"photo:" + capture_id.encode("ascii")
    return item, f"smartshelf/{row_id}/photo-ack", capture_id.encode("ascii")


def photo_from_event(event, now):
    capture = parse_capture(event, now)
    return capture[0] if capture else None


def ingest(event, _context):
    capture = parse_capture(event, int(time()))
    if capture is None:
        print("Rejected invalid SmartShelf photo")
        return

    item, topic, payload = capture
    db = aws_client("dynamodb")
    try:
        db.put_item(
            TableName=os.environ["PHOTO_TABLE"],
            Item=item,
            ConditionExpression="attribute_not_exists(photo_key)",
            ReturnValuesOnConditionCheckFailure="ALL_OLD",
        )
    except db.exceptions.ConditionalCheckFailedException as error:
        # An earlier write may have succeeded even if its ACK was lost.
        if error.response.get("Item") != item:
            print("Rejected conflicting SmartShelf photo")
            return

    aws_client("iot-data").publish(topic=topic, qos=1, payload=payload)


def expired_key(now):
    return f"{now - RETENTION_SECONDS:010d}-" + "f" * 32


def history_projection(detection):
    fields = (*HISTORY_FIELDS, "overlay") if detection else HISTORY_FIELDS
    return {
        "ProjectionExpression": ", ".join(f"#{field}" for field in fields),
        "ExpressionAttributeNames": {f"#{field}": field for field in fields},
    }


def history_entry(item, detection):
    entry = decode({key: value for key, value in item.items() if key != "reasons"})
    entry["reasons"] = [reason["S"] for reason in item["reasons"]["L"]]
    entry["has_image"] = entry.pop("jpeg_bytes") > 0
    if detection:
        entry["overlay"] = json.loads(entry["overlay"])
    return entry


def list_photos(db, table, row_id, now, cursor=None, *, detection=False):
    cutoff = expired_key(now)
    if cursor is not None and cursor <= cutoff:
        return [], None

    partition = test_photo_partition(row_id) if detection else row_id
    query = {
        "TableName": table,
        "KeyConditionExpression": "row_id = :row AND photo_key > :cutoff",
        "ExpressionAttributeValues": encode({":row": partition, ":cutoff": cutoff}),
        **history_projection(detection),
        "ScanIndexForward": False,
        "ConsistentRead": True,
        "Limit": HISTORY_PAGE_SIZE,
    }
    if cursor is not None:
        query["ExclusiveStartKey"] = encode({"row_id": partition, "photo_key": cursor})
    page = db.query(**query)

    entries = [history_entry(item, detection) for item in page["Items"] if int(item["expires_at"]["N"]) > now]
    last_key = page.get("LastEvaluatedKey")
    return entries, last_key["photo_key"]["S"] if last_key else None


def get_test_photo(db, table, row_id, photo_key, now):
    if photo_key <= expired_key(now):
        return None
    item = db.get_item(TableName=table, Key=encode({"row_id": test_photo_partition(row_id), "photo_key": photo_key}),
                       ConsistentRead=True, **history_projection(True)).get("Item")
    return history_entry(item, True) if item and int(item["expires_at"]["N"]) > now else None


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
    for row_id in (*ROW_IDS, *(test_photo_partition(row_id) for row_id in ROW_IDS)):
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
