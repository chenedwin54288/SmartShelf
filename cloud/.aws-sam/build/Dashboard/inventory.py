import os
import re
from datetime import datetime, timezone
from functools import lru_cache

ROW_IDS = ("row-1", "row-2", "row-3")
ALERTS = ("none", "misplaced", "review_required")
PRODUCT = re.compile(r"[A-Za-z0-9 _.\-]{1,31}")
CURRENT = "current"


@lru_cache
def aws_client(service):
    import boto3

    if service == "iot-data":
        return boto3.client(service, endpoint_url="https://" + os.environ["IOT_ENDPOINT"])
    return boto3.client(service)


def encode(record):
    return {
        key: {"NULL": True} if value is None else
        {"N": str(value)} if type(value) is int else {"S": value}
        for key, value in record.items()
    }


def decode(record):
    return {
        key: None if "NULL" in value else int(value["N"]) if "N" in value else value["S"]
        for key, value in record.items()
    }


def snapshot_from_event(event):
    row_id = event.get("row_id")
    revision = event.get("revision")
    count = event.get("count")
    product = event.get("product")
    alert = event.get("alert")
    if (
        row_id not in ROW_IDS or event.get("source_row") != row_id
        or event.get("schema_version") != 1
        or type(revision) is not int or not 1 <= revision <= 0xFFFFFFFF
        or type(count) is not int or not 0 <= count <= 2
        or alert not in ALERTS
        or (product is None and (count != 0 or alert != "none"))
        or (product is not None and (not isinstance(product, str) or not PRODUCT.fullmatch(product)))
    ):
        return None
    return {
        "schema_version": 1, "row_id": row_id, "revision": revision,
        "product": product, "count": count, "alert": alert,
    }


def store_snapshot(db, table, snapshot):
    current = dict(snapshot, record=CURRENT, updated_at=datetime.now(timezone.utc).isoformat())
    history = dict(current, record=f"event#{snapshot['revision']:010d}")
    try:
        db.transact_write_items(TransactItems=[
            {"Put": {
                "TableName": table, "Item": encode(current),
                "ConditionExpression": "attribute_not_exists(revision) OR revision < :incoming",
                "ExpressionAttributeValues": {":incoming": {"N": str(snapshot["revision"])}},
            }},
            {"Put": {
                "TableName": table, "Item": encode(history),
                "ConditionExpression": "attribute_not_exists(#record)",
                "ExpressionAttributeNames": {"#record": "record"},
            }},
        ])
        return True
    except db.exceptions.TransactionCanceledException:
        stored = db.get_item(
            TableName=table,
            Key=encode({"row_id": snapshot["row_id"], "record": CURRENT}),
            ConsistentRead=True,
        ).get("Item")
        if stored and decode(stored)["revision"] >= snapshot["revision"]:
            return False
        raise


def ingest(event, _context):
    snapshot = snapshot_from_event(event)
    if snapshot is None:
        print("Rejected invalid SmartShelf snapshot")
        return
    store_snapshot(aws_client("dynamodb"), os.environ["INVENTORY_TABLE"], snapshot)
    aws_client("iot-data").publish(
        topic=f"smartshelf/{snapshot['row_id']}/ack", qos=1,
        payload=str(snapshot["revision"]).encode("ascii"),
    )


def notification_reasons(old, new):
    old = old or {}
    reasons = []
    if new["alert"] == "misplaced" and old.get("alert") != "misplaced":
        reasons.append("Wrong product detected")
    was_low = old.get("product") is not None and old["count"] <= 1
    if new["product"] is not None and new["count"] <= 1 and (
        not was_low or old.get("product") != new["product"]
    ):
        reasons.append("Confirmed stock is low")
    return reasons


def notify(event, _context):
    for record in event["Records"]:
        stream = record["dynamodb"]
        if "NewImage" not in stream or stream["Keys"]["record"]["S"] != CURRENT:
            continue
        new = decode(stream["NewImage"])
        reasons = notification_reasons(decode(stream.get("OldImage", {})), new)
        if reasons:
            aws_client("sns").publish(
                TopicArn=os.environ["ALERTS_TOPIC"],
                Subject=f"SmartShelf {new['row_id']}",
                Message="\n".join([
                    *reasons,
                    f"Product: {new['product']}",
                    f"Confirmed stock: {new['count']}/2",
                    f"Revision: {new['revision']}",
                ]),
            )
