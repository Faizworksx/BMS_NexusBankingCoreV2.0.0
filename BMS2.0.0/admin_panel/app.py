from flask import Flask, render_template, request, redirect, url_for, flash, session, Response, jsonify
from functools import wraps
import csv
import logging
import os
import secrets
import sys
from io import StringIO

try:
    from .runtime_config import get_runtime_config, validate_runtime_config
except ImportError:  # pragma: no cover - direct script execution
    from runtime_config import get_runtime_config, validate_runtime_config

BASE_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))

def load_environment_file(path):
    if not os.path.exists(path):
        return
    with open(path, 'r', encoding='utf-8') as handle:
        for raw_line in handle:
            line = raw_line.strip()
            if not line or line.startswith('#') or '=' not in line:
                continue
            key, value = line.split('=', 1)
            key = key.strip()
            value = value.strip().strip('"').strip("'")
            os.environ.setdefault(key, value)

load_environment_file(os.path.join(BASE_DIR, '.env'))

try:
    from .mysql_storage import get_storage, mysql_enabled
except ImportError:
    try:
        from mysql_storage import get_storage, mysql_enabled
    except ImportError:
        get_storage = None
        mysql_enabled = lambda: False

try:
    from .security_utils import hash_password, is_password_strong_enough, validate_password, verify_password
except ImportError:  # pragma: no cover - direct script execution
    from security_utils import hash_password, is_password_strong_enough, validate_password, verify_password

runtime_config = get_runtime_config()
IS_PRODUCTION = runtime_config['APP_ENV'] == 'production'
FLASK_SECRET_KEY = os.getenv('FLASK_SECRET_KEY') or os.getenv('SECRET_KEY')
APP_SECRET = os.getenv('BMS_APP_SECRET') or os.getenv('APP_SECRET') or os.getenv('SECRET_KEY')

app = Flask(__name__)
app.secret_key = FLASK_SECRET_KEY or 'nexus_admin_secret_2026_dev_only_change_in_production'
app.config['PERMANENT_SESSION_LIFETIME'] = int(os.getenv('SESSION_TIMEOUT', 3600))
app.config['SESSION_COOKIE_HTTPONLY'] = True
app.config['SESSION_COOKIE_SAMESITE'] = os.getenv('SESSION_COOKIE_SAMESITE', 'Lax')
secure_cookies = os.getenv('SESSION_COOKIE_SECURE')
if secure_cookies is not None and secure_cookies != '':
    app.config['SESSION_COOKIE_SECURE'] = secure_cookies.lower() in ('1', 'true', 'yes')
else:
    app.config['SESSION_COOKIE_SECURE'] = IS_PRODUCTION and os.getenv('APP_URL', '').lower().startswith('https://')
APP_SECRET = APP_SECRET or 'NEXUS_CORE_LOCAL_SECRET_2026'

config_issues = validate_runtime_config(os.environ)
if config_issues:
    if IS_PRODUCTION:
        raise RuntimeError('Runtime configuration invalid: ' + '; '.join(config_issues))
    else:
        for issue in config_issues:
            print(f'Warning: {issue}')

if not mysql_enabled():
    print('Warning: MySQL storage is not configured; admin panel will run in limited mode.')

logging.basicConfig(level=logging.INFO, format='%(asctime)s %(levelname)s %(name)s %(message)s')
logger = logging.getLogger('bms_admin')
if not logger.handlers:
    try:
        from logging.handlers import RotatingFileHandler
        log_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', 'logs'))
        os.makedirs(log_dir, exist_ok=True)
        handler = RotatingFileHandler(os.path.join(log_dir, 'bms_admin.log'), maxBytes=5 * 1024 * 1024, backupCount=5)
        handler.setFormatter(logging.Formatter('%(asctime)s %(levelname)s %(name)s %(message)s'))
        logger.addHandler(handler)
    except Exception:
        pass
    logger.setLevel(logging.INFO)
    logger.propagate = False

FIELD_NAMES = [
    'username', 'passwordHash', 'passwordSalt', 'department', 'role', 'displayName', 'employeeId', 'designation',
    'dob', 'cnic', 'branchCode', 'phone', 'email', 'status', 'lastLogin', 'failedAttempts',
    'locked', 'passwordHistory', 'employeePinHash'
]

EMPLOYEE_FIELDS = [
    'code', 'name', 'middleName', 'cnic', 'dob', 'age', 'gender', 'department',
    'designation', 'salary', 'joiningDate', 'phone', 'email', 'branch', 'status',
    'failedAttempts', 'locked', 'mobile', 'city', 'education'
]

# Add username mapping to employees so admin can link an employee to a user account
EMPLOYEE_FIELDS.append('username')

BRANCHES_FIELDS = [
    'code', 'name', 'city', 'manager', 'address', 'phone', 'email', 'openingHours', 'status',
    'targetDeposits', 'targetLoans', 'cashBalance', 'isActive', 'workingHoursStart', 'workingHoursEnd',
    'created_date'
]

# Dropdown options for forms
GENDERS = ['Male', 'Female', 'Other']
DEPARTMENTS = ['Branch Management', 'Retail Banking', 'IT', 'HR', 'Operations', 'Finance']
DESIGNATIONS_BY_DEPARTMENT = {
    'Branch Management': ['Branch Manager', 'Branch Director', 'Operations Manager', 'Teller', 'Clerk', 'Supervisor', 'Officer', 'Director', 'Chief Executive Officer'],
    'Retail Banking': ['Relationship Manager', 'Customer Service Representative', 'Cashier', 'Teller', 'Loan Officer', 'Retail Director', 'Director', 'Chief Executive Officer'],
    'IT': ['IT Manager', 'IT Support', 'Developer', 'System Analyst', 'IT Director', 'Chief Technology Officer', 'Director'],
    'HR': ['HR Manager', 'Recruiter', 'Training Coordinator', 'Payroll Specialist', 'HR Director', 'Director', 'Chief Human Resources Officer'],
    'Operations': ['Operations Manager', 'Operations Officer', 'Process Executive', 'Operations Director', 'Director', 'Chief Operating Officer'],
    'Finance': ['Finance Manager', 'Accountant', 'Credit Analyst', 'Accounts Payable Specialist', 'Finance Director', 'Director', 'Chief Financial Officer', 'Chief Executive Officer']
}
DESIGNATIONS = sorted({des for values in DESIGNATIONS_BY_DEPARTMENT.values() for des in values})
STATUSES = ['Active', 'Inactive']

BOOLEAN_SETTINGS = [
    'require_admin_login', 'enable_network_access', 'allow_remote_clients',
    'maintenance_mode', 'feature_loans', 'feature_fixed_deposits', 'credit_line_enabled'
]


def require_db():
    if not get_storage or not mysql_enabled():
        raise RuntimeError('MySQL storage is required for admin panel. Set BMS_STORAGE=mysql and configure DB access.')

    db = get_storage()
    if db is None:
        raise RuntimeError('MySQL storage is unavailable. Check that the database driver and environment variables are configured.')

    return db


def get_csrf_token():
    try:
        token = session.get('_csrf_token')
    except RuntimeError:
        token = None
    if not token:
        token = secrets.token_urlsafe(32)
        try:
            session['_csrf_token'] = token
        except RuntimeError:
            pass
    return token


def get_current_admin_user():
    try:
        username = session.get('admin_user')
    except RuntimeError:
        username = None
    return find_user(username) if username else None


def has_admin_access(user):
    if not user:
        return False
    username = user.get('username', '').lower()
    if username in ('admin', 'sysadmin'):
        return True
    return user.get('role', '') == '1'


@app.context_processor
def inject_admin_user():
    current = get_current_admin_user()
    settings = read_settings()
    return {
        'admin_user': current['username'] if current else None,
        'admin_user_info': current,
        'admin_has_access': has_admin_access(current),
        'csrf_token': get_csrf_token(),
        'app_settings': settings
    }


def escape_field(value):
    output = ''
    for ch in str(value or ''):
        if ch == '\\':
            output += '\\\\'
        elif ch == '|':
            output += '\\p'
        elif ch in ('\n', '\r'):
            output += '\\n'
        else:
            output += ch
    return output


def parse_row(row):
    fields = []
    current = ''
    escaped = False
    for ch in row:
        if escaped:
            if ch == 'p':
                current += '|'
            elif ch == 'n':
                current += '\n'
            elif ch == '\\':
                current += '\\'
            else:
                current += ch
            escaped = False
        elif ch == '\\':
            escaped = True
        elif ch == '|':
            fields.append(current)
            current = ''
        else:
            current += ch
    if escaped:
        current += '\\'
    fields.append(current)
    return fields


def row_to_dict(row, fields):
    values = parse_row(row)
    return {fields[i]: values[i] if i < len(values) else '' for i in range(len(fields))}


def dict_to_row(data, fields):
    return '|'.join([escape_field(data.get(field, '')) for field in fields])


def default_settings():
    return {
        'app_name': 'Nexus Banking System',
        'app_short_name': 'Nexus',
        'bank_name': 'Nexus Banking System',
        'app_version': '2.0.0',
        'app_build': '20260704',
        'build_date': '2026-07-12',
        'app_credit': 'Spearheaded By Eclipse Core Collective',
        'credit_line_enabled': 'true',
        'credit_line_text': 'Spearheaded By Eclipse Core Collective',
        'app_edition': 'Enterprise MySQL',
        'footer_text': 'Secure, auditable banking operations',
        'splash_text': 'Enterprise banking platform ready for secure operations',
        'about_info': 'Enterprise banking solution with MySQL persistence and admin controls',
        'login_title': 'Secure Admin Access',
        'copyright_info': '© 2026 Nexus Banking System',
        'require_admin_login': 'true',
        'enable_network_access': 'true',
        'network_port': '3306',
        'allow_remote_clients': 'true',
        'maintenance_mode': 'false',
        'feature_loans': 'true',
        'feature_fixed_deposits': 'true'
    }


def read_settings():
    db = require_db()
    settings = default_settings()
    stored = db.load_settings()
    if stored:
        settings.update(stored)
    else:
        db.save_settings(settings)
    return settings


def write_settings(settings):
    require_db().save_settings(settings)


def split_fields(value):
    return [part for part in parse_row(value) if part]


def parse_int_value(value, default=0):
    if value in (None, ''):
        return default
    if isinstance(value, bool):
        return 1 if value else 0
    try:
        return int(str(value).strip())
    except (TypeError, ValueError):
        return default


def append_password_history(user, new_hash):
    history = split_fields(user.get('passwordHistory', ''))
    clean = [new_hash]
    for item in history:
        if item != new_hash:
            clean.append(item)
        if len(clean) >= 5:
            break
    return '|'.join(clean)


def simple_password_hash(password):
    return hash_password(password)


def secure_password_hash(username, cnic, password):
    return hash_password(f'{username.lower()}:{cnic}:{APP_SECRET}:{password}')


def salted_password_hash(username, cnic, salt, password):
    return hash_password(f'{username.lower()}:{cnic}:{salt}:{APP_SECRET}:{password}')


def password_matches_user(user, password):
    if not user or not user.get('passwordHash'):
        return False
    if verify_password(user['passwordHash'], password):
        return True
    if user['passwordHash'] == simple_password_hash(password):
        return True
    if user['passwordHash'] == secure_password_hash(user['username'], user.get('cnic', ''), password):
        return True
    salt = user.get('passwordSalt', '')
    if salt and user['passwordHash'] == salted_password_hash(user['username'], user.get('cnic', ''), salt, password):
        return True
    return False


def login_required(f):
    @wraps(f)
    def wrapper(*args, **kwargs):
        if not session.get('admin_user'):
            logger.warning('unauthorized access to %s', request.path)
            return redirect(url_for('login'))
        return f(*args, **kwargs)
    return wrapper


def require_strong_password(password: str) -> bool:
    return validate_password(password)[0]


@app.route('/healthz')
def healthz():
    return jsonify({'status': 'ok', 'service': 'bms-admin'})


@app.before_request
def validate_csrf_token():
    if request.method not in ('POST', 'PUT', 'PATCH', 'DELETE'):
        return None

    if request.path in {'/login', '/logout'}:
        return None

    expected = session.get('_csrf_token')
    submitted = request.form.get('csrf_token') or request.headers.get('X-CSRF-Token')

    if not expected or not submitted or not secrets.compare_digest(expected, submitted):
        if request.path.startswith('/api/'):
            return {'success': False, 'error': 'CSRF validation failed'}, 400
        flash('Security validation failed. Please retry the action.', 'danger')
        return redirect(request.referrer or url_for('dashboard'))

    return None


def admin_access_required(f):
    @wraps(f)
    def wrapper(*args, **kwargs):
        current = get_current_admin_user()
        if not has_admin_access(current):
            flash('Access denied. You do not have permission to perform that action.', 'danger')
            return redirect(url_for('dashboard'))
        return f(*args, **kwargs)
    return wrapper


def get_users():
    return require_db().load_users()


def get_employees():
    return require_db().load_employees()


def get_all_branches():
    return require_db().load_branches()


def get_accounts(filters=None, limit=500):
    return require_db().load_accounts(filters or {}, limit)


def get_transactions(filters=None, limit=500):
    return require_db().load_transactions(filters or {}, limit)


def get_audit_logs(limit=500):
    return require_db().load_audit_logs(limit)


def get_enterprise_summary():
    return require_db().enterprise_summary()


def save_users(users):
    require_db().save_users(users)


def save_employees(employees):
    require_db().save_employees(employees)


def save_branches(branches):
    require_db().save_branches(branches)


def export_csv(rows, fields):
    output = StringIO()
    writer = csv.DictWriter(output, fieldnames=fields)
    writer.writeheader()
    for row in rows:
        writer.writerow({field: row.get(field, '') for field in fields})
    return output.getvalue()


def import_csv(file_stream, fields):
    decoded = file_stream.read().decode('utf-8', errors='ignore')
    input_io = StringIO(decoded)
    reader = csv.DictReader(input_io)
    imported = []

    for row in reader:
        entry = {field: row.get(field, '').strip() for field in fields}
        imported.append(entry)

    return imported


def csv_response(content, filename):
    return Response(
        content,
        mimetype='text/csv',
        headers={'Content-Disposition': f'attachment; filename={filename}'}
    )


def find_user(username):
    if not username:
        return None
    target = str(username).strip().lower()
    return next((u for u in get_users() if str(u.get('username','')).strip().lower() == target), None)


def find_employee(code):
    return next((e for e in get_employees() if e['code'] == code), None)


# Try to register branch/assignment API if available (provides /api/* endpoints)
try:
    from .branch_routes import branch_bp
    app.register_blueprint(branch_bp)
except Exception:
    try:
        from branch_routes import branch_bp
        app.register_blueprint(branch_bp)
    except Exception:
        # branches API not available in this lightweight admin, continue gracefully
        pass

# Optional branch helpers used by templates and assignment logic
try:
    from .branches_module import (
        get_all_branches, assign_employee_to_branch,
        get_all_employee_assignments, get_employee_assignment, remove_employee_assignment
    )
except Exception:
    try:
        from branches_module import (
            get_all_branches, assign_employee_to_branch,
            get_all_employee_assignments, get_employee_assignment, remove_employee_assignment
        )
    except Exception:
        get_all_branches = lambda: []
        assign_employee_to_branch = None
        get_all_employee_assignments = lambda: []
        get_employee_assignment = lambda eid: None
        remove_employee_assignment = lambda eid: {'success': False, 'error': 'Not available'}


@app.route('/')
def index():
    return redirect(url_for('dashboard') if session.get('admin_user') else url_for('login'))


@app.route('/health')
def health():
    settings = default_settings()
    try:
        settings.update(read_settings())
    except Exception:
        pass
    return {
        'status': 'ready',
        'mysql_enabled': bool(mysql_enabled()),
        'app_name': settings.get('app_name', 'Nexus Banking System'),
        'app_version': settings.get('app_version', '2.0.0')
    }


@app.route('/dashboard')
@login_required
def dashboard():
    users = get_users()
    employees = get_employees()
    branches = get_all_branches()
    settings = read_settings()
    enterprise = get_enterprise_summary()
    
    # Calculate branch statistics
    cities = set(b.get('city', '') for b in branches if b.get('city'))
    
    return render_template(
        'dashboard.html',
        total_users=len(users),
        active_users=sum(1 for u in users if u.get('status', '').lower() == 'active'),
        inactive_users=sum(1 for u in users if u.get('status', '').lower() != 'active'),
        total_employees=len(employees),
        active_employees=sum(1 for e in employees if e.get('status', '').lower() == 'active'),
        inactive_employees=sum(1 for e in employees if e.get('status', '').lower() != 'active'),
        total_branches=len(branches),
        active_branches=sum(1 for b in branches if b.get('status', '') == 'Active'),
        cities_covered=len(cities),
        enterprise=enterprise,
        settings=settings
    )


@app.route('/login', methods=['GET', 'POST'])
def login():
    if session.get('admin_user'):
        return redirect(url_for('dashboard'))

    if request.method == 'POST':
        username = request.form.get('username', '').strip()
        password = request.form.get('password', '')
        
        if not username or len(username) > 100:
            flash('Invalid username format.', 'danger')
            return render_template('login.html', settings=read_settings())
        
        if not password or len(password) > 500:
            flash('Invalid password format.', 'danger')
            return render_template('login.html', settings=read_settings())

        if not username or not password:
            flash('Username and password are required.', 'danger')
            return render_template('login.html', settings=read_settings())
        
        users = get_users()
        user = next((candidate for candidate in users if candidate.get('username') == username), None)

        if not user:
            flash('Invalid username or password.', 'danger')
            return render_template('login.html', settings=read_settings())

        if str(user.get('locked', '0')).lower() in ('1', 'true', 'yes'):
            flash('This account is locked due to repeated failed login attempts. Please contact support.', 'danger')
            return render_template('login.html', settings=read_settings())

        if user and password_matches_user(user, password) and user.get('status', '').lower() == 'active':
            logger.info('successful login for %s', username)
            user = dict(user)
            user['failedAttempts'] = '0'
            user['locked'] = '0'
            for index, candidate in enumerate(users):
                if candidate.get('username') == username:
                    users[index] = user
                    break
            save_users(users)
            session.permanent = True
            session['admin_user'] = user['username']
            session['login_time'] = str(int(__import__('time').time()))
            flash('Welcome back, %s!' % user.get('displayName', username), 'success')
            return redirect(url_for('dashboard'))

        logger.warning('failed login attempt for %s', username)
        updated_user = dict(user)
        attempts = parse_int_value(updated_user.get('failedAttempts'), 0) + 1
        updated_user['failedAttempts'] = str(attempts)
        if attempts >= 5:
            updated_user['locked'] = '1'
            flash('Account locked after repeated failed attempts. Please contact support.', 'danger')
        else:
            flash('Invalid username or password.', 'danger')

        for index, candidate in enumerate(users):
            if candidate.get('username') == username:
                users[index] = updated_user
                break
        save_users(users)

    return render_template('login.html', settings=read_settings())


@app.route('/logout')
def logout():
    session.pop('admin_user', None)
    flash('Logged out successfully.', 'success')
    return redirect(url_for('login'))


@app.route('/users')
@login_required
def users():
    return render_template('users.html', users=get_users())


@app.route('/employees')
@login_required
def employees():
    return render_template('employees.html', employees=get_employees(), departments=DEPARTMENTS)


@app.route('/api/employees/all', methods=['GET'])
@login_required
def api_employees_all():
    emps = get_employees()
    results = []
    for e in emps:
        results.append({
            'id': e.get('code', ''),
            'name': e.get('name', ''),
            'designation': e.get('designation', ''),
            'branch': e.get('branch', ''),
        })
    return {'success': True, 'employees': results}


@app.route('/assign_employee_branch')
@login_required
def assign_employee_branch_page():
    return render_template('assign_employee_branch.html')


@app.route('/api/branches/all', methods=['GET'])
@login_required
def api_branches_all():
    try:
        return {'success': True, 'branches': get_all_branches()}
    except Exception as e:
        return {'success': False, 'error': str(e)}, 500


@app.route('/api/branches/city/<city>', methods=['GET'])
@login_required
def api_branches_city(city):
    try:
        branches = [b for b in get_all_branches() if b.get('city') == city]
        return {'success': True, 'branches': branches}
    except Exception as e:
        return {'success': False, 'error': str(e)}, 500


@app.route('/api/accounts', methods=['GET'])
@login_required
def api_accounts():
    try:
        limit = parse_int_value(request.args.get('limit'), 500)
        return {'success': True, 'accounts': get_accounts(request.args.to_dict(), limit)}
    except Exception as e:
        return {'success': False, 'error': str(e)}, 500


@app.route('/api/transactions', methods=['GET'])
@login_required
def api_transactions():
    try:
        limit = parse_int_value(request.args.get('limit'), 500)
        return {'success': True, 'transactions': get_transactions(request.args.to_dict(), limit)}
    except Exception as e:
        return {'success': False, 'error': str(e)}, 500


@app.route('/api/audit_logs', methods=['GET'])
@login_required
def api_audit_logs():
    try:
        limit = parse_int_value(request.args.get('limit'), 500)
        return {'success': True, 'auditLogs': get_audit_logs(limit)}
    except Exception as e:
        return {'success': False, 'error': str(e)}, 500


@app.route('/api/enterprise/dashboard', methods=['GET'])
@login_required
def api_enterprise_dashboard():
    try:
        return {'success': True, 'summary': get_enterprise_summary()}
    except Exception as e:
        return {'success': False, 'error': str(e)}, 500


@app.route('/api/assign_employee_branch', methods=['POST'])
@login_required
def api_assign_employee_branch():
    data = request.get_json() or request.form.to_dict()
    if not assign_employee_to_branch:
        return {'success': False, 'error': 'Assignment module not available'}, 500
    try:
        result = assign_employee_to_branch({
            'employeeId': data.get('employeeId') or data.get('employeeId'),
            'employeeName': data.get('employeeName', ''),
            'city': data.get('city', ''),
            'branchCode': data.get('branchCode') or data.get('branch', ''),
            'assignmentDate': data.get('assignmentDate') or data.get('assignmentDate', ''),
            'description': data.get('description', '')
        })
        return result
    except Exception as e:
        return {'success': False, 'error': str(e)}, 500


@app.route('/api/employee_branch_assignments', methods=['GET'])
@login_required
def api_employee_assignments():
    try:
        return {'success': True, 'assignments': get_all_employee_assignments()}
    except Exception as e:
        return {'success': False, 'error': str(e)}, 500


@app.route('/api/employee_branch_assignments/<employee_id>', methods=['DELETE'])
@login_required
def api_remove_assignment(employee_id):
    try:
        return remove_employee_assignment(employee_id)
    except Exception as e:
        return {'success': False, 'error': str(e)}, 500


@app.route('/export/<resource>')
@login_required
@admin_access_required
def export_resource(resource):
    if resource == 'users':
        return csv_response(export_csv(get_users(), FIELD_NAMES), 'users.csv')
    elif resource == 'employees':
        return csv_response(export_csv(get_employees(), EMPLOYEE_FIELDS), 'employees.csv')

    flash('Unknown export resource.', 'danger')
    return redirect(url_for('dashboard'))


@app.route('/import/<resource>', methods=['GET', 'POST'])
@login_required
@admin_access_required
def import_resource(resource):
    current_settings = read_settings()
    resource_label = 'Users' if resource == 'users' else 'Employees' if resource == 'employees' else None

    if resource_label is None:
        flash('Unknown import resource.', 'danger')
        return redirect(url_for('dashboard'))

    if request.method == 'POST':
        csv_file = request.files.get('csv_file')
        if not csv_file or csv_file.filename == '':
            flash('Please select a CSV file to import.', 'danger')
            return redirect(url_for('import_resource', resource=resource))

        try:
            if resource == 'users':
                imported = import_csv(csv_file, FIELD_NAMES)
                existing = get_users()
                combined = existing + imported
                save_users(combined)
            else:
                imported = import_csv(csv_file, EMPLOYEE_FIELDS)
                existing = get_employees()
                combined = existing + imported
                save_employees(combined)

            flash(f'{resource_label} imported successfully.', 'success')
            return redirect(url_for(resource if resource == 'users' else 'employees'))
        except Exception as error:
            flash(f'Failed to import CSV: {error}', 'danger')
            return redirect(url_for('import_resource', resource=resource))

    return render_template('import_csv.html', resource=resource, resource_label=resource_label)


@app.route('/user/new', methods=['GET', 'POST'])
@login_required
@admin_access_required
def new_user():
    if request.method == 'POST':
        username = request.form.get('username', '').strip()
        if not username:
            flash('Username is required.', 'danger')
            return redirect(url_for('new_user'))

        if find_user(username):
            flash('Username already exists.', 'danger')
            return redirect(url_for('new_user'))

        password = request.form.get('new_password', '').strip()
        if not password:
            flash('Password is required.', 'danger')
            return redirect(url_for('new_user'))
        if not require_strong_password(password):
            flash('Password must be at least 8 characters and include uppercase, lowercase, and a number.', 'danger')
            return redirect(url_for('new_user'))

        user = {field: request.form.get(field, '').strip() for field in FIELD_NAMES}
        user['username'] = username
        user['passwordHash'] = secure_password_hash(username, user.get('cnic', ''), password)
        user['passwordHistory'] = user['passwordHash']
        user['status'] = user.get('status', 'Active') or 'Active'
        if not user.get('role'):
            user['role'] = '1'

        users = get_users()
        users.append(user)
        save_users(users)
        flash('User created successfully!', 'success')
        return redirect(url_for('users'))

    user = {field: '' for field in FIELD_NAMES}
    user['status'] = 'Active'
    return render_template('edit_user.html', user=user, fields=FIELD_NAMES, is_new=True)


@app.route('/user/edit/<username>', methods=['GET', 'POST'])
@login_required
@admin_access_required
def edit_user(username):
    users = get_users()
    user = next((u for u in users if u['username'] == username), None)
    if not user:
        flash('User not found', 'danger')
        return redirect(url_for('users'))

    if request.method == 'POST':
        editable_fields = [field for field in FIELD_NAMES if field not in ('username', 'passwordHash', 'passwordHistory', 'employeePinHash')]
        for field in editable_fields:
            if field in request.form:
                user[field] = request.form.get(field, '').strip()

        new_password = request.form.get('new_password', '').strip()
        if new_password:
            if not require_strong_password(new_password):
                flash('Password must be at least 8 characters and include uppercase, lowercase, and a number.', 'danger')
                return redirect(url_for('edit_user', username=username))
            user['passwordHash'] = secure_password_hash(user['username'], user.get('cnic', ''), new_password)
            user['passwordHistory'] = append_password_history(user, user['passwordHash'])

        save_users(users)
        flash('User saved successfully!', 'success')
        return redirect(url_for('users'))

    return render_template('edit_user.html', user=user, fields=FIELD_NAMES, is_new=False)


@app.route('/user/delete/<username>', methods=['POST'])
@login_required
@admin_access_required
def delete_user(username):
    users = get_users()
    user = next((u for u in users if u['username'] == username), None)
    if user is None:
        flash('User not found.', 'danger')
    else:
        require_db().delete_user(username)
        flash('User deleted successfully.', 'success')
    return redirect(url_for('users'))


@app.route('/employee/new', methods=['GET', 'POST'])
@login_required
@admin_access_required
def new_employee():
    if request.method == 'POST':
        code = request.form.get('code', '').strip()
        if not code:
            flash('Employee code is required.', 'danger')
            return redirect(url_for('new_employee'))

        if find_employee(code):
            flash('Employee code already exists.', 'danger')
            return redirect(url_for('new_employee'))

        employee = {field: request.form.get(field, '').strip() for field in EMPLOYEE_FIELDS}
        employee['status'] = employee.get('status', 'Active') or 'Active'
        
        # Auto-set username to email address
        email = employee.get('email', '').strip()
        employee['username'] = email
        
        # Handle password creation for new employee
        change_password = request.form.get('change_password', '').strip()
        users = get_users()
        
        employees = get_employees()
        employees.append(employee)
        save_employees(employees)
        
        # Create user account if password provided
        if change_password and email:
            existing_user = next((u for u in users if u['username'] == email), None)
            if not existing_user:
                new_user = {field: '' for field in FIELD_NAMES}
                new_user['username'] = email
                new_user['passwordHash'] = secure_password_hash(email, employee.get('cnic', ''), change_password)
                new_user['passwordHistory'] = new_user['passwordHash']
                new_user['displayName'] = employee.get('name', email)
                new_user['employeeId'] = employee.get('code', '')
                new_user['status'] = 'Active'
                new_user['role'] = '2'
                users.append(new_user)
                save_users(users)
                flash('Employee and login credentials created successfully!', 'success')
            else:
                flash('Employee created, but user account with this email already exists!', 'warning')
        else:
            flash('Employee created successfully! (No login credentials created)', 'success')
        
        return redirect(url_for('employees'))

    employee = {field: '' for field in EMPLOYEE_FIELDS}
    employee['status'] = 'Active'
    branches = get_all_branches() if callable(get_all_branches) else []
    return render_template('edit_employee.html', employee=employee, fields=EMPLOYEE_FIELDS, is_new=True,
                           genders=GENDERS, departments=DEPARTMENTS, designations=DESIGNATIONS,
                           designations_by_department=DESIGNATIONS_BY_DEPARTMENT,
                           statuses=STATUSES, branches=branches)


@app.route('/employee/edit/<code>', methods=['GET', 'POST'])
@login_required
@admin_access_required
def edit_employee(code):
    employees = get_employees()
    employee = next((e for e in employees if e['code'] == code), None)
    if not employee:
        flash('Employee not found', 'danger')
        return redirect(url_for('employees'))

    if request.method == 'POST':
        # Update employee fields
        for field in EMPLOYEE_FIELDS:
            if field in request.form:
                employee[field] = request.form.get(field, '').strip()

        # Auto-set username to email address and handle password changes
        email = employee.get('email', '').strip()
        employee['username'] = email  # Always use email as username
        
        change_password = request.form.get('change_password', '').strip()
        users = get_users()
        existing_user = next((u for u in users if u['username'] == email), None)
        
        if change_password:
            # User wants to change/set password
            if existing_user:
                # Update existing user's password
                existing_user['passwordHash'] = secure_password_hash(email, employee.get('cnic', ''), change_password)
                existing_user['passwordHistory'] = append_password_history(existing_user, existing_user['passwordHash'])
                save_users(users)
                flash('Employee password updated successfully!', 'success')
            else:
                # Create new user with email username
                new_user = {field: '' for field in FIELD_NAMES}
                new_user['username'] = email
                new_user['passwordHash'] = secure_password_hash(email, employee.get('cnic', ''), change_password)
                new_user['passwordHistory'] = new_user['passwordHash']
                new_user['displayName'] = employee.get('name', email)
                new_user['employeeId'] = employee.get('code', '')
                new_user['status'] = 'Active'
                new_user['role'] = '2'
                users.append(new_user)
                save_users(users)
                flash('Employee login credentials created successfully!', 'success')
        elif not existing_user and email:
            # Create user account without password (will need to set it later)
            new_user = {field: '' for field in FIELD_NAMES}
            new_user['username'] = email
            new_user['displayName'] = employee.get('name', email)
            new_user['employeeId'] = employee.get('code', '')
            new_user['status'] = 'Active'
            new_user['role'] = '2'
            users.append(new_user)
            save_users(users)

        # If branch was provided, attempt to assign via branch module
        branch_code = request.form.get('branch', '').strip()
        if branch_code and assign_employee_to_branch:
            branches = get_all_branches() if callable(get_all_branches) else []
            city = ''
            for b in branches:
                if b.get('code') == branch_code:
                    city = b.get('city', '')
                    break
            try:
                assign_employee_to_branch({
                    'employeeId': employee.get('code', ''),
                    'employeeName': employee.get('name', ''),
                    'city': city,
                    'branchCode': branch_code,
                    'assignmentDate': request.form.get('assignmentDate', '') or __import__('datetime').datetime.now().isoformat(),
                    'description': request.form.get('assignmentDescription', '')
                })
            except Exception:
                pass

        save_employees(employees)
        flash('Employee saved successfully!', 'success')
        return redirect(url_for('employees'))

    branches = get_all_branches() if callable(get_all_branches) else []
    return render_template('edit_employee.html', employee=employee, fields=EMPLOYEE_FIELDS, is_new=False,
                           genders=GENDERS, departments=DEPARTMENTS, designations=DESIGNATIONS,
                           designations_by_department=DESIGNATIONS_BY_DEPARTMENT,
                           statuses=STATUSES, branches=branches)


@app.route('/employee/delete/<code>', methods=['POST'])
@login_required
@admin_access_required
def delete_employee(code):
    employees = get_employees()
    employee = next((e for e in employees if e['code'] == code), None)
    if employee is None:
        flash('Employee not found.', 'danger')
    else:
        require_db().delete_employee(code)
        flash('Employee deleted successfully.', 'success')
    return redirect(url_for('employees'))


@app.route('/settings', methods=['GET', 'POST'])
@login_required
@admin_access_required
def settings():
    current_settings = read_settings()

    if request.method == 'POST':
        updated_settings = {}
        for key in current_settings:
            if key in BOOLEAN_SETTINGS:
                updated_settings[key] = 'true' if request.form.get(key, 'false').lower() == 'true' else 'false'
            else:
                updated_settings[key] = request.form.get(key, current_settings[key]).strip()

        write_settings(updated_settings)
        flash('Settings saved successfully!', 'success')
        current_settings = updated_settings

    return render_template('settings.html', settings=current_settings, boolean_settings=BOOLEAN_SETTINGS)


# ========== BRANCHES MANAGEMENT ==========

@app.route('/manage_branches')
@login_required
@admin_access_required
def manage_branches():
    return render_template('manage_branches.html', branches=get_all_branches())


@app.route('/branch/new', methods=['GET', 'POST'])
@login_required
@admin_access_required
def new_branch():
    if request.method == 'POST':
        branches = get_all_branches()
        
        # Generate next branch code using the same numeric convention as the C++ core.
        branch_codes = []
        for b in branches:
            code = b.get('code', '')
            normalized = code[4:] if code.startswith('BRN-') else code
            if normalized.isdigit():
                branch_codes.append(int(normalized))
        next_code = max(branch_codes) + 1 if branch_codes else 1
        new_branch_code = f'{next_code:03d}'
        
        new_branch = {field: '' for field in BRANCHES_FIELDS}
        new_branch['code'] = new_branch_code
        new_branch['name'] = request.form.get('name', '').strip()
        new_branch['city'] = request.form.get('city', '').strip()
        new_branch['manager'] = request.form.get('manager', '').strip()
        new_branch['address'] = request.form.get('address', '').strip()
        new_branch['phone'] = request.form.get('phone', '').strip()
        new_branch['email'] = request.form.get('email', '').strip()
        new_branch['openingHours'] = request.form.get('openingHours', '9:00 AM - 5:00 PM').strip()
        new_branch['status'] = request.form.get('status', 'Active').strip()
        new_branch['created_date'] = __import__('datetime').datetime.now().strftime('%Y-%m-%d %H:%M:%S')
        
        if not new_branch['name'] or not new_branch['city']:
            flash('Branch name and city are required.', 'danger')
            return redirect(url_for('new_branch'))
        
        branches.append(new_branch)
        save_branches(branches)
        flash(f'Branch {new_branch_code} created successfully!', 'success')
        return redirect(url_for('manage_branches'))
    
    return render_template('edit_branch.html', branch=None, is_new=True)


@app.route('/branch/edit/<code>', methods=['GET', 'POST'])
@login_required
@admin_access_required
def edit_branch(code):
    branches = get_all_branches()
    branch = next((b for b in branches if b['code'] == code), None)
    
    if not branch:
        flash('Branch not found.', 'danger')
        return redirect(url_for('manage_branches'))
    
    if request.method == 'POST':
        branch['name'] = request.form.get('name', '').strip()
        branch['city'] = request.form.get('city', '').strip()
        branch['manager'] = request.form.get('manager', '').strip()
        branch['address'] = request.form.get('address', '').strip()
        branch['phone'] = request.form.get('phone', '').strip()
        branch['email'] = request.form.get('email', '').strip()
        branch['openingHours'] = request.form.get('openingHours', '').strip()
        branch['status'] = request.form.get('status', 'Active').strip()
        
        if not branch['name'] or not branch['city']:
            flash('Branch name and city are required.', 'danger')
            return redirect(url_for('edit_branch', code=code))
        
        save_branches(branches)
        flash('Branch updated successfully!', 'success')
        return redirect(url_for('manage_branches'))
    
    return render_template('edit_branch.html', branch=branch, is_new=False)


@app.route('/branch/delete/<code>', methods=['POST'])
@login_required
@admin_access_required
def delete_branch(code):
    branches = get_all_branches()
    branch = next((b for b in branches if b['code'] == code), None)

    if branch is None:
        flash('Branch not found.', 'danger')
    else:
        require_db().delete_branch(code)
        flash('Branch deleted successfully.', 'success')
    
    return redirect(url_for('manage_branches'))


if __name__ == '__main__':
    host = '0.0.0.0'
    port = int(os.getenv('PORT', 5000))
    print(f"Starting admin panel on http://{host}:{port} (public access enabled)")
    app.run(
        host=host,
        port=port,
        debug=os.getenv('FLASK_DEBUG', '0') == '1',
        use_reloader=False
    )
