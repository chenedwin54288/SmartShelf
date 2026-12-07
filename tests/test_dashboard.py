import base64
import json
import os
import unittest
from unittest.mock import patch

from test_inventory import FakeDynamoDB, inventory, payload

import dashboard


class DashboardTests(unittest.TestCase):
    def test_page_and_api_require_authentication(self):
        for route in ("GET /", "GET /rows"):
            result = dashboard.handler({"routeKey": route}, None)
            self.assertEqual(result["statusCode"], 401)
            self.assertIn("Basic", result["headers"]["WWW-Authenticate"])

    def test_reads_three_independent_rows_and_serves_dashboard(self):
        db = FakeDynamoDB()
        for message in [payload("row-1", 1), payload("row-3", 1, "Orange", 1, "misplaced")]:
            inventory.store_snapshot(db, "fixture", inventory.snapshot_from_event(message))
        password = "fixture-password"
        credentials = base64.b64encode(f"viewer:{password}".encode()).decode()
        headers = {"authorization": "Basic " + credentials}
        with patch.dict(os.environ, {"DASHBOARD_PASSWORD": password, "INVENTORY_TABLE": "fixture"}):
            with patch.object(dashboard, "aws_client", return_value=db):
                result = dashboard.handler({"routeKey": "GET /rows", "headers": headers}, None)
                page = dashboard.handler({"routeKey": "GET /", "headers": headers}, None)
        self.assertEqual(result["statusCode"], 200)
        rows = json.loads(result["body"])["rows"]
        self.assertEqual([row["count"] for row in rows], [2, 0, 1])
        self.assertEqual(rows[2]["alert"], "misplaced")
        self.assertIsNone(rows[1]["updated_at"])
        self.assertTrue(rows[0]["updated_at"])
        self.assertIn("SmartShelf inventory", page["body"])
