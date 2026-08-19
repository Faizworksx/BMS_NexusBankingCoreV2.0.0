import sys
from pathlib import Path
from datetime import date, datetime
import random
# Ensure package path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os
import getpass

ROOT_DIR = Path(__file__).resolve().parents[2]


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

# Prompt for DB credentials if not set in environment so this script can run non-destructively
DB_HOST = os.getenv('DB_HOST') or os.getenv('MYSQL_HOST') or input('DB Host [localhost]: ') or 'localhost'
DB_PORT = os.getenv('DB_PORT') or os.getenv('MYSQL_PORT') or input('DB Port [3306]: ') or '3306'
DB_USER = os.getenv('DB_USER') or os.getenv('MYSQL_USER') or input('DB User [nexus_app]: ') or 'nexus_app'
DB_NAME = os.getenv('DB_NAME') or os.getenv('MYSQL_DB') or os.getenv('MYSQL_DATABASE') or input('DB Name [nexus_bms]: ') or 'nexus_bms'

# Securely prompt for password if not already present in env
if not (os.getenv('DB_PASSWORD') or os.getenv('MYSQL_PASSWORD') or os.getenv('MYSQL_PASS')):
    pw = getpass.getpass('DB Password (input hidden, press Enter for blank): ')
    if pw:
        os.environ['DB_PASSWORD'] = pw

# Export chosen values into environment for mysql_storage to read
os.environ['DB_HOST'] = DB_HOST
os.environ['DB_PORT'] = DB_PORT
os.environ['DB_USER'] = DB_USER
os.environ['DB_NAME'] = DB_NAME

from mysql_storage import get_storage, mysql_enabled

if not mysql_enabled():
    print('MySQL storage not enabled; aborting')
    sys.exit(1)

storage = get_storage()
if storage is None:
    print('Storage unavailable')
    sys.exit(1)

now = datetime.now()
uid = now.strftime('%Y%m%d%H%M%S')

cust_id = f'C{uid[-9:]}'
acc1 = f'A{uid}01'
acc2 = f'A{uid}02'
loan_id = f'L{uid}01'
txn_prefix = uid


def cleanup_test_data():
    """Remove only records created by this workflow run."""
    storage.execute(
        'DELETE FROM transactions WHERE account_no IN (%s,%s)',
        (acc1, acc2)
    )
    storage.execute('DELETE FROM loans WHERE loan_id=%s', (loan_id,))
    storage.execute(
        'DELETE FROM accounts WHERE account_no IN (%s,%s)',
        (acc1, acc2)
    )
    storage.execute('DELETE FROM customers WHERE customer_id=%s', (cust_id,))


try:
    print('Creating test customer:', cust_id)
    storage.execute(
        'INSERT INTO customers (customer_id, full_name, mobile, email, status) VALUES (%s,%s,%s,%s,%s)',
        (cust_id, 'Auto Test User', '03000000000', f'{cust_id}@test.local', 'Active')
    )

    open_date = now.date().isoformat()
    print('Ensuring Head Office branch exists')
    storage.execute(
        'INSERT INTO branches (branch_code, name, city, address, phone, manager, email, opening_hours, status, target_deposits, target_loans) VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s) ON DUPLICATE KEY UPDATE name=VALUES(name)',
        ('HO', 'Head Office', 'Islamabad', 'Main Office', '051-1111111', 'Branch Manager', 'ho@example.com', '09:00-17:00', 'Active', 1000000.00, 500000.00)
    )

    # Ensure a local test user exists so transaction FK constraints pass
    print('Ensuring test user exists')
    storage.execute(
        'INSERT INTO users (username, password_hash, password_salt, role_id, full_name, status) VALUES (%s,%s,%s,%s,%s,%s) ON DUPLICATE KEY UPDATE full_name=VALUES(full_name), status=VALUES(status)',
        ('testbot', 'placeholder_hash', 'placeholder_salt', 1, 'Test Bot', 'Active')
    )

    print('Creating account 1:', acc1)
    storage.execute(
        'INSERT INTO accounts (account_no, customer_id, name, branch_code, branch_name, account_type, status, balance, open_date) VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (acc1, cust_id, 'Auto Test User', 'HO', 'Head Office', 'Savings', 'Active', 0.00, open_date)
    )

    print('Creating account 2:', acc2)
    if acc2 == acc1:
        acc2 = acc1 + 'B'
        acc2 = acc2[:20]
    storage.execute(
        'INSERT INTO accounts (account_no, customer_id, name, branch_code, branch_name, account_type, status, balance, open_date) VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (acc2, cust_id, 'Auto Test User', 'HO', 'Head Office', 'Savings', 'Active', 0.00, open_date)
    )

    # Opening deposit into acc1
    txn1 = 'T' + txn_prefix + '01'
    amount1 = 1000.00
    print('Posting opening deposit to', acc1, amount1)
    storage.execute(
        'INSERT INTO transactions (transaction_id, account_no, txn_type, amount, txn_date, txn_time, channel, status, fee, balance_after, performed_by_username, reference) VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        (txn1, acc1, 'Opening Deposit', amount1, open_date, now.time().strftime('%H:%M:%S'), 'Branch', 'Posted', 0.00, amount1, None, 'Opening deposit')
    )
    storage.execute('UPDATE accounts SET balance=balance+%s WHERE account_no=%s', (amount1, acc1))

    # Deposit
    txn2 = 'T' + txn_prefix + '02'
    amount2 = 500.00
    print('Posting deposit to', acc1, amount2)
    # compute new balance
    rows = storage.fetch_all('SELECT balance FROM accounts WHERE account_no=%s', (acc1,))
    bal = float(rows[0]['balance']) if rows else 0.0
    newbal = bal + amount2
    storage.execute(
        'INSERT INTO transactions (transaction_id, account_no, txn_type, amount, txn_date, txn_time, channel, status, fee, balance_after, performed_by_username, reference) VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
        ('T' + txn_prefix + '02', acc1, 'Deposit', amount2, open_date, now.time().strftime('%H:%M:%S'), 'Branch', 'Posted', 0.00, newbal, 'testbot', 'Deposit test')
    )
    storage.execute('UPDATE accounts SET balance=balance+%s WHERE account_no=%s', (amount2, acc1))

    # Transfer from acc1 to acc2
    transfer_amt = 300.00
    print('Performing transfer', transfer_amt, 'from', acc1, 'to', acc2)
    # debit
    rows = storage.fetch_all('SELECT balance FROM accounts WHERE account_no=%s', (acc1,))
    bal1 = float(rows[0]['balance'])
    if bal1 < transfer_amt:
        raise RuntimeError('Insufficient funds for transfer')
    newbal1 = bal1 - transfer_amt
    storage.execute('INSERT INTO transactions (transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, channel, status, fee, balance_after, performed_by_username, reference) VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
                    ('T' + txn_prefix + '03', acc1, 'Transfer Out', transfer_amt, acc2, open_date, now.time().strftime('%H:%M:%S'), 'Branch', 'Posted', 0.00, newbal1, 'testbot', 'Transfer out to acc2'))
    storage.execute('UPDATE accounts SET balance=balance-%s WHERE account_no=%s', (transfer_amt, acc1))
    # credit
    rows2 = storage.fetch_all('SELECT balance FROM accounts WHERE account_no=%s', (acc2,))
    bal2 = float(rows2[0]['balance'])
    newbal2 = bal2 + transfer_amt
    storage.execute('INSERT INTO transactions (transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, channel, status, fee, balance_after, performed_by_username, reference) VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
                    ('T' + txn_prefix + '04', acc2, 'Transfer In', transfer_amt, acc1, open_date, now.time().strftime('%H:%M:%S'), 'Branch', 'Posted', 0.00, newbal2, 'testbot', 'Transfer in from acc1'))
    storage.execute('UPDATE accounts SET balance=balance+%s WHERE account_no=%s', (transfer_amt, acc2))

    # Loan creation and disbursal
    print('Creating loan', loan_id)
    principal = 2000.00
    annual_rate = 10.0
    term_months = 12
    emi = round((principal * (annual_rate/100) / 12) / (1 - (1 + (annual_rate/100)/12) ** (-term_months)), 2)
    storage.execute('INSERT INTO loans (loan_id, account_no, customer_id, customer_name, loan_type, principal_amount, annual_rate, term_months, emi_amount, outstanding_amount, status, applied_date) VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
                    (loan_id, acc1, cust_id, 'Auto Test User', 'Personal', principal, annual_rate, term_months, emi, principal, 'Approved', open_date))
    # Disburse to account as a credit
    disb_txn = 'T' + txn_prefix + '05'
    rows = storage.fetch_all('SELECT balance FROM accounts WHERE account_no=%s', (acc1,))
    bal3 = float(rows[0]['balance'])
    newbal3 = bal3 + principal
    storage.execute('INSERT INTO transactions (transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, channel, status, fee, balance_after, performed_by_username, reference) VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s)',
                    (disb_txn, acc1, 'Loan Payment', principal, acc2, open_date, now.time().strftime('%H:%M:%S'), 'Branch', 'Posted', 0.00, newbal3, 'testbot', 'Loan disbursal'))
    storage.execute('UPDATE accounts SET balance=balance+%s WHERE account_no=%s', (principal, acc1))
    storage.execute('UPDATE loans SET outstanding_amount=%s, status=%s, approved_date=%s, approved_by_username=%s WHERE loan_id=%s', (principal, 'Active', open_date, 'testbot', loan_id))

    print('Workflow test completed successfully')

    # Verify final balances
    rows_final = storage.fetch_all('SELECT account_no, balance FROM accounts WHERE account_no IN (%s,%s)', (acc1, acc2))
    for r in rows_final:
        print('Account', r['account_no'], 'balance=', r['balance'])

    cleanup_test_data()
    print('Temporary workflow data cleaned up')

except Exception as e:
    print('Workflow test failed:', e)
    try:
        cleanup_test_data()
        print('Temporary workflow data cleaned up after failure')
    except Exception as cleanup_error:
        print('Workflow cleanup failed:', cleanup_error)
    sys.exit(2)

sys.exit(0)
