import os
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
os.environ.setdefault('BMS_STORAGE', 'mysql')

import app as admin_app


class LoginSecurityTests(unittest.TestCase):
    def setUp(self):
        self.client = admin_app.app.test_client()
        self.client.testing = True

    def test_failed_login_increments_failed_attempts(self):
        user = {
            'username': 'demo',
            'passwordHash': 'not-used',
            'status': 'Active',
            'displayName': 'Demo User',
            'failedAttempts': '0',
            'locked': '0',
            'passwordHistory': '',
            'role': '1',
            'cnic': '1234567890',
            'passwordSalt': ''
        }

        saved_users = []

        def fake_save_users(users):
            saved_users.append(users)

        with patch.object(admin_app, 'get_users', return_value=[user]), \
             patch.object(admin_app, 'save_users', side_effect=fake_save_users):
            response = self.client.post('/login', data={'username': 'demo', 'password': 'wrong-pass'})

        self.assertEqual(response.status_code, 200)
        self.assertTrue(saved_users)
        self.assertEqual(saved_users[0][0]['failedAttempts'], '1')


if __name__ == '__main__':
    unittest.main()
