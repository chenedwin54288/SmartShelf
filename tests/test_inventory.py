import os
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "cloud" / "src"))
import inventory


class TransactionCanceled(Exception):
    pass


class FakeDynamoDB:
    exceptions = SimpleNamespace(TransactionCanceledException=TransactionCanceled)

    def __init__(self):
        self.items = {}

    def get_item(self, *, Key, **kwargs):
        key = inventory.decode(Key)
        item = self.items.get((key["row_id"], key["record"]))
        return {"Item": item} if item else {}

    def transact_write_items(self, *, TransactItems):
        current, history = (operation["Put"]["Item"] for operation in TransactItems)
        row = current["row_id"]["S"]
        revision = int(current["revision"]["N"])
        previous = self.items.get((row, "current"))
        event_key = (row, history["record"]["S"])
        if (previous and int(previous["revision"]["N"]) >= revision) or event_key in self.items:
            raise TransactionCanceled()
        self.items[(row, "current")] = current
        self.items[event_key] = history


def payload(row, revision, product="Apple", count=2, alert="none"):
    return dict(source_row=row, row_id=row, schema_version=1, revision=revision,
                product=product, count=count, alert=alert)


class InventoryTests(unittest.TestCase):
    def test_reset_duplicate_and_row_isolation(self):
        db = FakeDynamoDB()
        broker = Mock()
        messages = [
            payload("row-1", 1),
            payload("row-1", 3, None, 0),
            payload("row-1", 2, count=1),
            payload("row-1", 3, None, 0),
            payload("row-2", 1, "Orange"),
        ]
        with patch.object(inventory, "aws_client", side_effect=[db, broker] * len(messages)):
            with patch.dict(os.environ, {"INVENTORY_TABLE": "fixture"}):
                for message in messages:
                    inventory.ingest(message, None)
        self.assertIsNone(inventory.decode(db.items[("row-1", "current")])["product"])
        self.assertNotIn(("row-1", "event#0000000002"), db.items)
        self.assertEqual(inventory.decode(db.items[("row-2", "current")])["product"], "Orange")
        self.assertEqual(len(db.items), 5)
        self.assertEqual(
            [call.kwargs["payload"] for call in broker.publish.call_args_list],
            [b"1", b"3", b"2", b"3", b"1"],
        )

    def test_rejects_wrong_topic_or_invalid_snapshot(self):
        event = payload("row-1", 1)
        for field, value in [("source_row", "row-2"), ("count", 3),
                             ("revision", 0), ("product", None)]:
            self.assertIsNone(inventory.snapshot_from_event(dict(event, **{field: value})))

    def test_notifies_only_when_entering_a_condition(self):
        full = payload("row-1", 1)
        low = payload("row-1", 2, count=1)
        misplaced = payload("row-1", 3, count=1, alert="misplaced")
        empty = payload("row-1", 4, None, 0)
        self.assertEqual(inventory.notification_reasons(full, low), ["Confirmed stock is low"])
        self.assertEqual(inventory.notification_reasons(low, misplaced), ["Wrong product detected"])
        self.assertEqual(inventory.notification_reasons(misplaced, misplaced), [])
        self.assertEqual(inventory.notification_reasons(misplaced, empty), [])
