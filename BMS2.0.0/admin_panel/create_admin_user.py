import os
import secrets

try:
    from .mysql_storage import get_storage, mysql_enabled
    from .security_utils import hash_password, validate_password
except ImportError:  # pragma: no cover - direct script execution
    from mysql_storage import get_storage, mysql_enabled
    from security_utils import hash_password, validate_password


APP_SECRET = os.getenv('BMS_APP_SECRET') or 'NEXUS_CORE_LOCAL_SECRET_2026'
ADMIN_CNIC = os.getenv('BMS_INITIAL_ADMIN_CNIC', '1234512345671')
IS_PRODUCTION = (os.getenv('APP_ENV') or os.getenv('FLASK_ENV') or '').lower() == 'production'

if IS_PRODUCTION and APP_SECRET == 'NEXUS_CORE_LOCAL_SECRET_2026':
    raise SystemExit('BMS_APP_SECRET must be set before creating a production admin user.')


def salted_password_hash(username, cnic, salt, password):
    return hash_password(f'{username.lower()}:{cnic}:{salt}:{APP_SECRET}:{password}')


password = os.getenv('BMS_INITIAL_ADMIN_PASSWORD')
if not password:
    raise SystemExit('Set BMS_INITIAL_ADMIN_PASSWORD to a strong initial password before running this script.')
ok, reason = validate_password(password)
if not ok:
    raise SystemExit(reason)
if password.lower() in {'admin1234', 'password', 'password123', 'admin', 'changeme'}:
    raise SystemExit('Refusing common/default admin password. Set a unique production password.')

salt = secrets.token_hex(16)
initial_username = os.getenv('BMS_INITIAL_ADMIN_USERNAME', 'admin')
initial_username = str(initial_username).strip().lower()
admin_user = {
    'username': initial_username,
    'passwordHash': salted_password_hash(os.getenv('BMS_INITIAL_ADMIN_USERNAME', 'admin'), ADMIN_CNIC, salt, password),
    'passwordSalt': salt,
    'department': '1',
    'role': '1',
    'displayName': os.getenv('BMS_INITIAL_ADMIN_NAME', 'System Administrator'),
    'employeeId': os.getenv('BMS_INITIAL_ADMIN_EMPLOYEE_ID', 'ADM001'),
    'designation': 'System Admin',
    'dob': os.getenv('BMS_INITIAL_ADMIN_DOB', '1990-01-01'),
    'cnic': ADMIN_CNIC,
    'branchCode': os.getenv('BMS_INITIAL_ADMIN_BRANCH', '001'),
    'phone': os.getenv('BMS_INITIAL_ADMIN_PHONE', ''),
    'email': os.getenv('BMS_INITIAL_ADMIN_EMAIL', 'admin@nexus.local'),
    'status': 'Active',
    'lastLogin': '',
    'failedAttempts': '0',
    'locked': '0',
    'passwordHistory': '',
    'employeePinHash': '',
}
admin_user['passwordHistory'] = admin_user['passwordHash']

if mysql_enabled():
    get_storage().save_users([admin_user])
    print('Admin user created/updated in MySQL.')
else:
    raise SystemExit('MySQL storage is required. Set BMS_STORAGE=mysql and configure DB access.')
