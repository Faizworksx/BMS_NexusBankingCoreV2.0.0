import os
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
os.environ.setdefault('BMS_STORAGE', 'mysql')

import app as admin_app


class HealthRouteTests(unittest.TestCase):
    def setUp(self):
        self.client = admin_app.app.test_client()
        self.client.testing = True

    def test_health_endpoint_reports_ready(self):
        response = self.client.get('/health')
        self.assertEqual(response.status_code, 200)
        payload = response.get_json()
        self.assertEqual(payload['status'], 'ready')
        self.assertTrue(payload['mysql_enabled'])


if __name__ == '__main__':
    unittest.main()
