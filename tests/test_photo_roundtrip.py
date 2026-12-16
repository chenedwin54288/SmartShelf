"""Exercise the C++ photo wire format and Python ingest handler without AWS or a board."""
import base64
from contextlib import ExitStack
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "cloud" / "src"))
import photos

CXX = os.environ.get("CXX", "c++")
CAPTURE_ID = b"0123456789abcdef0123456789abcdef"


class Duplicate(Exception):
    def __init__(self, item):
        self.response = {"Item": item}


def read_event(stream):
    header = stream.readline()
    if not header:
        raise AssertionError("C++ sender stopped retrying before receiving a matching ACK")
    jpeg = stream.read(json.loads(header)["jpeg_bytes"])
    return {"source_row": "row-2", "payload": base64.b64encode(header + jpeg).decode()}


@unittest.skipUnless(shutil.which(CXX), "needs a host C++17 compiler")
class PhotoRoundtripTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.wire = Path(tmp.name) / "photo_wire"
        subprocess.run([CXX, "-std=c++17", "tests/photo_wire.cpp", "SmartShelfRow/RowPhoto.cpp",
                        "SmartShelfRow/RowController.cpp", "-o", cls.wire], cwd=ROOT, check=True)

    def test_wrong_product_retries_same_capture_after_lost_ack(self):
        for channel, suffix, payload in (("dedicated", "photo-ack", CAPTURE_ID),
                                         ("shared", "ack", b"photo:" + CAPTURE_ID)):
            with self.subTest(channel=channel):
                self.roundtrip(channel, suffix, payload)

    def roundtrip(self, channel, suffix, payload):
        db, broker = Mock(), Mock()
        db.exceptions = SimpleNamespace(ConditionalCheckFailedException=Duplicate)
        clients = {"dynamodb": db, "iot-data": broker}
        # Clock sync at two seconds, five lost ACKs, then a long disconnection.
        attempts = (2, 5, 8, 11, 14, 182)
        broker.publish.side_effect = [TimeoutError("lost ACK") for _ in attempts[:-1]] + [{}]
        with ExitStack() as stack:
            stack.enter_context(patch.dict(os.environ, PHOTO_TABLE="fixture"))
            stack.enter_context(patch.object(photos, "aws_client", side_effect=clients.__getitem__))
            times = [1765500000 + seconds for seconds in attempts]
            stack.enter_context(patch.object(photos, "time", side_effect=times))
            device = stack.enter_context(subprocess.Popen(
                [self.wire, channel, *map(str, attempts)], stdin=subprocess.PIPE, stdout=subprocess.PIPE))
            event = read_event(device.stdout)
            with self.assertRaises(TimeoutError):
                photos.ingest(event, None)
            item = db.put_item.call_args.kwargs["Item"]
            db.put_item.side_effect = Duplicate(item)
            for _ in attempts[1:-1]:
                retry = read_event(device.stdout)
                self.assertEqual(event, retry)
                with self.assertRaises(TimeoutError):
                    photos.ingest(retry, None)
            retry = read_event(device.stdout)
            self.assertEqual(event, retry)
            photos.ingest(retry, None)
            device.communicate(input=broker.publish.call_args.kwargs["payload"], timeout=5)
            self.assertEqual(device.returncode, 0, "C++ sender rejected the Lambda acknowledgement")

        self.assertEqual(item["photo_key"], {"S": "1765500000-" + CAPTURE_ID.decode()})
        self.assertEqual(item["alert"], {"S": "misplaced"})
        self.assertEqual(item["reasons"], {"L": [{"S": "misplaced"}]})
        self.assertEqual(item["revision"], {"N": "42"})
        self.assertEqual(item["jpeg"], {"B": b"\xff\xd8\x00\x0a\xff\xd9"})
        ack = call(topic="smartshelf/row-2/" + suffix, qos=1, payload=payload)
        self.assertEqual(db.put_item.call_count, len(attempts))
        self.assertEqual(broker.publish.call_args_list, [ack] * len(attempts))
