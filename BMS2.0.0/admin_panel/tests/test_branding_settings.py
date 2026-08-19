import os
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
os.environ.setdefault('BMS_STORAGE', 'mysql')

import app as admin_app


class BrandingSettingsTests(unittest.TestCase):
    def test_default_branding_keys_are_present(self):
        settings = admin_app.default_settings()
        for key in ['app_name', 'app_version', 'app_build', 'app_credit', 'app_edition']:
            self.assertIn(key, settings)
            self.assertTrue(settings[key])

    def test_extended_branding_keys_are_present(self):
        settings = admin_app.default_settings()
        for key in ['app_short_name', 'bank_name', 'build_date', 'footer_text', 'splash_text', 'about_info', 'login_title', 'copyright_info']:
            self.assertIn(key, settings)
            self.assertTrue(settings[key])

    def test_credit_line_controls_are_present(self):
        settings = admin_app.default_settings()
        self.assertIn('credit_line_enabled', settings)
        self.assertIn('credit_line_text', settings)
        self.assertTrue(settings['credit_line_enabled'] in ('true', 'false'))
        self.assertTrue(settings['credit_line_text'])

    def test_context_injects_branding_settings(self):
        with patch.object(admin_app, 'read_settings', return_value={'app_name': 'Demo Bank', 'app_version': '9.9.9'}), \
             patch.object(admin_app, 'get_current_admin_user', return_value=None):
            context = admin_app.inject_admin_user()

        self.assertEqual(context['app_settings']['app_name'], 'Demo Bank')
        self.assertEqual(context['app_settings']['app_version'], '9.9.9')


if __name__ == '__main__':
    unittest.main()
