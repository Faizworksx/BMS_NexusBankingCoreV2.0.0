import os
import sys
import time
import threading
from decimal import Decimal
from pathlib import Path
from datetime import datetime, timedelta


ROOT_DIR = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT_DIR))


def load_environment_file(path):
    if not path.exists():
        return
    for raw_line in path.read_text(encoding='utf-8', errors='ignore').splitlines():
        line = raw_line.strip()
        if not line or line.startswith('#') or '=' not in line:
            continue
        key, value = line.split('=', 1)
        os.environ.setdefault(key.strip(), value.strip().strip('"').strip("'"))


load_environment_file(ROOT_DIR / '.env')

os.environ.setdefault('BMS_STORAGE', 'mysql')
if os.getenv('MYSQL_PASS') and not os.getenv('DB_PASSWORD'):
    os.environ.setdefault('DB_PASSWORD', os.getenv('MYSQL_PASS'))

from admin_panel.mysql_storage import get_storage, mysql_enabled
from admin_panel.security_utils import hash_password
import admin_panel.app as admin_app


if not mysql_enabled():
    raise SystemExit('BMS_STORAGE=mysql is required for feature regression testing.')

storage = get_storage()
if storage is None:
    raise SystemExit('MySQL storage is unavailable.')


now = datetime.now()
suffix = now.strftime('%m%d%H%M%S')
branch_code = f'F{suffix[-9:]}'
employee_id = f'E{suffix[-9:]}'
username = f'ft_user_{suffix}'
customer_id = f'C{suffix[-9:]}'
acc1 = f'FA{suffix}01'
acc2 = f'FA{suffix}02'
loan_id = f'FL{suffix}01'
fd_id = f'FD{suffix}01'
approval_id = f'APR{suffix}01'
setting_key = f'feature_test_{suffix}'
audit_id = f'LOG{suffix}01'
test_password = 'FeatureTest@2026'

checks = []


def check(name, condition, detail=''):
    if not condition:
        raise AssertionError(f'{name} failed' + (f': {detail}' if detail else ''))
    checks.append(name)
    print(f'PASS {name}', flush=True)


def fetch_scalar(sql, params=None):
    rows = storage.fetch_all(sql, params or ())
    if not rows:
        return None
    return list(rows[0].values())[0]


def cleanup():
    account_params = (acc1, acc2)
    cleanup_steps = [
        ('DELETE FROM transactions WHERE account_no IN (%s,%s)', account_params),
        ('DELETE FROM approval_requests WHERE id=%s OR account_no IN (%s,%s)', (approval_id, acc1, acc2)),
        ('DELETE FROM fixed_deposits WHERE fd_id=%s OR account_no IN (%s,%s)', (fd_id, acc1, acc2)),
        ('DELETE FROM loans WHERE loan_id=%s OR account_no IN (%s,%s)', (loan_id, acc1, acc2)),
        ('DELETE FROM accounts WHERE account_no IN (%s,%s)', account_params),
        ('DELETE FROM audit_logs WHERE audit_id=%s', (audit_id,)),
        ('DELETE FROM customers WHERE customer_id=%s', (customer_id,)),
        ('DELETE FROM employee_branch_assignments WHERE employee_id=%s OR branch_code=%s', (employee_id, branch_code)),
        ('DELETE FROM users WHERE username=%s', (username,)),
        ('DELETE FROM employees WHERE employee_id=%s', (employee_id,)),
        ('DELETE FROM branches WHERE branch_code=%s', (branch_code,)),
        ('DELETE FROM app_settings WHERE setting_key=%s', (setting_key,)),
    ]
    for sql, params in cleanup_steps:
        try:
            storage.execute(sql, params)
        except Exception as exc:
            print(f'Cleanup warning: {exc}')


def insert_customer_if_supported():
    tables = {list(row.values())[0] for row in storage.fetch_all('SHOW TABLES')}
    if 'customers' not in tables:
        return
    columns = storage.get_table_columns('customers')
    values = {
        'customer_id': customer_id,
        'full_name': 'Feature Test Customer',
        'mobile': '03009990000',
        'email': f'{customer_id.lower()}@test.local',
        'status': 'Active',
    }
    insert_columns = [column for column in values if column in columns]
    placeholders = ', '.join(['%s'] * len(insert_columns))
    storage.execute(
        f'INSERT INTO customers ({", ".join(insert_columns)}) VALUES ({placeholders})',
        tuple(values[column] for column in insert_columns),
    )


def seed_feature_data():
    cleanup()

    storage.save_branches([{
        'code': branch_code,
        'name': 'Feature Test Branch',
        'city': 'Karachi',
        'manager': 'Feature Manager',
        'address': 'Feature Street',
        'phone': '0210000000',
        'email': f'{branch_code.lower()}@test.local',
        'openingHours': '09:00-17:00',
        'status': 'Active',
        'targetDeposits': '500000',
        'targetLoans': '250000',
        'cashBalance': '100000',
        'isActive': '1',
        'workingHoursStart': '09:00',
        'workingHoursEnd': '17:00',
    }])

    storage.save_employees([{
        'code': employee_id,
        'name': 'Feature Test Employee',
        'middleName': 'QA',
        'cnic': f'9{suffix[-12:]}',
        'dob': '1995-01-01',
        'age': '31',
        'gender': 'Other',
        'department': 'Operations',
        'designation': 'QA Teller',
        'salary': '75000',
        'joiningDate': now.date().isoformat(),
        'phone': '03001112222',
        'email': f'{username}@test.local',
        'branch': branch_code,
        'status': 'Active',
        'failedAttempts': '0',
        'locked': '24',
        'mobile': '03001113333',
        'city': 'Karachi',
        'education': 'BS',
    }])

    salt = f'salt{suffix}'
    password_hash = hash_password(f'{username.lower()}:9999999999999:{salt}:{admin_app.APP_SECRET}:{test_password}')
    storage.save_users([{
        'username': username,
        'passwordHash': password_hash,
        'passwordSalt': salt,
        'department': '2',
        'role': '1',
        'displayName': 'Feature Test User',
        'employeeId': employee_id,
        'designation': 'QA Teller',
        'dob': '1995-01-01',
        'cnic': '9999999999999',
        'branchCode': branch_code,
        'phone': '03001112222',
        'email': f'{username}@test.local',
        'status': 'Active',
        'lastLogin': '',
        'failedAttempts': '0',
        'locked': '0',
        'passwordHistory': password_hash,
        'employeePinHash': '',
        'dailyLimit': '250000',
    }])

    insert_customer_if_supported()

    open_date = now.date().isoformat()
    storage.execute(
        'INSERT INTO accounts (account_no, customer_id, name, cnic, mobile, email, branch_code, branch_name, '
        'account_type, status, balance, open_date, kyc_status, risk_rating, account_officer_username) '
        'VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (acc1, customer_id, 'Feature Test Customer', '9999999999999', '03009990000',
         f'{customer_id.lower()}@test.local', branch_code, 'Feature Test Branch',
         'Savings', 'Active', Decimal('1000.00'), open_date, 'Verified', 'Low', username),
    )
    storage.execute(
        'INSERT INTO accounts (account_no, customer_id, name, cnic, mobile, email, branch_code, branch_name, '
        'account_type, status, balance, open_date, kyc_status, risk_rating, account_officer_username) '
        'VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (acc2, customer_id, 'Feature Test Customer', '9999999999999', '03009990000',
         f'{customer_id.lower()}@test.local', branch_code, 'Feature Test Branch',
         'Current', 'Active', Decimal('500.00'), open_date, 'Verified', 'Low', username),
    )

    storage.execute(
        'INSERT INTO audit_logs (audit_id, log_date, log_time, username, action, details) '
        'VALUES (%s,%s,%s,%s,%s,%s)',
        (audit_id, open_date, now.time().strftime('%H:%M:%S'), username, 'FEATURE_TEST', 'Feature regression audit log'),
    )


def run_storage_feature_tests():
    branches = storage.load_branches()
    check('branch create/load', any(b.get('code') == branch_code for b in branches))

    employees = storage.load_employees()
    check('employee create/load', any(e.get('code') == employee_id for e in employees))

    users = storage.load_users()
    check('user create/load', any(u.get('username') == username for u in users))

    storage.assign_employee({
        'employeeId': employee_id,
        'employeeName': 'Feature Test Employee',
        'city': 'Karachi',
        'branchCode': branch_code,
        'branchName': 'Feature Test Branch',
        'assignedDate': now,
        'description': 'Feature regression assignment',
    })
    assignments = storage.load_assignments()
    check('employee branch assignment', any(a.get('employeeId') == employee_id and a.get('status') == 'Active' for a in assignments))

    storage.remove_assignment(employee_id)
    assignments = storage.load_assignments()
    check('employee assignment removal', not any(a.get('employeeId') == employee_id and a.get('status') == 'Active' for a in assignments))

    storage.save_settings({setting_key: '<b>safe-value</b>'})
    settings = storage.load_settings()
    check('settings save/load and sanitization', settings.get(setting_key) == 'safe-value')

    accounts = storage.load_accounts({'accountNo': acc1}, limit=10)
    check('account search/filter', len(accounts) == 1 and accounts[0].get('accountNo') == acc1)

    txn_date = now.date().isoformat()
    txn_time = now.time().strftime('%H:%M:%S')

    storage.execute('UPDATE accounts SET balance=balance+%s WHERE account_no=%s', (Decimal('250.00'), acc1))
    new_balance = fetch_scalar('SELECT balance FROM accounts WHERE account_no=%s', (acc1,))
    storage.execute(
        'INSERT INTO transactions (transaction_id, account_no, txn_type, amount, txn_date, txn_time, channel, '
        'status, fee, balance_after, performed_by_username, reference, note) '
        'VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (f'TD{suffix}01', acc1, 'Deposit', Decimal('250.00'), txn_date, txn_time, 'Branch',
         'Posted', Decimal('0.00'), new_balance, username, 'feature-deposit', 'Feature deposit'),
    )

    transfer_amount = Decimal('125.00')
    storage.execute('UPDATE accounts SET balance=balance-%s WHERE account_no=%s', (transfer_amount, acc1))
    bal1 = fetch_scalar('SELECT balance FROM accounts WHERE account_no=%s', (acc1,))
    storage.execute('UPDATE accounts SET balance=balance+%s WHERE account_no=%s', (transfer_amount, acc2))
    bal2 = fetch_scalar('SELECT balance FROM accounts WHERE account_no=%s', (acc2,))
    storage.execute(
        'INSERT INTO transactions (transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, '
        'channel, status, fee, balance_after, performed_by_username, reference, note) '
        'VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (f'TO{suffix}01', acc1, 'Transfer Out', transfer_amount, acc2, txn_date, txn_time,
         'Branch', 'Posted', Decimal('0.00'), bal1, username, 'feature-transfer-out', 'Feature transfer out'),
    )
    storage.execute(
        'INSERT INTO transactions (transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, '
        'channel, status, fee, balance_after, performed_by_username, reference, note) '
        'VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (f'TI{suffix}01', acc2, 'Transfer In', transfer_amount, acc1, txn_date, txn_time,
         'Branch', 'Posted', Decimal('0.00'), bal2, username, 'feature-transfer-in', 'Feature transfer in'),
    )
    transactions = storage.load_transactions({'accountNo': acc1}, limit=20)
    check('deposit/transfer transaction load', any(t.get('type') == 'Deposit' for t in transactions) and any(t.get('type') == 'Transfer Out' for t in transactions))

    principal = Decimal('2000.00')
    storage.execute(
        'INSERT INTO loans (loan_id, account_no, customer_id, customer_name, loan_type, principal_amount, annual_rate, '
        'term_months, emi_amount, outstanding_amount, status, purpose, collateral, applied_date, approved_date, approved_by_username) '
        'VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (loan_id, acc1, customer_id, 'Feature Test Customer', 'Personal Loan', principal, Decimal('10.00'),
         12, Decimal('175.83'), principal, 'Active', 'Feature test', 'Test collateral', now, now, username),
    )
    check('loan create/load', fetch_scalar('SELECT COUNT(*) FROM loans WHERE loan_id=%s AND status=%s', (loan_id, 'Active')) == 1)

    fd_principal = Decimal('300.00')
    storage.execute('UPDATE accounts SET balance=balance-%s WHERE account_no=%s', (fd_principal, acc1))
    storage.execute(
        'INSERT INTO fixed_deposits (fd_id, account_no, customer_id, customer_name, principal_amount, annual_rate, '
        'term_months, maturity_amount, start_date, maturity_date, status) '
        'VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (fd_id, acc1, customer_id, 'Feature Test Customer', fd_principal, Decimal('8.00'), 12,
         Decimal('324.00'), now.date(), (now + timedelta(days=365)).date(), 'Active'),
    )
    check('fixed deposit create/load', fetch_scalar('SELECT COUNT(*) FROM fixed_deposits WHERE fd_id=%s AND status=%s', (fd_id, 'Active')) == 1)

    storage.execute(
        'INSERT INTO approval_requests (id, request_type, account_no, related_account_no, amount, fee, note, '
        'requested_by_username, requested_at, status, branch_code) '
        'VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (approval_id, 'Withdrawal', acc1, None, Decimal('50.00'), Decimal('0.00'),
         'Feature approval', username, now, 'Pending', branch_code),
    )
    summary = storage.enterprise_summary()
    check('approval queue summary', summary.get('pendingApprovals', 0) >= 1)
    check('enterprise dashboard summary', summary.get('totalAccounts', 0) >= 2 and summary.get('cashAvailable', 0) >= 0)

    audit_logs = storage.load_audit_logs(limit=50)
    check('audit log load', any(log.get('id') == audit_id for log in audit_logs))


def run_concurrent_transaction_test():
    start_balance = Decimal(str(fetch_scalar('SELECT balance FROM accounts WHERE account_no=%s', (acc2,))))
    worker_count = 5
    amount = Decimal('10.00')
    errors = []

    def worker(index):
        try:
            with storage.connect() as conn:
                with conn.cursor() as cur:
                    cur.execute('UPDATE accounts SET balance=balance+%s WHERE account_no=%s', (amount, acc2))
                    cur.execute('SELECT balance FROM accounts WHERE account_no=%s', (acc2,))
                    balance_after = cur.fetchone()['balance']
                    cur.execute(
                        'INSERT INTO transactions (transaction_id, account_no, txn_type, amount, txn_date, txn_time, channel, '
                        'status, fee, balance_after, performed_by_username, reference, note) '
                        'VALUES (%s,%s,%s,%s,CURDATE(),CURTIME(),%s,%s,%s,%s,%s,%s,%s)',
                        (f'TC{suffix}{index:02d}', acc2, 'Deposit', amount, 'Branch', 'Posted',
                         Decimal('0.00'), balance_after, username, f'concurrent-{index}', 'Concurrent feature test'),
                    )
                conn.commit()
        except Exception as exc:
            errors.append(exc)

    threads = [threading.Thread(target=worker, args=(index,)) for index in range(worker_count)]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()

    if errors:
        raise errors[0]

    final_balance = Decimal(str(fetch_scalar('SELECT balance FROM accounts WHERE account_no=%s', (acc2,))))
    expected = start_balance + (amount * worker_count)
    check('concurrent deposits consistency', final_balance == expected, f'expected {expected}, got {final_balance}')


def login_admin(client):
    admin_password = os.getenv('BMS_INITIAL_ADMIN_PASSWORD')
    if not admin_password:
        raise AssertionError('BMS_INITIAL_ADMIN_PASSWORD is required for admin route testing.')
    response = client.post('/login', data={'username': 'admin', 'password': admin_password}, follow_redirects=False)
    check('admin login', response.status_code in (302, 303), f'status {response.status_code}')


def current_csrf_token(client):
    client.get('/dashboard')
    with client.session_transaction() as sess:
        token = sess.get('_csrf_token')
    if not token:
        raise AssertionError('CSRF token was not created after login.')
    return token


def run_web_feature_tests():
    app = admin_app.app
    app.config['TESTING'] = True
    with app.test_client() as client:
        check('health endpoint', client.get('/health').status_code == 200)
        check('healthz endpoint', client.get('/healthz').status_code == 200)
        check('protected dashboard redirects', client.get('/dashboard').status_code in (302, 303))
        injection = client.post('/login', data={'username': "admin' OR '1'='1", 'password': 'anything'}, follow_redirects=False)
        check('sql injection login rejected', injection.status_code == 200)
        login_admin(client)
        csrf_headers = {'X-CSRF-Token': current_csrf_token(client)}

        for path in (
            '/dashboard',
            '/users',
            '/employees',
            '/manage_branches',
            '/assign_employee_branch',
            '/settings',
            '/user/new',
            '/employee/new',
            '/branch/new',
            '/import/users',
            '/import/employees',
        ):
            response = client.get(path)
            check(f'html route {path}', response.status_code == 200, f'status {response.status_code}')

        api_expectations = {
            '/api/employees/all': 'employees',
            '/api/branches/all': 'branches',
            f'/api/branches/city/Karachi': 'branches',
            f'/api/accounts?accountNo={acc1}': 'accounts',
            f'/api/transactions?accountNo={acc1}': 'transactions',
            '/api/audit_logs?limit=50': 'auditLogs',
            '/api/enterprise/dashboard': 'summary',
            '/api/employee_branch_assignments': 'assignments',
        }
        for path, key in api_expectations.items():
            response = client.get(path)
            check(f'api route {path}', response.status_code == 200, f'status {response.status_code}')
            data = response.get_json()
            check(f'api payload {path}', data and data.get('success') is True and key in data)

        assign_response = client.post('/api/assign_employee_branch', json={
            'employeeId': employee_id,
            'employeeName': 'Feature Test Employee',
            'city': 'Karachi',
            'branchCode': branch_code,
            'assignmentDate': now.isoformat(sep=' '),
            'description': 'API assignment feature test',
        }, headers=csrf_headers)
        assign_data = assign_response.get_json()
        check(
            'api assign employee branch',
            assign_response.status_code == 200 and assign_data and assign_data.get('success') is True,
            f'status={assign_response.status_code}, payload={assign_data}',
        )

        delete_response = client.delete(f'/api/employee_branch_assignments/{employee_id}', headers=csrf_headers)
        delete_data = delete_response.get_json()
        check(
            'api remove employee branch assignment',
            delete_response.status_code == 200 and delete_data and delete_data.get('success') is True,
            f'status={delete_response.status_code}, payload={delete_data}',
        )

        export_response = client.get('/export/users')
        check('users CSV export', export_response.status_code == 200 and 'text/csv' in export_response.content_type)

        settings_payload = dict(admin_app.read_settings())
        settings_payload['csrf_token'] = csrf_headers['X-CSRF-Token']
        settings_response = client.post('/settings', data=settings_payload, follow_redirects=False)
        settings_body = settings_response.get_data(as_text=True)
        check(
            'settings POST',
            settings_response.status_code == 200 and 'Settings saved successfully' in settings_body,
            f'status={settings_response.status_code}',
        )


def main():
    try:
        seed_feature_data()
        run_storage_feature_tests()
        run_concurrent_transaction_test()
        run_web_feature_tests()
        print(f'Feature regression completed successfully: {len(checks)} checks passed')
    except Exception as exc:
        print(f'Feature regression failed: {exc}')
        raise
    finally:
        cleanup()
        print('Temporary feature regression data cleaned up')


if __name__ == '__main__':
    main()
