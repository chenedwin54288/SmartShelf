import json
import os
from time import time
from uuid import uuid4

from inventory import PRODUCT, ROW_IDS, aws_client, decode, encode
from photos import CAPTURE_ID, ERRORS, RETENTION_SECONDS, test_photo_partition, unpack_photo, valid_capture_time

ONLINE_SECONDS = 75
REQUEST_SECONDS = 30
BOX_LIMIT = 16
STATE = "state"


def valid_id(value):
    return isinstance(value, str) and CAPTURE_ID.fullmatch(value) is not None


def key(row_id, record):
    return encode({"row_id": row_id, "record": record})


def request_record(request_id):
    return f"request#{request_id}"


def read_record(db, table, row_id, record):
    return decode(db.get_item(TableName=table, Key=key(row_id, record), ConsistentRead=True).get("Item", {}))


def describe_mode(state, now):
    seen = state.get("reported_at", 0) // 1000
    online = seen > now - ONLINE_SECONDS
    return {"online": online, "mode": state.get("mode") if online else None,
            "camera_ready": online and state.get("camera_ready") == 1,
            "busy": online and state.get("active_boot") == state.get("boot_id")
            and state.get("active_deadline", 0) > now,
            "last_seen": seen or None}


def store_mode(db, table, event):
    row_id = event.get("source_row")
    boot_id = event.get("boot_id")
    mode = event.get("mode")
    camera_ready = event.get("camera_ready")
    reported_at = event.get("reported_at")
    if (row_id not in ROW_IDS or type(event.get("schema_version")) is not int or event["schema_version"] != 1
            or not valid_id(boot_id) or mode not in ("running", "test") or type(camera_ready) is not bool
            or type(reported_at) is not int or reported_at <= 0):
        return
    try:
        db.update_item(
            TableName=table, Key=key(row_id, STATE),
            UpdateExpression="SET boot_id=:boot, #mode=:mode, camera_ready=:ready, reported_at=:reported",
            ConditionExpression="attribute_not_exists(reported_at) OR reported_at < :reported",
            ExpressionAttributeNames={"#mode": "mode"},
            ExpressionAttributeValues=encode({":boot": boot_id, ":mode": mode, ":ready": int(camera_ready),
                                             ":reported": reported_at}),
        )
    except db.exceptions.ConditionalCheckFailedException:
        return


def condition_failed(error):
    return any(reason.get("Code") == "ConditionalCheckFailed"
               for reason in error.response.get("CancellationReasons", []))


def start_request(db, table, row_id, now):
    state = read_record(db, table, row_id, STATE)
    mode = describe_mode(state, now)
    if mode["mode"] != "test" or not mode["camera_ready"]:
        return None, "unavailable"
    if mode["busy"]:
        return None, "busy"

    request_id = uuid4().hex
    previous = state.get("request_sequence", 0)
    sequence = previous + 1
    deadline = now + REQUEST_SECONDS
    job = dict(row_id=row_id, record=request_record(request_id), request_id=request_id, status="pending",
               boot_id=state["boot_id"], deadline=deadline, expires_at=now + RETENTION_SECONDS)
    try:
        db.transact_write_items(TransactItems=[
            {"Update": {
                "TableName": table, "Key": key(row_id, STATE),
                "UpdateExpression": "SET request_sequence=:sequence, active_request=:id, "
                                    "active_deadline=:deadline, active_boot=:boot",
                "ConditionExpression": "boot_id=:boot AND #mode=:test AND camera_ready=:ready "
                                       "AND reported_at > :fresh "
                                       "AND (attribute_not_exists(request_sequence) OR request_sequence=:previous) "
                                       "AND (attribute_not_exists(active_deadline) OR active_deadline <= :now "
                                       "OR active_boot <> :boot)",
                "ExpressionAttributeNames": {"#mode": "mode"},
                "ExpressionAttributeValues": encode({":sequence": sequence, ":id": request_id,
                    ":deadline": deadline, ":boot": state["boot_id"], ":test": "test", ":ready": 1,
                    ":fresh": (now - ONLINE_SECONDS) * 1000, ":previous": previous, ":now": now}),
            }},
            {"Put": {"TableName": table, "Item": encode(job),
                     "ConditionExpression": "attribute_not_exists(#record)",
                     "ExpressionAttributeNames": {"#record": "record"}}},
        ])
    except db.exceptions.TransactionCanceledException as error:
        if not condition_failed(error):
            raise
        return None, "busy"
    return {"schema_version": 1, "request_id": request_id, "boot_id": state["boot_id"],
            "sequence": sequence, "deadline": deadline}, None


def get_request(db, table, row_id, request_id, now):
    job = read_record(db, table, row_id, request_record(request_id))
    if not job or job["expires_at"] <= now:
        return None
    status = job["status"]
    if status == "pending":
        state = read_record(db, table, row_id, STATE)
        if state.get("boot_id") != job["boot_id"]:
            status = "cancelled"
        elif job["deadline"] <= now:
            status = "timed_out"
    return {"request_id": request_id, "status": status, "deadline": job["deadline"],
            "photo_key": job.get("photo_key"), "error": job.get("error")}


def finish_request(db, table, row_id, request_id, boot_id, now, *, error=None, photo=None, photo_table=None):
    status = "failed" if error else "succeeded"
    photo_key = photo["photo_key"]["S"] if photo else None
    items = [
        {"Update": {
            "TableName": table, "Key": key(row_id, STATE),
            "UpdateExpression": "REMOVE active_request, active_deadline, active_boot",
            "ConditionExpression": "boot_id=:boot AND active_request=:id AND #mode=:test",
            "ExpressionAttributeNames": {"#mode": "mode"},
            "ExpressionAttributeValues": encode({":boot": boot_id, ":id": request_id, ":test": "test"}),
        }},
        {"Update": {
            "TableName": table, "Key": key(row_id, request_record(request_id)),
            "UpdateExpression": "SET #status=:status, photo_key=:photo, #error=:error",
            "ConditionExpression": "boot_id=:boot AND #status=:pending AND deadline > :now",
            "ExpressionAttributeNames": {"#status": "status", "#error": "error"},
            "ExpressionAttributeValues": encode({":status": status, ":photo": photo_key, ":error": error,
                                                ":boot": boot_id, ":pending": "pending", ":now": now}),
        }},
    ]
    if photo:
        items.append({"Put": {"TableName": photo_table, "Item": photo,
                              "ConditionExpression": "attribute_not_exists(photo_key)"}})
    try:
        db.transact_write_items(TransactItems=items)
    except db.exceptions.TransactionCanceledException as exc:
        if not condition_failed(exc):
            raise


def overlay_from_metadata(metadata):
    size_fields = ("image_width", "image_height", "model_width", "model_height")
    if any(type(metadata.get(field)) is not int or not 1 <= metadata[field] <= 1024 for field in size_fields):
        return None
    inference_ms = metadata.get("inference_ms")
    truncated = metadata.get("detections_truncated")
    detections = metadata.get("detections")
    if (type(inference_ms) is not int or not 0 <= inference_ms <= 30000 or type(truncated) is not bool
            or not isinstance(detections, list) or len(detections) > BOX_LIMIT):
        return None

    boxes = []
    for box in detections:
        if not isinstance(box, dict):
            return None
        label, confidence = box.get("label"), box.get("confidence")
        coords = ("x", "y", "width", "height")
        if (not isinstance(label, str) or not PRODUCT.fullmatch(label)
                or type(confidence) not in (int, float) or not 0 <= confidence <= 1
                or any(type(box.get(field)) is not int for field in coords)):
            return None
        x, y, width, height = (box[field] for field in coords)
        if (min(x, y) < 0 or min(width, height) < 1 or x + width > metadata["model_width"]
                or y + height > metadata["model_height"]):
            return None
        boxes.append(dict(label=label, confidence=confidence, x=x, y=y, width=width, height=height))
    return dict({field: metadata[field] for field in size_fields}, detections=boxes,
                detections_truncated=truncated, inference_ms=inference_ms)


def ingest_result(db, table, photo_table, event, now):
    row_id = event.get("source_row")
    packed = unpack_photo(event.get("payload"))
    if row_id not in ROW_IDS or packed is None:
        return
    metadata, jpeg = packed
    request_id = metadata.get("request_id")
    boot_id = metadata.get("boot_id")
    captured_at = metadata.get("captured_at")
    error = metadata.get("error")
    overlay = overlay_from_metadata(metadata)
    if (not valid_id(request_id) or not valid_id(boot_id) or not valid_capture_time(captured_at, now)
            or (error is not None and error not in ERRORS) or (not jpeg and not error) or overlay is None):
        return

    photo = None
    if jpeg:
        photo = encode(dict(row_id=test_photo_partition(row_id), photo_key=f"{captured_at:010d}-{request_id}",
                            captured_at=captured_at, expires_at=captured_at + RETENTION_SECONDS,
                            jpeg_bytes=len(jpeg), overlay=json.dumps(overlay, separators=(",", ":"))))
        photo["jpeg"] = {"B": jpeg}
        photo["reasons"] = {"L": [{"S": "test"}]}
        if error:
            photo["error"] = {"S": error}
    finish_request(db, table, row_id, request_id, boot_id, now,
                   error=error, photo=photo, photo_table=photo_table)


def ingest(event, _context):
    db = aws_client("dynamodb")
    table = os.environ["DETECTION_TABLE"]
    if event.get("event_type") == "mode":
        store_mode(db, table, event)
    elif event.get("event_type") == "result":
        ingest_result(db, table, os.environ["PHOTO_TABLE"], event, int(time()))
