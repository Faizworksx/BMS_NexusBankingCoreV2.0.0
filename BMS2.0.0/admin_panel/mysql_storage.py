import os
from datetime import date, datetime
import re
from pathlib import Path

try:
    from dotenv import load_dotenv
except ImportError:  # pragma: no cover - optional dependency
    load_dotenv = None


BASE_DIR = Path(__file__).resolve().parents[1]
if load_dotenv:
    load_dotenv(BASE_DIR / '.env')


def mysql_enabled():
    return os.getenv('BMS_STORAGE', 'mysql').lower() == 'mysql'


def normalize_branch_code(value):
    code = str(value or '').strip()
    if code.upper().startswith('BRN-') and code[4:].isdigit():
        return code[4:].zfill(3)
    return code


def to_int(value, default=0):
    if value in (None, ''):
        return default
    if isinstance(value, bool):
        return 1 if value else 0
    try:
        return int(str(value).strip())
    except ValueError:
        return default


def to_decimal(value):
    if value in (None, ''):
        return None
    try:
        return float(str(value).strip())
    except ValueError:
        return None


def decimal_or_default(value, default):
    parsed = to_decimal(value)
    return default if parsed is None else parsed


def to_date(value):
    if isinstance(value, date):
        return value
    text = str(value or '').strip()
    if not text:
        return None
    for fmt in ('%Y-%m-%d', '%d-%m-%Y', '%d/%m/%Y'):
        try:
            return datetime.strptime(text, fmt).date()
        except ValueError:
            pass
    return None


def to_datetime(value):
    if isinstance(value, datetime):
        return value
    text = str(value or '').strip()
    if not text:
        return None
    text = text.replace('T', ' ')
    if '.' in text:
        text = text.split('.', 1)[0]
    for fmt in ('%Y-%m-%d %H:%M:%S', '%Y-%m-%d %H:%M', '%Y-%m-%d'):
        try:
            return datetime.strptime(text, fmt)
        except ValueError:
            pass
    return None


def stringify(value):
    if value is None:
        return ''
    if isinstance(value, (datetime, date)):
        return value.isoformat(sep=' ') if isinstance(value, datetime) else value.isoformat()
    return str(value)


class MySQLStorage:
    def __init__(self):
        self.host = os.getenv('DB_HOST') or os.getenv('MYSQL_HOST') or 'localhost'
        self.port = int(os.getenv('DB_PORT') or os.getenv('MYSQL_PORT') or 3306)
        self.user = os.getenv('DB_USER') or os.getenv('MYSQL_USER') or 'nexus_app'
        self.password = os.getenv('DB_PASSWORD') or os.getenv('MYSQL_PASS') or os.getenv('MYSQL_PASSWORD') or ''
        self.database = os.getenv('DB_NAME') or os.getenv('MYSQL_DB') or os.getenv('MYSQL_DATABASE') or 'nexus_bms'

    def connect(self):
        try:
            import pymysql
            from pymysql.cursors import DictCursor
        except ImportError as exc:
            raise RuntimeError('PyMySQL is required for MySQL storage. Run: pip install -r admin_panel/requirements.txt') from exc

        return pymysql.connect(
            host=self.host,
            port=self.port,
            user=self.user,
            password=self.password,
            database=self.database,
            charset='utf8mb4',
            cursorclass=DictCursor,
            autocommit=False,
        )

    def fetch_all(self, sql, params=None):
        with self.connect() as conn:
            with conn.cursor() as cur:
                cur.execute(sql, params or ())
                return cur.fetchall()

    def execute_many(self, sql, rows):
        rows = list(rows)
        if not rows:
            return
        with self.connect() as conn:
            with conn.cursor() as cur:
                cur.executemany(sql, rows)
            conn.commit()

    def execute(self, sql, params=None):
        with self.connect() as conn:
            with conn.cursor() as cur:
                cur.execute(sql, params or ())
            conn.commit()

    def touch_sync_marker(self):
        marker = datetime.utcnow().strftime('%Y-%m-%d %H:%M:%S')
        self.execute(
            'INSERT INTO app_settings (setting_key, setting_value) VALUES (%s, %s) '
            'ON DUPLICATE KEY UPDATE setting_value=VALUES(setting_value)',
            ('__live_sync_marker', marker)
        )

    def load_settings(self):
        rows = self.fetch_all('SELECT setting_key, setting_value FROM app_settings ORDER BY setting_key')

        def sanitize_setting_value(value):
            text = stringify(value)
            # Remove any HTML tags to avoid reflected XSS in templates.
            # Keep plain text only.
            try:
                return re.sub(r'<[^>]*?>', '', text)
            except Exception:
                return text

        return {row['setting_key']: sanitize_setting_value(row['setting_value']) for row in rows}

    def save_settings(self, settings):
        sql = (
            'INSERT INTO app_settings (setting_key, setting_value) VALUES (%s, %s) '
            'ON DUPLICATE KEY UPDATE setting_value=VALUES(setting_value)'
        )
        self.execute_many(sql, [(key, value) for key, value in settings.items()])
        self.touch_sync_marker()

    def load_users(self):
        try:
            sql = (
                'SELECT username, password_hash, password_salt, department, role_id, full_name, employee_id, '
                'designation, dob, cnic, branch_code, phone, email, status, last_login, failed_attempts, locked, '
                'password_history, employee_pin_hash, daily_limit FROM users ORDER BY username'
            )
            rows = self.fetch_all(sql)
        except Exception:
            sql = (
                'SELECT username, password_hash, password_salt, department, role_id, full_name, employee_id, '
                'designation, dob, cnic, branch_code, phone, email, status, last_login, failed_attempts, locked, '
                'password_history, employee_pin_hash FROM users ORDER BY username'
            )
            rows = self.fetch_all(sql)

        users = []
        for row in rows:
            users.append({
                'username': stringify(row.get('username')),
                'passwordHash': stringify(row.get('password_hash')),
                'passwordSalt': stringify(row.get('password_salt')),
                'department': stringify(row.get('department')),
                'role': stringify(row.get('role_id')),
                'displayName': stringify(row.get('full_name')),
                'employeeId': stringify(row.get('employee_id')),
                'designation': stringify(row.get('designation')),
                'dob': stringify(row.get('dob')),
                'cnic': stringify(row.get('cnic')),
                'branchCode': stringify(row.get('branch_code')),
                'phone': stringify(row.get('phone')),
                'email': stringify(row.get('email')),
                'status': stringify(row.get('status')),
                'lastLogin': stringify(row.get('last_login')),
                'failedAttempts': stringify(row.get('failed_attempts')),
                'locked': stringify(row.get('locked')),
                'passwordHistory': stringify(row.get('password_history')),
                'employeePinHash': stringify(row.get('employee_pin_hash')),
                'dailyLimit': stringify(row.get('daily_limit') or 100000),
            })
        return users

    def save_users(self, users):
        try:
            sql = (
                'INSERT INTO users (username, password_hash, password_salt, department, role_id, full_name, employee_id, '
                'designation, dob, cnic, branch_code, phone, email, status, last_login, failed_attempts, locked, '
                'password_history, employee_pin_hash, daily_limit) '
                'VALUES (%s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s) '
                'ON DUPLICATE KEY UPDATE password_hash=VALUES(password_hash), password_salt=VALUES(password_salt), '
                'department=VALUES(department), role_id=VALUES(role_id), full_name=VALUES(full_name), '
                'employee_id=VALUES(employee_id), designation=VALUES(designation), dob=VALUES(dob), cnic=VALUES(cnic), '
                'branch_code=VALUES(branch_code), phone=VALUES(phone), email=VALUES(email), status=VALUES(status), '
                'last_login=VALUES(last_login), failed_attempts=VALUES(failed_attempts), locked=VALUES(locked), '
                'password_history=VALUES(password_history), employee_pin_hash=VALUES(employee_pin_hash), '
                'daily_limit=VALUES(daily_limit)'
            )
            rows = []
            for user in users:
                rows.append((
                    user.get('username'), user.get('passwordHash'), user.get('passwordSalt') or None,
                    to_int(user.get('department')), to_int(user.get('role')), user.get('displayName') or None,
                    user.get('employeeId') or None, user.get('designation') or None, to_date(user.get('dob')),
                    user.get('cnic') or None, normalize_branch_code(user.get('branchCode')) or None,
                    user.get('phone') or None, user.get('email') or None, user.get('status') or 'Active',
                    to_datetime(user.get('lastLogin')), to_int(user.get('failedAttempts')), to_int(user.get('locked')),
                    user.get('passwordHistory') or None, user.get('employeePinHash') or None,
                    decimal_or_default(user.get('dailyLimit'), 100000),
                ))
            self.execute_many(sql, rows)
        except Exception:
            sql = (
                'INSERT INTO users (username, password_hash, password_salt, department, role_id, full_name, employee_id, '
                'designation, dob, cnic, branch_code, phone, email, status, last_login, failed_attempts, locked, '
                'password_history, employee_pin_hash) '
                'VALUES (%s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s) '
                'ON DUPLICATE KEY UPDATE password_hash=VALUES(password_hash), password_salt=VALUES(password_salt), '
                'department=VALUES(department), role_id=VALUES(role_id), full_name=VALUES(full_name), '
                'employee_id=VALUES(employee_id), designation=VALUES(designation), dob=VALUES(dob), cnic=VALUES(cnic), '
                'branch_code=VALUES(branch_code), phone=VALUES(phone), email=VALUES(email), status=VALUES(status), '
                'last_login=VALUES(last_login), failed_attempts=VALUES(failed_attempts), locked=VALUES(locked), '
                'password_history=VALUES(password_history), employee_pin_hash=VALUES(employee_pin_hash)'
            )
            rows = []
            for user in users:
                rows.append((
                    user.get('username'), user.get('passwordHash'), user.get('passwordSalt') or None,
                    to_int(user.get('department')), to_int(user.get('role')), user.get('displayName') or None,
                    user.get('employeeId') or None, user.get('designation') or None, to_date(user.get('dob')),
                    user.get('cnic') or None, normalize_branch_code(user.get('branchCode')) or None,
                    user.get('phone') or None, user.get('email') or None, user.get('status') or 'Active',
                    to_datetime(user.get('lastLogin')), to_int(user.get('failedAttempts')), to_int(user.get('locked')),
                    user.get('passwordHistory') or None, user.get('employeePinHash') or None,
                ))
            self.execute_many(sql, rows)
        self.touch_sync_marker()

    def delete_user(self, username):
        self.execute('DELETE FROM users WHERE username=%s', (username,))
        self.touch_sync_marker()

    def load_employees(self):
        sql = (
            'SELECT e.employee_id, e.full_name, e.father_name, e.cnic, e.dob, e.age, e.gender, e.department, '
            'e.designation, e.salary, e.joining_date, e.phone, e.email, e.address, e.status, e.leaves_taken, '
            'e.total_leaves, e.attendance, e.emergency_contact, e.blood_group, e.qualification, '
            'a.branch_code, a.city AS assignment_city '
            'FROM employees e '
            'LEFT JOIN employee_branch_assignments a ON a.employee_id=e.employee_id AND a.status="Active" '
            'ORDER BY e.employee_id'
        )
        employees = []
        for row in self.fetch_all(sql):
            employees.append({
                'code': stringify(row.get('employee_id')),
                'name': stringify(row.get('full_name')),
                'middleName': stringify(row.get('father_name')),
                'cnic': stringify(row.get('cnic')),
                'dob': stringify(row.get('dob')),
                'age': stringify(row.get('age')),
                'gender': stringify(row.get('gender')),
                'department': stringify(row.get('department')),
                'designation': stringify(row.get('designation')),
                'salary': stringify(row.get('salary')),
                'joiningDate': stringify(row.get('joining_date')),
                'phone': stringify(row.get('phone')),
                'email': stringify(row.get('email')),
                'branch': stringify(row.get('branch_code')),
                'status': stringify(row.get('status')),
                'failedAttempts': stringify(row.get('leaves_taken')),
                'locked': stringify(row.get('total_leaves')),
                'mobile': stringify(row.get('emergency_contact')),
                'city': stringify(row.get('assignment_city') or row.get('blood_group')),
                'education': stringify(row.get('qualification')),
                'username': stringify(row.get('email')),
            })
        return employees

    def save_employees(self, employees):
        sql = (
            'INSERT INTO employees (employee_id, full_name, father_name, cnic, dob, age, gender, department, '
            'designation, salary, joining_date, phone, email, address, status, leaves_taken, total_leaves, '
            'attendance, emergency_contact, blood_group, qualification) '
            'VALUES (%s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s) '
            'ON DUPLICATE KEY UPDATE full_name=VALUES(full_name), father_name=VALUES(father_name), '
            'cnic=VALUES(cnic), dob=VALUES(dob), age=VALUES(age), gender=VALUES(gender), department=VALUES(department), '
            'designation=VALUES(designation), salary=VALUES(salary), joining_date=VALUES(joining_date), '
            'phone=VALUES(phone), email=VALUES(email), address=VALUES(address), status=VALUES(status), '
            'leaves_taken=VALUES(leaves_taken), total_leaves=VALUES(total_leaves), attendance=VALUES(attendance), '
            'emergency_contact=VALUES(emergency_contact), blood_group=VALUES(blood_group), qualification=VALUES(qualification)'
        )
        rows = []
        for employee in employees:
            rows.append((
                employee.get('code'), employee.get('name'), employee.get('middleName') or None,
                employee.get('cnic') or None, to_date(employee.get('dob')), to_int(employee.get('age')),
                employee.get('gender') or None, employee.get('department') or None, employee.get('designation') or None,
                to_decimal(employee.get('salary')), to_date(employee.get('joiningDate')), employee.get('phone') or None,
                employee.get('email') or None, employee.get('branch') or None, employee.get('status') or 'Active',
                to_int(employee.get('failedAttempts')), to_int(employee.get('locked'), 24), 100,
                employee.get('mobile') or None, employee.get('city') or None, employee.get('education') or None,
            ))
        self.execute_many(sql, rows)
        self.touch_sync_marker()

    def delete_employee(self, employee_id):
        self.execute('DELETE FROM employees WHERE employee_id=%s', (employee_id,))
        self.touch_sync_marker()

    def get_table_columns(self, table_name):
        try:
            with self.connect() as conn:
                with conn.cursor() as cur:
                    cur.execute(f'SHOW COLUMNS FROM {table_name}')
                    return {row['Field'] for row in cur.fetchall()}
        except Exception:
            return set()

    def load_branches(self):
        columns = self.get_table_columns('branches')
        select_columns = [
            'branch_code', 'name', 'city', 'manager', 'address', 'phone', 'email',
            'opening_hours', 'status', 'target_deposits', 'target_loans'
        ]
        if 'cash_balance' in columns:
            select_columns.append('cash_balance')
        if 'is_active' in columns:
            select_columns.append('is_active')
        if 'working_hours_start' in columns:
            select_columns.append('working_hours_start')
        if 'working_hours_end' in columns:
            select_columns.append('working_hours_end')
        if 'created_at' in columns:
            select_columns.append('created_at')
        elif 'updated_at' in columns:
            select_columns.append('updated_at')

        sql = f'SELECT {", ".join(select_columns)} FROM branches ORDER BY branch_code'
        rows = self.fetch_all(sql)

        return [{
            'code': stringify(row.get('branch_code')),
            'name': stringify(row.get('name')),
            'city': stringify(row.get('city')),
            'manager': stringify(row.get('manager')),
            'address': stringify(row.get('address')),
            'phone': stringify(row.get('phone')),
            'email': stringify(row.get('email')),
            'openingHours': stringify(row.get('opening_hours')),
            'status': stringify(row.get('status') or 'Active'),
            'targetDeposits': stringify(row.get('target_deposits') or 0),
            'targetLoans': stringify(row.get('target_loans') or 0),
            'cashBalance': stringify(row.get('cash_balance') or 0),
            'isActive': stringify(row.get('is_active') if row.get('is_active') is not None else 1),
            'workingHoursStart': stringify(row.get('working_hours_start') or '09:00'),
            'workingHoursEnd': stringify(row.get('working_hours_end') or '17:00'),
            'created_date': stringify(row.get('created_at') or row.get('updated_at')),
        } for row in rows]

    def save_branches(self, branches):
        columns = self.get_table_columns('branches')
        base_columns = [
            'branch_code', 'name', 'city', 'manager', 'address', 'phone', 'email',
            'opening_hours', 'status', 'target_deposits', 'target_loans'
        ]
        optional_columns = []
        if 'cash_balance' in columns:
            optional_columns.append('cash_balance')
        if 'is_active' in columns:
            optional_columns.append('is_active')
        if 'working_hours_start' in columns:
            optional_columns.append('working_hours_start')
        if 'working_hours_end' in columns:
            optional_columns.append('working_hours_end')

        insert_columns = base_columns + optional_columns
        placeholders = ', '.join(['%s'] * len(insert_columns))
        update_clause = ', '.join([f'{column}=VALUES({column})' for column in insert_columns[1:]])
        sql = (
            f'INSERT INTO branches ({", ".join(insert_columns)}) '
            f'VALUES ({placeholders}) '
            f'ON DUPLICATE KEY UPDATE {update_clause}'
        )

        rows = []
        for branch in branches:
            values = [
                normalize_branch_code(branch.get('code')), branch.get('name'), branch.get('city') or None,
                branch.get('manager') or None, branch.get('address') or None, branch.get('phone') or None,
                branch.get('email') or None, branch.get('openingHours') or None, branch.get('status') or 'Active',
                decimal_or_default(branch.get('targetDeposits'), 0), decimal_or_default(branch.get('targetLoans'), 0),
            ]
            if 'cash_balance' in columns:
                values.append(decimal_or_default(branch.get('cashBalance'), 1000000))
            if 'is_active' in columns:
                values.append(to_int(branch.get('isActive'), 1))
            if 'working_hours_start' in columns:
                values.append(branch.get('workingHoursStart') or '09:00')
            if 'working_hours_end' in columns:
                values.append(branch.get('workingHoursEnd') or '17:00')
            rows.append(tuple(values))

        self.execute_many(sql, rows)
        self.touch_sync_marker()

    def delete_branch(self, code):
        self.execute('DELETE FROM branches WHERE branch_code=%s', (code,))
        self.touch_sync_marker()

    def load_accounts(self, filters=None, limit=500):
        filters = filters or {}
        where = []
        params = []

        def add_like(key, column):
            value = str(filters.get(key) or '').strip()
            if value:
                where.append(f'{column} LIKE %s')
                params.append(f'%{value}%')

        def add_equal(key, column):
            value = str(filters.get(key) or '').strip()
            if value:
                where.append(f'{column} = %s')
                params.append(value)

        add_like('accountNo', 'a.account_no')
        add_like('customerName', 'a.name')
        add_like('cnic', 'a.cnic')
        add_like('phone', 'a.mobile')
        add_equal('branch', 'a.branch_code')
        add_like('city', 'b.city')
        add_equal('accountType', 'a.account_type')
        add_equal('status', 'a.status')
        add_equal('riskLevel', 'a.risk_rating')
        add_equal('kycStatus', 'a.kyc_status')
        add_equal('employee', 'a.account_officer_username')
        add_equal('teller', 'a.account_officer_username')
        add_equal('manager', 'b.manager')
        add_equal('loanStatus', 'l.status')

        if str(filters.get('active') or '').lower() in ('1', 'true', 'yes'):
            where.append("a.status = 'Active'")
        if str(filters.get('inactive') or '').lower() in ('1', 'true', 'yes'):
            where.append("a.status <> 'Active'")

        min_balance = to_decimal(filters.get('minBalance'))
        if min_balance is not None:
            where.append('a.balance >= %s')
            params.append(min_balance)

        max_balance = to_decimal(filters.get('maxBalance'))
        if max_balance is not None:
            where.append('a.balance <= %s')
            params.append(max_balance)

        for key, column, operator in (
            ('dateCreatedFrom', 'a.open_date', '>='),
            ('dateCreatedTo', 'a.open_date', '<='),
            ('dateFrom', 'a.open_date', '>='),
            ('dateTo', 'a.open_date', '<='),
            ('lastTransactionFrom', 'a.last_updated', '>='),
            ('lastTransactionTo', 'a.last_updated', '<='),
        ):
            parsed = to_datetime(filters.get(key)) or to_date(filters.get(key))
            if parsed is not None:
                where.append(f'{column} {operator} %s')
                params.append(parsed)

        where_sql = (' WHERE ' + ' AND '.join(where)) if where else ''
        safe_limit = max(1, min(to_int(limit, 500), 1000))
        sql = (
            'SELECT a.account_no, a.customer_id, a.name, a.cnic, a.mobile, a.email, a.balance, '
            'a.account_type, a.status, a.open_date, a.branch_code, a.branch_name, b.city, '
            'a.kyc_status, a.risk_rating, a.pep_status, a.account_officer_username, '
            'a.last_kyc_review, a.last_updated, a.freeze_reason, l.status AS loan_status '
            'FROM accounts a '
            'LEFT JOIN branches b ON b.branch_code=a.branch_code '
            'LEFT JOIN loans l ON l.account_no=a.account_no '
            f'{where_sql} ORDER BY a.last_updated DESC, a.account_no LIMIT {safe_limit}'
        )
        accounts = []
        for row in self.fetch_all(sql, tuple(params)):
            accounts.append({
                'accountNo': stringify(row.get('account_no')),
                'customerId': stringify(row.get('customer_id')),
                'customerName': stringify(row.get('name')),
                'cnic': stringify(row.get('cnic')),
                'phone': stringify(row.get('mobile')),
                'email': stringify(row.get('email')),
                'balance': stringify(row.get('balance')),
                'accountType': stringify(row.get('account_type')),
                'status': stringify(row.get('status')),
                'openDate': stringify(row.get('open_date')),
                'branchCode': stringify(row.get('branch_code')),
                'branchName': stringify(row.get('branch_name')),
                'city': stringify(row.get('city')),
                'kycStatus': stringify(row.get('kyc_status')),
                'riskLevel': stringify(row.get('risk_rating')),
                'pepStatus': stringify(row.get('pep_status')),
                'accountOfficer': stringify(row.get('account_officer_username')),
                'lastKycReview': stringify(row.get('last_kyc_review')),
                'lastUpdated': stringify(row.get('last_updated')),
                'freezeReason': stringify(row.get('freeze_reason')),
                'loanStatus': stringify(row.get('loan_status')),
            })
        return accounts

    def load_transactions(self, filters=None, limit=500):
        filters = filters or {}
        where = []
        params = []

        for key, column in (
            ('accountNo', 't.account_no'),
            ('type', 't.txn_type'),
            ('status', 't.status'),
            ('user', 't.performed_by_username'),
            ('branch', 'a.branch_code'),
        ):
            value = str(filters.get(key) or '').strip()
            if value:
                where.append(f'{column} = %s')
                params.append(value)

        for key, column, operator in (
            ('dateFrom', 't.txn_date', '>='),
            ('dateTo', 't.txn_date', '<='),
        ):
            parsed = to_date(filters.get(key))
            if parsed is not None:
                where.append(f'{column} {operator} %s')
                params.append(parsed)

        where_sql = (' WHERE ' + ' AND '.join(where)) if where else ''
        safe_limit = max(1, min(to_int(limit, 500), 1000))
        sql = (
            'SELECT t.transaction_id, t.account_no, a.name AS customer_name, a.branch_code, '
            't.txn_type, t.amount, t.related_account_no, t.txn_date, t.txn_time, t.channel, '
            't.reference, t.status, t.fee, t.balance_after, t.performed_by_username, t.note '
            'FROM transactions t LEFT JOIN accounts a ON a.account_no=t.account_no '
            f'{where_sql} ORDER BY t.txn_date DESC, t.txn_time DESC, t.transaction_id DESC LIMIT {safe_limit}'
        )
        return [{
            'id': stringify(row.get('transaction_id')),
            'accountNo': stringify(row.get('account_no')),
            'customerName': stringify(row.get('customer_name')),
            'branchCode': stringify(row.get('branch_code')),
            'type': stringify(row.get('txn_type')),
            'amount': stringify(row.get('amount')),
            'relatedAccount': stringify(row.get('related_account_no')),
            'date': stringify(row.get('txn_date')),
            'time': stringify(row.get('txn_time')),
            'channel': stringify(row.get('channel')),
            'reference': stringify(row.get('reference')),
            'status': stringify(row.get('status')),
            'fee': stringify(row.get('fee')),
            'balanceAfter': stringify(row.get('balance_after')),
            'performedBy': stringify(row.get('performed_by_username')),
            'note': stringify(row.get('note')),
        } for row in self.fetch_all(sql, tuple(params))]

    def load_audit_logs(self, limit=500):
        safe_limit = max(1, min(to_int(limit, 500), 1000))
        sql = (
            'SELECT audit_id, log_date, log_time, username, action, details, created_at '
            f'FROM audit_logs ORDER BY log_date DESC, log_time DESC, audit_id DESC LIMIT {safe_limit}'
        )
        return [{
            'id': stringify(row.get('audit_id')),
            'date': stringify(row.get('log_date')),
            'time': stringify(row.get('log_time')),
            'username': stringify(row.get('username')),
            'action': stringify(row.get('action')),
            'details': stringify(row.get('details')),
            'createdAt': stringify(row.get('created_at')),
        } for row in self.fetch_all(sql)]

    def enterprise_summary(self):
        def scalar(sql, params=None):
            rows = self.fetch_all(sql, params or ())
            if not rows:
                return 0
            return list(rows[0].values())[0] or 0

        branch_columns = self.get_table_columns('branches')
        cash_available = 0.0
        if 'cash_balance' in branch_columns:
            cash_available = float(scalar('SELECT COALESCE(SUM(cash_balance),0) AS value FROM branches'))

        return {
            'totalAccounts': int(scalar('SELECT COUNT(*) AS value FROM accounts')),
            'activeAccounts': int(scalar("SELECT COUNT(*) AS value FROM accounts WHERE status='Active'")),
            'frozenAccounts': int(scalar("SELECT COUNT(*) AS value FROM accounts WHERE status='Frozen'")),
            'highRiskAccounts': int(scalar("SELECT COUNT(*) AS value FROM accounts WHERE risk_rating='High'")),
            'pendingApprovals': int(scalar("SELECT COUNT(*) AS value FROM approval_requests WHERE status='Pending'")),
            'cashAvailable': cash_available,
            'todaysDeposits': float(scalar("SELECT COALESCE(SUM(amount),0) AS value FROM transactions WHERE txn_type='Deposit' AND txn_date=CURDATE()")),
            'todaysWithdrawals': float(scalar("SELECT COALESCE(SUM(amount),0) AS value FROM transactions WHERE txn_type='Withdrawal' AND txn_date=CURDATE()")),
            'todaysTransfers': float(scalar("SELECT COALESCE(SUM(amount),0) AS value FROM transactions WHERE txn_type='Transfer Out' AND txn_date=CURDATE()")),
            'auditLogCount': int(scalar('SELECT COUNT(*) AS value FROM audit_logs')),
        }

    def load_assignments(self):
        sql = (
            'SELECT employee_id, employee_name, city, branch_code, branch_name, assigned_at, description, status '
            'FROM employee_branch_assignments ORDER BY assigned_at, id'
        )
        return [{
            'employeeId': stringify(row.get('employee_id')),
            'employeeName': stringify(row.get('employee_name')),
            'city': stringify(row.get('city')),
            'branchCode': stringify(row.get('branch_code')),
            'branchName': stringify(row.get('branch_name')),
            'assignedDate': stringify(row.get('assigned_at')),
            'description': stringify(row.get('description')),
            'status': stringify(row.get('status')),
        } for row in self.fetch_all(sql)]

    def load_branch_assignments(self):
        return self.load_assignments()

    def assign_employee(self, assignment):
        employee_id = assignment.get('employeeId')
        branch_code = normalize_branch_code(assignment.get('branchCode'))
        with self.connect() as conn:
            with conn.cursor() as cur:
                cur.execute('SELECT full_name FROM employees WHERE employee_id=%s', (employee_id,))
                employee = cur.fetchone()
                if not employee:
                    raise ValueError(f'Employee {employee_id} does not exist')

                cur.execute('SELECT name, city FROM branches WHERE branch_code=%s', (branch_code,))
                branch = cur.fetchone()
                if not branch:
                    raise ValueError(f'Branch {branch_code} does not exist')

                cur.execute(
                    'UPDATE employee_branch_assignments SET status="Inactive" '
                    'WHERE employee_id=%s AND status="Active"',
                    (employee_id,),
                )
                cur.execute(
                    'INSERT INTO employee_branch_assignments '
                    '(employee_id, employee_name, city, branch_code, branch_name, assigned_at, description, status) '
                    'VALUES (%s, %s, %s, %s, %s, %s, %s, "Active")',
                    (
                        employee_id,
                        employee.get('full_name') or assignment.get('employeeName'),
                        branch.get('city') or assignment.get('city'),
                        branch_code,
                        branch.get('name') or assignment.get('branchName'),
                        to_datetime(assignment.get('assignedDate')) or datetime.now(),
                        assignment.get('description') or None,
                    ),
                )
            conn.commit()

    def remove_assignment(self, employee_id):
        self.execute(
            'UPDATE employee_branch_assignments SET status="Inactive" WHERE employee_id=%s AND status="Active"',
            (employee_id,),
        )


def get_storage():
    return MySQLStorage() if mysql_enabled() else None
