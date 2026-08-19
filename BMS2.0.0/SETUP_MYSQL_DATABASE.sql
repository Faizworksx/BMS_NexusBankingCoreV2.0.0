-- ============================================================================
-- Nexus Banking Core - MySQL Database Schema
-- ============================================================================
-- This script creates the complete database schema for Nexus Banking Core
-- with all tables for branches, users, accounts, transactions, loans, etc.
-- ============================================================================

-- Create the database
CREATE DATABASE IF NOT EXISTS nexus_bms
CHARACTER SET utf8mb4 
COLLATE utf8mb4_unicode_ci;

USE nexus_bms;

-- ============================================================================
-- BRANCHES TABLE
-- ============================================================================
CREATE TABLE IF NOT EXISTS branches (
    branch_code VARCHAR(10) NOT NULL PRIMARY KEY,
    name VARCHAR(100) NOT NULL,
    city VARCHAR(50),
    address TEXT,
    phone VARCHAR(20),
    manager VARCHAR(100),
    email VARCHAR(100),
    opening_hours VARCHAR(50),
    status VARCHAR(20) DEFAULT 'Active',
    target_deposits DECIMAL(15,2) DEFAULT 0.00,
    target_loans DECIMAL(15,2) DEFAULT 0.00,
    cash_balance DECIMAL(15,2) DEFAULT 1000000.00,
    is_active TINYINT DEFAULT 1,
    working_hours_start VARCHAR(5) DEFAULT '09:00',
    working_hours_end VARCHAR(5) DEFAULT '17:00',
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
    INDEX idx_city (city),
    INDEX idx_manager (manager)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- ============================================================================
-- USERS TABLE (System Users/Employees)
-- ============================================================================
CREATE TABLE IF NOT EXISTS users (
    username VARCHAR(50) NOT NULL PRIMARY KEY,
    password_hash VARCHAR(255) NOT NULL,
    password_salt VARCHAR(50),
    role_id INT DEFAULT 0,
    department INT DEFAULT 0,
    full_name VARCHAR(100),
    employee_id VARCHAR(20),
    designation VARCHAR(100),
    dob DATE,
    cnic VARCHAR(20),
    branch_code VARCHAR(10),
    phone VARCHAR(20),
    email VARCHAR(100),
    status VARCHAR(20) DEFAULT 'Active',
    last_login DATETIME,
    failed_attempts INT DEFAULT 0,
    locked INT DEFAULT 0,
    password_history TEXT,
    employee_pin_hash VARCHAR(255),
    daily_limit DECIMAL(15,2) DEFAULT 100000.00,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
    FOREIGN KEY (branch_code) REFERENCES branches(branch_code),
    INDEX idx_email (email),
    INDEX idx_status (status),
    INDEX idx_department (department)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- ============================================================================
-- ACCOUNTS TABLE
-- ============================================================================
CREATE TABLE IF NOT EXISTS accounts (
    account_no VARCHAR(20) NOT NULL PRIMARY KEY,
    customer_id VARCHAR(20),
    name VARCHAR(100) NOT NULL,
    joint_name VARCHAR(100),
    father_name VARCHAR(100),
    dob DATE,
    age INT,
    gender VARCHAR(20),
    cnic VARCHAR(20),
    mobile VARCHAR(20),
    email VARCHAR(100),
    address TEXT,
    balance DECIMAL(15,2) DEFAULT 0.00,
    account_type VARCHAR(30),
    status VARCHAR(20) DEFAULT 'Active',
    open_date DATE,
    branch_code VARCHAR(10),
    branch_name VARCHAR(100),
    nominee_name VARCHAR(100),
    nominee_relation VARCHAR(50),
    nominee_cnic VARCHAR(20),
    source_of_income VARCHAR(100),
    occupation VARCHAR(100),
    company_name VARCHAR(100),
    business_name VARCHAR(100),
    business_type VARCHAR(50),
    annual_income DECIMAL(15,2),
    purpose TEXT,
    cheque_book_requested INT DEFAULT 0,
    atm_card_no VARCHAR(20),
    atm_pin INT,
    atm_status VARCHAR(20) DEFAULT 'Not Issued',
    national_tax_number VARCHAR(30),
    kyc_status VARCHAR(20) DEFAULT 'Pending',
    risk_rating VARCHAR(20) DEFAULT 'Low',
    pep_status VARCHAR(20) DEFAULT 'No',
    account_officer_username VARCHAR(50),
    last_kyc_review DATE,
    last_updated TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
    freeze_reason TEXT,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    FOREIGN KEY (branch_code) REFERENCES branches(branch_code),
    FOREIGN KEY (account_officer_username) REFERENCES users(username),
    INDEX idx_customer_name (name),
    INDEX idx_cnic (cnic),
    INDEX idx_status (status),
    INDEX idx_kyc_status (kyc_status),
    INDEX idx_balance (balance)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- ============================================================================
-- TRANSACTIONS TABLE
-- ============================================================================
CREATE TABLE IF NOT EXISTS transactions (
    transaction_id VARCHAR(30) NOT NULL PRIMARY KEY,
    account_no VARCHAR(20) NOT NULL,
    txn_type VARCHAR(30),
    amount DECIMAL(15,2),
    related_account_no VARCHAR(20),
    txn_date DATE,
    txn_time TIME,
    note TEXT,
    performed_by_username VARCHAR(50),
    channel VARCHAR(30),
    reference VARCHAR(50),
    status VARCHAR(20) DEFAULT 'Posted',
    fee DECIMAL(15,2) DEFAULT 0.00,
    balance_after DECIMAL(15,2),
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    FOREIGN KEY (account_no) REFERENCES accounts(account_no),
    FOREIGN KEY (performed_by_username) REFERENCES users(username),
    INDEX idx_account_date (account_no, txn_date),
    INDEX idx_transaction_date (txn_date),
    INDEX idx_status (status)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- ============================================================================
-- APPROVAL REQUESTS TABLE
-- ============================================================================
CREATE TABLE IF NOT EXISTS approval_requests (
    id VARCHAR(30) NOT NULL PRIMARY KEY,
    request_type VARCHAR(50),
    account_no VARCHAR(20),
    related_account_no VARCHAR(20),
    amount DECIMAL(15,2) DEFAULT 0.00,
    fee DECIMAL(15,2) DEFAULT 0.00,
    note TEXT,
    requested_by_username VARCHAR(50) NOT NULL,
    requested_at DATETIME,
    status VARCHAR(20) DEFAULT 'Pending',
    checked_by_username VARCHAR(50),
    checked_at DATETIME,
    decision_note TEXT,
    branch_code VARCHAR(10),
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
    FOREIGN KEY (account_no) REFERENCES accounts(account_no),
    FOREIGN KEY (requested_by_username) REFERENCES users(username),
    FOREIGN KEY (checked_by_username) REFERENCES users(username),
    INDEX idx_status (status),
    INDEX idx_requested_at (requested_at)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- ============================================================================
-- LOANS TABLE
-- ============================================================================
CREATE TABLE IF NOT EXISTS loans (
    loan_id VARCHAR(30) NOT NULL PRIMARY KEY,
    account_no VARCHAR(20),
    customer_id VARCHAR(20),
    customer_name VARCHAR(100),
    loan_type VARCHAR(50),
    principal_amount DECIMAL(15,2),
    annual_rate DECIMAL(5,2),
    term_months INT,
    emi_amount DECIMAL(15,2),
    outstanding_amount DECIMAL(15,2),
    status VARCHAR(20) DEFAULT 'Pending',
    purpose TEXT,
    collateral TEXT,
    applied_date DATETIME,
    approved_date DATETIME,
    approved_by_username VARCHAR(50),
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
    FOREIGN KEY (account_no) REFERENCES accounts(account_no),
    FOREIGN KEY (approved_by_username) REFERENCES users(username),
    INDEX idx_status (status),
    INDEX idx_account_no (account_no),
    INDEX idx_applied_date (applied_date)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- ============================================================================
-- FIXED DEPOSITS TABLE
-- ============================================================================
CREATE TABLE IF NOT EXISTS fixed_deposits (
    fd_id VARCHAR(30) NOT NULL PRIMARY KEY,
    account_no VARCHAR(20),
    customer_id VARCHAR(20),
    customer_name VARCHAR(100),
    principal_amount DECIMAL(15,2),
    annual_rate DECIMAL(5,2),
    term_months INT,
    maturity_amount DECIMAL(15,2),
    start_date DATE,
    maturity_date DATE,
    status VARCHAR(20) DEFAULT 'Active',
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
    FOREIGN KEY (account_no) REFERENCES accounts(account_no),
    INDEX idx_status (status),
    INDEX idx_account_no (account_no),
    INDEX idx_maturity_date (maturity_date)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- ============================================================================
-- EMPLOYEES TABLE
-- ============================================================================
CREATE TABLE IF NOT EXISTS employees (
    employee_id VARCHAR(20) NOT NULL PRIMARY KEY,
    full_name VARCHAR(100) NOT NULL,
    father_name VARCHAR(100),
    cnic VARCHAR(20) UNIQUE,
    dob DATE,
    age INT,
    gender VARCHAR(20),
    department VARCHAR(50),
    designation VARCHAR(100),
    salary DECIMAL(15,2),
    joining_date DATE,
    phone VARCHAR(20),
    email VARCHAR(100),
    address TEXT,
    status VARCHAR(20) DEFAULT 'Active',
    leaves_taken INT DEFAULT 0,
    total_leaves INT DEFAULT 24,
    attendance DECIMAL(5,2) DEFAULT 100.00,
    emergency_contact VARCHAR(100),
    blood_group VARCHAR(50),
    qualification VARCHAR(100),
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
    INDEX idx_email (email),
    INDEX idx_status (status),
    INDEX idx_department (department)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- ============================================================================
-- AUDIT LOGS TABLE
-- ============================================================================
CREATE TABLE IF NOT EXISTS audit_logs (
    audit_id VARCHAR(30) NOT NULL PRIMARY KEY,
    log_date DATE,
    log_time TIME,
    username VARCHAR(50),
    action VARCHAR(255),
    details TEXT,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    FOREIGN KEY (username) REFERENCES users(username),
    INDEX idx_date_user (log_date, username),
    INDEX idx_action (action)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- ============================================================================
-- OPERATIONAL LOGGING TABLES
-- ============================================================================
CREATE TABLE IF NOT EXISTS wal_log (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
    status VARCHAR(30) NOT NULL,
    operation VARCHAR(100) NOT NULL,
    source_module VARCHAR(100),
    details TEXT,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    INDEX idx_wal_created_at (created_at),
    INDEX idx_wal_status (status)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS data_checksums (
    file_name VARCHAR(150) NOT NULL PRIMARY KEY,
    checksum VARCHAR(64) NOT NULL,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS app_settings (
    setting_key VARCHAR(100) NOT NULL PRIMARY KEY,
    setting_value TEXT,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

INSERT INTO app_settings (setting_key, setting_value) VALUES
('app_name', 'Nexus Banking System'),
('app_version', '2.0.0'),
('app_build', '20260704'),
('app_credit', 'Spearheaded By Eclipse Core Collective'),
('app_edition', 'Enterprise MySQL'),
('require_admin_login', 'true'),
('enable_network_access', 'true'),
('network_port', '3306'),
('allow_remote_clients', 'true'),
('maintenance_mode', 'false'),
('feature_loans', 'true'),
('feature_fixed_deposits', 'true')
ON DUPLICATE KEY UPDATE setting_value=VALUES(setting_value);

CREATE TABLE IF NOT EXISTS employee_branch_assignments (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
    employee_id VARCHAR(20) NOT NULL,
    employee_name VARCHAR(100),
    city VARCHAR(50),
    branch_code VARCHAR(10),
    branch_name VARCHAR(100),
    assigned_at DATETIME,
    description TEXT,
    status VARCHAR(20) DEFAULT 'Active',
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    INDEX idx_assignment_employee (employee_id, status),
    INDEX idx_assignment_branch (branch_code, status)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS employee_login_master (
    username VARCHAR(50) NOT NULL PRIMARY KEY,
    legacy_password VARCHAR(255),
    department INT DEFAULT 0,
    role_id INT DEFAULT 0,
    full_name VARCHAR(100),
    employee_id VARCHAR(20),
    dob DATE,
    cnic VARCHAR(20),
    branch_code VARCHAR(10),
    phone VARCHAR(20),
    email VARCHAR(100),
    migrated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    INDEX idx_login_master_employee (employee_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS corrupt_records (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
    detected_at DATETIME,
    issue_type VARCHAR(100),
    source_file VARCHAR(150),
    expected_value TEXT,
    actual_value TEXT,
    raw_details TEXT,
    migrated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    INDEX idx_corrupt_source (source_file),
    INDEX idx_corrupt_detected_at (detected_at)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS data_version (
    id TINYINT NOT NULL PRIMARY KEY DEFAULT 1,
    version_number BIGINT NOT NULL DEFAULT 0,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS export_logs (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
    bundle_name VARCHAR(255) NOT NULL,
    category VARCHAR(100),
    details TEXT,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    INDEX idx_export_created_at (created_at)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS sync_log (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
    machine VARCHAR(100),
    timestamp DATETIME,
    status VARCHAR(50),
    details TEXT,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    INDEX idx_sync_timestamp (timestamp),
    INDEX idx_sync_status (status)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- ============================================================================
-- SAFE MIGRATIONS FOR EXISTING DATABASES
-- ============================================================================

DELIMITER $$

DROP PROCEDURE IF EXISTS add_column_if_missing $$
CREATE PROCEDURE add_column_if_missing(
    IN table_name_param VARCHAR(64),
    IN column_name_param VARCHAR(64),
    IN alter_sql_param TEXT
)
BEGIN
    IF NOT EXISTS (
        SELECT 1
        FROM information_schema.columns
        WHERE table_schema = DATABASE()
          AND table_name = table_name_param
          AND column_name = column_name_param
    ) THEN
        SET @alter_column_sql = alter_sql_param;
        PREPARE alter_column_stmt FROM @alter_column_sql;
        EXECUTE alter_column_stmt;
        DEALLOCATE PREPARE alter_column_stmt;
    END IF;
END $$

DELIMITER ;

CALL add_column_if_missing(
    'branches',
    'cash_balance',
    'ALTER TABLE branches ADD COLUMN cash_balance DECIMAL(15,2) DEFAULT 1000000.00 AFTER target_loans'
);

CALL add_column_if_missing(
    'branches',
    'is_active',
    'ALTER TABLE branches ADD COLUMN is_active TINYINT DEFAULT 1 AFTER cash_balance'
);

CALL add_column_if_missing(
    'branches',
    'working_hours_start',
    'ALTER TABLE branches ADD COLUMN working_hours_start VARCHAR(5) DEFAULT ''09:00'' AFTER is_active'
);

CALL add_column_if_missing(
    'branches',
    'working_hours_end',
    'ALTER TABLE branches ADD COLUMN working_hours_end VARCHAR(5) DEFAULT ''17:00'' AFTER working_hours_start'
);

CALL add_column_if_missing(
    'users',
    'daily_limit',
    'ALTER TABLE users ADD COLUMN daily_limit DECIMAL(15,2) DEFAULT 100000.00 AFTER employee_pin_hash'
);

CALL add_column_if_missing(
    'accounts',
    'freeze_reason',
    'ALTER TABLE accounts ADD COLUMN freeze_reason TEXT AFTER last_updated'
);

CALL add_column_if_missing(
    'approval_requests',
    'branch_code',
    'ALTER TABLE approval_requests ADD COLUMN branch_code VARCHAR(10) AFTER decision_note'
);

UPDATE branches
SET is_active = CASE WHEN LOWER(COALESCE(status, 'Active')) = 'active' THEN 1 ELSE 0 END
WHERE is_active IS NULL;

UPDATE branches
SET cash_balance = 1000000.00
WHERE cash_balance IS NULL;

UPDATE branches
SET working_hours_start = '09:00'
WHERE working_hours_start IS NULL OR working_hours_start = '';

UPDATE branches
SET working_hours_end = '17:00'
WHERE working_hours_end IS NULL OR working_hours_end = '';

UPDATE approval_requests ar
LEFT JOIN accounts a ON a.account_no = ar.account_no
LEFT JOIN users u ON u.username = ar.requested_by_username
SET ar.branch_code = COALESCE(NULLIF(a.branch_code, ''), NULLIF(u.branch_code, ''), ar.branch_code)
WHERE ar.branch_code IS NULL OR ar.branch_code = '';

DROP PROCEDURE IF EXISTS add_column_if_missing;

-- ============================================================================
-- CREATE INDEXES FOR PERFORMANCE
-- ============================================================================

DELIMITER $$

DROP PROCEDURE IF EXISTS create_index_if_missing $$
CREATE PROCEDURE create_index_if_missing(
    IN table_name_param VARCHAR(64),
    IN index_name_param VARCHAR(64),
    IN create_sql_param TEXT
)
BEGIN
    IF NOT EXISTS (
        SELECT 1
        FROM information_schema.statistics
        WHERE table_schema = DATABASE()
          AND table_name = table_name_param
          AND index_name = index_name_param
    ) THEN
        SET @create_index_sql = create_sql_param;
        PREPARE create_index_stmt FROM @create_index_sql;
        EXECUTE create_index_stmt;
        DEALLOCATE PREPARE create_index_stmt;
    END IF;
END $$

DELIMITER ;

-- Transaction search optimization
CALL create_index_if_missing(
    'transactions',
    'idx_transactions_account_type',
    'CREATE INDEX idx_transactions_account_type ON transactions(account_no, txn_type)'
);

CALL create_index_if_missing(
    'transactions',
    'idx_transactions_user_date',
    'CREATE INDEX idx_transactions_user_date ON transactions(performed_by_username, txn_date)'
);

-- Account search optimization
CALL create_index_if_missing(
    'accounts',
    'idx_accounts_customer',
    'CREATE INDEX idx_accounts_customer ON accounts(customer_id, status)'
);

CALL create_index_if_missing(
    'accounts',
    'idx_accounts_branch_status',
    'CREATE INDEX idx_accounts_branch_status ON accounts(branch_code, status)'
);

CALL create_index_if_missing(
    'approval_requests',
    'idx_approval_branch_status',
    'CREATE INDEX idx_approval_branch_status ON approval_requests(branch_code, status)'
);

-- Loan and FD queries
CALL create_index_if_missing(
    'loans',
    'idx_loans_customer',
    'CREATE INDEX idx_loans_customer ON loans(customer_name, status)'
);

CALL create_index_if_missing(
    'fixed_deposits',
    'idx_fd_customer',
    'CREATE INDEX idx_fd_customer ON fixed_deposits(customer_name, status)'
);

DROP PROCEDURE IF EXISTS create_index_if_missing;

-- ============================================================================
-- PRIVILEGES (Optional - Create restricted user for application)
-- ============================================================================
-- Uncomment and modify for production:
-- CREATE USER 'nexus_app'@'localhost' IDENTIFIED WITH mysql_native_password BY 'your_secure_password';
-- GRANT SELECT, INSERT, UPDATE, DELETE ON nexus_bms.* TO 'nexus_app'@'localhost';
-- FLUSH PRIVILEGES;

-- ============================================================================
-- END OF SCHEMA
-- ============================================================================
