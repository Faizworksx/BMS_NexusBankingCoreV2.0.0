import os
import sys
from pathlib import Path

# Ensure admin_panel package path is importable
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

try:
    from mysql_storage import get_storage, mysql_enabled
except Exception as e:
    print('Import error:', e)
    sys.exit(2)

if not mysql_enabled():
    print('MySQL storage not enabled')
    sys.exit(1)

db = get_storage()
if db is None:
    print('Storage object unavailable')
    sys.exit(1)

settings = db.load_settings() or {}
marker = 'HOT_RELOAD_TEST_MARKER_20260717_01'
settings['splash_text'] = marker
try:
    db.save_settings(settings)
    print('Updated splash_text to:', marker)
except Exception as e:
    print('Failed to save settings:', e)
    sys.exit(1)

sys.exit(0)
