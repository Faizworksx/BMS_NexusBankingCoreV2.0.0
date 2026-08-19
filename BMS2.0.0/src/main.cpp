#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cerrno>
#include <csignal>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <cstring>
#ifdef _WIN32
#ifdef NETWORK_MODE
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include <windows.h>
#include <conio.h>
#endif

#ifndef USE_MYSQL
#define USE_MYSQL 1
#endif

#ifdef USE_MYSQL
#include <mysql.h>
#if defined(MYSQL_VERSION_ID) && MYSQL_VERSION_ID >= 80000
typedef bool my_bool;
#endif
#ifdef MYSQL_PORT
#undef MYSQL_PORT
#endif
#endif

// Live sync module - Auto-sync changes from admin panel
#include "nexus_live_sync.h"

using namespace std;

#ifdef USE_MYSQL
class DatabaseManager
{
public:
    MYSQL* conn;

    DatabaseManager()
        : conn(NULL)
    {
    }

    ~DatabaseManager()
    {
        disconnect();
    }

    bool connect(const char* host,
                 const char* user,
                 const char* password,
                 const char* database,
                 unsigned int port = 3306)
    {
        conn = mysql_init(NULL);

        if(conn == NULL)
        {
            cerr << "MySQL init failed" << endl;
            return false;
        }

        enum mysql_protocol_type protocol = MYSQL_PROTOCOL_TCP;
        mysql_options(conn, MYSQL_OPT_PROTOCOL, &protocol);

#if defined(MYSQL_OPT_SSL_MODE) && defined(SSL_MODE_DISABLED)
        enum mysql_ssl_mode sslMode = SSL_MODE_DISABLED;
        mysql_options(conn, MYSQL_OPT_SSL_MODE, &sslMode);
#endif

        if(mysql_real_connect(conn, host, user, password, database, port, NULL, 0) == NULL)
        {
            cerr << "MySQL connect failed: " << mysql_error(conn) << endl;
            mysql_close(conn);
            conn = NULL;
            return false;
        }

        if(mysql_set_character_set(conn, "utf8mb4") != 0)
        {
            cerr << "MySQL charset failed: " << mysql_error(conn) << endl;
        }

        return true;
    }

    void disconnect()
    {
        if(conn != NULL)
        {
            mysql_close(conn);
            conn = NULL;
        }
    }

    bool isConnected() const
    {
        return conn != NULL;
    }

    bool execute(const string& sql)
    {
        if(conn == NULL)
        {
            cerr << "MySQL execute failed: not connected" << endl;
            return false;
        }

        if(mysql_query(conn, sql.c_str()) != 0)
        {
            cerr << "MySQL execute error: " << mysql_error(conn) << endl;
            return false;
        }

        return true;
    }

    bool executePrepared(const string& sql, const vector<string>& params)
    {
        if(conn == NULL)
        {
            cerr << "MySQL prepared execute failed: not connected" << endl;
            return false;
        }

        MYSQL_STMT* stmt = mysql_stmt_init(conn);
        if(stmt == NULL)
        {
            cerr << "MySQL stmt init failed: " << mysql_error(conn) << endl;
            return false;
        }

        if(mysql_stmt_prepare(stmt, sql.c_str(), (unsigned long)sql.length()) != 0)
        {
            cerr << "MySQL stmt prepare failed: " << mysql_stmt_error(stmt) << endl;
            mysql_stmt_close(stmt);
            return false;
        }

        size_t count = params.size();
        vector<MYSQL_BIND> bind(count);
        vector<unsigned long> lengths(count);
        vector<char> isNull(count);

        memset(bind.data(), 0, sizeof(MYSQL_BIND) * count);

        for(size_t i = 0; i < count; i++)
        {
            if(params[i] == "__NULL__")
            {
                isNull[i] = 1;
                bind[i].buffer_type = MYSQL_TYPE_STRING;
                bind[i].buffer = NULL;
                bind[i].buffer_length = 0;
                bind[i].is_null = (my_bool*)&isNull[i];
            }
            else
            {
                lengths[i] = (unsigned long)params[i].length();
                isNull[i] = 0;
                bind[i].buffer_type = MYSQL_TYPE_STRING;
                bind[i].buffer = (char*)params[i].c_str();
                bind[i].buffer_length = lengths[i];
                bind[i].length = &lengths[i];
                bind[i].is_null = (my_bool*)&isNull[i];
            }
        }

        if(mysql_stmt_bind_param(stmt, bind.data()) != 0)
        {
            cerr << "MySQL stmt bind failed: " << mysql_stmt_error(stmt) << endl;
            mysql_stmt_close(stmt);
            return false;
        }

        if(mysql_stmt_execute(stmt) != 0)
        {
            cerr << "MySQL stmt execute failed: " << mysql_stmt_error(stmt) << endl;
            mysql_stmt_close(stmt);
            return false;
        }

        mysql_stmt_close(stmt);
        return true;
    }

    MYSQL_RES* query(const string& sql)
    {
        if(conn == NULL)
        {
            cerr << "MySQL query failed: not connected" << endl;
            return NULL;
        }

        if(mysql_query(conn, sql.c_str()) != 0)
        {
            cerr << "MySQL query error: " << mysql_error(conn) << endl;
            return NULL;
        }

        return mysql_store_result(conn);
    }

    string escape(const string& value)
    {
        if(conn == NULL)
        {
            return value;
        }

        unsigned long length = (unsigned long)value.length();
        char* buffer = new char[length * 2 + 1];
        unsigned long escapedLength = mysql_real_escape_string(conn, buffer, value.c_str(), length);
        string result(buffer, escapedLength);
        delete [] buffer;
        return result;
    }
};

DatabaseManager db;
// MySQL-only mode: database connection is mandatory
// Constant: useDatabaseMode is always true (for backwards compatibility with existing guards)
const bool useDatabaseMode = true;
#endif

#ifdef USE_MYSQL
static unsigned long g_lastLiveSyncCheck = 0;
static unsigned long g_liveSyncPollIntervalMs = 2500;
static string g_lastLiveSyncMarker = "";
static bool g_hasLoadedLiveSyncMarker = false;

bool readLiveSyncMarkerFromDatabase(string& marker)
{
    marker.clear();
    if(!db.isConnected())
    {
        return false;
    }

    MYSQL_RES* result = db.query("SELECT setting_value FROM app_settings WHERE setting_key='__live_sync_marker' LIMIT 1");
    if(result == NULL)
    {
        return false;
    }

    MYSQL_ROW row = mysql_fetch_row(result);
    if(row != NULL && row[0] != NULL)
    {
        marker = row[0];
    }

    mysql_free_result(result);
    return true;
}

bool shouldRefreshLiveDataFromDatabase()
{
    if(!db.isConnected())
    {
        return false;
    }

    unsigned long now = GetTickCount();
    if(g_lastLiveSyncCheck != 0 && (now - g_lastLiveSyncCheck) < g_liveSyncPollIntervalMs)
    {
        return false;
    }

    g_lastLiveSyncCheck = now;

    string marker;
    if(!readLiveSyncMarkerFromDatabase(marker))
    {
        return false;
    }

    if(!g_hasLoadedLiveSyncMarker || marker != g_lastLiveSyncMarker)
    {
        g_hasLoadedLiveSyncMarker = true;
        g_lastLiveSyncMarker = marker;
        return true;
    }

    return false;
}
#endif

void loadBranches();
void loadUsers();
void saveBranches();
void saveUsers();
void loadAccounts();
void saveAccounts();
void loadTransactions();
void saveTransactions();
void loadApprovalRequests();
void saveApprovalRequests();
void loadLoans();
void saveLoans();
void loadFixedDeposits();
void saveFixedDeposits();
void loadEmployees();
void saveEmployees();
void loadAuditLogs();
void saveAuditLogs();

// Forward declarations for MySQL DB functions
struct Branch;
struct User;
struct Account;
struct Transaction;
struct ApprovalRequest;
struct Loan;
struct FixedDeposit;
struct Employee;
struct AuditLog;

extern vector<Branch> branches;
extern vector<User> users;
extern vector<Account> accounts;
extern vector<Transaction> transactions;
extern vector<ApprovalRequest> approvalRequests;
extern vector<Loan> loans;
extern vector<FixedDeposit> fixedDeposits;
extern vector<Employee> employees;
extern vector<AuditLog> auditLogs;

#ifdef USE_MYSQL
bool loadBranchesDb();
bool loadUsersDb();
bool loadAccountsDb();
bool loadTransactionsDb();
bool loadApprovalRequestsDb();
bool loadLoansDb();
bool loadFixedDepositsDb();
bool loadEmployeesDb();
bool loadAuditLogsDb();

bool saveBranchesDb();
bool saveUsersDb();
bool saveAccountsDb();
bool saveTransactionsDb();
bool saveApprovalRequestsDb();
bool saveLoansDb();
bool saveFixedDepositsDb();
bool saveEmployeesDb();
bool saveAuditLogsDb();

bool saveWalDb(const string& status, const string& operation);
bool saveChecksumsDb();
bool saveExportLogDb(const string& exportId, const string& bundleName, const string& category, const string& details);
#endif

void reloadLiveData(const vector<string>& modifiedFiles);
void initLiveSync();
void initializeLiveSync();
void stopLiveSync();
void checkAndSyncChanges();
void notifyLiveDataModified(const vector<string>& files);
string roleName(int department, int role);
int stringToInt(const string& value, int fallback);
string intToString(int value);
string doubleToStorage(double value);
double stringToDouble(const string& value, double fallback);
void printError(const string& message, int autoDismissSeconds = 0);
#ifdef USE_MYSQL
MYSQL_RES* querySql(const string& sql);
#endif

// Additional forward declarations for helper functions used before their definitions
void initializeBranches();
void writeStartupDiagnostic(const string& message);
void registerSignalHandlers();
void applyRuntimeBranding();
vector<string> managedDataFiles();
unsigned long crc32File(const string& path);
string hexNumber(unsigned long value);
int findBranchIndexByCode(const string& code);
string currentDateTime();
string timestampForFile();
string backupPath(const string& fileName);
vector<string> readAllLines(const string& path);
void appendRawLine(const string& path, const string& line);
void writeAllLines(const string& path, const vector<string>& lines);
void copyFileSimple(const string& source, const string& destination);
string machineName();

// Data model struct definitions (before MySQL database functions)
struct Branch
{
    string code;
    string name;
    string city;
    string address;
    string phone;
    string manager;
    double targetDeposits;
    double targetLoans;
    double cashBalance;
    int isActive;
    string workingHoursStart;
    string workingHoursEnd;

    Branch()
    {
        targetDeposits = 10000000.0;
        targetLoans = 5000000.0;
        cashBalance = 1000000.0;
        isActive = 1;
        workingHoursStart = "09:00";
        workingHoursEnd = "17:00";
    }
};

struct User
{
    string username;
    string passwordHash;
    string passwordSalt;
    int department;
    int role;
    string fullName;
    string employeeId;
    string designation;
    string dob;
    string cnic;
    string branchCode;
    string phone;
    string email;
    string status;
    string lastLogin;
    int failedAttempts;
    int locked;
    string passwordHistory;
    string employeePinHash;
    double dailyLimit;

    User()
    {
        department = 0;
        role = 0;
        status = "Active";
        failedAttempts = 0;
        locked = 0;
        passwordHistory = "";
        employeePinHash = "";
        passwordSalt = "";
        dailyLimit = 100000.0;
    }
};

struct Account
{
    string customerId;
    string accountNo;
    string name;
    string jointName;
    string fatherName;
    string dob;
    int age;
    string gender;
    string cnic;
    string mobile;
    string email;
    string address;
    double balance;
    string accountType;
    string status;
    string openDate;
    string branchCode;
    string branchName;
    string nomineeName;
    string nomineeRelation;
    string nomineeCNIC;
    string sourceOfIncome;
    string occupation;
    string companyName;
    string businessName;
    string businessType;
    double annualIncome;
    string purpose;
    int chequeBookRequested;
    string atmCardNo;
    int atmPin;
    string atmStatus;
    string nationalTaxNumber;
    string kycStatus;
    string riskRating;
    string pepStatus;
    string accountOfficer;
    string lastKycReview;
    string lastUpdated;
    string freezeReason;

    Account()
    {
        age = 0;
        balance = 0.0;
        annualIncome = 0.0;
        chequeBookRequested = 0;
        atmPin = 0;
        status = "Active";
        atmStatus = "Not Issued";
        kycStatus = "Pending";
        riskRating = "Low";
        pepStatus = "No";
    }
};

struct Transaction
{
    string id;
    string accountNo;
    string type;
    double amount;
    string relatedAccount;
    string date;
    string time;
    string note;
    string performedBy;
    string channel;
    string reference;
    string status;
    double fee;
    double balanceAfter;

    Transaction()
    {
        amount = 0.0;
        fee = 0.0;
        balanceAfter = 0.0;
        channel = "Branch";
        status = "Posted";
    }
};

struct ChequeClearance
{
    string id;
    string accountNo;
    string chequeNo;
    double amount;
    string bankName;
    string issueDate;
    string status;
    string presentedDate;
    string notes;

    ChequeClearance()
    {
        amount = 0.0;
        status = "Pending";
    }
};

struct ApprovalRequest
{
    string id;
    string requestType;
    string accountNo;
    string relatedAccount;
    double amount;
    double fee;
    string note;
    string requestedBy;
    string requestedAt;
    string status;
    string checkedBy;
    string checkedAt;
    string decisionNote;
    string branchCode;

    ApprovalRequest()
    {
        amount = 0.0;
        fee = 0.0;
        status = "Pending";
        branchCode = "";
    }
};

struct Loan
{
    string id;
    string accountNo;
    string customerName;
    string type;
    double amount;
    double annualRate;
    int months;
    double emi;
    double outstanding;
    string status;
    string purpose;
    string collateral;
    string appliedDate;
    string approvedDate;
    string approvedBy;

    Loan()
    {
        amount = 0.0;
        annualRate = 0.0;
        months = 0;
        emi = 0.0;
        outstanding = 0.0;
        status = "Pending";
    }
};

struct FixedDeposit
{
    string id;
    string accountNo;
    string customerName;
    double principal;
    double annualRate;
    int months;
    double maturityAmount;
    string startDate;
    string maturityDate;
    string status;

    FixedDeposit()
    {
        principal = 0.0;
        annualRate = 0.0;
        months = 0;
        maturityAmount = 0.0;
        status = "Active";
    }
};

struct Employee
{
    string id;
    string name;
    string fatherName;
    string cnic;
    string dob;
    int age;
    string gender;
    string department;
    string designation;
    double salary;
    string joiningDate;
    string phone;
    string email;
    string address;
    string status;
    int leavesTaken;
    int totalLeaves;
    double attendance;
    string emergencyContact;
    string bloodGroup;
    string qualification;

    Employee()
    {
        age = 0;
        salary = 0.0;
        status = "Active";
        leavesTaken = 0;
        totalLeaves = 24;
        attendance = 100.0;
    }
};

struct AuditLog
{
    string id;
    string date;
    string time;
    string username;
    string action;
    string details;
};

string roleName(int department, int role);
string departmentName(int department);
string dataPath(const string& fileName);
User* currentUserPtr();

// Global variables for application state
int operationCounter = 0;
int dataVersion = 0;
time_t sessionStartTime = 0;
string currentUsername = "";


string getEnvOrDefault(const string& name, const string& fallback)
{
    const char* value = getenv(name.c_str());
    return value != NULL ? string(value) : fallback;
}

int getEnvInt(const string& name, int fallback)
{
    const char* value = getenv(name.c_str());
    if(value == NULL)
    {
        return fallback;
    }
    return stringToInt(value, fallback);
}

string APP_NAME = "Nexus Banking Core";
string APP_SHORT_NAME = getEnvOrDefault("APP_SHORT_NAME", "Nexus");
string BANK_NAME = getEnvOrDefault("BANK_NAME", "Nexus Banking System");
string APP_VERSION = getEnvOrDefault("APP_VERSION", "2.0.0");
string APP_BUILD = getEnvOrDefault("APP_BUILD", "20260704");
string BUILD_DATE = getEnvOrDefault("BUILD_DATE", "2026-07-12");
string APP_CREDIT = getEnvOrDefault("APP_CREDIT", "Spearheaded By Eclipse Core Collective");
string CREDIT_LINE_ENABLED = getEnvOrDefault("CREDIT_LINE_ENABLED", "true");
string CREDIT_LINE_TEXT = getEnvOrDefault("CREDIT_LINE_TEXT", APP_CREDIT);
string APP_EDITION = getEnvOrDefault("APP_EDITION", "Enterprise MySQL");
string FOOTER_TEXT = getEnvOrDefault("FOOTER_TEXT", "Secure, auditable banking operations");
string SPLASH_TEXT = getEnvOrDefault("SPLASH_TEXT", "Enterprise banking platform ready for secure operations");
string ABOUT_INFO = getEnvOrDefault("ABOUT_INFO", "Enterprise banking solution with MySQL persistence and admin controls");
string LOGIN_TITLE = getEnvOrDefault("LOGIN_TITLE", "Secure Admin Access");
string COPYRIGHT_INFO = getEnvOrDefault("COPYRIGHT_INFO", "© 2026 Nexus Banking System");
string REQUIRE_ADMIN_LOGIN = getEnvOrDefault("REQUIRE_ADMIN_LOGIN", "true");
string ENABLE_NETWORK_ACCESS = getEnvOrDefault("ENABLE_NETWORK_ACCESS", "true");
string ALLOW_REMOTE_CLIENTS = getEnvOrDefault("ALLOW_REMOTE_CLIENTS", "true");
string MAINTENANCE_MODE = getEnvOrDefault("MAINTENANCE_MODE", "false");
string FEATURE_LOANS = getEnvOrDefault("FEATURE_LOANS", "true");
string FEATURE_FIXED_DEPOSITS = getEnvOrDefault("FEATURE_FIXED_DEPOSITS", "true");

string appSecret()
{
    return getEnvOrDefault("BMS_APP_SECRET", getEnvOrDefault("APP_SECRET", "NEXUS_CORE_LOCAL_SECRET_2026"));
}

const string DATA_DIR = "data";
const string EXPORT_DIR = "exports";
const string BACKUP_DIR = "backups";
const string MYSQL_HOST = getEnvOrDefault("MYSQL_HOST", "127.0.0.1");
const string MYSQL_USER = getEnvOrDefault("MYSQL_USER", "nexus_app");
const string MYSQL_PASS = getEnvOrDefault("MYSQL_PASS", "");
const string MYSQL_DB   = getEnvOrDefault("MYSQL_DB", "nexus_bms");
const unsigned int MYSQL_PORT_NUMBER = (unsigned int)getEnvInt("MYSQL_PORT", 3306);

#ifdef NETWORK_MODE
#ifndef BANKING_SERVER_PORT
#define BANKING_SERVER_PORT 3306
#endif
const int NETWORK_PORT = BANKING_SERVER_PORT;
const string NETWORK_PROTOCOL = "TCP";
bool isNetworkMode = true;
#ifdef NETWORK_SERVER
bool isServerMode = true;
bool isClientMode = false;
#elif defined(NETWORK_CLIENT)
bool isServerMode = false;
bool isClientMode = true;
#else
bool isServerMode = false;
bool isClientMode = false;
#endif
#else
bool isNetworkMode = false;
bool isServerMode = false;
bool isClientMode = false;
#endif

const double MAX_AMOUNT = 1000000000.0;
const double KYC_TRANSACTION_LIMIT = 100000.0;
const double DAILY_CASH_WITHDRAWAL_LIMIT = 500000.0;
const double DAILY_TRANSFER_LIMIT = 1000000.0;
const double HIGH_VALUE_TRANSACTION_LIMIT = 500000.0;
const double CASH_TRANSACTION_REPORT_LIMIT = 1000000.0;
const double TRANSFER_FEE_RATE = 0.001;
const double TRANSFER_FEE_CAP = 500.0;
const double DAILY_SAVINGS_INTEREST_RATE = 0.035 / 365.0;
const double DAILY_CURRENT_ACCOUNT_FEE = 10.0;
const int AUTO_BACKUP_OPERATION_LIMIT = 100;

void clearScreen();
string currentDate();
string currentTime();
bool ensureDirectory(const string& path);

void setColor(int color)
{
#ifdef _WIN32
    HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    SetConsoleTextAttribute(handle, color);
#else
    (void)color;
#endif
}

void resetColor()
{
    setColor(11);
}

void colorHeader()
{
    setColor(13);
}

void colorPrompt()
{
    setColor(10);
}

void colorSuccess()
{
    setColor(32);
}

void colorError()
{
    setColor(79);
}

void colorWarning()
{
    setColor(96);
}

void colorInfo()
{
    setColor(11);
}

void consoleSleep(int milliseconds)
{
#ifdef _WIN32
    Sleep(milliseconds);
#else
    (void)milliseconds;
#endif
}

string trim(const string& text)
{
    int start = 0;
    int end = (int)text.length() - 1;

    while(start <= end && isspace((unsigned char)text[start]))
    {
        start++;
    }

    while(end >= start && isspace((unsigned char)text[end]))
    {
        end--;
    }

    if(start > end)
    {
        return "";
    }

    return text.substr(start, end - start + 1);
}

void setEnvIfMissing(const string& key, const string& value)
{
    if(key.empty() || getenv(key.c_str()) != NULL)
    {
        return;
    }

#ifdef _WIN32
    string assignment = key + "=" + value;
    char* envBuffer = new char[assignment.length() + 1];
    strcpy(envBuffer, assignment.c_str());
    _putenv(envBuffer);
#else
    setenv(key.c_str(), value.c_str(), 0);
#endif
}

void loadEnvFile(const string& path)
{
    ifstream file(path.c_str());
    if(!file)
    {
        return;
    }

    string line;
    while(getline(file, line))
    {
        line = trim(line);
        if(line.empty() || line[0] == '#')
        {
            continue;
        }

        size_t separator = line.find('=');
        if(separator == string::npos)
        {
            continue;
        }

        string key = trim(line.substr(0, separator));
        string value = trim(line.substr(separator + 1));
        if(value.length() >= 2)
        {
            char first = value[0];
            char last = value[value.length() - 1];
            if((first == '"' && last == '"') || (first == '\'' && last == '\''))
            {
                value = value.substr(1, value.length() - 2);
            }
        }

        setEnvIfMissing(key, value);
    }
}

void ensureRuntimeDirectories()
{
    ensureDirectory(DATA_DIR);
    ensureDirectory(EXPORT_DIR);
    ensureDirectory(BACKUP_DIR);
}

void writeStartupDiagnostic(const string& message)
{
    ensureRuntimeDirectories();

    ofstream file(dataPath("startup_diagnostics.log").c_str(), ios::app);
    if(file)
    {
        file << currentDateTime() << " | " << message << endl;
        file.close();
    }
}

void writeCrashLog(const string& module, const string& exception, const string& user, const string& branch)
{
    ensureRuntimeDirectories();

    ofstream file(dataPath("crash_logs.log").c_str(), ios::app);
    if(file)
    {
        file << currentDateTime() << " | module=" << module
             << " | exception=" << exception
             << " | user=" << (user.empty() ? "unknown" : user)
             << " | branch=" << (branch.empty() ? "unknown" : branch) << endl;
        file.close();
    }
}

void handleCrashSignal(int signalNumber)
{
    writeCrashLog("signal", "Crash signal received: " + intToString(signalNumber), currentUsername, "system");
    writeStartupDiagnostic("Crash signal received: " + intToString(signalNumber));
    exit(128 + signalNumber);
}

void registerSignalHandlers()
{
    signal(SIGABRT, handleCrashSignal);
    signal(SIGFPE, handleCrashSignal);
    signal(SIGILL, handleCrashSignal);
    signal(SIGINT, handleCrashSignal);
    signal(SIGSEGV, handleCrashSignal);
    signal(SIGTERM, handleCrashSignal);
}

void writeStartupSummary()
{
    string summary = "startup summary: app=" + APP_NAME + " version=" + APP_VERSION + " build=" + APP_BUILD + " edition=" + APP_EDITION;
    summary += " short_name=" + APP_SHORT_NAME + " bank=" + BANK_NAME;
    summary += " mysql_host=" + getEnvOrDefault("MYSQL_HOST", getEnvOrDefault("DB_HOST", "localhost"));
    summary += " mysql_db=" + getEnvOrDefault("MYSQL_DB", getEnvOrDefault("DB_NAME", "nexus_bms"));
    writeStartupDiagnostic(summary);
}

void printStartupBanner()
{
    cout << endl;
    cout << "============================================================" << endl;
    cout << "Starting " << APP_NAME << " v" << APP_VERSION << " Build " << APP_BUILD << endl;
    cout << "Edition: " << APP_EDITION << endl;
    cout << "Database: " << getEnvOrDefault("MYSQL_DB", getEnvOrDefault("DB_NAME", "nexus_bms"))
         << "@" << getEnvOrDefault("MYSQL_HOST", getEnvOrDefault("DB_HOST", "localhost"))
         << ":" << getEnvOrDefault("MYSQL_PORT", getEnvOrDefault("DB_PORT", "3306")) << endl;
    cout << "============================================================" << endl;
    cout << endl;
}

void applyRuntimeBranding()
{
#ifdef USE_MYSQL
    if(db.isConnected())
    {
        MYSQL_RES* result = db.query("SELECT setting_key, setting_value FROM app_settings WHERE setting_key IN ('app_name','app_short_name','bank_name','app_version','app_build','build_date','app_credit','credit_line_enabled','credit_line_text','app_edition','footer_text','splash_text','about_info','login_title','copyright_info','require_admin_login','enable_network_access','allow_remote_clients','maintenance_mode','feature_loans','feature_fixed_deposits') ORDER BY setting_key");
        if(result != NULL)
        {
            MYSQL_ROW row;
            while((row = mysql_fetch_row(result)) != NULL)
            {
                string key = (row[0] != NULL) ? row[0] : "";
                string value = (row[1] != NULL) ? row[1] : "";
                if(key == "app_name" && !value.empty())
                {
                    APP_NAME = value;
                }
                else if(key == "app_short_name" && !value.empty())
                {
                    APP_SHORT_NAME = value;
                }
                else if(key == "bank_name" && !value.empty())
                {
                    BANK_NAME = value;
                }
                else if(key == "app_version" && !value.empty())
                {
                    APP_VERSION = value;
                }
                else if(key == "app_build" && !value.empty())
                {
                    APP_BUILD = value;
                }
                else if(key == "build_date" && !value.empty())
                {
                    BUILD_DATE = value;
                }
                else if(key == "app_credit" && !value.empty())
                {
                    APP_CREDIT = value;
                    CREDIT_LINE_TEXT = value;
                }
                else if(key == "credit_line_enabled" && !value.empty())
                {
                    CREDIT_LINE_ENABLED = value;
                }
                else if(key == "credit_line_text" && !value.empty())
                {
                    CREDIT_LINE_TEXT = value;
                    APP_CREDIT = value;
                }
                else if(key == "app_edition" && !value.empty())
                {
                    APP_EDITION = value;
                }
                else if(key == "footer_text" && !value.empty())
                {
                    FOOTER_TEXT = value;
                }
                else if(key == "splash_text" && !value.empty())
                {
                    SPLASH_TEXT = value;
                }
                else if(key == "about_info" && !value.empty())
                {
                    ABOUT_INFO = value;
                }
                else if(key == "login_title" && !value.empty())
                {
                    LOGIN_TITLE = value;
                }
                else if(key == "copyright_info" && !value.empty())
                {
                    COPYRIGHT_INFO = value;
                }
                else if(key == "require_admin_login" && !value.empty())
                {
                    REQUIRE_ADMIN_LOGIN = value;
                }
                else if(key == "enable_network_access" && !value.empty())
                {
                    ENABLE_NETWORK_ACCESS = value;
                }
                else if(key == "allow_remote_clients" && !value.empty())
                {
                    ALLOW_REMOTE_CLIENTS = value;
                }
                else if(key == "maintenance_mode" && !value.empty())
                {
                    MAINTENANCE_MODE = value;
                }
                else if(key == "feature_loans" && !value.empty())
                {
                    FEATURE_LOANS = value;
                }
                else if(key == "feature_fixed_deposits" && !value.empty())
                {
                    FEATURE_FIXED_DEPOSITS = value;
                }
            }
            mysql_free_result(result);
        }
    }
#endif
}

void validateRuntimeEnvironment()
{
    vector<string> requiredKeys;
    requiredKeys.push_back("MYSQL_HOST");
    requiredKeys.push_back("MYSQL_USER");
    requiredKeys.push_back("MYSQL_DB");

    string issues;
    for(int i = 0; i < (int)requiredKeys.size(); i++)
    {
        const string& key = requiredKeys[i];
        if(getenv(key.c_str()) == NULL || trim(getEnvOrDefault(key, "")).empty())
        {
            if(!issues.empty())
            {
                issues += "; ";
            }
            issues += key + " is not set";
        }
    }

    if(!issues.empty())
    {
        writeStartupDiagnostic("Runtime configuration warning: " + issues);
    }
}

void loadRuntimeEnvironment()
{
    loadEnvFile(".env");

#ifdef _WIN32
    char modulePath[MAX_PATH];
    DWORD length = GetModuleFileNameA(NULL, modulePath, MAX_PATH);
    if(length > 0 && length < MAX_PATH)
    {
        string exePath(modulePath);
        size_t slash = exePath.find_last_of("\\/");
        if(slash != string::npos)
        {
            loadEnvFile(exePath.substr(0, slash + 1) + ".env");
        }
    }
#endif

    setEnvIfMissing("MYSQL_HOST", getEnvOrDefault("DB_HOST", "127.0.0.1"));
    setEnvIfMissing("MYSQL_USER", getEnvOrDefault("DB_USER", "nexus_app"));
    setEnvIfMissing("MYSQL_PASS", getEnvOrDefault("DB_PASSWORD", ""));
    setEnvIfMissing("MYSQL_DB", getEnvOrDefault("DB_NAME", "nexus_bms"));
    setEnvIfMissing("MYSQL_PORT", getEnvOrDefault("DB_PORT", "3306"));
    validateRuntimeEnvironment();
}

bool initDatabaseMode()
{
    ensureRuntimeDirectories();

    string mysqlHost = trim(getEnvOrDefault("MYSQL_HOST", getEnvOrDefault("DB_HOST", "127.0.0.1")));
    string mysqlUser = trim(getEnvOrDefault("MYSQL_USER", getEnvOrDefault("DB_USER", "nexus_app")));
    string mysqlPass = trim(getEnvOrDefault("MYSQL_PASS", getEnvOrDefault("DB_PASSWORD", "")));
    string mysqlDb = trim(getEnvOrDefault("MYSQL_DB", getEnvOrDefault("DB_NAME", "nexus_bms")));
    unsigned int mysqlPort = (unsigned int)getEnvInt("MYSQL_PORT", getEnvInt("DB_PORT", 3306));

    if(mysqlHost.empty())
    {
        mysqlHost = "127.0.0.1";
    }

    if(mysqlUser.empty())
    {
        mysqlUser = "nexus_app";
    }

    if(mysqlDb.empty())
    {
        mysqlDb = "nexus_bms";
    }

    if(mysqlPort == 0)
    {
        mysqlPort = 3306;
    }

    string startupMessage = "MySQL startup configuration: host=" + mysqlHost + " user=" + mysqlUser + " database=" + mysqlDb + " port=" + intToString(mysqlPort);
    if(mysqlPass.empty())
    {
        startupMessage += " password=empty";
    }
    writeStartupDiagnostic(startupMessage);

    if(db.connect(mysqlHost.c_str(), mysqlUser.c_str(), mysqlPass.c_str(), mysqlDb.c_str(), mysqlPort))
    {
        cout << "MySQL connection successful to " << mysqlDb << "@" << mysqlHost << ":" << mysqlPort << endl;
        writeStartupDiagnostic("MySQL connection successful to " + mysqlDb + "@" + mysqlHost + ":" + intToString(mysqlPort));
        return true;
    }

    string failureMessage = "MySQL connection failed for " + mysqlDb + "@" + mysqlHost + ":" + intToString(mysqlPort);
    cout << failureMessage << endl;
    writeStartupDiagnostic(failureMessage);
    return false;
}

string sqlEscape(const string& value)
{
    // MySQL-only: database is required
    return db.escape(value);
}

string sqlQuoted(const string& value)
{
    return "'" + sqlEscape(value) + "'";
}

bool executeSql(const string& sql)
{
    // MySQL-only: database is required
    return db.execute(sql);
}

string sqlNullable(const string& value)
{
    if(value.empty())
    {
        return "NULL";
    }
    return sqlQuoted(value);
}

// MySQL helper functions - database is now mandatory
string mysqlRowString(MYSQL_ROW row, int index)
{
    if(row == NULL || row[index] == NULL)
    {
        return "";
    }
    return string(row[index]);
}

int mysqlRowInt(MYSQL_ROW row, int index)
{
    if(row == NULL || row[index] == NULL)
    {
        return 0;
    }
    return stringToInt(row[index], 0);
}

double mysqlRowDouble(MYSQL_ROW row, int index)
{
    if(row == NULL || row[index] == NULL)
    {
        return 0.0;
    }
    return stringToDouble(row[index], 0.0);
}

bool loadBranchesDb()
{
    branches.clear();
    MYSQL_RES* result = querySql("SELECT branch_code, name, city, address, phone, manager, target_deposits, target_loans, cash_balance, is_active, working_hours_start, working_hours_end FROM branches ORDER BY branch_code");

    if(result)
    {
        MYSQL_ROW row;

        while((row = mysql_fetch_row(result)) != NULL)
        {
            Branch b;
            b.code = mysqlRowString(row, 0);
            b.name = mysqlRowString(row, 1);
            b.city = mysqlRowString(row, 2);
            b.address = mysqlRowString(row, 3);
            b.phone = mysqlRowString(row, 4);
            b.manager = mysqlRowString(row, 5);
            b.targetDeposits = mysqlRowDouble(row, 6);
            b.targetLoans = mysqlRowDouble(row, 7);
            b.cashBalance = mysqlRowDouble(row, 8);
            b.isActive = mysqlRowInt(row, 9);
            b.workingHoursStart = mysqlRowString(row, 10);
            b.workingHoursEnd = mysqlRowString(row, 11);
            if(b.workingHoursStart.empty()) b.workingHoursStart = "09:00";
            if(b.workingHoursEnd.empty()) b.workingHoursEnd = "17:00";
            branches.push_back(b);
        }
        mysql_free_result(result);
    }

    if(branches.empty())
    {
        initializeBranches();
    }

    return true;
}

bool saveBranchesDb()
{
    string sql = "INSERT INTO branches (branch_code, name, city, address, phone, manager, target_deposits, target_loans, cash_balance, is_active, working_hours_start, working_hours_end) VALUES (?,?,?,?,?,?,?,?,?,?,?,?) "
                 "ON DUPLICATE KEY UPDATE name=VALUES(name), city=VALUES(city), address=VALUES(address), phone=VALUES(phone), manager=VALUES(manager), target_deposits=VALUES(target_deposits), target_loans=VALUES(target_loans), cash_balance=VALUES(cash_balance), is_active=VALUES(is_active), working_hours_start=VALUES(working_hours_start), working_hours_end=VALUES(working_hours_end)";

    for(int i = 0; i < (int)branches.size(); i++)
    {
        Branch& b = branches[i];
        vector<string> params;
        params.push_back(b.code);
        params.push_back(b.name);
        params.push_back(b.city);
        params.push_back(b.address.empty() ? string("__NULL__") : b.address);
        params.push_back(b.phone.empty() ? string("__NULL__") : b.phone);
        params.push_back(b.manager.empty() ? string("__NULL__") : b.manager);
        params.push_back(doubleToStorage(b.targetDeposits));
        params.push_back(doubleToStorage(b.targetLoans));
        params.push_back(doubleToStorage(b.cashBalance));
        params.push_back(intToString(b.isActive));
        params.push_back(b.workingHoursStart.empty() ? string("09:00") : b.workingHoursStart);
        params.push_back(b.workingHoursEnd.empty() ? string("17:00") : b.workingHoursEnd);

        if(!db.executePrepared(sql, params))
        {
            return false;
        }
    }

    return true;
}

bool loadUsersDb()
{
    users.clear();
    MYSQL_RES* result = querySql("SELECT username, password_hash, password_salt, role_id, department, employee_id, full_name, designation, dob, cnic, branch_code, email, phone, status, failed_attempts, last_login, locked, password_history, employee_pin_hash, daily_limit FROM users ORDER BY username");

    if(result)
    {
        MYSQL_ROW row;

        while((row = mysql_fetch_row(result)) != NULL)
        {
            User u;
            u.username = mysqlRowString(row, 0);
            u.passwordHash = mysqlRowString(row, 1);
            u.passwordSalt = mysqlRowString(row, 2);
            u.role = mysqlRowInt(row, 3);
            u.department = mysqlRowInt(row, 4);
            u.employeeId = mysqlRowString(row, 5);
            u.fullName = mysqlRowString(row, 6);
            u.designation = mysqlRowString(row, 7);
            u.dob = mysqlRowString(row, 8);
            u.cnic = mysqlRowString(row, 9);
            u.branchCode = mysqlRowString(row, 10);
            u.email = mysqlRowString(row, 11);
            u.phone = mysqlRowString(row, 12);
            u.status = mysqlRowString(row, 13);
            u.failedAttempts = mysqlRowInt(row, 14);
            u.lastLogin = mysqlRowString(row, 15);
            u.locked = mysqlRowInt(row, 16);
            u.passwordHistory = mysqlRowString(row, 17);
            u.employeePinHash = mysqlRowString(row, 18);
            u.dailyLimit = mysqlRowDouble(row, 19);
            if(u.dailyLimit <= 0.0) u.dailyLimit = 100000.0;

            if(u.designation.empty())
            {
                u.designation = roleName(u.department, u.role);
            }

            users.push_back(u);
        }
        mysql_free_result(result);
    }

    return true;
}

bool saveUsersDb()
{
    string sql = "INSERT INTO users (username, password_hash, password_salt, role_id, department, employee_id, full_name, designation, dob, cnic, branch_code, email, phone, status, failed_attempts, last_login, locked, password_history, employee_pin_hash, daily_limit) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
                 "ON DUPLICATE KEY UPDATE password_hash=VALUES(password_hash), password_salt=VALUES(password_salt), role_id=VALUES(role_id), department=VALUES(department), employee_id=VALUES(employee_id), full_name=VALUES(full_name), designation=VALUES(designation), dob=VALUES(dob), cnic=VALUES(cnic), branch_code=VALUES(branch_code), email=VALUES(email), phone=VALUES(phone), status=VALUES(status), failed_attempts=VALUES(failed_attempts), last_login=VALUES(last_login), locked=VALUES(locked), password_history=VALUES(password_history), employee_pin_hash=VALUES(employee_pin_hash), daily_limit=VALUES(daily_limit)";

    for(int i = 0; i < (int)users.size(); i++)
    {
        User& u = users[i];
        vector<string> params;
        params.push_back(u.username);
        params.push_back(u.passwordHash);
        params.push_back(u.passwordSalt);
        params.push_back(intToString(u.role));
        params.push_back(intToString(u.department));
        params.push_back(u.employeeId.empty() ? string("__NULL__") : u.employeeId);
        params.push_back(u.fullName);
        params.push_back(u.designation.empty() ? string("__NULL__") : u.designation);
        params.push_back(u.dob.empty() ? string("__NULL__") : u.dob);
        params.push_back(u.cnic.empty() ? string("__NULL__") : u.cnic);
        params.push_back(u.branchCode.empty() ? string("__NULL__") : u.branchCode);
        params.push_back(u.email.empty() ? string("__NULL__") : u.email);
        params.push_back(u.phone.empty() ? string("__NULL__") : u.phone);
        params.push_back(u.status);
        params.push_back(intToString(u.failedAttempts));
        params.push_back(u.lastLogin.empty() ? string("__NULL__") : u.lastLogin);
        params.push_back(intToString(u.locked));
        params.push_back(u.passwordHistory.empty() ? string("__NULL__") : u.passwordHistory);
        params.push_back(u.employeePinHash.empty() ? string("__NULL__") : u.employeePinHash);
        params.push_back(doubleToStorage(u.dailyLimit <= 0.0 ? 100000.0 : u.dailyLimit));

        if(!db.executePrepared(sql, params))
        {
            return false;
        }
    }

    return true;
}

bool loadAccountsDb()
{
    accounts.clear();
    MYSQL_RES* result = querySql("SELECT account_no, customer_id, name, joint_name, father_name, dob, age, gender, cnic, mobile, email, address, balance, account_type, status, open_date, branch_code, branch_name, nominee_name, nominee_relation, nominee_cnic, source_of_income, occupation, company_name, business_name, business_type, annual_income, purpose, cheque_book_requested, atm_card_no, atm_status, national_tax_number, kyc_status, risk_rating, pep_status, account_officer_username, last_kyc_review, last_updated, freeze_reason FROM accounts ORDER BY account_no");

    if(result)
    {
        MYSQL_ROW row;

        while((row = mysql_fetch_row(result)) != NULL)
        {
            Account a;
            a.accountNo = mysqlRowString(row, 0);
            a.customerId = mysqlRowString(row, 1);
            a.name = mysqlRowString(row, 2);
            a.jointName = mysqlRowString(row, 3);
            a.fatherName = mysqlRowString(row, 4);
            a.dob = mysqlRowString(row, 5);
            a.age = mysqlRowInt(row, 6);
            a.gender = mysqlRowString(row, 7);
            a.cnic = mysqlRowString(row, 8);
            a.mobile = mysqlRowString(row, 9);
            a.email = mysqlRowString(row, 10);
            a.address = mysqlRowString(row, 11);
            a.balance = mysqlRowDouble(row, 12);
            a.accountType = mysqlRowString(row, 13);
            a.status = mysqlRowString(row, 14);
            a.openDate = mysqlRowString(row, 15);
            a.branchCode = mysqlRowString(row, 16);
            a.branchName = mysqlRowString(row, 17);
            a.nomineeName = mysqlRowString(row, 18);
            a.nomineeRelation = mysqlRowString(row, 19);
            a.nomineeCNIC = mysqlRowString(row, 20);
            a.sourceOfIncome = mysqlRowString(row, 21);
            a.occupation = mysqlRowString(row, 22);
            a.companyName = mysqlRowString(row, 23);
            a.businessName = mysqlRowString(row, 24);
            a.businessType = mysqlRowString(row, 25);
            a.annualIncome = mysqlRowDouble(row, 26);
            a.purpose = mysqlRowString(row, 27);
            a.chequeBookRequested = mysqlRowInt(row, 28);
            a.atmCardNo = mysqlRowString(row, 29);
            a.atmStatus = mysqlRowString(row, 30);
            a.nationalTaxNumber = mysqlRowString(row, 31);
            a.kycStatus = mysqlRowString(row, 32);
            a.riskRating = mysqlRowString(row, 33);
            a.pepStatus = mysqlRowString(row, 34);
            a.accountOfficer = mysqlRowString(row, 35);
            a.lastKycReview = mysqlRowString(row, 36);
            a.lastUpdated = mysqlRowString(row, 37);
            a.freezeReason = mysqlRowString(row, 38);
            a.atmPin = 0;

            if(a.customerId.empty() && !a.accountNo.empty())
            {
                a.customerId = "CUST" + a.accountNo.substr(3);
            }

            if(!a.accountNo.empty())
            {
                accounts.push_back(a);
            }
        }
        mysql_free_result(result);
    }

    return true;
}

bool saveAccountsDb()
{
    string sql = "INSERT INTO accounts (account_no, customer_id, name, joint_name, father_name, dob, age, gender, cnic, mobile, email, address, balance, account_type, status, open_date, branch_code, branch_name, nominee_name, nominee_relation, nominee_cnic, source_of_income, occupation, company_name, business_name, business_type, annual_income, purpose, cheque_book_requested, atm_card_no, atm_status, national_tax_number, kyc_status, risk_rating, pep_status, account_officer_username, last_kyc_review, last_updated, freeze_reason) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
                 "ON DUPLICATE KEY UPDATE customer_id=VALUES(customer_id), name=VALUES(name), joint_name=VALUES(joint_name), father_name=VALUES(father_name), dob=VALUES(dob), age=VALUES(age), gender=VALUES(gender), cnic=VALUES(cnic), mobile=VALUES(mobile), email=VALUES(email), address=VALUES(address), balance=VALUES(balance), account_type=VALUES(account_type), status=VALUES(status), open_date=VALUES(open_date), branch_code=VALUES(branch_code), branch_name=VALUES(branch_name), nominee_name=VALUES(nominee_name), nominee_relation=VALUES(nominee_relation), nominee_cnic=VALUES(nominee_cnic), source_of_income=VALUES(source_of_income), occupation=VALUES(occupation), company_name=VALUES(company_name), business_name=VALUES(business_name), business_type=VALUES(business_type), annual_income=VALUES(annual_income), purpose=VALUES(purpose), cheque_book_requested=VALUES(cheque_book_requested), atm_card_no=VALUES(atm_card_no), atm_status=VALUES(atm_status), national_tax_number=VALUES(national_tax_number), kyc_status=VALUES(kyc_status), risk_rating=VALUES(risk_rating), pep_status=VALUES(pep_status), account_officer_username=VALUES(account_officer_username), last_kyc_review=VALUES(last_kyc_review), last_updated=VALUES(last_updated), freeze_reason=VALUES(freeze_reason)";

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        Account& a = accounts[i];
        vector<string> params;
        params.push_back(a.accountNo);
        params.push_back(a.customerId.empty() ? string("__NULL__") : a.customerId);
        params.push_back(a.name);
        params.push_back(a.jointName.empty() ? string("__NULL__") : a.jointName);
        params.push_back(a.fatherName.empty() ? string("__NULL__") : a.fatherName);
        params.push_back(a.dob.empty() ? string("__NULL__") : a.dob);
        params.push_back(intToString(a.age));
        params.push_back(a.gender.empty() ? string("__NULL__") : a.gender);
        params.push_back(a.cnic.empty() ? string("__NULL__") : a.cnic);
        params.push_back(a.mobile.empty() ? string("__NULL__") : a.mobile);
        params.push_back(a.email.empty() ? string("__NULL__") : a.email);
        params.push_back(a.address.empty() ? string("__NULL__") : a.address);
        params.push_back(doubleToStorage(a.balance));
        params.push_back(a.accountType);
        params.push_back(a.status);
        params.push_back(a.openDate.empty() ? string("__NULL__") : a.openDate);
        params.push_back(a.branchCode.empty() ? string("__NULL__") : a.branchCode);
        params.push_back(a.branchName.empty() ? string("__NULL__") : a.branchName);
        params.push_back(a.nomineeName.empty() ? string("__NULL__") : a.nomineeName);
        params.push_back(a.nomineeRelation.empty() ? string("__NULL__") : a.nomineeRelation);
        params.push_back(a.nomineeCNIC.empty() ? string("__NULL__") : a.nomineeCNIC);
        params.push_back(a.sourceOfIncome.empty() ? string("__NULL__") : a.sourceOfIncome);
        params.push_back(a.occupation.empty() ? string("__NULL__") : a.occupation);
        params.push_back(a.companyName.empty() ? string("__NULL__") : a.companyName);
        params.push_back(a.businessName.empty() ? string("__NULL__") : a.businessName);
        params.push_back(a.businessType.empty() ? string("__NULL__") : a.businessType);
        params.push_back(doubleToStorage(a.annualIncome));
        params.push_back(a.purpose.empty() ? string("__NULL__") : a.purpose);
        params.push_back(intToString(a.chequeBookRequested));
        params.push_back(a.atmCardNo.empty() ? string("__NULL__") : a.atmCardNo);
        params.push_back(a.atmStatus);
        params.push_back(a.nationalTaxNumber.empty() ? string("__NULL__") : a.nationalTaxNumber);
        params.push_back(a.kycStatus);
        params.push_back(a.riskRating);
        params.push_back(a.pepStatus);
        params.push_back(a.accountOfficer.empty() ? string("__NULL__") : a.accountOfficer);
        params.push_back(a.lastKycReview.empty() ? string("__NULL__") : a.lastKycReview);
        params.push_back(a.lastUpdated.empty() ? string("__NULL__") : a.lastUpdated);
        params.push_back(a.freezeReason.empty() ? string("__NULL__") : a.freezeReason);

        if(!db.executePrepared(sql, params))
        {
            return false;
        }
    }

    return true;
}

bool loadTransactionsDb()
{
    transactions.clear();
    MYSQL_RES* result = querySql("SELECT transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, channel, reference, status, fee, balance_after, performed_by_username, note FROM transactions ORDER BY txn_date, txn_time, transaction_id");

    if(result)
    {
        MYSQL_ROW row;

        while((row = mysql_fetch_row(result)) != NULL)
        {
            Transaction t;
            t.id = mysqlRowString(row, 0);
            t.accountNo = mysqlRowString(row, 1);
            t.type = mysqlRowString(row, 2);
            t.amount = mysqlRowDouble(row, 3);
            t.relatedAccount = mysqlRowString(row, 4);
            t.date = mysqlRowString(row, 5);
            t.time = mysqlRowString(row, 6);
            t.channel = mysqlRowString(row, 7);
            t.reference = mysqlRowString(row, 8);
            t.status = mysqlRowString(row, 9);
            t.fee = mysqlRowDouble(row, 10);
            t.balanceAfter = mysqlRowDouble(row, 11);
            t.performedBy = mysqlRowString(row, 12);
            t.note = mysqlRowString(row, 13);

            if(!t.id.empty())
            {
                transactions.push_back(t);
            }
        }
        mysql_free_result(result);
    }

    return true;
}

bool saveTransactionsDb()
{
    string sql = "INSERT INTO transactions (transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, channel, reference, status, fee, balance_after, performed_by_username, note) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
                 "ON DUPLICATE KEY UPDATE account_no=VALUES(account_no), txn_type=VALUES(txn_type), amount=VALUES(amount), related_account_no=VALUES(related_account_no), txn_date=VALUES(txn_date), txn_time=VALUES(txn_time), channel=VALUES(channel), reference=VALUES(reference), status=VALUES(status), fee=VALUES(fee), balance_after=VALUES(balance_after), performed_by_username=VALUES(performed_by_username), note=VALUES(note)";

    for(int i = 0; i < (int)transactions.size(); i++)
    {
        Transaction& t = transactions[i];
        vector<string> params;
        params.push_back(t.id);
        params.push_back(t.accountNo);
        params.push_back(t.type);
        params.push_back(doubleToStorage(t.amount));
        params.push_back(t.relatedAccount.empty() ? string("__NULL__") : t.relatedAccount);
        params.push_back(t.date.empty() ? string("__NULL__") : t.date);
        params.push_back(t.time.empty() ? string("__NULL__") : t.time);
        params.push_back(t.channel);
        params.push_back(t.reference.empty() ? string("__NULL__") : t.reference);
        params.push_back(t.status);
        params.push_back(doubleToStorage(t.fee));
        params.push_back(doubleToStorage(t.balanceAfter));
        params.push_back(t.performedBy.empty() ? string("__NULL__") : t.performedBy);
        params.push_back(t.note.empty() ? string("__NULL__") : t.note);

        if(!db.executePrepared(sql, params))
        {
            return false;
        }
    }

    return true;
}

bool loadApprovalRequestsDb()
{
    approvalRequests.clear();
    MYSQL_RES* result = querySql("SELECT id, request_type, account_no, related_account_no, amount, fee, note, requested_by_username, requested_at, status, checked_by_username, checked_at, decision_note, branch_code FROM approval_requests ORDER BY requested_at, id");

    if(result)
    {
        MYSQL_ROW row;

        while((row = mysql_fetch_row(result)) != NULL)
        {
            ApprovalRequest r;
            r.id = mysqlRowString(row, 0);
            r.requestType = mysqlRowString(row, 1);
            r.accountNo = mysqlRowString(row, 2);
            r.relatedAccount = mysqlRowString(row, 3);
            r.amount = mysqlRowDouble(row, 4);
            r.fee = mysqlRowDouble(row, 5);
            r.note = mysqlRowString(row, 6);
            r.requestedBy = mysqlRowString(row, 7);
            r.requestedAt = mysqlRowString(row, 8);
            r.status = mysqlRowString(row, 9);
            r.checkedBy = mysqlRowString(row, 10);
            r.checkedAt = mysqlRowString(row, 11);
            r.decisionNote = mysqlRowString(row, 12);
            r.branchCode = mysqlRowString(row, 13);

            if(!r.id.empty())
            {
                approvalRequests.push_back(r);
            }
        }
        mysql_free_result(result);
    }

    return true;
}

bool saveApprovalRequestsDb()
{
    string sql = "INSERT INTO approval_requests (id, request_type, account_no, related_account_no, amount, fee, note, requested_by_username, requested_at, status, checked_by_username, checked_at, decision_note, branch_code) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
                 "ON DUPLICATE KEY UPDATE request_type=VALUES(request_type), account_no=VALUES(account_no), related_account_no=VALUES(related_account_no), amount=VALUES(amount), fee=VALUES(fee), note=VALUES(note), requested_by_username=VALUES(requested_by_username), requested_at=VALUES(requested_at), status=VALUES(status), checked_by_username=VALUES(checked_by_username), checked_at=VALUES(checked_at), decision_note=VALUES(decision_note), branch_code=VALUES(branch_code)";

    for(int i = 0; i < (int)approvalRequests.size(); i++)
    {
        ApprovalRequest& r = approvalRequests[i];
        vector<string> params;
        params.push_back(r.id);
        params.push_back(r.requestType);
        params.push_back(r.accountNo);
        params.push_back(r.relatedAccount.empty() ? string("__NULL__") : r.relatedAccount);
        params.push_back(doubleToStorage(r.amount));
        params.push_back(doubleToStorage(r.fee));
        params.push_back(r.note.empty() ? string("__NULL__") : r.note);
        params.push_back(r.requestedBy.empty() ? string("__NULL__") : r.requestedBy);
        params.push_back(r.requestedAt.empty() ? string("__NULL__") : r.requestedAt);
        params.push_back(r.status);
        params.push_back(r.checkedBy.empty() ? string("__NULL__") : r.checkedBy);
        params.push_back(r.checkedAt.empty() ? string("__NULL__") : r.checkedAt);
        params.push_back(r.decisionNote.empty() ? string("__NULL__") : r.decisionNote);
        params.push_back(r.branchCode.empty() ? string("__NULL__") : r.branchCode);

        if(!db.executePrepared(sql, params))
        {
            return false;
        }
    }

    return true;
}

bool loadLoansDb()
{
    loans.clear();
    MYSQL_RES* result = querySql("SELECT loan_id, account_no, customer_name, loan_type, principal_amount, annual_rate, term_months, emi_amount, outstanding_amount, status, purpose, collateral, applied_date, approved_date, approved_by_username FROM loans ORDER BY loan_id");

    if(result)
    {
        MYSQL_ROW row;

        while((row = mysql_fetch_row(result)) != NULL)
        {
            Loan l;
            l.id = mysqlRowString(row, 0);
            l.accountNo = mysqlRowString(row, 1);
            l.customerName = mysqlRowString(row, 2);
            l.type = mysqlRowString(row, 3);
            l.amount = mysqlRowDouble(row, 4);
            l.annualRate = mysqlRowDouble(row, 5);
            l.months = mysqlRowInt(row, 6);
            l.emi = mysqlRowDouble(row, 7);
            l.outstanding = mysqlRowDouble(row, 8);
            l.status = mysqlRowString(row, 9);
            l.purpose = mysqlRowString(row, 10);
            l.collateral = mysqlRowString(row, 11);
            l.appliedDate = mysqlRowString(row, 12);
            l.approvedDate = mysqlRowString(row, 13);
            l.approvedBy = mysqlRowString(row, 14);

            if(!l.id.empty())
            {
                loans.push_back(l);
            }
        }
        mysql_free_result(result);
    }

    return true;
}

bool saveLoansDb()
{
    string sql = "INSERT INTO loans (loan_id, account_no, customer_id, customer_name, loan_type, principal_amount, annual_rate, term_months, emi_amount, outstanding_amount, status, purpose, collateral, applied_date, approved_date, approved_by_username) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
                 "ON DUPLICATE KEY UPDATE account_no=VALUES(account_no), customer_id=VALUES(customer_id), customer_name=VALUES(customer_name), loan_type=VALUES(loan_type), principal_amount=VALUES(principal_amount), annual_rate=VALUES(annual_rate), term_months=VALUES(term_months), emi_amount=VALUES(emi_amount), outstanding_amount=VALUES(outstanding_amount), status=VALUES(status), purpose=VALUES(purpose), collateral=VALUES(collateral), applied_date=VALUES(applied_date), approved_date=VALUES(approved_date), approved_by_username=VALUES(approved_by_username)";

    for(int i = 0; i < (int)loans.size(); i++)
    {
        Loan& l = loans[i];
        vector<string> params;
        params.push_back(l.id);
        params.push_back(l.accountNo);
        params.push_back(l.accountNo.empty() ? string("__NULL__") : l.accountNo);  // customer_id uses accountNo
        params.push_back(l.customerName.empty() ? string("__NULL__") : l.customerName);
        params.push_back(l.type);
        params.push_back(doubleToStorage(l.amount));
        params.push_back(doubleToStorage(l.annualRate));
        params.push_back(intToString(l.months));
        params.push_back(doubleToStorage(l.emi));
        params.push_back(doubleToStorage(l.outstanding));
        params.push_back(l.status);
        params.push_back(l.purpose.empty() ? string("__NULL__") : l.purpose);
        params.push_back(l.collateral.empty() ? string("__NULL__") : l.collateral);
        params.push_back(l.appliedDate.empty() ? string("__NULL__") : l.appliedDate);
        params.push_back(l.approvedDate.empty() ? string("__NULL__") : l.approvedDate);
        params.push_back(l.approvedBy.empty() ? string("__NULL__") : l.approvedBy);

        if(!db.executePrepared(sql, params))
        {
            return false;
        }
    }

    return true;
}

bool loadFixedDepositsDb()
{
    fixedDeposits.clear();
    MYSQL_RES* result = querySql("SELECT fd_id, account_no, customer_name, principal_amount, annual_rate, term_months, maturity_amount, start_date, maturity_date, status FROM fixed_deposits ORDER BY fd_id");

    if(result)
    {
        MYSQL_ROW row;

        while((row = mysql_fetch_row(result)) != NULL)
        {
            FixedDeposit fd;
            fd.id = mysqlRowString(row, 0);
            fd.accountNo = mysqlRowString(row, 1);
            fd.customerName = mysqlRowString(row, 2);
            fd.principal = mysqlRowDouble(row, 3);
            fd.annualRate = mysqlRowDouble(row, 4);
            fd.months = mysqlRowInt(row, 5);
            fd.maturityAmount = mysqlRowDouble(row, 6);
            fd.startDate = mysqlRowString(row, 7);
            fd.maturityDate = mysqlRowString(row, 8);
            fd.status = mysqlRowString(row, 9);

            if(!fd.id.empty())
            {
                fixedDeposits.push_back(fd);
            }
        }
        mysql_free_result(result);
    }

    return true;
}

bool saveFixedDepositsDb()
{
    string sql = "INSERT INTO fixed_deposits (fd_id, account_no, customer_id, customer_name, principal_amount, annual_rate, term_months, maturity_amount, start_date, maturity_date, status) VALUES (?,?,?,?,?,?,?,?,?,?,?) "
                 "ON DUPLICATE KEY UPDATE account_no=VALUES(account_no), customer_id=VALUES(customer_id), customer_name=VALUES(customer_name), principal_amount=VALUES(principal_amount), annual_rate=VALUES(annual_rate), term_months=VALUES(term_months), maturity_amount=VALUES(maturity_amount), start_date=VALUES(start_date), maturity_date=VALUES(maturity_date), status=VALUES(status)";

    for(int i = 0; i < (int)fixedDeposits.size(); i++)
    {
        FixedDeposit& fd = fixedDeposits[i];
        vector<string> params;
        params.push_back(fd.id);
        params.push_back(fd.accountNo);
        params.push_back(fd.accountNo.empty() ? string("__NULL__") : fd.accountNo);  // customer_id uses accountNo
        params.push_back(fd.customerName.empty() ? string("__NULL__") : fd.customerName);
        params.push_back(doubleToStorage(fd.principal));
        params.push_back(doubleToStorage(fd.annualRate));
        params.push_back(intToString(fd.months));
        params.push_back(doubleToStorage(fd.maturityAmount));
        params.push_back(fd.startDate.empty() ? string("__NULL__") : fd.startDate);
        params.push_back(fd.maturityDate.empty() ? string("__NULL__") : fd.maturityDate);
        params.push_back(fd.status);

        if(!db.executePrepared(sql, params))
        {
            return false;
        }
    }

    return true;
}

bool loadEmployeesDb()
{
    employees.clear();
    MYSQL_RES* result = querySql("SELECT employee_id, full_name, father_name, cnic, dob, age, gender, department, designation, salary, joining_date, phone, email, address, status, leaves_taken, total_leaves, attendance, emergency_contact, blood_group, qualification FROM employees ORDER BY employee_id");

    if(result)
    {
        MYSQL_ROW row;

        while((row = mysql_fetch_row(result)) != NULL)
        {
            Employee e;
            e.id = mysqlRowString(row, 0);
            e.name = mysqlRowString(row, 1);
            e.fatherName = mysqlRowString(row, 2);
            e.cnic = mysqlRowString(row, 3);
            e.dob = mysqlRowString(row, 4);
            e.age = mysqlRowInt(row, 5);
            e.gender = mysqlRowString(row, 6);
            e.department = mysqlRowString(row, 7);
            e.designation = mysqlRowString(row, 8);
            e.salary = mysqlRowDouble(row, 9);
            e.joiningDate = mysqlRowString(row, 10);
            e.phone = mysqlRowString(row, 11);
            e.email = mysqlRowString(row, 12);
            e.address = mysqlRowString(row, 13);
            e.status = mysqlRowString(row, 14);
            e.leavesTaken = mysqlRowInt(row, 15);
            e.totalLeaves = mysqlRowInt(row, 16);
            e.attendance = mysqlRowDouble(row, 17);
            e.emergencyContact = mysqlRowString(row, 18);
            e.bloodGroup = mysqlRowString(row, 19);
            e.qualification = mysqlRowString(row, 20);

            if(!e.id.empty())
            {
                employees.push_back(e);
            }
        }
        mysql_free_result(result);
    }

    return true;
}

bool saveEmployeesDb()
{
    string sql = "INSERT INTO employees (employee_id, full_name, father_name, cnic, dob, age, gender, department, designation, salary, joining_date, phone, email, address, status, leaves_taken, total_leaves, attendance, emergency_contact, blood_group, qualification) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
                 "ON DUPLICATE KEY UPDATE full_name=VALUES(full_name), father_name=VALUES(father_name), cnic=VALUES(cnic), dob=VALUES(dob), age=VALUES(age), gender=VALUES(gender), department=VALUES(department), designation=VALUES(designation), salary=VALUES(salary), joining_date=VALUES(joining_date), phone=VALUES(phone), email=VALUES(email), address=VALUES(address), status=VALUES(status), leaves_taken=VALUES(leaves_taken), total_leaves=VALUES(total_leaves), attendance=VALUES(attendance), emergency_contact=VALUES(emergency_contact), blood_group=VALUES(blood_group), qualification=VALUES(qualification)";

    for(int i = 0; i < (int)employees.size(); i++)
    {
        Employee& e = employees[i];
        vector<string> params;
        params.push_back(e.id);
        params.push_back(e.name);
        params.push_back(e.fatherName.empty() ? string("__NULL__") : e.fatherName);
        params.push_back(e.cnic.empty() ? string("__NULL__") : e.cnic);
        params.push_back(e.dob.empty() ? string("__NULL__") : e.dob);
        params.push_back(intToString(e.age));
        params.push_back(e.gender.empty() ? string("__NULL__") : e.gender);
        params.push_back(e.department.empty() ? string("__NULL__") : e.department);
        params.push_back(e.designation.empty() ? string("__NULL__") : e.designation);
        params.push_back(doubleToStorage(e.salary));
        params.push_back(e.joiningDate.empty() ? string("__NULL__") : e.joiningDate);
        params.push_back(e.phone.empty() ? string("__NULL__") : e.phone);
        params.push_back(e.email.empty() ? string("__NULL__") : e.email);
        params.push_back(e.address.empty() ? string("__NULL__") : e.address);
        params.push_back(e.status);
        params.push_back(intToString(e.leavesTaken));
        params.push_back(intToString(e.totalLeaves));
        params.push_back(doubleToStorage(e.attendance));
        params.push_back(e.emergencyContact.empty() ? string("__NULL__") : e.emergencyContact);
        params.push_back(e.bloodGroup.empty() ? string("__NULL__") : e.bloodGroup);
        params.push_back(e.qualification.empty() ? string("__NULL__") : e.qualification);

        if(!db.executePrepared(sql, params))
        {
            return false;
        }
    }

    return true;
}

bool loadAuditLogsDb()
{
    auditLogs.clear();
    MYSQL_RES* result = querySql("SELECT audit_id, created_at, username, action, details FROM audit_logs ORDER BY created_at, audit_id");

    if(result)
    {
        MYSQL_ROW row;

        while((row = mysql_fetch_row(result)) != NULL)
        {
            AuditLog log;
            log.id = mysqlRowString(row, 0);
            string createdAt = mysqlRowString(row, 1);
            if(createdAt.length() >= 19)
            {
                log.date = createdAt.substr(0, 10);
                log.time = createdAt.substr(11, 8);
            }
            else
            {
                log.date = mysqlRowString(row, 1);
                log.time = "";
            }
            log.username = mysqlRowString(row, 2);
            log.action = mysqlRowString(row, 3);
            log.details = mysqlRowString(row, 4);

            if(!log.id.empty())
            {
                auditLogs.push_back(log);
            }
        }
        mysql_free_result(result);
    }

    return true;
}

bool saveAuditLogsDb()
{
    string sql = "INSERT INTO audit_logs (audit_id, username, action, details, created_at) VALUES (?,?,?,?,?) "
                 "ON DUPLICATE KEY UPDATE username=VALUES(username), action=VALUES(action), details=VALUES(details), created_at=VALUES(created_at)";

    for(int i = 0; i < (int)auditLogs.size(); i++)
    {
        AuditLog& log = auditLogs[i];
        vector<string> params;
        params.push_back(log.id);
        params.push_back(log.username.empty() ? string("__NULL__") : log.username);
        params.push_back(log.action);
        params.push_back(log.details.empty() ? string("__NULL__") : log.details);
        params.push_back((log.date.empty() && log.time.empty()) ? string("__NULL__") : log.date + " " + log.time);

        if(!db.executePrepared(sql, params))
        {
            return false;
        }
    }

    return true;
}

// MySQL-only: WAL and checkpoint logging functions
bool saveWalDb(const string& status, const string& operation)
{
    string sql = "INSERT INTO wal_log (status, operation, source_module, details) VALUES (?,?,?,?)";
    vector<string> params;
    params.push_back(status);
    params.push_back(operation);
    params.push_back("core");
    params.push_back("");
    return db.executePrepared(sql, params);
}

bool saveChecksumsDb()
{
    if(!executeSql("TRUNCATE TABLE data_checksums"))
    {
        return false;
    }

    vector<string> files = managedDataFiles();
    string sql = "INSERT INTO data_checksums (file_name, checksum) VALUES (?,?)";

    for(int i = 0; i < (int)files.size(); i++)
    {
        string path = dataPath(files[i]);
        ifstream exists(path.c_str());

        if(exists)
        {
            string checksum = hexNumber(crc32File(path));
            vector<string> params;
            params.push_back(files[i]);
            params.push_back(checksum);

            if(!db.executePrepared(sql, params))
            {
                return false;
            }
        }
    }

    return true;
}

bool saveExportLogDb(const string& exportId, const string& bundleName, const string& category, const string& details)
{
    (void)exportId;
    string sql = "INSERT INTO export_logs (bundle_name, category, details) VALUES (?,?,?)";
    vector<string> params;
    params.push_back(bundleName);
    params.push_back(category);
    params.push_back(details.empty() ? string("__NULL__") : details);
    return db.executePrepared(sql, params);
}

// MySQL transaction support
bool executeSqlStatements(const vector<string>& statements)
{
    if(!executeSql("START TRANSACTION"))
    {
        return false;
    }

    for(int i = 0; i < (int)statements.size(); i++)
    {
        if(!executeSql(statements[i]))
        {
            executeSql("ROLLBACK");
            return false;
        }
    }

    if(!executeSql("COMMIT"))
    {
        executeSql("ROLLBACK");
        return false;
    }

    return true;
}

MYSQL_RES* querySql(const string& sql)
{
    // MySQL-only: database is required
    return db.query(sql);
}

string toLowerCase(string text)
{
    for(int i = 0; i < (int)text.length(); i++)
    {
        text[i] = (char)tolower((unsigned char)text[i]);
    }
    return text;
}

string toUpperCase(string text)
{
    for(int i = 0; i < (int)text.length(); i++)
    {
        text[i] = (char)toupper((unsigned char)text[i]);
    }
    return text;
}

bool equalsIgnoreCase(const string& a, const string& b)
{
    return toLowerCase(a) == toLowerCase(b);
}

bool containsIgnoreCase(const string& text, const string& query)
{
    return toLowerCase(text).find(toLowerCase(query)) != string::npos;
}

bool isDigitsOnly(const string& value)
{
    if(value.empty())
    {
        return false;
    }

    for(int i = 0; i < (int)value.length(); i++)
    {
        if(!isdigit((unsigned char)value[i]))
        {
            return false;
        }
    }

    return true;
}

string intToString(int value)
{
    stringstream ss;
    ss << value;
    return ss.str();
}

string doubleToStorage(double value)
{
    stringstream ss;
    ss << setprecision(15) << value;
    return ss.str();
}

string formatMoney(double value)
{
    stringstream ss;
    ss << fixed << setprecision(2) << value;
    return ss.str();
}

int stringToInt(const string& value, int fallback)
{
    stringstream ss(value);
    int result;
    char extra;

    if(ss >> result)
    {
        if(!(ss >> extra))
        {
            return result;
        }
    }

    return fallback;
}

double stringToDouble(const string& value, double fallback)
{
    stringstream ss(value);
    double result;
    char extra;

    if(ss >> result)
    {
        if(!(ss >> extra))
        {
            return result;
        }
    }

    return fallback;
}

void printLine(char ch, int width)
{
    for(int i = 0; i < width; i++)
    {
        cout << ch;
    }
    cout << endl;
}

void printDoubleLine(int width)
{
    printLine('=', width);
}

string centeredText(const string& text, int width)
{
    if((int)text.length() >= width)
    {
        return text.substr(0, width);
    }

    int left = (width - (int)text.length()) / 2;
    int right = width - (int)text.length() - left;
    return string(left, ' ') + text + string(right, ' ');
}

void printHeader(const string& title)
{
    int width = 90;
    vector<string> tips;
    tips.push_back("Shortcut: Press 0 to go back");
    tips.push_back("Tip: Use account numbers for quick search");
    tips.push_back("Hint: Export reports at shift end");
    tips.push_back("Tip: Verify KYC before high value txns");

    string line1 = APP_NAME + " v" + APP_VERSION;
    string line2 = title;
    User* cu = currentUserPtr();
    string userLine = "User: Guest";

    if(cu != 0)
    {
        userLine = "User: " + cu->fullName + " (" + roleName(cu->department, cu->role) + ", " + departmentName(cu->department) + ")";
    }

    string dtLine = "Date: " + currentDate() + "    Time: " + currentTime();
    string netLine = "Mode: STANDALONE | Session: ";

    if(sessionStartTime > 0)
    {
        time_t now = time(0);
        int secs = (int)difftime(now, sessionStartTime);
        int h = secs / 3600; int m = (secs % 3600) / 60; int s = secs % 60;
        netLine += intToString(h) + ":" + (m < 10 ? "0" + intToString(m) : intToString(m)) + ":" + (s < 10 ? "0" + intToString(s) : intToString(s));
    }
    else
    {
        netLine += "00:00:00";
    }

    string tip = tips.empty() ? "" : tips[operationCounter % (int)tips.size()];

    colorHeader();
    cout << endl;
    cout << "+" << string(width-2, '-') << "+" << endl;
    cout << "| " << setw(width-4) << left << centeredText(line1, width-4) << " |" << endl;
    cout << "| " << setw(width-4) << left << centeredText(line2, width-4) << " |" << endl;
    cout << "| " << setw(width-4) << left << centeredText(userLine, width-4) << " |" << endl;
    cout << "| " << setw(width-4) << left << centeredText(dtLine, width-4) << " |" << endl;
    cout << "| " << setw(width-4) << left << centeredText(netLine + "   " + tip, width-4) << " |" << endl;
    cout << "+" << string(width-2, '=') << "+" << endl;
    resetColor();
}

void printFooter()
{
    int width = 90;
    colorInfo();
    cout << "+" << string(width-2, '-') << "+" << endl;
    cout << "| SHORTCUTS: [Up/Down] Navigate  [1-9] Select  [0] Back  [C] Cancel  [M] Main Menu  [D] Dashboard" << " |" << endl;
    cout << "| [H] Help  [Q] Exit  [Esc] Home  [Enter] Confirm  Press Ctrl+C to Exit" << " |" << endl;
    cout << "| " << centeredText(FOOTER_TEXT, width - 4) << " |" << endl;
    cout << "+" << string(width-2, '=') << "+" << endl;
    resetColor();
}

// Forward declarations for global navigation helpers used by interactive input functions.
void showHelpScreen();
void showDashboard();
bool confirmQuit();

void printMenu(const vector<string>& items, int highlight)
{
    colorPrompt();
    for(size_t i = 0; i < items.size(); ++i)
    {
        if((int)i == highlight)
        {
            colorSuccess();
            cout << " \x10 > ";
            cout << items[i] << endl;
            resetColor();
            colorPrompt();
        }
        else
        {
            cout << "   " << items[i] << endl;
        }
    }
    resetColor();
}

int getKeyboardInput()
{
    const char* testMode = getenv("BMS_TEST_MODE");
    if(testMode != NULL && testMode[0] != '\0')
    {
        // Test mode: read a single visible character from stdin so we can pipe inputs.
        int ch = getchar();
        if(ch == EOF) return 0;
        if(ch == '\n')
        {
            return '\r';
        }
        // Log test input for diagnostics
        {
            FILE* f = fopen("test_input_log.txt", "a");
            if(f)
            {
                fputc((char)ch, f);
                fputc('\n', f);
                fclose(f);
            }
        }
        return ch;
    }
#ifdef _WIN32
    int ch = _getch();
    if(ch == 0 || ch == 224)
    {
        int special = _getch();
        return special + 256;
    }
    return ch;
#else
    return getchar();
#endif
}

// Global exit flag (declared later). Required by input handlers.
extern bool gExitRequested;

int interactiveMenuSelection(const string& title, const vector<string>& items)
{
    if(items.empty())
    {
        return -1;
    }

    int selected = 0;
    while(true)
    {
        clearScreen();
        printHeader(title);
        cout << endl;

        for(int i = 0; i < (int)items.size(); i++)
        {
            if(i == selected)
            {
                colorSuccess();
                cout << " \x10 > ";
                cout << items[i] << endl;
                resetColor();
            }
            else
            {
                cout << "   " << items[i] << endl;
            }
        }

        colorPrompt();
        cout << endl;
        cout << " SHORTCUTS: [\x18\x19] Move | [1-9] Quick Select | [Q] Quit | [M] Main | [D] Dashboard | [Enter] Confirm | [Esc/0] Back" << endl;
        resetColor();

        int ch = getKeyboardInput();

        if(ch == 328)
        {
            selected = (selected + (int)items.size() - 1) % items.size();
        }
        else if(ch == 336)
        {
            selected = (selected + 1) % items.size();
        }
        else if(ch >= '1' && ch <= '9')
        {
            int index = ch - '1';
            if(index < (int)items.size())
            {
                selected = index;
            }
        }
        else if(ch == 'm' || ch == 'M')
        {
            return -1;
        }
        else if(ch == 'd' || ch == 'D')
        {
            showDashboard();
        }
        else if(ch == 'h' || ch == 'H')
        {
            showHelpScreen();
        }
        else if(ch == '0' || ch == 27)
        {
            return -1;
        }
        else if(ch == 'q' || ch == 'Q')
        {
            if(confirmQuit())
            {
                gExitRequested = true;
                return -1;
            }

            continue;
        }
        else if(ch == '\r' || ch == '\n')
        {
            return selected;
        }
    }
}

void printSuccess(const string& message, int autoDismissSeconds = 0)
{
    colorSuccess();
    int width = 80;
    cout << endl;
    cout << "\xda" << string(width-2, '\xc4') << "\xbf" << endl;
    cout << "\xb3 " << setw(width-4) << left << ("  \x03 SUCCESS: " + message) << " \xb3" << endl;
    cout << "\xc0" << string(width-2, '\xc4') << "\xd9" << endl;
    
    if(autoDismissSeconds > 0)
    {
        cout << "  Auto-dismiss in " << autoDismissSeconds << " seconds";
        for(int i = autoDismissSeconds; i > 0; i--)
        {
            cout << " .";
            cout.flush();
            consoleSleep(1000);
        }
        cout << " OK!" << endl;
    }
    else
    {
        cout << endl;
    }
    resetColor();
}

void printError(const string& message, int autoDismissSeconds)
{
    colorError();
    int width = 80;
    cout << endl;
    cout << "\xda" << string(width-2, '\xc4') << "\xbf" << endl;
    cout << "\xb3 " << setw(width-4) << left << ("  \x04 ERROR: " + message) << " \xb3" << endl;
    cout << "\xc0" << string(width-2, '\xc4') << "\xd9" << endl;
    
    if(autoDismissSeconds > 0)
    {
        cout << "  Retry in " << autoDismissSeconds << " seconds";
        for(int i = autoDismissSeconds; i > 0; i--)
        {
            cout << " .";
            cout.flush();
            consoleSleep(1000);
        }
        cout << " OK!" << endl;
    }
    else
    {
        cout << endl;
    }
    resetColor();
}

void printWarning(const string& message, int autoDismissSeconds = 0)
{
    colorWarning();
    int width = 80;
    cout << endl;
    cout << "\xda" << string(width-2, '\xc4') << "\xbf" << endl;
    cout << "\xb3 " << setw(width-4) << left << ("  ! WARNING: " + message) << " \xb3" << endl;
    cout << "\xc0" << string(width-2, '\xc4') << "\xd9" << endl;
    
    if(autoDismissSeconds > 0)
    {
        cout << "  Continuing in " << autoDismissSeconds << " seconds";
        for(int i = autoDismissSeconds; i > 0; i--)
        {
            cout << " .";
            cout.flush();
            consoleSleep(1000);
        }
        cout << " OK!" << endl;
    }
    else
    {
        cout << endl;
    }
    resetColor();
}

void printInfo(const string& message, int autoDismissSeconds = 0)
{
    colorInfo();
    int width = 80;
    cout << endl;
    cout << "\xda" << string(width-2, '\xc4') << "\xbf" << endl;
    cout << "\xb3 " << setw(width-4) << left << ("  i INFO: " + message) << " \xb3" << endl;
    cout << "\xc0" << string(width-2, '\xc4') << "\xd9" << endl;
    
    if(autoDismissSeconds > 0)
    {
        cout << "  Continuing in " << autoDismissSeconds << " seconds";
        for(int i = autoDismissSeconds; i > 0; i--)
        {
            cout << " .";
            cout.flush();
            consoleSleep(1000);
        }
        cout << " OK!" << endl;
    }
    else
    {
        cout << endl;
    }
    resetColor();
}

void printMessage(int priority, const string& type, const string& message)
{
    int width = 80;
    string icon = "";
    
    if(type == "SUCCESS" || priority == 1)
    {
        colorSuccess();
        icon = "\x03 SUCCESS";
    }
    else if(type == "ERROR" || priority == 2)
    {
        colorError();
        icon = "\x04 ERROR";
    }
    else if(type == "WARNING" || priority == 3)
    {
        colorWarning();
        icon = "! WARNING";
    }
    else
    {
        colorInfo();
        icon = "i INFO";
    }
    
    cout << endl;
    cout << "\xda" << string(width-2, '\xc4') << "\xbf" << endl;
    cout << "\xb3 " << setw(width-4) << left << ("  " + icon + ": " + message) << " \xb3" << endl;
    cout << "\xc0" << string(width-2, '\xc4') << "\xd9" << endl << endl;
    resetColor();
}

void loadingDots(const string& label, int steps)
{
    colorInfo();
    cout << label;
    for(int i = 0; i < steps; i++)
    {
        cout << ".";
        cout.flush();
        consoleSleep(120);
    }
    cout << endl;
    resetColor();
}

void spinner(const string& label, int rounds)
{
    char frames[4] = {'|', '/', '-', '\\'};
    colorInfo();
    cout << label << " ";
    for(int i = 0; i < rounds; i++)
    {
        cout << frames[i % 4] << "\b";
        cout.flush();
        consoleSleep(90);
    }
    cout << "done" << endl;
    resetColor();
}

void progressBar(const string& label)
{
    colorInfo();
    cout << label << " [";
    for(int i = 0; i <= 20; i++)
    {
        cout << "=";
        cout.flush();
        consoleSleep(35);
    }
    cout << ">] 100%" << endl;
    resetColor();
}

void printStatusBar(const string& user, const string& module)
{
    colorInfo();
    printLine('-', 90);
    cout << "STATUS | " << APP_NAME
         << " | Module: " << module
         << " | User: " << (user.empty() ? "Guest" : user)
         << " | Date: " << currentDate()
         << " | Time: " << currentTime() << endl;
    printLine('-', 90);
    resetColor();
}

void showSplashScreen()
{
    clearScreen();
    colorHeader();
    printDoubleLine(90);
    cout << "| " << centeredText(APP_NAME, 86) << " |" << endl;
    cout << "| " << centeredText("Version " + APP_VERSION + " Build " + APP_BUILD + " (" + APP_EDITION + ")", 86) << " |" << endl;
    cout << "| " << centeredText(BANK_NAME, 86) << " |" << endl;
    cout << "| " << centeredText(SPLASH_TEXT, 86) << " |" << endl;
    if(equalsIgnoreCase(CREDIT_LINE_ENABLED, "true") && !CREDIT_LINE_TEXT.empty())
    {
        cout << "| " << centeredText(CREDIT_LINE_TEXT, 86) << " |" << endl;
    }
    cout << "| " << centeredText(COPYRIGHT_INFO, 86) << " |" << endl;
    printDoubleLine(90);
    resetColor();
    cout << endl;
    progressBar("Initializing secure banking services");
    spinner("Loading teller, loans, compliance, and audit modules", 18);
    loadingDots("Preparing encrypted employee access", 5);
    consoleSleep(250);
}

void clearScreen()
{
#ifdef _WIN32
    system("cls");
#else
    system("clear");
#endif
}

void pauseScreen()
{
    cout << endl;
    printFooter();
    cout << "Press Enter to continue...";
    string temp;
    getline(cin, temp);
}

extern bool gExitRequested;
void showHelpScreen();
void showDashboard();
bool confirmQuit();

enum InputCommandType
{
    CMD_NONE,
    CMD_BACK,
    CMD_REFRESH,
    CMD_CANCEL,
    CMD_HOME,
    CMD_HELP,
    CMD_MAIN,
    CMD_DASHBOARD,
    CMD_QUIT
};

struct InputCommandResult
{
    InputCommandType command;
    string value;
};

string readLine(const string& prompt, bool allowEmpty)
{
    string value;

    while(true)
    {
        colorPrompt();
        cout << prompt;
        resetColor();
        getline(cin, value);
        value = trim(value);

        if(value.length() > 1000)
        {
            printWarning("Input too long. Maximum 1000 characters allowed.");
            continue;
        }

        if(allowEmpty || !value.empty())
        {
            return value;
        }

        printWarning("Input cannot be empty.");
    }
}

InputCommandResult readLineCommand(const string& prompt, bool allowEmpty, const string& currentValue = "")
{
    InputCommandResult result;
    result.command = CMD_NONE;
    result.value = "";

    while(true)
    {
        colorPrompt();
        cout << prompt;

        if(!currentValue.empty())
        {
            cout << " [current: " << currentValue << "]";
        }

        cout << " ";
        resetColor();

        string input;
        getline(cin, input);
        input = trim(input);

        if(equalsIgnoreCase(input, "escape") || equalsIgnoreCase(input, "esc") || input == "\x1b")
        {
            result.command = CMD_HOME;
            return result;
        }

        if(equalsIgnoreCase(input, "0") || equalsIgnoreCase(input, "back"))
        {
            result.command = CMD_BACK;
            return result;
        }

        if(equalsIgnoreCase(input, "0011"))
        {
            result.command = CMD_BACK;
            return result;
        }

        if(equalsIgnoreCase(input, "refresh") || equalsIgnoreCase(input, "r"))
        {
            result.command = CMD_REFRESH;
            return result;
        }

        if(equalsIgnoreCase(input, "cancel") || equalsIgnoreCase(input, "c"))
        {
            result.command = CMD_CANCEL;
            return result;
        }

        if(equalsIgnoreCase(input, "home") || equalsIgnoreCase(input, "m") || equalsIgnoreCase(input, "menu"))
        {
            result.command = CMD_MAIN;
            return result;
        }

        if(equalsIgnoreCase(input, "dashboard") || equalsIgnoreCase(input, "d"))
        {
            showDashboard();
            continue;
        }

        if(equalsIgnoreCase(input, "help") || equalsIgnoreCase(input, "h") || input == "?")
        {
            showHelpScreen();
            continue;
        }

        if(equalsIgnoreCase(input, "quit") || equalsIgnoreCase(input, "q"))
        {
            if(confirmQuit())
            {
                result.command = CMD_QUIT;
                return result;
            }

            continue;
        }

        if(input.empty())
        {
            if(!allowEmpty && !currentValue.empty())
            {
                result.value = currentValue;
                return result;
            }

            if(allowEmpty)
            {
                result.value = "";
                return result;
            }

            printWarning("Input cannot be empty.");
            continue;
        }

        result.value = input;
        return result;
    }
}

InputCommandResult readIntCommand(const string& prompt, int minValue, int maxValue, int currentValue = -1)
{
    while(true)
    {
        string currentText = currentValue >= minValue && currentValue <= maxValue ? intToString(currentValue) : "";
        InputCommandResult result = readLineCommand(prompt, false, currentText);

        if(result.command != CMD_NONE)
        {
            return result;
        }

        int value = stringToInt(result.value, minValue - 1);
        if(value >= minValue && value <= maxValue)
        {
            result.value = intToString(value);
            return result;
        }

        printWarning("Please enter a number from " + intToString(minValue) + " to " + intToString(maxValue) + ".");
    }
}

InputCommandResult readDoubleCommand(const string& prompt, double minValue, double maxValue, double currentValue = -1.0)
{
    while(true)
    {
        string currentText = (currentValue >= minValue && currentValue <= maxValue) ? formatMoney(currentValue) : "";
        InputCommandResult result = readLineCommand(prompt, false, currentText);

        if(result.command != CMD_NONE)
        {
            return result;
        }

        double value = stringToDouble(result.value, minValue - 1.0);
        if(value >= minValue && value <= maxValue)
        {
            result.value = formatMoney(value);
            return result;
        }

        printWarning("Please enter an amount from " + formatMoney(minValue) + " to " + formatMoney(maxValue) + ".");
    }
}

InputCommandResult readYesNoCommand(const string& prompt, bool currentValue = false, bool hasCurrent = false)
{
    while(true)
    {
        string defaultText = hasCurrent ? (currentValue ? "yes" : "no") : "";
        InputCommandResult result = readLineCommand(prompt + " (y/n):", false, defaultText);

        if(result.command != CMD_NONE)
        {
            return result;
        }

        string answer = toLowerCase(result.value);
        if(answer == "y" || answer == "yes")
        {
            result.value = "yes";
            return result;
        }

        if(answer == "n" || answer == "no")
        {
            result.value = "no";
            return result;
        }

        cout << "Please enter y or n." << endl;
    }
}

int readInt(const string& prompt, int minValue, int maxValue)
{
    while(true)
    {
        string raw = readLine(prompt, false);
        int value = stringToInt(raw, minValue - 1);

        if(value >= minValue && value <= maxValue)
        {
            return value;
        }

        printWarning("Please enter a number from " + intToString(minValue) + " to " + intToString(maxValue) + ".");
    }
}

double readDouble(const string& prompt, double minValue, double maxValue)
{
    while(true)
    {
        string raw = readLine(prompt, false);
        double value = stringToDouble(raw, minValue - 1.0);

        if(value >= minValue && value <= maxValue)
        {
            return value;
        }

        printWarning("Please enter an amount from " + formatMoney(minValue) + " to " + formatMoney(maxValue) + ".");
    }
}

bool askYesNo(const string& prompt)
{
    while(true)
    {
        string answer = toLowerCase(readLine(prompt + " (y/n): ", false));

        if(answer == "y" || answer == "yes")
        {
            return true;
        }

        if(answer == "n" || answer == "no")
        {
            return false;
        }

        cout << "Please enter y or n." << endl;
    }
}

string currentDate()
{
    time_t now = time(0);
    tm* local = localtime(&now);
    char buffer[20];
    sprintf(buffer, "%04d-%02d-%02d",
            local->tm_year + 1900,
            local->tm_mon + 1,
            local->tm_mday);
    return string(buffer);
}

string currentTime()
{
    time_t now = time(0);
    tm* local = localtime(&now);
    char buffer[20];
    sprintf(buffer, "%02d:%02d:%02d",
            local->tm_hour,
            local->tm_min,
            local->tm_sec);
    return string(buffer);
}

string currentDateTime()
{
    return currentDate() + " " + currentTime();
}

string dateAfterMonths(int months)
{
    time_t now = time(0);
    now += (time_t)months * 30 * 24 * 60 * 60;
    tm* local = localtime(&now);
    char buffer[20];
    sprintf(buffer, "%04d-%02d-%02d",
            local->tm_year + 1900,
            local->tm_mon + 1,
            local->tm_mday);
    return string(buffer);
}

string timestampForFile()
{
    time_t now = time(0);
    tm* local = localtime(&now);
    char buffer[32];
    sprintf(buffer, "%04d%02d%02d_%02d%02d%02d",
            local->tm_year + 1900,
            local->tm_mon + 1,
            local->tm_mday,
            local->tm_hour,
            local->tm_min,
            local->tm_sec);
    return string(buffer);
}

bool validCNIC(const string& cnic)
{
    return cnic.length() == 13 && isDigitsOnly(cnic);
}

bool validMobile(const string& mobile)
{
    return mobile.length() == 11 && isDigitsOnly(mobile);
}

bool validEmail(const string& email)
{
    if(email.empty())
    {
        return true;
    }

    int at = (int)email.find('@');
    int dot = (int)email.find('.', at + 1);
    return at > 0 && dot > at + 1 && dot < (int)email.length() - 1;
}

bool validDateFormat(const string& date)
{
    if(date.length() != 10)
    {
        return false;
    }

    if(date[2] != '-' || date[5] != '-')
    {
        return false;
    }

    string day = date.substr(0, 2);
    string month = date.substr(3, 2);
    string year = date.substr(6, 4);

    if(!isDigitsOnly(day) || !isDigitsOnly(month) || !isDigitsOnly(year))
    {
        return false;
    }

    int dd = stringToInt(day, 0);
    int mm = stringToInt(month, 0);
    int yy = stringToInt(year, 0);

    return dd >= 1 && dd <= 31 && mm >= 1 && mm <= 12 && yy >= 1900 && yy <= 2100;
}

string readCNIC()
{
    while(true)
    {
        string value = readLine("CNIC (13 digits, no dashes): ", false);

        if(validCNIC(value))
        {
            return value;
        }

        cout << "Invalid CNIC. Enter exactly 13 digits." << endl;
    }
}

string readMobile()
{
    while(true)
    {
        string value = readLine("Mobile (11 digits): ", false);

        if(validMobile(value))
        {
            return value;
        }

        cout << "Invalid mobile number. Enter exactly 11 digits." << endl;
    }
}

string readEmail()
{
    while(true)
    {
        string value = readLine("Email (optional): ", true);

        if(validEmail(value))
        {
            return value;
        }

        cout << "Invalid email format." << endl;
    }
}

string readDate()
{
    while(true)
    {
        string value = readLine("Date (DD-MM-YYYY): ", false);

        if(validDateFormat(value))
        {
            return value;
        }

        cout << "Invalid date format. Example: 15-08-2005" << endl;
    }
}

InputCommandResult readDateCommand(const string& prompt, const string& currentValue = "")
{
    while(true)
    {
        InputCommandResult result = readLineCommand(prompt, false, currentValue);
        if(result.command != CMD_NONE)
        {
            return result;
        }

        if(validDateFormat(result.value))
        {
            return result;
        }

        cout << "Invalid date format. Example: 15-08-2005" << endl;
    }
}

InputCommandResult readCNICCommand(const string& prompt, const string& currentValue = "")
{
    while(true)
    {
        InputCommandResult result = readLineCommand(prompt, false, currentValue);
        if(result.command != CMD_NONE)
        {
            return result;
        }

        if(validCNIC(result.value))
        {
            return result;
        }

        cout << "Invalid CNIC. Enter exactly 13 digits." << endl;
    }
}

InputCommandResult readMobileCommand(const string& prompt, const string& currentValue = "")
{
    while(true)
    {
        InputCommandResult result = readLineCommand(prompt, false, currentValue);
        if(result.command != CMD_NONE)
        {
            return result;
        }

        if(validMobile(result.value))
        {
            return result;
        }

        cout << "Invalid mobile number. Enter exactly 11 digits." << endl;
    }
}

InputCommandResult readEmailCommand(const string& prompt, const string& currentValue = "")
{
    while(true)
    {
        InputCommandResult result = readLineCommand(prompt, true, currentValue);
        if(result.command != CMD_NONE)
        {
            return result;
        }

        if(validEmail(result.value))
        {
            return result;
        }

        cout << "Invalid email format." << endl;
    }
}

string escapeField(const string& value)
{
    string output = "";

    for(int i = 0; i < (int)value.length(); i++)
    {
        char ch = value[i];

        if(ch == '\\')
        {
            output += "\\\\";
        }
        else if(ch == '|')
        {
            output += "\\p";
        }
        else if(ch == '\n')
        {
            output += "\\n";
        }
        else if(ch == '\r')
        {
            output += "\\r";
        }
        else
        {
            output += ch;
        }
    }

    return output;
}

vector<string> splitFields(const string& line)
{
    vector<string> fields;
    string current = "";
    bool escaped = false;

    for(int i = 0; i < (int)line.length(); i++)
    {
        char ch = line[i];

        if(escaped)
        {
            if(ch == 'p')
            {
                current += '|';
            }
            else if(ch == 'n')
            {
                current += '\n';
            }
            else if(ch == 'r')
            {
                current += '\r';
            }
            else
            {
                current += ch;
            }
            escaped = false;
        }
        else if(ch == '\\')
        {
            escaped = true;
        }
        else if(ch == '|')
        {
            fields.push_back(current);
            current = "";
        }
        else
        {
            current += ch;
        }
    }

    fields.push_back(current);
    return fields;
}

string joinFields(const vector<string>& fields)
{
    string line = "";

    for(int i = 0; i < (int)fields.size(); i++)
    {
        if(i > 0)
        {
            line += "|";
        }
        line += escapeField(fields[i]);
    }

    return line;
}

string fieldAt(const vector<string>& fields, int index, const string& fallback)
{
    if(index >= 0 && index < (int)fields.size())
    {
        return fields[index];
    }

    return fallback;
}

string simplePasswordHash(const string& password)
{
    unsigned long hash = 5381;
    string salted = "BMS-DEVCPP-2026:" + password;

    for(int i = 0; i < (int)salted.length(); i++)
    {
        hash = ((hash << 5) + hash) + (unsigned char)salted[i];
    }

    stringstream ss;
    ss << hex << hash;
    return ss.str();
}

string securePasswordHash(const string& username, const string& cnic, const string& password)
{
    return simplePasswordHash(toLowerCase(username) + ":" + cnic + ":" + appSecret() + ":" + password);
}

string generateRandomSalt(int bytes = 16)
{
    static bool seeded = false;
    if(!seeded)
    {
        seeded = true;
        srand((unsigned int)time(NULL));
    }

    stringstream ss;
    ss << hex << setfill('0');

    for(int i = 0; i < bytes; i++)
    {
        int v = rand() % 256;
        ss << setw(2) << (v & 0xFF);
    }

    return ss.str();
}

string saltedPasswordHash(const string& username, const string& cnic, const string& salt, const string& password)
{
    return simplePasswordHash(toLowerCase(username) + ":" + cnic + ":" + salt + ":" + appSecret() + ":" + password);
}

string pinHash(const string& username, const string& pin)
{
    return simplePasswordHash(toLowerCase(username) + ":PIN:" + appSecret() + ":" + pin);
}

string machineName()
{
    char* name = getenv("COMPUTERNAME");

    if(name != 0 && string(name).length() > 0)
    {
        return string(name);
    }

    name = getenv("HOSTNAME");

    if(name != 0 && string(name).length() > 0)
    {
        return string(name);
    }

    return "LOCALHOST";
}

bool isPasswordStrong(const string& password)
{
    if(password.length() < 8)
    {
        return false;
    }

    if(password.length() > 128)
    {
        return false;
    }

    bool hasUpper = false;
    bool hasDigit = false;
    bool hasLower = false;

    for(int i = 0; i < (int)password.length(); i++)
    {
        unsigned char ch = (unsigned char)password[i];
        if(isupper(ch)) hasUpper = true;
        if(islower(ch)) hasLower = true;
        if(isdigit(ch)) hasDigit = true;
    }

    return hasUpper && hasLower && hasDigit;
}

double calculateEMI(double principal, double annualRate, int months)
{
    if(months <= 0)
    {
        return 0.0;
    }

    double monthlyRate = annualRate / 1200.0;

    if(fabs(monthlyRate) < 0.000001)
    {
        return principal / months;
    }

    double factor = pow(1.0 + monthlyRate, months);
    return principal * monthlyRate * factor / (factor - 1.0);
}

string makePaddedNumber(int value, int width)
{
    stringstream ss;
    ss << setw(width) << setfill('0') << value;
    return ss.str();
}

bool ensureDirectory(const string& path);

void ensureFolders()
{
    bool okData = ensureDirectory(DATA_DIR);
    bool okExports = ensureDirectory(EXPORT_DIR);
    bool okBackups = ensureDirectory(BACKUP_DIR);

    if(!okData || !okExports || !okBackups)
    {
        appendRawLine(dataPath("corrupt_records.txt"), currentDateTime() + "|FOLDER_CREATE_FAILED|" + DATA_DIR + "|" + EXPORT_DIR + "|" + BACKUP_DIR);
    }
}

bool passwordInHistory(const User& user, const string& newHash)
{
    vector<string> history = splitFields(user.passwordHistory);

    for(int i = 0; i < (int)history.size(); i++)
    {
        if(history[i] == newHash)
        {
            return true;
        }
    }

    return false;
}

string appendPasswordHistory(const User& user, const string& newHash)
{
    vector<string> history = splitFields(user.passwordHistory);
    vector<string> clean;
    clean.push_back(newHash);

    for(int i = 0; i < (int)history.size() && (int)clean.size() < 5; i++)
    {
        if(history[i] != newHash && !history[i].empty())
        {
            clean.push_back(history[i]);
        }
    }

    return joinFields(clean);
}

bool passwordMatchesUser(const User& user, const string& password)
{
    string oldHash = simplePasswordHash(password);
    string newHash = securePasswordHash(user.username, user.cnic, password);
    if(user.passwordHash == oldHash || user.passwordHash == newHash)
    {
        return true;
    }

    if(!user.passwordSalt.empty())
    {
        string salted = saltedPasswordHash(user.username, user.cnic, user.passwordSalt, password);
        if(user.passwordHash == salted)
        {
            return true;
        }
    }

    return false;
}

string makeUserPasswordHash(const User& user, const string& password)
{
    if(user.passwordSalt.empty())
    {
        return securePasswordHash(user.username, user.cnic, password);
    }

    return saltedPasswordHash(user.username, user.cnic, user.passwordSalt, password);
}

vector<Branch> branches;
vector<User> users;
vector<Account> accounts;
vector<Transaction> transactions;
vector<ApprovalRequest> approvalRequests;
vector<ChequeClearance> chequeClearances;
vector<Loan> loans;
vector<FixedDeposit> fixedDeposits;
vector<Employee> employees;
vector<AuditLog> auditLogs;

string currentSessionToken = "";
int emergencyLockdown = 0;
bool gExitRequested = false;

void saveAll();
void addAudit(const string& action, const string& details);
void databaseBackup();
void exportBundle();
void importBundle();
void showHelpScreen();
void showDashboard();
void exportDashboardCSV();
bool confirmQuit();
bool isPasswordStrong(const string& password);
void logLoginAttempt(const string& username, int department, int success);
int findUserIndex(const string& username);
int findUserIndexByEmployeeId(const string& employeeId);
int findAccountIndex(const string& accountNo);
int findLoanIndex(const string& loanId);
int findFixedDepositIndex(const string& fdId);
int findEmployeeIndex(const string& employeeId);
string nextApprovalId();

void createAccount();
void updateAccount();
void depositMoney();
void withdrawMoney();
void transferMoney();
void checkBalance();
void searchAccount();
void displayAllAccounts();
void miniStatement();
void accountStatementExport();
void requestChequeBook();
void blockUnblockAccount();
void closeAccount();
void sortAccountsMenu();
void atmCardManagement();
void approvalQueueMenu();
void forgotPasswordFlow(int department, const string& identifier);

void fixedDepositMenu();
void createFixedDeposit();
void listFixedDeposits();
void closeFixedDeposit();

void loanMenu();
void loanCalculator();
void applyLoan();
void approveRejectLoan();
void disburseApprovedLoan();
void viewLoans();
void repayLoan();
void markLoanDefaulted();

void employeeMenu();
void addEmployee();
void viewEmployees();
void searchEmployee();
void updateEmployee();
void terminateEmployee();
void payrollReport();

void reportsMenu();
void branchWiseReport();
void financialStatement();
void profitLossStatement();
void taxReport();
void auditReport();
void complianceReport();
void operationalExceptionReport();
void branchPerformanceReport();
void endOfDayProcessing();
void exportDataToFile();
void chequeClearanceMenu();

void userManagementMenu();
void addUser();
void listUsers();
void resetUserPassword();
void changePassword(const string& username);
void activateDeactivateUser();

void headOfficeMenu(const User& user);
void branchManagementMenu(const User& user);
void hrMenu(const User& user);
void accountsFinanceMenu(const User& user);
void loansCreditsMenu(const User& user);
void itDigitalMenu(const User& user);
void cashReconciliationMenu(const User& user);
void viewBranchCashLedger(const User& user);
void branchCashTransferMenu(const User& user);

string departmentName(int department)
{
    if(department == 1) return "Head Office";
    if(department == 2) return "Branch Management";
    if(department == 3) return "Human Resources";
    if(department == 4) return "Accounts & Finance";
    if(department == 5) return "Loans & Credits";
    if(department == 6) return "IT & Digital Banking";
    return "Unknown";
}

string roleName(int department, int role)
{
    if(department == 1)
    {
        if(role == 1) return "CEO";
        if(role == 2) return "Director";
        if(role == 3) return "Board Member";
        if(role == 4) return "Compliance Officer";
    }

    if(department == 2)
    {
        if(role == 1) return "Branch Manager";
        if(role == 2) return "Operations Manager";
        if(role == 3) return "General Banking Officer";
        if(role == 4) return "Cash Officer / Teller";
        if(role == 5) return "Senior Cash Officer";
    }

    if(department == 3)
    {
        if(role == 1) return "HR Manager";
        if(role == 2) return "Recruitment Officer";
        if(role == 3) return "Payroll Officer";
        if(role == 4) return "Training Coordinator";
    }

    if(department == 4)
    {
        if(role == 1) return "Chief Accountant";
        if(role == 2) return "Senior Accountant";
        if(role == 3) return "Accounts Officer";
        if(role == 4) return "Auditor";
    }

    if(department == 5)
    {
        if(role == 1) return "Chief Loan Officer";
        if(role == 2) return "Credit Analyst";
        if(role == 3) return "Loan Officer";
        if(role == 4) return "Recovery Officer";
    }

    if(department == 6)
    {
        if(role == 1) return "IT Manager";
        if(role == 2) return "System Administrator";
        if(role == 3) return "Database Administrator";
        if(role == 4) return "Digital Banking Officer";
        if(role == 5) return "Cybersecurity Officer";
    }

    return "User";
}

bool isSuperUser(const User& user)
{
    if(equalsIgnoreCase(user.username, "admin"))
    {
        return true;
    }

    if(user.department == 1 && user.role == 1)
    {
        return true;
    }

    if(user.department == 6 && user.role <= 2)
    {
        return true;
    }

    return false;
}

bool canManageAccounts(const User& user)
{
    return isSuperUser(user) || user.department == 2 || user.department == 1;
}

bool canApproveLoans(const User& user)
{
    return isSuperUser(user) ||
           (user.department == 5 && (user.role == 1 || user.role == 2)) ||
           (user.department == 2 && user.role == 2);
}

bool canManageHR(const User& user)
{
    return isSuperUser(user) || user.department == 3;
}

bool canViewFinance(const User& user)
{
    return isSuperUser(user) || user.department == 4 || user.department == 1;
}

User* currentUserPtr()
{
    int index = findUserIndex(currentUsername);

    if(index == -1)
    {
        return 0;
    }

    return &users[index];
}

bool canAuthorizeSensitiveAction(const User& user)
{
    if(isSuperUser(user))
    {
        return true;
    }

    if(user.department == 1)
    {
        return true;
    }

    if(user.department == 2 && user.role == 2)
    {
        return true;
    }

    if(user.department == 4 && user.role <= 2)
    {
        return true;
    }

    if(user.department == 5 && user.role <= 2)
    {
        return true;
    }

    return false;
}

bool isSeniorCashOfficer(const User& user)
{
    return user.department == 2 && user.role == 5;
}

bool isBranchTeller(const User& user)
{
    return user.department == 2 && (user.role == 4 || user.role == 5);
}

bool isBranchManager(const User& user)
{
    return user.department == 2 && user.role == 1;
}

bool branchIsOpenForTransactions(const Branch& branch)
{
    string now = currentTime();
    return now >= branch.workingHoursStart && now <= branch.workingHoursEnd;
}

bool branchHasCashForWithdrawal(const Branch& branch, double amount)
{
    return branch.cashBalance >= amount;
}

bool userCanAccessBranch(const User& user, const string& branchCode)
{
    if(user.branchCode.empty())
    {
        return true;
    }

    return equalsIgnoreCase(user.branchCode, branchCode);
}

bool canOpenApprovalQueue(const User& user)
{
    return canAuthorizeSensitiveAction(user) || isSeniorCashOfficer(user);
}

bool canApproveRequestForUser(const ApprovalRequest& request, const User& user)
{
    if(request.branchCode.empty())
    {
        return canAuthorizeSensitiveAction(user);
    }

    if(!userCanAccessBranch(user, request.branchCode))
    {
        return false;
    }

    if(equalsIgnoreCase(request.requestType, "Withdrawal"))
    {
        return isSeniorCashOfficer(user) || isSuperUser(user) ||
               (isBranchManager(user) && !request.branchCode.empty());
    }

    return canAuthorizeSensitiveAction(user);
}

bool managerAuthorization(const string& reason)
{
    printLine('-', 80);
    cout << "MANAGER AUTHORIZATION REQUIRED" << endl;
    cout << "Reason: " << reason << endl;
    printLine('-', 80);

    string username = readLine("Authorizing username: ", false);
    string password = readLine("Authorizing password: ", false);
    int index = findUserIndex(username);

    if(index != -1 &&
       users[index].status == "Active" &&
       passwordMatchesUser(users[index], password) &&
       canAuthorizeSensitiveAction(users[index]))
    {
        addAudit("Manager Authorization", reason + " by " + username);
        cout << "Authorization approved." << endl;
        return true;
    }

    addAudit("Authorization Failed", reason + " by " + username);
    cout << "Authorization failed." << endl;
    return false;
}

string chooseKycStatus()
{
    vector<string> items;
    items.push_back("1. Pending");
    items.push_back("2. Verified");
    items.push_back("3. Enhanced Due Diligence");

    int selected = interactiveMenuSelection("SELECT KYC STATUS", items);
    int choice = (selected == -1 ? 1 : selected + 1);

    if(choice == 1) return "Pending";
    if(choice == 2) return "Verified";
    return "EDD";
}

string chooseRiskRating()
{
    vector<string> items;
    items.push_back("1. Low");
    items.push_back("2. Medium");
    items.push_back("3. High");

    int selected = interactiveMenuSelection("SELECT RISK RATING", items);
    int choice = (selected == -1 ? 1 : selected + 1);

    if(choice == 1) return "Low";
    if(choice == 2) return "Medium";
    return "High";
}

double totalTransactionsToday(const string& accountNo, const string& typeKeyword)
{
    double total = 0.0;
    string today = currentDate();

    for(int i = 0; i < (int)transactions.size(); i++)
    {
        if(equalsIgnoreCase(transactions[i].accountNo, accountNo) &&
           transactions[i].date == today &&
           containsIgnoreCase(transactions[i].type, typeKeyword))
        {
            total += transactions[i].amount;
        }
    }

    return total;
}

double transferServiceFee(double amount)
{
    double fee = amount * TRANSFER_FEE_RATE;

    if(fee > TRANSFER_FEE_CAP)
    {
        fee = TRANSFER_FEE_CAP;
    }

    if(fee < 0.0)
    {
        fee = 0.0;
    }

    return fee;
}

void createApprovalRequest(const string& requestType, const string& accountNo,
                           const string& relatedAccount, double amount, double fee,
                           const string& note)
{
    ApprovalRequest request;
    request.id = nextApprovalId();
    request.requestType = requestType;
    request.accountNo = accountNo;
    request.relatedAccount = relatedAccount;
    request.amount = amount;
    request.fee = fee;
    request.note = note;
    request.requestedBy = currentUsername.empty() ? "system" : currentUsername;
    request.requestedAt = currentDateTime();
    request.status = "Pending";
    int accountIndex = findAccountIndex(accountNo);
    if(accountIndex != -1)
    {
        request.branchCode = accounts[accountIndex].branchCode;
    }
    if(request.branchCode.empty())
    {
        User* user = currentUserPtr();
        request.branchCode = user != 0 ? user->branchCode : "";
    }
    approvalRequests.push_back(request);

    addAudit("Approval Requested", request.id + " " + requestType + " " + accountNo + " Rs. " + formatMoney(amount));
    saveAll();

    cout << "Transaction not posted yet." << endl;
    cout << "Maker-checker approval request created: " << request.id << endl;
}

bool currentUserCanAuthorize()
{
    User* user = currentUserPtr();

    if(user == 0)
    {
        return false;
    }

    return canAuthorizeSensitiveAction(*user);
}

void printTransferRecipientPreview(const Account& a)
{
    printLine('-', 80);
    cout << "RECIPIENT PREVIEW" << endl;
    cout << "Name            : " << a.name << endl;
    cout << "Father Name     : " << a.fatherName << endl;
    cout << "CNIC            : " << a.cnic << endl;
    cout << "City            : " << a.address << endl;
    cout << "Branch          : " << a.branchCode << " - " << a.branchName << endl;
    cout << "Account Type    : " << a.accountType << endl;
    cout << "Status          : " << a.status << endl;
    cout << "Balance         : Rs. " << formatMoney(a.balance) << endl;
    cout << "Mobile          : " << a.mobile << endl;
    cout << "Email           : " << a.email << endl;
    cout << "Opening Date    : " << a.openDate << endl;
    cout << "Risk Level      : " << a.riskRating << endl;
    printLine('-', 80);
}

void triggerComplianceAlert(Account& account, const string& trigger, const string& reason, double amount)
{
    if(account.status == "Closed")
    {
        return;
    }

    bool needsEscalation = amount >= HIGH_VALUE_TRANSACTION_LIMIT ||
                           containsIgnoreCase(reason, "daily") ||
                           containsIgnoreCase(reason, "high") ||
                           containsIgnoreCase(reason, "suspicious") ||
                           account.kycStatus != "Verified" ||
                           account.pepStatus == "Yes";

    if(!needsEscalation || account.riskRating == "High")
    {
        return;
    }

    account.riskRating = "High";
    account.lastUpdated = currentDateTime();
    addAudit("Compliance Alert", account.accountNo + " " + trigger + " Rs. " + formatMoney(amount) + " | " + reason);
}

bool transactionControlCheck(Account& account, const string& type, double amount,
                             const string& relatedAccount = "", const string& note = "",
                             double fee = 0.0)
{
    User* actingUser = currentUserPtr();
    bool actingUserIsSuper = (actingUser != 0 && isSuperUser(*actingUser));
    if(actingUser != 0 && isBranchTeller(*actingUser))
    {
        double today = 0.0;
        for(int i = 0; i < (int)transactions.size(); i++)
        {
            if(equalsIgnoreCase(transactions[i].performedBy, actingUser->username) &&
               transactions[i].date == currentDate())
            {
                today += transactions[i].amount;
            }
        }

        if(today + amount > actingUser->dailyLimit)
        {
            cout << "Teller daily limit exceeded. Branch manager approval required." << endl;
            addAudit("Teller Limit Exceeded", actingUser->username + " " + formatMoney(today + amount));
            return false;
        }
    }

    if(account.status == "Frozen")
    {
        cout << "Transaction blocked: account is frozen. Reason: " << (account.freezeReason.empty() ? "Not provided" : account.freezeReason) << endl;
        addAudit("Frozen Account Block", account.accountNo + " " + type);
        return false;
    }

    int branchIndex = findBranchIndexByCode(account.branchCode);
    if(branchIndex != -1)
    {
        Branch& branch = branches[branchIndex];
        if(branch.isActive == 0)
        {
            cout << "Branch is disabled. Transaction rejected." << endl;
            addAudit("Branch Disabled Block", account.accountNo + " " + branch.code);
            return false;
        }

        if(!branchIsOpenForTransactions(branch) && !actingUserIsSuper)
        {
            cout << "Transactions are outside branch working hours. Authorization required." << endl;
            addAudit("Branch Hours Block", account.accountNo + " outside working hours");
            return false;
        }

        if(containsIgnoreCase(type, "Withdrawal") && !branchHasCashForWithdrawal(branch, amount))
        {
            cout << "Branch cash is insufficient for this withdrawal." << endl;
            addAudit("Branch Cash Block", account.accountNo + " " + type);
            return false;
        }
    }
    if(account.kycStatus != "Verified" && amount > KYC_TRANSACTION_LIMIT)
    {
        cout << "Transaction blocked: KYC is " << account.kycStatus
             << ". Verify KYC before transactions above Rs. "
             << formatMoney(KYC_TRANSACTION_LIMIT) << "." << endl;
        addAudit("KYC Block", account.accountNo + " " + type + " Rs. " + formatMoney(amount));
        return false;
    }

    bool approvalRequired = false;
    string approvalReason = "";

    if(account.riskRating == "High" && amount > KYC_TRANSACTION_LIMIT)
    {
        approvalRequired = true;
        approvalReason = "High risk customer transaction";
    }

    if(amount >= HIGH_VALUE_TRANSACTION_LIMIT)
    {
        approvalRequired = true;
        approvalReason = "High value transaction";
    }

    if(containsIgnoreCase(type, "Withdrawal"))
    {
        double today = totalTransactionsToday(account.accountNo, "Withdrawal");

        if(today + amount > DAILY_CASH_WITHDRAWAL_LIMIT)
        {
            approvalRequired = true;
            approvalReason = "Daily withdrawal limit override";
        }
    }

    if(containsIgnoreCase(type, "Transfer"))
    {
        double today = totalTransactionsToday(account.accountNo, "Transfer Out");

        if(today + amount > DAILY_TRANSFER_LIMIT)
        {
            approvalRequired = true;
            approvalReason = "Daily transfer limit override";
        }
    }

    if(approvalRequired)
    {
        if(!currentUserCanAuthorize())
        {
            createApprovalRequest(type, account.accountNo, relatedAccount, amount, fee,
                                  approvalReason + (note.empty() ? "" : (" | " + note)));
            return false;
        }

        addAudit("Self Authorized", account.accountNo + " " + type + " " + approvalReason);
    }

    if(amount >= CASH_TRANSACTION_REPORT_LIMIT)
    {
        string source = readLine("Large transaction source/purpose note: ", false);
        addAudit("CTR Flag", account.accountNo + " " + type + " Rs. " + formatMoney(amount) + " | " + source);
    }

    if(amount >= HIGH_VALUE_TRANSACTION_LIMIT || approvalRequired)
    {
        triggerComplianceAlert(account, type, approvalReason.empty() ? "High value transaction" : approvalReason, amount);
    }

    return true;
}

int findUserIndex(const string& username)
{
    for(int i = 0; i < (int)users.size(); i++)
    {
        if(equalsIgnoreCase(users[i].username, username))
        {
            return i;
        }
    }
    return -1;
}

int findUserIndexByEmployeeId(const string& employeeId)
{
    for(int i = 0; i < (int)users.size(); i++)
    {
        if(equalsIgnoreCase(users[i].employeeId, employeeId))
        {
            return i;
        }
    }
    return -1;
}

int findAccountIndex(const string& accountNo)
{
    for(int i = 0; i < (int)accounts.size(); i++)
    {
        if(equalsIgnoreCase(accounts[i].accountNo, accountNo))
        {
            return i;
        }
    }
    return -1;
}

int findLoanIndex(const string& loanId)
{
    for(int i = 0; i < (int)loans.size(); i++)
    {
        if(equalsIgnoreCase(loans[i].id, loanId))
        {
            return i;
        }
    }
    return -1;
}

int findFixedDepositIndex(const string& fdId)
{
    for(int i = 0; i < (int)fixedDeposits.size(); i++)
    {
        if(equalsIgnoreCase(fixedDeposits[i].id, fdId))
        {
            return i;
        }
    }
    return -1;
}

int findEmployeeIndex(const string& employeeId)
{
    for(int i = 0; i < (int)employees.size(); i++)
    {
        if(equalsIgnoreCase(employees[i].id, employeeId))
        {
            return i;
        }
    }
    return -1;
}

int findBranchIndexByCode(const string& code)
{
    for(int i = 0; i < (int)branches.size(); i++)
    {
        if(branches[i].code == code)
        {
            return i;
        }
    }
    return -1;
}

bool cnicAlreadyHasActiveAccount(const string& cnic)
{
    for(int i = 0; i < (int)accounts.size(); i++)
    {
        if(accounts[i].cnic == cnic && accounts[i].status != "Closed")
        {
            return true;
        }
    }
    return false;
}

int suffixNumber(const string& id, const string& prefix)
{
    if(id.find(prefix) != 0)
    {
        return 0;
    }

    return stringToInt(id.substr(prefix.length()), 0);
}

string nextAccountNo()
{
    // MySQL-only: attempt database query first
    MYSQL_RES* result = querySql("SELECT account_no FROM accounts ORDER BY account_no DESC LIMIT 1");
    if(result)
    {
        MYSQL_ROW row = mysql_fetch_row(result);
        string value = "BMS100001";
        if(row && row[0])
        {
            value = row[0];
        }
        mysql_free_result(result);

        int suffix = suffixNumber(value, "BMS");
        return "BMS" + makePaddedNumber(suffix + 1, 6);
    }

    // Fallback to in-memory lookup
    int maxNumber = 100000;

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        maxNumber = max(maxNumber, suffixNumber(accounts[i].accountNo, "BMS"));
    }

    return "BMS" + makePaddedNumber(maxNumber + 1, 6);
}

string nextTransactionId()
{
    // MySQL-only: attempt database query first
    MYSQL_RES* result = querySql("SELECT transaction_id FROM transactions ORDER BY transaction_id DESC LIMIT 1");
    if(result)
    {
        MYSQL_ROW row = mysql_fetch_row(result);
        string value = "TXN000000";
        if(row && row[0])
        {
            value = row[0];
        }
        mysql_free_result(result);

        int suffix = suffixNumber(value, "TXN");
        return "TXN" + makePaddedNumber(suffix + 1, 6);
    }

    // Fallback to in-memory lookup
    int maxNumber = 0;

    for(int i = 0; i < (int)transactions.size(); i++)
    {
        maxNumber = max(maxNumber, suffixNumber(transactions[i].id, "TXN"));
    }

    return "TXN" + makePaddedNumber(maxNumber + 1, 6);
}

string nextApprovalId()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        MYSQL_RES* result = querySql("SELECT id FROM approval_requests ORDER BY id DESC LIMIT 1");
        if(result)
        {
            MYSQL_ROW row = mysql_fetch_row(result);
            string value = "APR000000";
            if(row && row[0])
            {
                value = row[0];
            }
            mysql_free_result(result);

            int suffix = suffixNumber(value, "APR");
            return "APR" + makePaddedNumber(suffix + 1, 6);
        }
    }
#endif

    int maxNumber = 0;

    for(int i = 0; i < (int)approvalRequests.size(); i++)
    {
        maxNumber = max(maxNumber, suffixNumber(approvalRequests[i].id, "APR"));
    }

    return "APR" + makePaddedNumber(maxNumber + 1, 6);
}

string nextLoanId()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        MYSQL_RES* result = querySql("SELECT loan_id FROM loans ORDER BY loan_id DESC LIMIT 1");
        if(result)
        {
            MYSQL_ROW row = mysql_fetch_row(result);
            string value = "LN00000";
            if(row && row[0])
            {
                value = row[0];
            }
            mysql_free_result(result);

            int suffix = suffixNumber(value, "LN");
            return "LN" + makePaddedNumber(suffix + 1, 5);
        }
    }
#endif

    int maxNumber = 0;

    for(int i = 0; i < (int)loans.size(); i++)
    {
        maxNumber = max(maxNumber, suffixNumber(loans[i].id, "LN"));
    }

    return "LN" + makePaddedNumber(maxNumber + 1, 5);
}

string nextFixedDepositId()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        MYSQL_RES* result = querySql("SELECT fd_id FROM fixed_deposits ORDER BY fd_id DESC LIMIT 1");
        if(result)
        {
            MYSQL_ROW row = mysql_fetch_row(result);
            string value = "FD00000";
            if(row && row[0])
            {
                value = row[0];
            }
            mysql_free_result(result);

            int suffix = suffixNumber(value, "FD");
            return "FD" + makePaddedNumber(suffix + 1, 5);
        }
    }
#endif

    int maxNumber = 0;

    for(int i = 0; i < (int)fixedDeposits.size(); i++)
    {
        maxNumber = max(maxNumber, suffixNumber(fixedDeposits[i].id, "FD"));
    }

    return "FD" + makePaddedNumber(maxNumber + 1, 5);
}

string nextEmployeeId()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        MYSQL_RES* result = querySql("SELECT employee_id FROM employees ORDER BY employee_id DESC LIMIT 1");
        if(result)
        {
            MYSQL_ROW row = mysql_fetch_row(result);
            string value = "EMP0000";
            if(row && row[0])
            {
                value = row[0];
            }
            mysql_free_result(result);

            int suffix = suffixNumber(value, "EMP");
            return "EMP" + makePaddedNumber(suffix + 1, 4);
        }
    }
#endif

    int maxNumber = 0;

    for(int i = 0; i < (int)employees.size(); i++)
    {
        maxNumber = max(maxNumber, suffixNumber(employees[i].id, "EMP"));
    }

    return "EMP" + makePaddedNumber(maxNumber + 1, 4);
}

string nextAuditId()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        MYSQL_RES* result = querySql("SELECT audit_id FROM audit_logs ORDER BY audit_id DESC LIMIT 1");
        if(result)
        {
            MYSQL_ROW row = mysql_fetch_row(result);
            string value = "LOG000000";
            if(row && row[0])
            {
                value = row[0];
            }
            mysql_free_result(result);

            int suffix = suffixNumber(value, "LOG");
            return "LOG" + makePaddedNumber(suffix + 1, 6);
        }
    }
#endif

    int maxNumber = 0;

    for(int i = 0; i < (int)auditLogs.size(); i++)
    {
        maxNumber = max(maxNumber, suffixNumber(auditLogs[i].id, "LOG"));
    }

    return "LOG" + makePaddedNumber(maxNumber + 1, 6);
}

bool ensureDirectory(const string& path)
{
    if(path.empty())
    {
        return true;
    }

#ifdef _WIN32
    if(CreateDirectoryA(path.c_str(), NULL) || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        return true;
    }
#else
    if(mkdir(path.c_str(), 0755) == 0 || errno == EEXIST)
    {
        return true;
    }
#endif

    return false;
}

bool fileExists(const string& path)
{
    ifstream file(path.c_str());
    return file.good();
}

void initializeDataStore()
{
    ensureFolders();

    vector<string> files = managedDataFiles();
    files.push_back("settings.txt");
    files.push_back("sync_log.txt");
    files.push_back("checksums.txt");
    files.push_back("corrupt_records.txt");
    files.push_back("version.txt");
    files.push_back("wal.txt");

    for(int i = 0; i < (int)files.size(); i++)
    {
        string path = dataPath(files[i]);
        if(!fileExists(path))
        {
            ofstream file(path.c_str());
            if(file)
            {
                file.close();
            }
        }
    }
}

vector<string> readAllLines(const string& path)
{
    vector<string> lines;
#ifdef USE_MYSQL
    writeStartupDiagnostic("Deprecated file read attempted: " + path + " (MySQL-only mode)");
    return lines;
#else
    ifstream file(path.c_str());
    string line;
,
    while(getline(file, line))
    {
        if(!trim(line).empty())
        {
            lines.push_back(line);
        }
    }

    return lines;
#endif
}

void appendRawLine(const string& path, const string& line)
{
#ifdef USE_MYSQL
    writeStartupDiagnostic("Deprecated appendRawLine attempted: " + path + " data=" + line + " (MySQL-only mode)");
    return;
#else
    ensureFolders();
    ofstream file(path.c_str(), ios::app);

    if(file)
    {
        file << line << endl;
        file.close();
    }
    else
    {
        string fallback = dataPath("corrupt_records.txt");
        ofstream fallbackFile(fallback.c_str(), ios::app);
        if(fallbackFile)
        {
            fallbackFile << currentDateTime() << "|APPEND_RAW_FAILED|" << path << "|" << line << endl;
            fallbackFile.close();
        }
    }
#endif
}

void writeAllLines(const string& path, const vector<string>& lines)
{
#ifdef USE_MYSQL
    (void)lines;
    writeStartupDiagnostic("Deprecated writeAllLines attempted: " + path + " (MySQL-only mode) - skipping file write");
    return;
#else
    ensureFolders();
    string tempPath = path + ".tmp";
    ofstream file(tempPath.c_str(), ios::out | ios::trunc);

    if(!file)
    {
        appendRawLine(dataPath("corrupt_records.txt"), currentDateTime() + "|WRITE_OPEN_FAILED|" + path);
        return;
    }

    for(int i = 0; i < (int)lines.size(); i++)
    {
        file << lines[i] << endl;
    }

    file.close();

    if(!file)
    {
        appendRawLine(dataPath("corrupt_records.txt"), currentDateTime() + "|WRITE_FAILED|" + path);
        remove(tempPath.c_str());
        return;
    }

    if(remove(path.c_str()) != 0 && errno != ENOENT)
    {
        appendRawLine(dataPath("corrupt_records.txt"), currentDateTime() + "|REMOVE_FAILED|" + path);
    }

    if(rename(tempPath.c_str(), path.c_str()) != 0)
    {
        appendRawLine(dataPath("corrupt_records.txt"), currentDateTime() + "|RENAME_FAILED|" + tempPath + "|" + path);
        remove(tempPath.c_str());
    }
#endif
}

string dataPath(const string& fileName)
{
    return DATA_DIR + "/" + fileName;
}

string exportPath(const string& fileName)
{
    return EXPORT_DIR + "/" + fileName;
}

string backupPath(const string& fileName)
{
    return BACKUP_DIR + "/" + fileName;
}

vector<string> managedDataFiles()
{
    vector<string> files;
    files.push_back("branches.txt");
    files.push_back("users.txt");
    files.push_back("accounts.txt");
    files.push_back("transactions.txt");
    files.push_back("approvals.txt");
    files.push_back("loans.txt");
    files.push_back("fixed_deposits.txt");
    files.push_back("employees.txt");
    files.push_back("audit_logs.txt");
    files.push_back("journal.txt");
    files.push_back("employee_login_master.txt");
    return files;
}

unsigned long crc32File(const string& path)
{
    ifstream file(path.c_str(), ios::binary);
    if(!file.is_open() || !file.good())
    {
        appendRawLine(dataPath("sync_log.txt"), currentDateTime() + "|CRC32_FILE_NOT_FOUND|" + path);
        return 0UL;
    }

    unsigned long crc = 0xFFFFFFFFUL;
    char ch;

    while(file.get(ch))
    {
        crc ^= (unsigned char)ch;

        for(int i = 0; i < 8; i++)
        {
            if(crc & 1UL)
            {
                crc = (crc >> 1) ^ 0xEDB88320UL;
            }
            else
            {
                crc >>= 1;
            }
        }
    }

    file.close();
    return crc ^ 0xFFFFFFFFUL;
}

string hexNumber(unsigned long value)
{
    stringstream ss;
    ss << hex << uppercase << value;
    return ss.str();
}

void recordWal(const string& status, const string& operation)
{
    appendRawLine(dataPath("wal.txt"), currentDateTime() + "|" + status + "|" + operation + "|" + machineName());
}

void checkWalOnStartup()
{
    vector<string> lines = readAllLines(dataPath("wal.txt"));

    if(!lines.empty())
    {
        appendRawLine(dataPath("sync_log.txt"), currentDateTime() + "|WAL_RECOVERY_CHECK|" + intToString((int)lines.size()) + " records reviewed");
        ofstream clearFile(dataPath("wal.txt").c_str());
        clearFile.close();
    }
}

void saveChecksums()
{
    vector<string> files = managedDataFiles();
    ofstream file(dataPath("checksums.txt").c_str());

    for(int i = 0; i < (int)files.size(); i++)
    {
        string path = dataPath(files[i]);
        ifstream exists(path.c_str());

        if(exists)
        {
            file << files[i] << "|" << hexNumber(crc32File(path)) << endl;
        }
    }
}

void verifyChecksums()
{
    vector<string> lines = readAllLines(dataPath("checksums.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        vector<string> fields = splitFields(lines[i]);

        if(fields.size() < 2)
        {
            appendRawLine(dataPath("corrupt_records.txt"), currentDateTime() + "|CHECKSUM_BAD_ROW|" + lines[i]);
            continue;
        }

        string fileName = fieldAt(fields, 0, "");
        string expected = fieldAt(fields, 1, "");
        string actual = hexNumber(crc32File(dataPath(fileName)));

        if(expected != actual)
        {
            appendRawLine(dataPath("corrupt_records.txt"), currentDateTime() + "|CHECKSUM_MISMATCH|" + fileName + "|expected=" + expected + "|actual=" + actual);
        }
    }
}

void loadVersionCounter()
{
    vector<string> lines = readAllLines(dataPath("version.txt"));

    if(!lines.empty())
    {
        dataVersion = stringToInt(lines[0], 0);
    }
}

void saveVersionCounter()
{
    ofstream file(dataPath("version.txt").c_str());
    file << dataVersion << endl;
}

void appendFinancialJournal(const Transaction& transaction)
{
    appendRawLine(dataPath("journal.txt"),
                  transaction.id + "|" + transaction.accountNo + "|" + transaction.type + "|" +
                  doubleToStorage(transaction.amount) + "|" + doubleToStorage(transaction.fee) + "|" +
                  doubleToStorage(transaction.balanceAfter) + "|" + transaction.date + "|" +
                  transaction.time + "|" + transaction.performedBy + "|" + transaction.reference);
}

void performAutoBackupNoSave()
{
    ensureFolders();
    string stamp = timestampForFile();
    vector<string> files = managedDataFiles();

    for(int i = 0; i < (int)files.size(); i++)
    {
        ifstream in(dataPath(files[i]).c_str(), ios::binary);
        ofstream out(backupPath(files[i] + "_" + stamp + ".bak").c_str(), ios::binary);
        char ch;

        while(in.get(ch))
        {
            out.put(ch);
        }
    }

    appendRawLine(dataPath("sync_log.txt"), currentDateTime() + "|AUTO_BACKUP|" + stamp);
}

void exportBundle()
{
    printHeader("EXPORT DATA BUNDLE");
    ensureFolders();
    string bundleName = dataPath("bundle_" + timestampForFile() + ".dat");
    ofstream bundle(bundleName.c_str());
    vector<string> files = managedDataFiles();

    if(!bundle)
    {
        printError("Unable to create data bundle file.");
        return;
    }

    for(int i = 0; i < (int)files.size(); i++)
    {
        vector<string> lines = readAllLines(dataPath(files[i]));
        bundle << "BEGIN_FILE|" << files[i] << "|" << lines.size() << endl;

        for(int j = 0; j < (int)lines.size(); j++)
        {
            bundle << lines[j] << endl;
        }

        bundle << "END_FILE|" << files[i] << endl;
    }

    bundle.close();
    appendRawLine(dataPath("sync_log.txt"), currentDateTime() + "|EXPORT_BUNDLE|" + bundleName);
    cout << "Bundle exported: " << bundleName << endl;
}

void importBundle()
{
    printHeader("IMPORT DATA BUNDLE");
    string bundleName = readLine("Bundle file path: ", false);
    if(bundleName.empty())
    {
        printError("Bundle file path is required.");
        return;
    }

    ifstream bundle(bundleName.c_str());
    if(!bundle)
    {
        printError("Bundle file not found.");
        return;
    }

    ensureFolders();
    string line;
    while(getline(bundle, line))
    {
        if(line.find("BEGIN_FILE|") == 0)
        {
            vector<string> header = splitFields(line);
            string fileName = fieldAt(header, 1, "");
            int count = stringToInt(fieldAt(header, 2, "0"), 0);
            vector<string> lines;

            for(int i = 0; i < count && getline(bundle, line); i++)
            {
                lines.push_back(line);
            }

            if(!fileName.empty())
            {
                writeAllLines(dataPath(fileName), lines);
            }
        }
    }

    bundle.close();
    appendRawLine(dataPath("sync_log.txt"), currentDateTime() + "|IMPORT_BUNDLE|" + bundleName);
    cout << "Bundle import completed. Restart recommended." << endl;
}

void initializeBranches()
{
    branches.clear();

    string codes[20] = {
        "001", "002", "003", "004", "005", "006", "007", "008", "009", "010",
        "011", "012", "013", "014", "015", "016", "017", "018", "019", "020"
    };

    string names[20] = {
        "Head Office Karachi", "Gulshan Karachi", "DHA Karachi", "Clifton Karachi",
        "Lahore Main", "Gulberg Lahore", "Johar Town Lahore", "Islamabad Main",
        "F-7 Islamabad", "G-11 Islamabad", "Rawalpindi", "Peshawar", "Quetta",
        "Multan", "Faisalabad", "Sialkot", "Gujranwala", "Hyderabad", "Sukkur", "Other"
    };

    string cities[20] = {
        "Karachi", "Karachi", "Karachi", "Karachi", "Lahore", "Lahore", "Lahore",
        "Islamabad", "Islamabad", "Islamabad", "Rawalpindi", "Peshawar", "Quetta",
        "Multan", "Faisalabad", "Sialkot", "Gujranwala", "Hyderabad", "Sukkur", "Other"
    };

    for(int i = 0; i < 20; i++)
    {
        Branch b;
        b.code = codes[i];
        b.name = names[i];
        b.city = cities[i];
        b.address = "Main Road, " + cities[i];
        b.phone = "021-0000000";
        b.manager = "Branch Manager " + intToString(i + 1);
        b.targetDeposits = 10000000.0;
        b.targetLoans = 5000000.0;
        branches.push_back(b);
    }
}

void loadBranches()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        loadBranchesDb();
        return;
    }
#endif
    branches.clear();
    vector<string> lines = readAllLines(dataPath("branches.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        if(i == 0 && lines[i].find("code|name|") == 0)
        {
            continue;
        }

        vector<string> f = splitFields(lines[i]);
        if(f.size() < 3)
        {
            continue;
        }

        Branch b;
        b.code = fieldAt(f, 0, "");
        b.name = fieldAt(f, 1, "");
        b.city = fieldAt(f, 2, "");
        b.manager = fieldAt(f, 3, "");
        b.address = fieldAt(f, 4, "");
        b.phone = fieldAt(f, 5, "");
        b.targetDeposits = 10000000.0;
        b.targetLoans = 5000000.0;

        if(!b.code.empty())
        {
            branches.push_back(b);
        }
    }

    if(branches.empty())
    {
        initializeBranches();
    }
}

void saveBranches()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        saveBranchesDb();
        return;
    }
#endif
    vector<string> lines;

    for(int i = 0; i < (int)branches.size(); i++)
    {
        Branch& b = branches[i];
        vector<string> f;
        f.push_back(b.code);
        f.push_back(b.name);
        f.push_back(b.city);
        f.push_back(b.manager);
        f.push_back(b.address);
        f.push_back(b.phone);
        lines.push_back(joinFields(f));
    }

    writeAllLines(dataPath("branches.txt"), lines);
}

void refreshLiveDataFromDatabase()
{
#ifdef USE_MYSQL
    if(db.isConnected())
    {
        applyRuntimeBranding();
        loadBranchesDb();
        loadUsersDb();
        loadAccountsDb();
        loadTransactionsDb();
        loadApprovalRequestsDb();
        loadLoansDb();
        loadFixedDepositsDb();
        loadEmployeesDb();
        loadAuditLogsDb();
    }
#endif
}

void initLiveSync()
{
    // MySQL-only mode: live sync is handled through direct DB reloads.
}

void initializeLiveSync()
{
    initLiveSync();
}

void stopLiveSync()
{
    // No active background sync thread in MySQL mode.
}

void checkAndSyncChanges()
{
#ifdef USE_MYSQL
    if(shouldRefreshLiveDataFromDatabase())
    {
        refreshLiveDataFromDatabase();
    }
#else
    refreshLiveDataFromDatabase();
#endif
}

void notifyLiveDataModified(const vector<string>& files)
{
#ifdef USE_MYSQL
    if(!db.isConnected())
    {
        return;
    }

    for(int i = 0; i < (int)files.size(); i++)
    {
        const string& item = files[i];

        if(item == "settings")
        {
            applyRuntimeBranding();
        }
        else if(item == "branches")
        {
            loadBranchesDb();
        }
        else if(item == "users")
        {
            loadUsersDb();
        }
        else if(item == "employees")
        {
            loadEmployeesDb();
        }
        else if(item == "accounts")
        {
            loadAccountsDb();
        }
        else if(item == "transactions")
        {
            loadTransactionsDb();
        }
        else if(item == "approvals")
        {
            loadApprovalRequestsDb();
        }
        else if(item == "loans")
        {
            loadLoansDb();
        }
        else if(item == "fixed_deposits")
        {
            loadFixedDepositsDb();
        }
        else if(item == "audit_logs")
        {
            loadAuditLogsDb();
        }
    }
#endif
}

void reloadLiveData(const vector<string>& modifiedFiles)
{
    for(int i = 0; i < (int)modifiedFiles.size(); i++)
    {
        const string& item = modifiedFiles[i];

        if(item == "branches")
        {
            loadBranches();
        }
        else if(item == "users")
        {
            loadUsers();
        }
        else if(item == "employees")
        {
            loadEmployees();
        }
        else if(item == "accounts")
        {
            loadAccounts();
        }
        else if(item == "transactions")
        {
            loadTransactions();
        }
        else if(item == "settings")
        {
            // No dedicated settings loader in core yet; data file changes are detected for future sync.
        }
    }
}

void saveUsers()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        saveUsersDb();
        return;
    }
#endif
    vector<string> lines;

    for(int i = 0; i < (int)users.size(); i++)
    {
        vector<string> f;
        f.push_back(users[i].username);
        f.push_back(users[i].passwordHash);
        f.push_back(users[i].passwordSalt);
        f.push_back(intToString(users[i].department));
        f.push_back(intToString(users[i].role));
        f.push_back(users[i].fullName);
        f.push_back(users[i].employeeId);
        f.push_back(users[i].designation);
        f.push_back(users[i].dob);
        f.push_back(users[i].cnic);
        f.push_back(users[i].branchCode);
        f.push_back(users[i].phone);
        f.push_back(users[i].email);
        f.push_back(users[i].status);
        f.push_back(users[i].lastLogin);
        f.push_back(intToString(users[i].failedAttempts));
        f.push_back(intToString(users[i].locked));
        f.push_back(users[i].passwordHistory);
        f.push_back(users[i].employeePinHash);
        lines.push_back(joinFields(f));
    }

    writeAllLines(dataPath("users.txt"), lines);
}

void loadUsers()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        loadUsersDb();
        return;
    }
#endif
    users.clear();
    vector<string> lines = readAllLines(dataPath("users.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        vector<string> f = splitFields(lines[i]);
        User u;
        u.username = fieldAt(f, 0, "");
        u.passwordHash = fieldAt(f, 1, "");
        // Backwards-compatible: new files include passwordSalt at index 2
        if(f.size() >= 19)
        {
            u.passwordSalt = fieldAt(f, 2, "");
        }
        else
        {
            u.passwordSalt = "";
        }
        // Determine whether the file contains the new salted format
        if(f.size() >= 19)
        {
            // New format: username(0), passwordHash(1), passwordSalt(2), department(3), role(4), fullName(5), employeeId(6), designation(7), dob(8), cnic(9), branchCode(10), phone(11), email(12), status(13), lastLogin(14), failedAttempts(15), locked(16), passwordHistory(17), employeePinHash(18)
            u.department = stringToInt(fieldAt(f, 3, "0"), 0);
            u.role = stringToInt(fieldAt(f, 4, "0"), 0);
            u.fullName = fieldAt(f, 5, "");
            u.employeeId = fieldAt(f, 6, "");
            u.designation = fieldAt(f, 7, roleName(u.department, u.role));
            u.dob = fieldAt(f, 8, "");
            u.cnic = fieldAt(f, 9, "");
            u.branchCode = fieldAt(f, 10, "001");
            u.phone = fieldAt(f, 11, "");
            u.email = fieldAt(f, 12, "");
            u.status = fieldAt(f, 13, "Active");
            u.lastLogin = fieldAt(f, 14, "");
            u.failedAttempts = stringToInt(fieldAt(f, 15, "0"), 0);
            u.locked = stringToInt(fieldAt(f, 16, "0"), 0);
            u.passwordHistory = fieldAt(f, 17, "");
            u.employeePinHash = fieldAt(f, 18, "");
        }
        else
        {
            // Legacy format without salt: username(0), passwordHash(1), department(2), role(3), fullName(4), employeeId(5), designation(6), dob(7), cnic(8), branchCode(9), phone(10), email(11), status(12), lastLogin(13), failedAttempts(14), locked(15), passwordHistory(16), employeePinHash(17)
            u.department = stringToInt(fieldAt(f, 2, "0"), 0);
            u.role = stringToInt(fieldAt(f, 3, "0"), 0);
            u.fullName = fieldAt(f, 4, "");
            u.employeeId = fieldAt(f, 5, "");
            u.designation = roleName(u.department, u.role);
            u.dob = "";
            u.cnic = "";
            u.branchCode = "001";
            u.phone = fieldAt(f, 6, "");
            u.email = fieldAt(f, 7, "");
            u.status = fieldAt(f, 8, "Active");
            u.lastLogin = fieldAt(f, 9, "");
            u.failedAttempts = 0;
            u.locked = 0;
        }

        if(!u.username.empty())
        {
            users.push_back(u);
        }
    }
}

void saveAccounts()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        saveAccountsDb();
        return;
    }
#endif
    vector<string> lines;

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        Account& a = accounts[i];
        vector<string> f;
        f.push_back(a.customerId);
        f.push_back(a.accountNo);
        f.push_back(a.name);
        f.push_back(a.jointName);
        f.push_back(a.fatherName);
        f.push_back(a.dob);
        f.push_back(intToString(a.age));
        f.push_back(a.gender);
        f.push_back(a.cnic);
        f.push_back(a.mobile);
        f.push_back(a.email);
        f.push_back(a.address);
        f.push_back(doubleToStorage(a.balance));
        f.push_back(a.accountType);
        f.push_back(a.status);
        f.push_back(a.openDate);
        f.push_back(a.branchCode);
        f.push_back(a.branchName);
        f.push_back(a.nomineeName);
        f.push_back(a.nomineeRelation);
        f.push_back(a.nomineeCNIC);
        f.push_back(a.sourceOfIncome);
        f.push_back(a.occupation);
        f.push_back(a.companyName);
        f.push_back(a.businessName);
        f.push_back(a.businessType);
        f.push_back(doubleToStorage(a.annualIncome));
        f.push_back(a.purpose);
        f.push_back(intToString(a.chequeBookRequested));
        f.push_back(a.atmCardNo);
        f.push_back(intToString(a.atmPin));
        f.push_back(a.atmStatus);
        f.push_back(a.nationalTaxNumber);
        f.push_back(a.kycStatus);
        f.push_back(a.riskRating);
        f.push_back(a.pepStatus);
        f.push_back(a.accountOfficer);
        f.push_back(a.lastKycReview);
        f.push_back(a.lastUpdated);
        lines.push_back(joinFields(f));
    }

    writeAllLines(dataPath("accounts.txt"), lines);
}

void loadAccounts()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        loadAccountsDb();
        return;
    }
#endif
    accounts.clear();
    vector<string> lines = readAllLines(dataPath("accounts.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        vector<string> f = splitFields(lines[i]);
        Account a;
        int offset = 0;

        if(f.size() >= 39)
        {
            a.customerId = fieldAt(f, 0, "");
            offset = 1;
        }
        else
        {
            a.customerId = "";
        }

        a.accountNo = fieldAt(f, offset + 0, "");
        a.name = fieldAt(f, offset + 1, "");
        a.jointName = fieldAt(f, offset + 2, "");
        a.fatherName = fieldAt(f, offset + 3, "");
        a.dob = fieldAt(f, offset + 4, "");
        a.age = stringToInt(fieldAt(f, offset + 5, "0"), 0);
        a.gender = fieldAt(f, offset + 6, "");
        a.cnic = fieldAt(f, offset + 7, "");
        a.mobile = fieldAt(f, offset + 8, "");
        a.email = fieldAt(f, offset + 9, "");
        a.address = fieldAt(f, offset + 10, "");
        a.balance = stringToDouble(fieldAt(f, offset + 11, "0"), 0.0);
        a.accountType = fieldAt(f, offset + 12, "Savings");
        a.status = fieldAt(f, offset + 13, "Active");
        a.openDate = fieldAt(f, offset + 14, "");
        a.branchCode = fieldAt(f, offset + 15, "");
        a.branchName = fieldAt(f, offset + 16, "");
        a.nomineeName = fieldAt(f, offset + 17, "");
        a.nomineeRelation = fieldAt(f, offset + 18, "");
        a.nomineeCNIC = fieldAt(f, offset + 19, "");
        a.sourceOfIncome = fieldAt(f, offset + 20, "");
        a.occupation = fieldAt(f, offset + 21, "");
        a.companyName = fieldAt(f, offset + 22, "");
        a.businessName = fieldAt(f, offset + 23, "");
        a.businessType = fieldAt(f, offset + 24, "");
        a.annualIncome = stringToDouble(fieldAt(f, offset + 25, "0"), 0.0);
        a.purpose = fieldAt(f, offset + 26, "");
        a.chequeBookRequested = stringToInt(fieldAt(f, offset + 27, "0"), 0);
        a.atmCardNo = fieldAt(f, offset + 28, "");
        a.atmPin = stringToInt(fieldAt(f, offset + 29, "0"), 0);
        a.atmStatus = fieldAt(f, offset + 30, "Not Issued");

        if(offset == 1)
        {
            a.nationalTaxNumber = fieldAt(f, 32, "");
            a.kycStatus = fieldAt(f, 33, "Pending");
            a.riskRating = fieldAt(f, 34, "Low");
            a.pepStatus = fieldAt(f, 35, "No");
            a.accountOfficer = fieldAt(f, 36, "");
            a.lastKycReview = fieldAt(f, 37, "");
            a.lastUpdated = fieldAt(f, 38, "");
        }
        else
        {
            a.nationalTaxNumber = "";
            a.kycStatus = "Pending";
            a.riskRating = "Low";
            a.pepStatus = "No";
            a.accountOfficer = "";
            a.lastKycReview = "";
            a.lastUpdated = fieldAt(f, 31, "");
        }

        if(a.customerId.empty() && !a.accountNo.empty())
        {
            a.customerId = "CUST" + a.accountNo.substr(3);
        }

        if(!a.accountNo.empty())
        {
            accounts.push_back(a);
        }
    }
}

void saveTransactions()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        saveTransactionsDb();
        return;
    }
#endif
    vector<string> lines;

    for(int i = 0; i < (int)transactions.size(); i++)
    {
        Transaction& t = transactions[i];
        vector<string> f;
        f.push_back(t.id);
        f.push_back(t.accountNo);
        f.push_back(t.type);
        f.push_back(doubleToStorage(t.amount));
        f.push_back(t.relatedAccount);
        f.push_back(t.date);
        f.push_back(t.time);
        f.push_back(t.note);
        f.push_back(t.performedBy);
        f.push_back(t.channel);
        f.push_back(t.reference);
        f.push_back(t.status);
        f.push_back(doubleToStorage(t.fee));
        f.push_back(doubleToStorage(t.balanceAfter));
        lines.push_back(joinFields(f));
    }

    writeAllLines(dataPath("transactions.txt"), lines);
}

void loadTransactions()
{
    transactions.clear();
    vector<string> lines = readAllLines(dataPath("transactions.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        vector<string> f = splitFields(lines[i]);
        Transaction t;
        t.id = fieldAt(f, 0, "");
        t.accountNo = fieldAt(f, 1, "");
        t.type = fieldAt(f, 2, "");
        t.amount = stringToDouble(fieldAt(f, 3, "0"), 0.0);
        t.relatedAccount = fieldAt(f, 4, "");
        t.date = fieldAt(f, 5, "");
        t.time = fieldAt(f, 6, "");
        t.note = fieldAt(f, 7, "");
        t.performedBy = fieldAt(f, 8, "");

        if(f.size() >= 14)
        {
            t.channel = fieldAt(f, 9, "Branch");
            t.reference = fieldAt(f, 10, "");
            t.status = fieldAt(f, 11, "Posted");
            t.fee = stringToDouble(fieldAt(f, 12, "0"), 0.0);
            t.balanceAfter = stringToDouble(fieldAt(f, 13, "0"), 0.0);
        }
        else
        {
            t.channel = "Branch";
            t.reference = "";
            t.status = "Posted";
            t.fee = 0.0;
            t.balanceAfter = stringToDouble(fieldAt(f, 9, "0"), 0.0);
        }

        if(!t.id.empty())
        {
            transactions.push_back(t);
        }
    }
}

void saveApprovalRequests()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        saveApprovalRequestsDb();
        return;
    }
#endif
    vector<string> lines;

    for(int i = 0; i < (int)approvalRequests.size(); i++)
    {
        ApprovalRequest& r = approvalRequests[i];
        vector<string> f;
        f.push_back(r.id);
        f.push_back(r.requestType);
        f.push_back(r.accountNo);
        f.push_back(r.relatedAccount);
        f.push_back(doubleToStorage(r.amount));
        f.push_back(doubleToStorage(r.fee));
        f.push_back(r.note);
        f.push_back(r.requestedBy);
        f.push_back(r.requestedAt);
        f.push_back(r.status);
        f.push_back(r.checkedBy);
        f.push_back(r.checkedAt);
        f.push_back(r.decisionNote);
        lines.push_back(joinFields(f));
    }

    writeAllLines(dataPath("approvals.txt"), lines);
}

void loadApprovalRequests()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        loadApprovalRequestsDb();
        return;
    }
#endif
    approvalRequests.clear();
    vector<string> lines = readAllLines(dataPath("approvals.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        vector<string> f = splitFields(lines[i]);
        ApprovalRequest r;
        r.id = fieldAt(f, 0, "");
        r.requestType = fieldAt(f, 1, "");
        r.accountNo = fieldAt(f, 2, "");
        r.relatedAccount = fieldAt(f, 3, "");
        r.amount = stringToDouble(fieldAt(f, 4, "0"), 0.0);
        r.fee = stringToDouble(fieldAt(f, 5, "0"), 0.0);
        r.note = fieldAt(f, 6, "");
        r.requestedBy = fieldAt(f, 7, "");
        r.requestedAt = fieldAt(f, 8, "");
        r.status = fieldAt(f, 9, "Pending");
        r.checkedBy = fieldAt(f, 10, "");
        r.checkedAt = fieldAt(f, 11, "");
        r.decisionNote = fieldAt(f, 12, "");

        if(!r.id.empty())
        {
            approvalRequests.push_back(r);
        }
    }
}

void saveLoans()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        saveLoansDb();
        return;
    }
#endif
    vector<string> lines;

    for(int i = 0; i < (int)loans.size(); i++)
    {
        Loan& l = loans[i];
        vector<string> f;
        f.push_back(l.id);
        f.push_back(l.accountNo);
        f.push_back(l.customerName);
        f.push_back(l.type);
        f.push_back(doubleToStorage(l.amount));
        f.push_back(doubleToStorage(l.annualRate));
        f.push_back(intToString(l.months));
        f.push_back(doubleToStorage(l.emi));
        f.push_back(doubleToStorage(l.outstanding));
        f.push_back(l.status);
        f.push_back(l.purpose);
        f.push_back(l.collateral);
        f.push_back(l.appliedDate);
        f.push_back(l.approvedDate);
        f.push_back(l.approvedBy);
        lines.push_back(joinFields(f));
    }

    writeAllLines(dataPath("loans.txt"), lines);
}

void loadLoans()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        loadLoansDb();
        return;
    }
#endif
    loans.clear();
    vector<string> lines = readAllLines(dataPath("loans.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        vector<string> f = splitFields(lines[i]);
        Loan l;
        l.id = fieldAt(f, 0, "");
        l.accountNo = fieldAt(f, 1, "");
        l.customerName = fieldAt(f, 2, "");
        l.type = fieldAt(f, 3, "");
        l.amount = stringToDouble(fieldAt(f, 4, "0"), 0.0);
        l.annualRate = stringToDouble(fieldAt(f, 5, "0"), 0.0);
        l.months = stringToInt(fieldAt(f, 6, "0"), 0);
        l.emi = stringToDouble(fieldAt(f, 7, "0"), 0.0);
        l.outstanding = stringToDouble(fieldAt(f, 8, "0"), 0.0);
        l.status = fieldAt(f, 9, "Pending");
        l.purpose = fieldAt(f, 10, "");
        l.collateral = fieldAt(f, 11, "");
        l.appliedDate = fieldAt(f, 12, "");
        l.approvedDate = fieldAt(f, 13, "");
        l.approvedBy = fieldAt(f, 14, "");

        if(!l.id.empty())
        {
            loans.push_back(l);
        }
    }
}

void saveFixedDeposits()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        saveFixedDepositsDb();
        return;
    }
#endif
    vector<string> lines;

    for(int i = 0; i < (int)fixedDeposits.size(); i++)
    {
        FixedDeposit& fd = fixedDeposits[i];
        vector<string> f;
        f.push_back(fd.id);
        f.push_back(fd.accountNo);
        f.push_back(fd.customerName);
        f.push_back(doubleToStorage(fd.principal));
        f.push_back(doubleToStorage(fd.annualRate));
        f.push_back(intToString(fd.months));
        f.push_back(doubleToStorage(fd.maturityAmount));
        f.push_back(fd.startDate);
        f.push_back(fd.maturityDate);
        f.push_back(fd.status);
        lines.push_back(joinFields(f));
    }

    writeAllLines(dataPath("fixed_deposits.txt"), lines);
}

void loadFixedDeposits()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        loadFixedDepositsDb();
        return;
    }
#endif
    fixedDeposits.clear();
    vector<string> lines = readAllLines(dataPath("fixed_deposits.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        vector<string> f = splitFields(lines[i]);
        FixedDeposit fd;
        fd.id = fieldAt(f, 0, "");
        fd.accountNo = fieldAt(f, 1, "");
        fd.customerName = fieldAt(f, 2, "");
        fd.principal = stringToDouble(fieldAt(f, 3, "0"), 0.0);
        fd.annualRate = stringToDouble(fieldAt(f, 4, "0"), 0.0);
        fd.months = stringToInt(fieldAt(f, 5, "0"), 0);
        fd.maturityAmount = stringToDouble(fieldAt(f, 6, "0"), 0.0);
        fd.startDate = fieldAt(f, 7, "");
        fd.maturityDate = fieldAt(f, 8, "");
        fd.status = fieldAt(f, 9, "Active");

        if(!fd.id.empty())
        {
            fixedDeposits.push_back(fd);
        }
    }
}

void saveEmployees()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        saveEmployeesDb();
        return;
    }
#endif
    vector<string> lines;

    for(int i = 0; i < (int)employees.size(); i++)
    {
        Employee& e = employees[i];
        vector<string> f;
        f.push_back(e.id);
        f.push_back(e.name);
        f.push_back(e.fatherName);
        f.push_back(e.cnic);
        f.push_back(e.dob);
        f.push_back(intToString(e.age));
        f.push_back(e.gender);
        f.push_back(e.department);
        f.push_back(e.designation);
        f.push_back(doubleToStorage(e.salary));
        f.push_back(e.joiningDate);
        f.push_back(e.phone);
        f.push_back(e.email);
        f.push_back(e.address);
        f.push_back(e.status);
        f.push_back(intToString(e.leavesTaken));
        f.push_back(intToString(e.totalLeaves));
        f.push_back(doubleToStorage(e.attendance));
        f.push_back(e.emergencyContact);
        f.push_back(e.bloodGroup);
        f.push_back(e.qualification);
        lines.push_back(joinFields(f));
    }

    writeAllLines(dataPath("employees.txt"), lines);
}

void loadEmployees()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        loadEmployeesDb();
        return;
    }
#endif
    employees.clear();
    vector<string> lines = readAllLines(dataPath("employees.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        vector<string> f = splitFields(lines[i]);
        Employee e;
        e.id = fieldAt(f, 0, "");
        e.name = fieldAt(f, 1, "");
        e.fatherName = fieldAt(f, 2, "");
        e.cnic = fieldAt(f, 3, "");
        e.dob = fieldAt(f, 4, "");
        e.age = stringToInt(fieldAt(f, 5, "0"), 0);
        e.gender = fieldAt(f, 6, "");
        e.department = fieldAt(f, 7, "");
        e.designation = fieldAt(f, 8, "");
        e.salary = stringToDouble(fieldAt(f, 9, "0"), 0.0);
        e.joiningDate = fieldAt(f, 10, "");
        e.phone = fieldAt(f, 11, "");
        e.email = fieldAt(f, 12, "");
        e.address = fieldAt(f, 13, "");
        e.status = fieldAt(f, 14, "Active");
        e.leavesTaken = stringToInt(fieldAt(f, 15, "0"), 0);
        e.totalLeaves = stringToInt(fieldAt(f, 16, "24"), 24);
        e.attendance = stringToDouble(fieldAt(f, 17, "100"), 100.0);
        e.emergencyContact = fieldAt(f, 18, "");
        e.bloodGroup = fieldAt(f, 19, "");
        e.qualification = fieldAt(f, 20, "");

        if(!e.id.empty())
        {
            employees.push_back(e);
        }
    }
}

void saveAuditLogs()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        saveAuditLogsDb();
        return;
    }
#endif
    vector<string> lines;

    for(int i = 0; i < (int)auditLogs.size(); i++)
    {
        vector<string> f;
        f.push_back(auditLogs[i].id);
        f.push_back(auditLogs[i].date);
        f.push_back(auditLogs[i].time);
        f.push_back(auditLogs[i].username);
        f.push_back(auditLogs[i].action);
        f.push_back(auditLogs[i].details);
        lines.push_back(joinFields(f));
    }

    writeAllLines(dataPath("audit_logs.txt"), lines);
}

void loadAuditLogs()
{
#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        loadAuditLogsDb();
        return;
    }
#endif
    auditLogs.clear();
    vector<string> lines = readAllLines(dataPath("audit_logs.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        vector<string> f = splitFields(lines[i]);
        AuditLog log;
        log.id = fieldAt(f, 0, "");
        log.date = fieldAt(f, 1, "");
        log.time = fieldAt(f, 2, "");
        log.username = fieldAt(f, 3, "");
        log.action = fieldAt(f, 4, "");
        log.details = fieldAt(f, 5, "");

        if(!log.id.empty())
        {
            auditLogs.push_back(log);
        }
    }
}

int ageFromDOB(const string& dob)
{
    if(dob.length() < 10)
    {
        return 30;
    }

    int birthYear = stringToInt(dob.substr(6, 4), 1995);
    int currentYear = stringToInt(currentDate().substr(0, 4), 2026);
    int age = currentYear - birthYear;

    if(age < 18 || age > 80)
    {
        return 30;
    }

    return age;
}

void ensureEmployeeForUser(const User& user)
{
    if(user.employeeId.empty())
    {
        return;
    }

    int index = findEmployeeIndex(user.employeeId);

    if(index == -1)
    {
        Employee e;
        e.id = user.employeeId;
        e.name = user.fullName;
        e.fatherName = "-";
        e.cnic = user.cnic.empty() ? "0000000000000" : user.cnic;
        e.dob = user.dob.empty() ? "01-01-1990" : user.dob;
        e.age = ageFromDOB(e.dob);
        e.gender = "Not Specified";
        e.department = departmentName(user.department);
        e.designation = user.designation.empty() ? roleName(user.department, user.role) : user.designation;
        e.salary = 60000 + user.role * 20000;
        e.joiningDate = currentDate();
        e.phone = user.phone.empty() ? "03000000000" : user.phone;
        e.email = user.email;
        e.address = "Branch Code " + (user.branchCode.empty() ? "001" : user.branchCode);
        e.status = "Active";
        e.leavesTaken = 0;
        e.totalLeaves = 24;
        e.attendance = 100.0;
        e.emergencyContact = "03000000000";
        e.bloodGroup = "Unknown";
        e.qualification = "Graduate";
        employees.push_back(e);
    }
    else
    {
        employees[index].name = user.fullName;
        employees[index].department = departmentName(user.department);
        employees[index].designation = user.designation.empty() ? roleName(user.department, user.role) : user.designation;

        if(!user.dob.empty()) employees[index].dob = user.dob;
        if(!user.cnic.empty()) employees[index].cnic = user.cnic;
        if(!user.email.empty()) employees[index].email = user.email;
        if(!user.phone.empty()) employees[index].phone = user.phone;
    }
}

void addSeedUser(const string& username, const string& password, int department, int role,
                 const string& fullName, const string& employeeId, const string& dob,
                 const string& cnic, const string& branchCode, const string& phone,
                 const string& email)
{
    int index = findUserIndex(username);

    if(index == -1)
    {
        User u;
        u.username = username;
        u.department = department;
        u.role = role;
        u.fullName = fullName;
        u.employeeId = employeeId;
        u.designation = roleName(department, role);
        u.dob = dob;
        u.cnic = cnic;
        u.passwordSalt = generateRandomSalt(16);
        u.passwordHash = makeUserPasswordHash(u, password);
        u.passwordHistory = u.passwordHash;
        u.employeePinHash = "";
        u.branchCode = branchCode;
        u.phone = phone.empty() ? "03000000000" : phone;
        u.email = email.empty() ? username + "@nexusbank.local" : email;
        u.status = "Active";
        u.lastLogin = "";
        u.failedAttempts = 0;
        u.locked = 0;
        users.push_back(u);
        ensureEmployeeForUser(u);
    }
    else
    {
        users[index].department = department;
        users[index].role = role;
        users[index].fullName = fullName;
        users[index].employeeId = employeeId;
        users[index].designation = roleName(department, role);
        users[index].dob = dob;
        users[index].cnic = cnic;
        users[index].branchCode = branchCode;
        users[index].phone = phone.empty() ? users[index].phone : phone;
        users[index].email = email.empty() ? users[index].email : email;

        if(users[index].status.empty())
        {
            users[index].status = "Active";
        }

        if(users[index].passwordHistory.empty())
        {
            users[index].passwordHistory = users[index].passwordHash;
        }

        ensureEmployeeForUser(users[index]);
    }
}

void loadEmployeeMasterCredentials()
{
    vector<string> lines = readAllLines(dataPath("employee_login_master.txt"));

    for(int i = 0; i < (int)lines.size(); i++)
    {
        vector<string> f = splitFields(lines[i]);

        if(f.size() < 11)
        {
            continue;
        }

        string username = fieldAt(f, 0, "");
        string password = fieldAt(f, 1, "");
        int department = stringToInt(fieldAt(f, 2, "0"), 0);
        int role = stringToInt(fieldAt(f, 3, "0"), 0);
        string fullName = fieldAt(f, 4, "");
        string employeeId = fieldAt(f, 5, "");
        string dob = fieldAt(f, 6, "");
        string cnic = fieldAt(f, 7, "");
        string branchCode = fieldAt(f, 8, "001");
        string phone = fieldAt(f, 9, "03000000000");
        string email = fieldAt(f, 10, username + "@nexusbank.local");

        if(!username.empty() && !password.empty() && department >= 1 && department <= 6)
        {
            addSeedUser(username, password, department, role, fullName, employeeId, dob, cnic, branchCode, phone, email);
        }
    }
}

void seedDefaultUsers()
{
#ifdef USE_MYSQL
    // MySQL is the source of truth; never read removed legacy credential files.
    return;
#else
    loadEmployeeMasterCredentials();
#endif
}

void seedDefaultEmployees()
{
    if(!employees.empty())
    {
        return;
    }

    for(int i = 0; i < (int)users.size(); i++)
    {
        Employee e;
        e.id = users[i].employeeId;
        e.name = users[i].fullName;
        e.fatherName = "-";
        e.cnic = "0000000000000";
        e.dob = "01-01-1990";
        e.age = 35;
        e.gender = "Not Specified";
        e.department = departmentName(users[i].department);
        e.designation = roleName(users[i].department, users[i].role);
        e.salary = 50000 + users[i].role * 15000;
        e.joiningDate = currentDate();
        e.phone = users[i].phone;
        e.email = users[i].email;
        e.address = "Bank Office";
        e.status = "Active";
        e.leavesTaken = 0;
        e.totalLeaves = 24;
        e.attendance = 100.0;
        e.emergencyContact = "03000000000";
        e.bloodGroup = "Unknown";
        e.qualification = "Graduate";
        employees.push_back(e);
    }
}

void addAudit(const string& action, const string& details)
{
    AuditLog log;
    log.id = nextAuditId();
    log.date = currentDate();
    log.time = currentTime();
    log.username = currentUsername.empty() ? "system" : currentUsername;
    log.action = action;
    log.details = details;
    auditLogs.push_back(log);
}

void loadAll()
{
    // MySQL-only mode: database is required for all data operations
    loadBranchesDb();
    loadUsersDb();
    loadAccountsDb();
    loadTransactionsDb();
    loadApprovalRequestsDb();
    loadLoansDb();
    loadFixedDepositsDb();
    loadEmployeesDb();
    loadAuditLogsDb();
    seedDefaultUsers();
    seedDefaultEmployees();
}

void saveAll()
{
    // MySQL-only mode: all data persisted to database
    if(!executeSql("START TRANSACTION"))
    {
        return;
    }

    // Record WAL begin entry inside the DB transaction
    if(!saveWalDb("BEGIN", "SAVE_ALL"))
    {
        executeSql("ROLLBACK");
        return;
    }

    if(!saveBranchesDb() || !saveUsersDb() || !saveAccountsDb() || !saveTransactionsDb() || !saveApprovalRequestsDb() || !saveLoansDb() || !saveFixedDepositsDb() || !saveEmployeesDb() || !saveAuditLogsDb())
    {
        executeSql("ROLLBACK");
        return;
    }

    if(!executeSql("COMMIT"))
    {
        executeSql("ROLLBACK");
        return;
    }

    // Post-commit: update checksums and close WAL
    // Increment data version
    dataVersion++;
    saveVersionCounter();

    saveChecksumsDb();
    saveWalDb("END", "SAVE_ALL_VERSION_" + intToString(dataVersion));
}

void printAccountDetails(const Account& a)
{
    printLine('-', 80);
    cout << "Customer ID     : " << (a.customerId.empty() ? "-" : a.customerId) << endl;
    cout << "Account No      : " << a.accountNo << endl;
    cout << "Name            : " << a.name << endl;
    cout << "Joint Name      : " << (a.jointName.empty() ? "-" : a.jointName) << endl;
    cout << "Father Name     : " << a.fatherName << endl;
    cout << "CNIC            : " << a.cnic << endl;
    cout << "DOB / Age       : " << a.dob << " / " << a.age << endl;
    cout << "Gender          : " << a.gender << endl;
    cout << "Mobile          : " << a.mobile << endl;
    cout << "Email           : " << (a.email.empty() ? "-" : a.email) << endl;
    cout << "Address         : " << a.address << endl;
    cout << "Account Type    : " << a.accountType << endl;
    cout << "Branch          : " << a.branchCode << " - " << a.branchName << endl;
    cout << "Status          : " << a.status << endl;
    cout << "Open Date       : " << a.openDate << endl;
    cout << "Balance         : Rs. " << formatMoney(a.balance) << endl;
    cout << "Nominee         : " << (a.nomineeName.empty() ? "-" : a.nomineeName) << endl;
    cout << "Occupation      : " << (a.occupation.empty() ? "-" : a.occupation) << endl;
    cout << "Source Income   : " << (a.sourceOfIncome.empty() ? "-" : a.sourceOfIncome) << endl;
    cout << "NTN             : " << (a.nationalTaxNumber.empty() ? "-" : a.nationalTaxNumber) << endl;
    cout << "KYC Status      : " << a.kycStatus << endl;
    cout << "Risk Rating     : " << a.riskRating << endl;
    cout << "PEP Status      : " << a.pepStatus << endl;
    cout << "Account Officer : " << (a.accountOfficer.empty() ? "-" : a.accountOfficer) << endl;
    cout << "Last KYC Review : " << (a.lastKycReview.empty() ? "-" : a.lastKycReview) << endl;
    cout << "ATM Status      : " << a.atmStatus << endl;
    printLine('-', 80);
}

void printAccountTableHeader()
{
    cout << left
         << setw(12) << "Account"
         << setw(22) << "Name"
         << setw(12) << "Type"
         << setw(12) << "Status"
         << setw(10) << "KYC"
         << setw(8) << "Risk"
         << setw(12) << "Branch"
         << right << setw(14) << "Balance" << endl;
    printLine('-', 102);
}

void printAccountTableRow(const Account& a)
{
    cout << left
         << setw(12) << a.accountNo
         << setw(22) << a.name.substr(0, 21)
         << setw(12) << a.accountType.substr(0, 11)
         << setw(12) << a.status
         << setw(10) << a.kycStatus.substr(0, 9)
         << setw(8) << a.riskRating.substr(0, 7)
         << setw(12) << a.branchCode
         << right << setw(14) << formatMoney(a.balance) << endl;
}

void addTransaction(const string& accountNo, const string& type, double amount,
                    const string& relatedAccount, const string& note, double balanceAfter,
                    double fee = 0.0, const string& channel = "Branch", const string& status = "Posted")
{
    Transaction t;
    t.id = nextTransactionId();
    t.accountNo = accountNo;
    t.type = type;
    t.amount = amount;
    t.relatedAccount = relatedAccount;
    t.date = currentDate();
    t.time = currentTime();
    t.note = note;
    t.performedBy = currentUsername;
    t.channel = channel;
    t.reference = accountNo + "-" + t.id;
    t.status = status;
    t.fee = fee;
    t.balanceAfter = balanceAfter;
    transactions.push_back(t);
    appendFinancialJournal(t);
    operationCounter++;
}

void printReceipt(const Transaction& t)
{
    ensureFolders();
    string fileName = exportPath("receipt_" + t.id + ".txt");
    ofstream file(fileName.c_str());

    colorHeader();
    printDoubleLine(70);
    cout << "| " << centeredText("NEXUS BANKING CORE - TRANSACTION RECEIPT", 66) << " |" << endl;
    printDoubleLine(70);
    resetColor();
    cout << "Receipt ID      : " << t.id << endl;
    cout << "Account No      : " << t.accountNo << endl;
    cout << "Transaction Type: " << t.type << endl;
    cout << "Amount          : Rs. " << formatMoney(t.amount) << endl;
    cout << "Fee             : Rs. " << formatMoney(t.fee) << endl;
    cout << "Balance After   : Rs. " << formatMoney(t.balanceAfter) << endl;
    cout << "Related Account : " << (t.relatedAccount.empty() ? "-" : t.relatedAccount) << endl;
    cout << "Channel         : " << t.channel << endl;
    cout << "Performed By    : " << t.performedBy << endl;
    cout << "Date / Time     : " << t.date << " " << t.time << endl;
    cout << "Status          : " << t.status << endl;
    cout << "Narration       : " << (t.note.empty() ? "-" : t.note) << endl;
    printDoubleLine(70);

    if(file)
    {
        file << "NEXUS BANKING CORE - TRANSACTION RECEIPT" << endl;
        file << string(70, '=') << endl;
        file << "Receipt ID      : " << t.id << endl;
        file << "Account No      : " << t.accountNo << endl;
        file << "Transaction Type: " << t.type << endl;
        file << "Amount          : Rs. " << formatMoney(t.amount) << endl;
        file << "Fee             : Rs. " << formatMoney(t.fee) << endl;
        file << "Balance After   : Rs. " << formatMoney(t.balanceAfter) << endl;
        file << "Related Account : " << (t.relatedAccount.empty() ? "-" : t.relatedAccount) << endl;
        file << "Channel         : " << t.channel << endl;
        file << "Performed By    : " << t.performedBy << endl;
        file << "Date / Time     : " << t.date << " " << t.time << endl;
        file << "Status          : " << t.status << endl;
        file << "Narration       : " << (t.note.empty() ? "-" : t.note) << endl;
        file.close();
        cout << "Receipt saved   : " << fileName << endl;
    }
}

string chooseAccountType()
{
    vector<string> items;
    items.push_back("1. Savings");
    items.push_back("2. Current");
    items.push_back("3. Salary");
    items.push_back("4. Business");

    int selected = interactiveMenuSelection("SELECT ACCOUNT TYPE", items);
    int choice = (selected == -1 ? 1 : selected + 1);

    if(choice == 1) return "Savings";
    if(choice == 2) return "Current";
    if(choice == 3) return "Salary";
    return "Business";
}

double minimumOpeningBalance(const string& accountType)
{
    if(accountType == "Savings") return 500.0;
    if(accountType == "Current") return 1000.0;
    if(accountType == "Salary") return 0.0;
    if(accountType == "Business") return 5000.0;
    return 500.0;
}

Branch chooseBranch()
{
    printHeader("BRANCH SELECTION");

    for(int i = 0; i < (int)branches.size(); i++)
    {
        cout << setw(2) << (i + 1) << ". "
             << branches[i].code << " - "
             << branches[i].name << " ("
             << branches[i].city << ")" << endl;
    }

    int choice = readInt("Select branch: ", 1, (int)branches.size());
    return branches[choice - 1];
}

bool confirmAccountAdvance(const InputCommandResult& result, int& step, Account& a, bool& cancelled, bool& refreshed)
{
    if(result.command == CMD_CANCEL)
    {
        cancelled = true;
        return true;
    }

    if(result.command == CMD_HOME)
    {
        cancelled = true;
        return true;
    }

    if(result.command == CMD_REFRESH)
    {
        refreshed = true;
        step = 0;
        a = Account();
        a.accountNo = nextAccountNo();
        a.customerId = "CUST" + a.accountNo.substr(3);
        return true;
    }

    if(result.command == CMD_BACK)
    {
        if(step > 0)
        {
            step--;
        }
        else
        {
            printWarning("Already at the first field. Use cancel to exit.");
        }
        return true;
    }

    return false;
}

bool chooseAccountTypeCommand(string& accountType, InputCommandResult& result, const string& currentValue = "")
{
    vector<pair<string, string> > options;
    pair<string, string> opt1;
    opt1.first = "1";
    opt1.second = "Savings";
    options.push_back(opt1);
    
    pair<string, string> opt2;
    opt2.first = "2";
    opt2.second = "Current";
    options.push_back(opt2);
    
    pair<string, string> opt3;
    opt3.first = "3";
    opt3.second = "Salary";
    options.push_back(opt3);
    
    pair<string, string> opt4;
    opt4.first = "4";
    opt4.second = "Business";
    options.push_back(opt4);

    while(true)
    {
        printHeader("SELECT ACCOUNT TYPE");
        for(size_t i = 0; i < options.size(); ++i)
        {
            cout << options[i].first << ". " << options[i].second << endl;
        }
        cout << "Type the number or name. 0011 = back, refresh, cancel." << endl;

        result = readLineCommand("Select account type: ", false, currentValue);
        if(result.command != CMD_NONE)
        {
            return false;
        }

        for(size_t i = 0; i < options.size(); ++i)
        {
            if(result.value == options[i].first || equalsIgnoreCase(result.value, options[i].second))
            {
                accountType = options[i].second;
                return true;
            }
        }

        printWarning("Invalid account type. Enter 1-4 or name.");
    }
}

bool chooseBranchCommand(Branch& branch, InputCommandResult& result, const string& currentCode = "")
{
    while(true)
    {
        printHeader("BRANCH SELECTION");
        for(int i = 0; i < (int)branches.size(); i++)
        {
            cout << setw(2) << (i + 1) << ". "
                 << branches[i].code << " - "
                 << branches[i].name << " ("
                 << branches[i].city << ")" << endl;
        }
        cout << "Type branch number or code. 0011 = back, refresh, cancel." << endl;

        result = readLineCommand("Select branch: ", false, currentCode);
        if(result.command != CMD_NONE)
        {
            return false;
        }

        if(isDigitsOnly(result.value))
        {
            int choice = stringToInt(result.value, -1);
            if(choice >= 1 && choice <= (int)branches.size())
            {
                branch = branches[choice - 1];
                return true;
            }
        }

        for(int i = 0; i < (int)branches.size(); i++)
        {
            if(equalsIgnoreCase(result.value, branches[i].code) || equalsIgnoreCase(result.value, branches[i].name))
            {
                branch = branches[i];
                return true;
            }
        }

        printWarning("Invalid branch selection. Use number or branch code.");
    }
}

void createAccount()
{
    printHeader("CREATE CUSTOMER ACCOUNT");

    Account a;
    a.accountNo = nextAccountNo();
    a.customerId = "CUST" + a.accountNo.substr(3);

    int step = 0;
    bool cancelled = false;
    bool refreshed = false;
    Branch selectedBranch;
    InputCommandResult cmd;

    while(step < 26 && !cancelled)
    {
        refreshed = false;

        switch(step)
        {
            case 0:
                cmd = readLineCommand("Customer full name: ", false, a.name);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.name = cmd.value;
                step++;
                break;

            case 1:
                cmd = readLineCommand("Joint account holder name (optional): ", true, a.jointName);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.jointName = cmd.value;
                step++;
                break;

            case 2:
                cmd = readLineCommand("Father name: ", false, a.fatherName);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.fatherName = cmd.value;
                step++;
                break;

            case 3:
                cmd = readDateCommand("Date of birth (DD-MM-YYYY): ", a.dob);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.dob = cmd.value;
                step++;
                break;

            case 4:
                cmd = readIntCommand("Age: ", 1, 120, a.age);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.age = stringToInt(cmd.value, a.age);
                step++;
                break;

            case 5:
                cmd = readLineCommand("Gender: ", false, a.gender);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.gender = cmd.value;
                step++;
                break;

            case 6:
                cmd = readCNICCommand("CNIC (13 digits, no dashes): ", a.cnic);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.cnic = cmd.value;
                if(cnicAlreadyHasActiveAccount(a.cnic))
                {
                    cout << "An active account already exists against this CNIC." << endl;
                    addAudit("Account Create Failed", "Duplicate CNIC " + a.cnic);
                    cancelled = true;
                }
                else
                {
                    step++;
                }
                break;

            case 7:
                cmd = readMobileCommand("Mobile (11 digits): ", a.mobile);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.mobile = cmd.value;
                step++;
                break;

            case 8:
                cmd = readEmailCommand("Email (optional): ", a.email);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.email = cmd.value;
                step++;
                break;

            case 9:
                cmd = readLineCommand("Address: ", false, a.address);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.address = cmd.value;
                step++;
                break;

            case 10:
                if(!chooseAccountTypeCommand(a.accountType, cmd, a.accountType))
                {
                    if(cmd.command == CMD_BACK)
                    {
                        step = 9;
                        break;
                    }
                    if(cmd.command == CMD_REFRESH)
                    {
                        refreshed = true;
                        step = 0;
                        a = Account();
                        a.accountNo = nextAccountNo();
                        a.customerId = "CUST" + a.accountNo.substr(3);
                        break;
                    }
                    if(cmd.command == CMD_CANCEL)
                    {
                        cancelled = true;
                        break;
                    }
                }
                if(cancelled || refreshed) break;
                step++;
                break;

            case 11:
                if(!chooseBranchCommand(selectedBranch, cmd, a.branchCode))
                {
                    if(cmd.command == CMD_BACK)
                    {
                        step = 10;
                        break;
                    }
                    if(cmd.command == CMD_REFRESH)
                    {
                        refreshed = true;
                        step = 0;
                        a = Account();
                        a.accountNo = nextAccountNo();
                        a.customerId = "CUST" + a.accountNo.substr(3);
                        break;
                    }
                    if(cmd.command == CMD_CANCEL)
                    {
                        cancelled = true;
                        break;
                    }
                }
                if(cancelled || refreshed) break;
                a.branchCode = selectedBranch.code;
                a.branchName = selectedBranch.name;
                step++;
                break;

            case 12:
                cmd = readLineCommand("Nominee name (optional): ", true, a.nomineeName);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.nomineeName = cmd.value;
                step++;
                break;

            case 13:
                if(!a.nomineeName.empty())
                {
                    cmd = readLineCommand("Nominee relation: ", false, a.nomineeRelation);
                    if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                    a.nomineeRelation = cmd.value;
                    step++;
                }
                else
                {
                    a.nomineeRelation.clear();
                    a.nomineeCNIC.clear();
                    step = 15;
                }
                break;

            case 14:
                if(!a.nomineeName.empty())
                {
                    cmd = readCNICCommand("Nominee CNIC (13 digits, no dashes): ", a.nomineeCNIC);
                    if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                    a.nomineeCNIC = cmd.value;
                    step++;
                }
                else
                {
                    step++;
                }
                break;

            case 15:
                cmd = readLineCommand("Source of income: ", false, a.sourceOfIncome);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.sourceOfIncome = cmd.value;
                step++;
                break;

            case 16:
                cmd = readLineCommand("Occupation: ", false, a.occupation);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.occupation = cmd.value;
                step++;
                break;

            case 17:
                cmd = readLineCommand("Company name (optional): ", true, a.companyName);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.companyName = cmd.value;
                step++;
                break;

            case 18:
                cmd = readLineCommand("Business name (optional): ", true, a.businessName);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.businessName = cmd.value;
                step++;
                break;

            case 19:
                cmd = readLineCommand("Business type (optional): ", true, a.businessType);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.businessType = cmd.value;
                step++;
                break;

            case 20:
                cmd = readDoubleCommand("Annual income: ", 0.0, MAX_AMOUNT, a.annualIncome);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.annualIncome = stringToDouble(cmd.value, a.annualIncome);
                step++;
                break;

            case 21:
                cmd = readLineCommand("Purpose of account: ", false, a.purpose);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.purpose = cmd.value;
                step++;
                break;

            case 22:
                cmd = readLineCommand("National Tax Number / NTN (optional): ", true, a.nationalTaxNumber);
                if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed)) break;
                a.nationalTaxNumber = cmd.value;
                step++;
                break;

            case 23:
                a.kycStatus = chooseKycStatus();
                step++;
                break;

            case 24:
                a.riskRating = chooseRiskRating();
                step++;
                break;

            case 25:
                {
                    InputCommandResult pep = readYesNoCommand("Is customer a politically exposed person (PEP)?", a.pepStatus == "Yes", !a.pepStatus.empty());
                    if(confirmAccountAdvance(pep, step, a, cancelled, refreshed)) break;
                    a.pepStatus = (toLowerCase(pep.value) == "yes") ? "Yes" : "No";
                    step++;
                }
                break;

            default:
                step++;
                break;
        }
    }

    if(cancelled)
    {
        cout << "Account opening cancelled." << endl;
        return;
    }

    a.accountOfficer = currentUsername.empty() ? "system" : currentUsername;
    a.lastKycReview = currentDate();
    if(a.kycStatus == "Verified")
    {
        a.status = "Active";
    }
    else
    {
        a.status = "Pending KYC";
    }
    a.openDate = currentDate();
    a.lastUpdated = currentDateTime();
    double minimumBalance = minimumOpeningBalance(a.accountType);
    cout << "Minimum opening deposit for " << a.accountType << ": Rs. " << formatMoney(minimumBalance) << endl;

    while(true)
    {
        cmd = readDoubleCommand("Opening deposit: ", minimumBalance, MAX_AMOUNT, a.balance);
        if(confirmAccountAdvance(cmd, step, a, cancelled, refreshed))
        {
            if(cancelled)
            {
                cout << "Account opening cancelled." << endl;
                return;
            }
            if(refreshed)
            {
                createAccount();
                return;
            }
            continue;
        }

        a.balance = stringToDouble(cmd.value, a.balance);
        break;
    }

    if(a.balance > 0 && !transactionControlCheck(a, "Opening Deposit", a.balance))
    {
        cout << "Account opening cancelled because opening deposit failed compliance checks." << endl;
        return;
    }

    accounts.push_back(a);

    if(a.balance > 0)
    {
        addTransaction(a.accountNo, "Opening Deposit", a.balance, "", "New account opening", a.balance);
        printReceipt(transactions.back());
    }

    addAudit("Account Created", a.accountNo + " - " + a.name);
    saveAll();

    cout << endl << "Account created successfully." << endl;
    printAccountDetails(a);
}

void updateAccount()
{
    printHeader("UPDATE CUSTOMER ACCOUNT");
    string accountNo = readLine("Account number: ", false);
    int index = findAccountIndex(accountNo);

    if(index == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[index];
    printAccountDetails(a);

    vector<string> items;
    items.push_back("1. Mobile");
    items.push_back("2. Email");
    items.push_back("3. Address");
    items.push_back("4. Occupation / Income");
    items.push_back("5. Nominee");
    items.push_back("6. KYC / Risk Profile");
    items.push_back("0. Cancel");

    int selected = interactiveMenuSelection("UPDATE CUSTOMER ACCOUNT", items);
    int choice = (selected == -1 ? 0 : selected + 1);

    if(choice == 0)
    {
        return;
    }
    else if(choice == 1)
    {
        a.mobile = readMobile();
    }
    else if(choice == 2)
    {
        a.email = readEmail();
    }
    else if(choice == 3)
    {
        a.address = readLine("New address: ", false);
    }
    else if(choice == 4)
    {
        a.occupation = readLine("Occupation: ", false);
        a.sourceOfIncome = readLine("Source of income: ", false);
        a.annualIncome = readDouble("Annual income: ", 0.0, MAX_AMOUNT);
    }
    else if(choice == 5)
    {
        a.nomineeName = readLine("Nominee name: ", true);
        if(!a.nomineeName.empty())
        {
            a.nomineeRelation = readLine("Nominee relation: ", false);
            a.nomineeCNIC = readCNIC();
        }
        else
        {
            a.nomineeRelation = "";
            a.nomineeCNIC = "";
        }
    }
    else if(choice == 6)
    {
        if(!managerAuthorization("KYC/risk profile update for " + a.accountNo))
        {
            return;
        }

        a.nationalTaxNumber = readLine("National Tax Number / NTN (optional): ", true);
        a.kycStatus = chooseKycStatus();
        a.riskRating = chooseRiskRating();
        a.pepStatus = askYesNo("Is customer a politically exposed person (PEP)?") ? "Yes" : "No";
        a.accountOfficer = currentUsername.empty() ? "system" : currentUsername;
        a.lastKycReview = currentDate();

        if(a.kycStatus == "Verified" && a.status == "Pending KYC")
        {
            a.status = "Active";
        }
    }

    a.lastUpdated = currentDateTime();
    addAudit("Account Updated", a.accountNo);
    saveAll();
    cout << "Account updated successfully." << endl;
}

bool requireActiveAccount(Account& a)
{
    if(a.status != "Active")
    {
        cout << "This account is not active. Current status: " << a.status << endl;
        return false;
    }

    return true;
}

void depositMoney()
{
    printHeader("DEPOSIT MONEY");
    string accountNo = readLine("Account number: ", false);
    int index = findAccountIndex(accountNo);

    if(index == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[index];

    if(!requireActiveAccount(a))
    {
        return;
    }

    cout << "Customer: " << a.name << endl;
    cout << "Current balance: Rs. " << formatMoney(a.balance) << endl;

    double amount = readDouble("Deposit amount: ", 1.0, MAX_AMOUNT);
    string note = readLine("Note (optional): ", true);

    if(!transactionControlCheck(a, "Deposit", amount, "", note, 0.0))
    {
        return;
    }

#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        if(!executeSql("START TRANSACTION"))
        {
            printError("Failed to start database transaction.");
            return;
        }

        MYSQL_RES* res = querySql("SELECT balance FROM accounts WHERE account_no=" + sqlQuoted(accountNo) + " FOR UPDATE");
        double currentBalance = 0.0;
        bool accountLocked = false;
        if(res)
        {
            MYSQL_ROW row = mysql_fetch_row(res);
            if(row && row[0])
            {
                currentBalance = stringToDouble(row[0], 0.0);
                accountLocked = true;
            }
            mysql_free_result(res);
        }

        if(!accountLocked)
        {
            executeSql("ROLLBACK");
            printError("Failed to lock account in DB.");
            return;
        }

        double newBalance = currentBalance + amount;

        string updateAccount = "UPDATE accounts SET balance=" + doubleToStorage(newBalance) + ", last_updated=" + sqlQuoted(currentDateTime()) + " WHERE account_no=" + sqlQuoted(accountNo);

        string txnId = string("T") + timestampForFile() + "_" + accountNo;
        string txnDate = currentDate();
        string txnTime = currentTime();
        string insertTxn = "INSERT INTO transactions (transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, channel, reference, status, fee, balance_after, performed_by_username, note) VALUES ("
            + sqlQuoted(txnId) + ", " + sqlQuoted(accountNo) + ", " + sqlQuoted("Deposit") + ", " + doubleToStorage(amount) + ", '' , " + sqlQuoted(txnDate) + ", " + sqlQuoted(txnTime) + ", 'Branch', '', 'Posted', 0.0, " + doubleToStorage(newBalance) + ", " + sqlQuoted(currentUsername) + ", " + sqlQuoted(note) + ")";

        if(!executeSql(updateAccount) || !executeSql(insertTxn))
        {
            executeSql("ROLLBACK");
            printError("Database deposit failed, rolled back.");
            return;
        }

        if(!executeSql("COMMIT"))
        {
            executeSql("ROLLBACK");
            printError("Database deposit commit failed.");
            return;
        }

        loadAccountsDb();
        loadTransactionsDb();
        saveWalDb("ok", "deposit");
        addAudit("Deposit", accountNo + " Rs. " + formatMoney(amount));
        cout << "Deposit successful (DB). New balance: Rs. " << formatMoney(newBalance) << endl;
    }
    else
#endif
    {
        a.balance += amount;
        a.lastUpdated = currentDateTime();
        addTransaction(a.accountNo, "Deposit", amount, "", note, a.balance);
        printReceipt(transactions.back());
        addAudit("Deposit", a.accountNo + " Rs. " + formatMoney(amount));
        saveAll();
        cout << "Deposit successful. New balance: Rs. " << formatMoney(a.balance) << endl;
    }
}

void withdrawMoney()
{
    printHeader("WITHDRAW MONEY");
    string accountNo = readLine("Account number: ", false);
    int index = findAccountIndex(accountNo);

    if(index == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[index];

    if(!requireActiveAccount(a))
    {
        return;
    }

    cout << "Customer: " << a.name << endl;
    cout << "Current balance: Rs. " << formatMoney(a.balance) << endl;

    double amount = readDouble("Withdrawal amount: ", 1.0, MAX_AMOUNT);

#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        if(amount > a.balance)
        {
            cout << "Insufficient balance." << endl;
            addAudit("Withdrawal Failed", a.accountNo + " insufficient balance");
            return;
        }

        double minimumBalance = minimumOpeningBalance(a.accountType);
        if(a.balance - amount < minimumBalance)
        {
            cout << "Minimum balance rule violated." << endl;
            cout << "Required minimum balance: Rs. " << formatMoney(minimumBalance) << endl;
            return;
        }

        string note = readLine("Note (optional): ", true);

        if(!transactionControlCheck(a, "Withdrawal", amount, "", note, 0.0))
        {
            return;
        }

        if(a.kycStatus != "Verified" && amount > KYC_TRANSACTION_LIMIT)
        {
            cout << "Withdrawal blocked: KYC is " << a.kycStatus << "." << endl;
            addAudit("Withdrawal KYC Block", a.accountNo + " Rs. " + formatMoney(amount));
            return;
        }

        string approvalNote = "Cash withdrawal requires branch checker approval";
        if(!note.empty()) approvalNote += " | " + note;

        createApprovalRequest("Withdrawal", a.accountNo, "", amount, 0.0, approvalNote);
        addAudit("Withdrawal Sent For Approval", a.accountNo + " Rs. " + formatMoney(amount));
        cout << "Withdrawal request sent to branch checker (DB)." << endl;
        cout << "Customer balance will update only after approval." << endl;
    }
    else
#endif
    {
        if(amount > a.balance)
        {
            cout << "Insufficient balance." << endl;
            addAudit("Withdrawal Failed", a.accountNo + " insufficient balance");
            return;
        }

        double minimumBalance = minimumOpeningBalance(a.accountType);
        if(a.balance - amount < minimumBalance)
        {
            cout << "Minimum balance rule violated." << endl;
            cout << "Required minimum balance: Rs. " << formatMoney(minimumBalance) << endl;
            return;
        }

        string note = readLine("Note (optional): ", true);

        if(!transactionControlCheck(a, "Withdrawal", amount, "", note, 0.0))
        {
            return;
        }

        if(a.kycStatus != "Verified" && amount > KYC_TRANSACTION_LIMIT)
        {
            cout << "Withdrawal blocked: KYC is " << a.kycStatus << "." << endl;
            addAudit("Withdrawal KYC Block", a.accountNo + " Rs. " + formatMoney(amount));
            return;
        }

        string approvalNote = "Cash withdrawal requires Senior Cash Officer approval";
        if(!note.empty()) approvalNote += " | " + note;

        createApprovalRequest("Withdrawal", a.accountNo, "", amount, 0.0, approvalNote);
        addAudit("Withdrawal Sent For SCO Approval", a.accountNo + " Rs. " + formatMoney(amount));
        cout << "Withdrawal request sent to Senior Cash Officer." << endl;
        cout << "Customer balance will update only after approval." << endl;
    }
}

void transferMoney()
{
    printHeader("TRANSFER MONEY");
    string fromNo = readLine("From account: ", false);
    string toNo = readLine("To account: ", false);

    int fromIndex = findAccountIndex(fromNo);
    int toIndex = findAccountIndex(toNo);

    if(fromIndex == -1 || toIndex == -1)
    {
        cout << "Source or destination account not found." << endl;
        return;
    }

    if(fromIndex == toIndex)
    {
        cout << "Source and destination accounts cannot be same." << endl;
        return;
    }

    Account& from = accounts[fromIndex];
    Account& to = accounts[toIndex];
    printTransferRecipientPreview(to);

    if(!askYesNo("Verify recipient details and continue transfer?"))
    {
        cout << "Transfer cancelled." << endl;
        return;
    }

    if(!requireActiveAccount(from) || !requireActiveAccount(to))
    {
        return;
    }

    cout << "From: " << from.name << " | Balance: Rs. " << formatMoney(from.balance) << endl;
    cout << "To  : " << to.name << endl;

    double amount = readDouble("Transfer amount: ", 1.0, MAX_AMOUNT);
    double fee = transferServiceFee(amount);
    double totalDebit = amount + fee;
    cout << "Transfer service fee: Rs. " << formatMoney(fee) << endl;
    string note = readLine("Note (optional): ", true);

    if(!transactionControlCheck(from, "Transfer Out", amount, to.accountNo, note, fee))
    {
        return;
    }

#ifdef USE_MYSQL
    if(useDatabaseMode)
    {
        if(!executeSql("START TRANSACTION"))
        {
            printError("Failed to start database transaction.");
            return;
        }

        string lockA = (from.accountNo < to.accountNo) ? from.accountNo : to.accountNo;
        string lockB = (from.accountNo < to.accountNo) ? to.accountNo : from.accountNo;

        MYSQL_RES* r1 = querySql("SELECT account_no, balance FROM accounts WHERE account_no=" + sqlQuoted(lockA) + " FOR UPDATE");
        MYSQL_RES* r2 = querySql("SELECT account_no, balance FROM accounts WHERE account_no=" + sqlQuoted(lockB) + " FOR UPDATE");

        if(!r1 || !r2)
        {
            if(r1) mysql_free_result(r1);
            if(r2) mysql_free_result(r2);
            executeSql("ROLLBACK");
            printError("Failed to lock accounts in DB.");
            return;
        }

        double fromBalance = 0.0, toBalance = 0.0;
        MYSQL_ROW row;
        if((row = mysql_fetch_row(r1)) != NULL && row[0] && row[1])
        {
            if(string(row[0]) == from.accountNo) fromBalance = stringToDouble(row[1], 0.0);
            else if(string(row[0]) == to.accountNo) toBalance = stringToDouble(row[1], 0.0);
        }
        if((row = mysql_fetch_row(r2)) != NULL && row[0] && row[1])
        {
            if(string(row[0]) == from.accountNo) fromBalance = stringToDouble(row[1], 0.0);
            else if(string(row[0]) == to.accountNo) toBalance = stringToDouble(row[1], 0.0);
        }
        mysql_free_result(r1);
        mysql_free_result(r2);

        if(totalDebit > fromBalance)
        {
            executeSql("ROLLBACK");
            printError("Insufficient balance in source account (DB).");
            return;
        }
        double minimumBalance = minimumOpeningBalance(from.accountType);
        if(fromBalance - totalDebit < minimumBalance)
        {
            executeSql("ROLLBACK");
            printError("Minimum balance rule violated (DB).");
            return;
        }

        double newFrom = fromBalance - totalDebit;
        double newTo = toBalance + amount;
        vector<string> stmts;
        stmts.push_back("UPDATE accounts SET balance=" + doubleToStorage(newFrom) + ", last_updated=" + sqlQuoted(currentDateTime()) + " WHERE account_no=" + sqlQuoted(from.accountNo));
        stmts.push_back("UPDATE accounts SET balance=" + doubleToStorage(newTo) + ", last_updated=" + sqlQuoted(currentDateTime()) + " WHERE account_no=" + sqlQuoted(to.accountNo));

        string txnDate = currentDate();
        string txnTime = currentTime();
        string txnId1 = string("T") + timestampForFile() + "_" + from.accountNo;
        string txnId2 = string("T") + timestampForFile() + "_" + to.accountNo;
        string outNote = note.empty() ? string("Transfer to ") + to.accountNo : note;
        string inNote = note.empty() ? string("Transfer from ") + from.accountNo : note;
        stmts.push_back("INSERT INTO transactions (transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, channel, status, fee, balance_after, performed_by_username, note) VALUES ("
            + sqlQuoted(txnId1) + ", " + sqlQuoted(from.accountNo) + ", " + sqlQuoted("Transfer Out") + ", " + doubleToStorage(amount) + ", " + sqlQuoted(to.accountNo) + ", " + sqlQuoted(txnDate) + ", " + sqlQuoted(txnTime) + ", 'Branch', 'Posted', " + doubleToStorage(fee) + ", " + doubleToStorage(newFrom) + ", " + sqlQuoted(currentUsername) + ", " + sqlQuoted(outNote) + ")");
        if(fee > 0.0)
        {
            string txnFeeId = string("T") + timestampForFile() + "_fee_" + from.accountNo;
            stmts.push_back("INSERT INTO transactions (transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, channel, status, fee, balance_after, performed_by_username, note) VALUES ("
                + sqlQuoted(txnFeeId) + ", " + sqlQuoted(from.accountNo) + ", " + sqlQuoted("Service Charge") + ", " + doubleToStorage(fee) + ", " + sqlQuoted(to.accountNo) + ", " + sqlQuoted(txnDate) + ", " + sqlQuoted(txnTime) + ", 'Branch', 'Posted', 0.0, " + doubleToStorage(newFrom) + ", " + sqlQuoted(currentUsername) + ", 'Transfer service fee')");
        }
        stmts.push_back("INSERT INTO transactions (transaction_id, account_no, txn_type, amount, related_account_no, txn_date, txn_time, channel, status, fee, balance_after, performed_by_username, note) VALUES ("
            + sqlQuoted(txnId2) + ", " + sqlQuoted(to.accountNo) + ", " + sqlQuoted("Transfer In") + ", " + doubleToStorage(amount) + ", " + sqlQuoted(from.accountNo) + ", " + sqlQuoted(txnDate) + ", " + sqlQuoted(txnTime) + ", 'Branch', 'Posted', 0.0, " + doubleToStorage(newTo) + ", " + sqlQuoted(currentUsername) + ", " + sqlQuoted(inNote) + ")");

        bool transactionOk = true;
        for(int i = 0; i < (int)stmts.size(); i++)
        {
            if(!executeSql(stmts[i]))
            {
                transactionOk = false;
                break;
            }
        }

        if(!transactionOk)
        {
            executeSql("ROLLBACK");
            printError("DB transfer failed, rolled back.");
            return;
        }

        if(!executeSql("COMMIT"))
        {
            executeSql("ROLLBACK");
            printError("DB transfer commit failed.");
            return;
        }

        loadAccountsDb();
        loadTransactionsDb();
        addAudit("Transfer", from.accountNo + " to " + to.accountNo + " Rs. " + formatMoney(amount));
        cout << "Transfer successful (DB)." << endl;
        cout << from.accountNo << " balance: Rs. " << formatMoney(newFrom) << endl;
        cout << to.accountNo << " balance: Rs. " << formatMoney(newTo) << endl;
    }
    else
#endif
    {
        double minimumBalance = minimumOpeningBalance(from.accountType);
        if(totalDebit > from.balance)
        {
            cout << "Insufficient balance in source account." << endl;
            cout << "Required including service fee: Rs. " << formatMoney(totalDebit) << endl;
            return;
        }
        if(from.balance - totalDebit < minimumBalance)
        {
            cout << "Minimum balance rule violated." << endl;
            cout << "Required minimum balance: Rs. " << formatMoney(minimumBalance) << endl;
            return;
        }

        from.balance -= totalDebit;
        to.balance += amount;
        from.lastUpdated = currentDateTime();
        to.lastUpdated = currentDateTime();

        addTransaction(from.accountNo, "Transfer Out", amount, to.accountNo, note, from.balance, fee);
        printReceipt(transactions.back());
        if(fee > 0.0)
        {
            addTransaction(from.accountNo, "Service Charge", fee, to.accountNo, "Transfer service fee", from.balance, 0.0);
            printReceipt(transactions.back());
        }
        addTransaction(to.accountNo, "Transfer In", amount, from.accountNo, note, to.balance);
        printReceipt(transactions.back());
        addAudit("Transfer", from.accountNo + " to " + to.accountNo + " Rs. " + formatMoney(amount));
        saveAll();

        cout << "Transfer successful." << endl;
        cout << from.accountNo << " balance: Rs. " << formatMoney(from.balance) << endl;
        cout << to.accountNo << " balance: Rs. " << formatMoney(to.balance) << endl;
    }
}

void checkBalance()
{
    printHeader("CHECK BALANCE");
    string accountNo = readLine("Account number: ", false);
    int index = findAccountIndex(accountNo);

    if(index == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    printAccountDetails(accounts[index]);
}

void searchAccount()
{
    printHeader("SEARCH ACCOUNT");
    string query = readLine("Search by account no, name, CNIC, mobile, branch: ", false);
    int found = 0;

    printAccountTableHeader();

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        Account& a = accounts[i];

        if(containsIgnoreCase(a.accountNo, query) ||
           containsIgnoreCase(a.name, query) ||
           containsIgnoreCase(a.cnic, query) ||
           containsIgnoreCase(a.mobile, query) ||
           containsIgnoreCase(a.branchName, query) ||
           containsIgnoreCase(a.accountType, query))
        {
            printAccountTableRow(a);
            found++;
        }
    }

    if(found == 0)
    {
        cout << "No matching accounts found." << endl;
    }
    else
    {
        cout << endl << found << " account(s) found." << endl;
    }
}

void displayAllAccounts()
{
    printHeader("ALL CUSTOMER ACCOUNTS");

    if(accounts.empty())
    {
        cout << "No accounts available." << endl;
        return;
    }

    printAccountTableHeader();

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        printAccountTableRow(accounts[i]);
    }
}

void miniStatement()
{
    printHeader("MINI STATEMENT");
    string accountNo = readLine("Account number: ", false);
    int accountIndex = findAccountIndex(accountNo);

    if(accountIndex == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[accountIndex];
    cout << "Account: " << a.accountNo << " | " << a.name << endl;
    cout << "Balance: Rs. " << formatMoney(a.balance) << endl;
    printLine('-', 100);

    cout << left
         << setw(10) << "Txn ID"
         << setw(12) << "Date"
         << setw(10) << "Time"
         << setw(16) << "Type"
         << right << setw(12) << "Amount"
         << setw(10) << "Fee"
         << setw(14) << "Balance"
         << "  Note" << endl;
    printLine('-', 110);

    int shown = 0;

    for(int i = (int)transactions.size() - 1; i >= 0 && shown < 10; i--)
    {
        Transaction& t = transactions[i];

        if(equalsIgnoreCase(t.accountNo, accountNo))
        {
            cout << left
                 << setw(10) << t.id
                 << setw(12) << t.date
                 << setw(10) << t.time
                 << setw(16) << t.type.substr(0, 15)
                 << right << setw(12) << formatMoney(t.amount)
                 << setw(10) << formatMoney(t.fee)
                 << setw(14) << formatMoney(t.balanceAfter)
                 << "  " << t.note << endl;
            shown++;
        }
    }

    if(shown == 0)
    {
        cout << "No transactions found." << endl;
    }
}

void accountStatementExport()
{
    printHeader("ACCOUNT STATEMENT EXPORT");
    string accountNo = readLine("Account number: ", false);
    int accountIndex = findAccountIndex(accountNo);

    if(accountIndex == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[accountIndex];
    ensureFolders();
    string fileName = exportPath("statement_" + a.accountNo + "_" + timestampForFile() + ".txt");
    ofstream file(fileName.c_str());

    if(!file)
    {
        cout << "Unable to create statement file." << endl;
        return;
    }

    file << "OFFICIAL ACCOUNT STATEMENT" << endl;
    file << string(90, '=') << endl;
    file << "Generated On : " << currentDateTime() << endl;
    file << "Customer ID  : " << a.customerId << endl;
    file << "Account No   : " << a.accountNo << endl;
    file << "Customer     : " << a.name << endl;
    file << "CNIC         : " << a.cnic << endl;
    file << "Account Type : " << a.accountType << endl;
    file << "Branch       : " << a.branchCode << " - " << a.branchName << endl;
    file << "Status       : " << a.status << endl;
    file << "KYC / Risk   : " << a.kycStatus << " / " << a.riskRating << endl;
    file << "Balance      : Rs. " << formatMoney(a.balance) << endl;
    file << string(90, '-') << endl;

    file << left
         << setw(10) << "Txn ID"
         << setw(12) << "Date"
         << setw(10) << "Time"
         << setw(18) << "Type"
         << setw(14) << "Amount"
         << setw(10) << "Fee"
         << setw(14) << "Balance"
         << "Narration" << endl;
    file << string(90, '-') << endl;

    int count = 0;
    double totalDebits = 0.0;
    double totalCredits = 0.0;
    double totalFees = 0.0;

    for(int i = 0; i < (int)transactions.size(); i++)
    {
        Transaction& t = transactions[i];

        if(!equalsIgnoreCase(t.accountNo, a.accountNo))
        {
            continue;
        }

        file << left
             << setw(10) << t.id
             << setw(12) << t.date
             << setw(10) << t.time
             << setw(18) << t.type.substr(0, 17)
             << setw(14) << formatMoney(t.amount)
             << setw(10) << formatMoney(t.fee)
             << setw(14) << formatMoney(t.balanceAfter)
             << t.note << endl;

        if(containsIgnoreCase(t.type, "Deposit") ||
           containsIgnoreCase(t.type, "Transfer In") ||
           containsIgnoreCase(t.type, "Credit") ||
           containsIgnoreCase(t.type, "Interest") ||
           containsIgnoreCase(t.type, "Maturity"))
        {
            totalCredits += t.amount;
        }
        else
        {
            totalDebits += t.amount;
        }

        totalFees += t.fee;
        count++;
    }

    file << string(90, '-') << endl;
    file << "Transactions : " << count << endl;
    file << "Total Credits: Rs. " << formatMoney(totalCredits) << endl;
    file << "Total Debits : Rs. " << formatMoney(totalDebits) << endl;
    file << "Total Fees   : Rs. " << formatMoney(totalFees) << endl;
    file << "Closing Bal. : Rs. " << formatMoney(a.balance) << endl;
    file.close();

    addAudit("Statement Exported", a.accountNo + " -> " + fileName);
    saveAll();
    cout << "Statement exported: " << fileName << endl;
}

void requestChequeBook()
{
    printHeader("CHEQUE BOOK REQUEST");
    string accountNo = readLine("Account number: ", false);
    int index = findAccountIndex(accountNo);

    if(index == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[index];

    if(!requireActiveAccount(a))
    {
        return;
    }

    if(a.chequeBookRequested)
    {
        cout << "Cheque book already requested for this account." << endl;
        return;
    }

    a.chequeBookRequested = 1;
    a.lastUpdated = currentDateTime();
    addAudit("Cheque Book Requested", a.accountNo);
    saveAll();

    cout << "Cheque book request submitted successfully." << endl;
}

void blockUnblockAccount()
{
    printHeader("ACCOUNT LIFECYCLE MANAGEMENT");
    string accountNo = readLine("Account number: ", false);
    int index = findAccountIndex(accountNo);

    if(index == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[index];
    printAccountDetails(a);

    vector<string> items;
    items.push_back("1. Mark Active");
    items.push_back("2. Mark Pending KYC");
    items.push_back("3. Mark Dormant");
    items.push_back("4. Freeze Account");
    items.push_back("5. Block Account");
    items.push_back("6. Close Account");
    items.push_back("0. Cancel");

    int selected = interactiveMenuSelection("ACCOUNT LIFECYCLE MANAGEMENT", items);
    int choice = (selected == -1 ? 0 : selected + 1);

    if(choice == 0)
    {
        return;
    }

    if(choice >= 4 && !managerAuthorization("Sensitive account status change for " + a.accountNo))
    {
        return;
    }

    if(choice == 1)
    {
        if(a.kycStatus != "Verified")
        {
            cout << "Cannot activate account until KYC is verified." << endl;
            return;
        }
        a.status = "Active";
    }
    else if(choice == 2)
    {
        a.status = "Pending KYC";
    }
    else if(choice == 3)
    {
        a.status = "Dormant";
    }
    else if(choice == 4)
    {
        a.status = "Frozen";
        a.freezeReason = readLine("Freeze reason: ", false);
        if(a.freezeReason.empty())
        {
            a.freezeReason = "Manual Freeze";
        }
    }
    else if(choice == 5)
    {
        a.status = "Blocked";
    }
    else
    {
        if(a.balance != 0.0)
        {
            cout << "Account cannot be closed until balance is zero." << endl;
            return;
        }
        a.status = "Closed";
    }

    a.lastUpdated = currentDateTime();
    addAudit("Account Status Changed", a.accountNo + " -> " + a.status);
    saveAll();

    cout << "Account status updated to " << a.status << "." << endl;
}

void closeAccount()
{
    printHeader("CLOSE ACCOUNT");
    string accountNo = readLine("Account number: ", false);
    int index = findAccountIndex(accountNo);

    if(index == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[index];

    for(int i = 0; i < (int)loans.size(); i++)
    {
        if(loans[i].accountNo == a.accountNo &&
           (loans[i].status == "Pending" || loans[i].status == "Approved" || loans[i].status == "Active" || loans[i].status == "Defaulted"))
        {
            cout << "Account cannot be closed while loan " << loans[i].id
                 << " is " << loans[i].status << "." << endl;
            return;
        }
    }

    for(int i = 0; i < (int)fixedDeposits.size(); i++)
    {
        if(fixedDeposits[i].accountNo == a.accountNo && fixedDeposits[i].status == "Active")
        {
            cout << "Account cannot be closed while fixed deposit " << fixedDeposits[i].id
                 << " is active." << endl;
            return;
        }
    }

    if(a.balance != 0.0)
    {
        cout << "Account cannot be closed until balance is zero." << endl;
        cout << "Current balance: Rs. " << formatMoney(a.balance) << endl;
        return;
    }

    if(!askYesNo("Are you sure you want to close this account?"))
    {
        return;
    }

    a.status = "Closed";
    a.lastUpdated = currentDateTime();
    addAudit("Account Closed", a.accountNo);
    saveAll();

    cout << "Account closed successfully." << endl;
}

bool compareAccountByNo(const Account& a, const Account& b)
{
    return a.accountNo < b.accountNo;
}

bool compareAccountByName(const Account& a, const Account& b)
{
    return toLowerCase(a.name) < toLowerCase(b.name);
}

bool compareAccountByBalanceHigh(const Account& a, const Account& b)
{
    return a.balance > b.balance;
}

void sortAccountsMenu()
{
    vector<string> items;
    items.push_back("1. By account number");
    items.push_back("2. By customer name");
    items.push_back("3. By highest balance");

    int selected = interactiveMenuSelection("SORT ACCOUNTS", items);
    int choice = (selected == -1 ? 1 : selected + 1);

    if(choice == 1)
    {
        sort(accounts.begin(), accounts.end(), compareAccountByNo);
    }
    else if(choice == 2)
    {
        sort(accounts.begin(), accounts.end(), compareAccountByName);
    }
    else
    {
        sort(accounts.begin(), accounts.end(), compareAccountByBalanceHigh);
    }

    saveAll();
    displayAllAccounts();
}

string generateAtmCardNo(const Account& a)
{
    string digits = "";

    for(int i = 0; i < (int)a.accountNo.length(); i++)
    {
        if(isdigit((unsigned char)a.accountNo[i]))
        {
            digits += a.accountNo[i];
        }
    }

    while((int)digits.length() < 12)
    {
        digits = "0" + digits;
    }

    return "4555" + digits.substr(digits.length() - 12);
}

void atmCardManagement()
{
    printHeader("ATM CARD MANAGEMENT");
    string accountNo = readLine("Account number: ", false);
    int index = findAccountIndex(accountNo);

    if(index == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[index];
    printAccountDetails(a);

    vector<string> items;
    items.push_back("1. Issue ATM Card");
    items.push_back("2. Activate ATM Card");
    items.push_back("3. Block ATM Card");
    items.push_back("4. Change ATM PIN");
    items.push_back("0. Back");

    int selected = interactiveMenuSelection("ATM CARD MANAGEMENT", items);
    int choice = (selected == -1 ? 0 : selected + 1);

    if(choice == 0)
    {
        return;
    }

    if(choice == 1)
    {
        if(!a.atmCardNo.empty())
        {
            cout << "ATM card already issued: " << a.atmCardNo << endl;
            return;
        }

        a.atmCardNo = generateAtmCardNo(a);
        a.atmPin = readInt("Set 4 digit PIN: ", 1000, 9999);
        a.atmStatus = "Active";
    }
    else if(choice == 2)
    {
        if(a.atmCardNo.empty())
        {
            cout << "No ATM card issued yet." << endl;
            return;
        }
        a.atmStatus = "Active";
    }
    else if(choice == 3)
    {
        if(a.atmCardNo.empty())
        {
            cout << "No ATM card issued yet." << endl;
            return;
        }
        a.atmStatus = "Blocked";
    }
    else if(choice == 4)
    {
        if(a.atmCardNo.empty())
        {
            cout << "No ATM card issued yet." << endl;
            return;
        }
        a.atmPin = readInt("New 4 digit PIN: ", 1000, 9999);
    }

    a.lastUpdated = currentDateTime();
    addAudit("ATM Updated", a.accountNo + " -> " + a.atmStatus);
    saveAll();

    cout << "ATM card details updated." << endl;
    cout << "Card No: " << a.atmCardNo << endl;
    cout << "Status : " << a.atmStatus << endl;
}

void printApprovalHeader()
{
    cout << left
         << setw(10) << "ID"
         << setw(16) << "Type"
         << setw(12) << "Account"
         << setw(12) << "Related"
         << setw(14) << "Maker"
         << right << setw(14) << "Amount"
         << setw(10) << "Fee"
         << "  Status" << endl;
    printLine('-', 100);
}

void printApprovalRow(const ApprovalRequest& request)
{
    cout << left
         << setw(10) << request.id
         << setw(16) << request.requestType.substr(0, 15)
         << setw(12) << request.accountNo
         << setw(12) << request.relatedAccount
         << setw(14) << request.requestedBy.substr(0, 13)
         << right << setw(14) << formatMoney(request.amount)
         << setw(10) << formatMoney(request.fee)
         << "  " << request.status << endl;
}

bool postApprovedRequest(ApprovalRequest& request)
{
    int accountIndex = findAccountIndex(request.accountNo);

    if(accountIndex == -1)
    {
        cout << "Account not found for request." << endl;
        return false;
    }

    Account& account = accounts[accountIndex];

    if(!requireActiveAccount(account))
    {
        return false;
    }

    if(request.requestType == "Deposit")
    {
        account.balance += request.amount;
        account.lastUpdated = currentDateTime();
        addTransaction(account.accountNo, "Deposit", request.amount, "", request.note, account.balance, request.fee);
        printReceipt(transactions.back());
        return true;
    }

    if(request.requestType == "Withdrawal")
    {
        double minimumBalance = minimumOpeningBalance(account.accountType);

        if(request.amount > account.balance || account.balance - request.amount < minimumBalance)
        {
            cout << "Insufficient balance or minimum balance violation at approval time." << endl;
            return false;
        }

        int branchIndex = findBranchIndexByCode(account.branchCode);
        if(branchIndex != -1)
        {
            Branch& branch = branches[branchIndex];
            if(branch.cashBalance < request.amount)
            {
                cout << "Branch cash is insufficient for this approved withdrawal." << endl;
                addAudit("Branch Cash Shortfall", branch.code + " " + request.id);
                return false;
            }
            branch.cashBalance -= request.amount;
            addAudit("Branch Cash Withdrawal", branch.code + " Rs. " + formatMoney(request.amount) + " " + request.id);
        }

        account.balance -= request.amount;
        account.lastUpdated = currentDateTime();
        addTransaction(account.accountNo, "Withdrawal", request.amount, "", request.note, account.balance, request.fee);
        printReceipt(transactions.back());
        saveAll();
        return true;
    }

    if(request.requestType == "Transfer Out")
    {
        int relatedIndex = findAccountIndex(request.relatedAccount);

        if(relatedIndex == -1)
        {
            cout << "Related transfer account not found." << endl;
            return false;
        }

        Account& related = accounts[relatedIndex];

        if(!requireActiveAccount(related))
        {
            return false;
        }

        double totalDebit = request.amount + request.fee;
        double minimumBalance = minimumOpeningBalance(account.accountType);

        if(totalDebit > account.balance || account.balance - totalDebit < minimumBalance)
        {
            cout << "Insufficient balance or minimum balance violation at approval time." << endl;
            return false;
        }

        account.balance -= totalDebit;
        related.balance += request.amount;
        account.lastUpdated = currentDateTime();
        related.lastUpdated = currentDateTime();

        addTransaction(account.accountNo, "Transfer Out", request.amount, related.accountNo,
                       request.note, account.balance, request.fee);
        printReceipt(transactions.back());

        if(request.fee > 0.0)
        {
            addTransaction(account.accountNo, "Service Charge", request.fee, related.accountNo,
                           "Transfer service fee", account.balance, 0.0);
            printReceipt(transactions.back());
        }

        addTransaction(related.accountNo, "Transfer In", request.amount, account.accountNo,
                       request.note, related.balance);
        printReceipt(transactions.back());
        return true;
    }

    cout << "Unsupported approval request type." << endl;
    return false;
}

void approvalQueueMenu()
{
    printHeader("MAKER-CHECKER APPROVAL QUEUE");

    User* user = currentUserPtr();

    if(user == 0 || !canOpenApprovalQueue(*user))
    {
        cout << "Access denied. Only authorized checker users can approve requests." << endl;
        return;
    }

    int pendingCount = 0;
    printApprovalHeader();

    for(int i = 0; i < (int)approvalRequests.size(); i++)
    {
        if(approvalRequests[i].status == "Pending" &&
           !equalsIgnoreCase(approvalRequests[i].requestedBy, currentUsername) &&
           canApproveRequestForUser(approvalRequests[i], *user))
        {
            printApprovalRow(approvalRequests[i]);
            pendingCount++;
        }
    }

    if(pendingCount == 0)
    {
        cout << "No pending approval requests for your branch and role." << endl;
        return;
    }

    string requestId = readLine("Approval ID (0 to cancel): ", false);

    if(requestId == "0")
    {
        return;
    }

    int index = -1;

    for(int i = 0; i < (int)approvalRequests.size(); i++)
    {
        if(equalsIgnoreCase(approvalRequests[i].id, requestId))
        {
            index = i;
            break;
        }
    }

    if(index == -1)
    {
        cout << "Approval request not found." << endl;
        return;
    }

    ApprovalRequest& request = approvalRequests[index];

    if(request.status != "Pending")
    {
        cout << "This request is already " << request.status << "." << endl;
        return;
    }

    if(equalsIgnoreCase(request.requestedBy, currentUsername))
    {
        cout << "Maker-checker rule: maker cannot approve their own request." << endl;
        return;
    }

    if(!canApproveRequestForUser(request, *user))
    {
        cout << "You are not authorized to approve this request type, branch, or amount." << endl;
        addAudit("Approval Access Denied", request.id + " by " + currentUsername);
        return;
    }

    vector<string> items;
    items.push_back("1. Approve");
    items.push_back("2. Reject");
    int selected = interactiveMenuSelection("APPROVAL DECISION", items);
    int choice = (selected == -1 ? 2 : selected + 1);
    request.checkedBy = currentUsername;
    request.checkedAt = currentDateTime();
    request.decisionNote = readLine("Decision note: ", true);

    if(choice == 1)
    {
        if(postApprovedRequest(request))
        {
            request.status = "Approved";
            addAudit("Approval Posted", request.id + " by " + currentUsername);
            cout << "Request approved and posted successfully." << endl;
        }
        else
        {
            request.status = "Failed";
            addAudit("Approval Failed", request.id + " by " + currentUsername);
            cout << "Request could not be posted and is marked Failed." << endl;
        }
    }
    else
    {
        request.status = "Rejected";
        addAudit("Approval Rejected", request.id + " by " + currentUsername);
        cout << "Request rejected." << endl;
    }

    saveAll();
}

void fixedDepositMenu()
{
    while(true)
    {
        vector<string> items;
        items.push_back("1. Create Fixed Deposit");
        items.push_back("2. View Fixed Deposits");
        items.push_back("3. Close Fixed Deposit");
        items.push_back("0. Back");

        int selected = interactiveMenuSelection("FIXED DEPOSIT MANAGEMENT", items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1) createFixedDeposit();
        else if(choice == 2) listFixedDeposits();
        else if(choice == 3) closeFixedDeposit();

        pauseScreen();
    }
}

void createFixedDeposit()
{
    printHeader("CREATE FIXED DEPOSIT");
    string accountNo = readLine("Account number: ", false);
    int index = findAccountIndex(accountNo);

    if(index == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[index];

    if(!requireActiveAccount(a))
    {
        return;
    }

    vector<string> items;
    items.push_back("1. 3 Months  - 5.50%");
    items.push_back("2. 6 Months  - 6.50%");
    items.push_back("3. 12 Months - 8.00%");
    items.push_back("4. 24 Months - 10.00%");

    int selected = interactiveMenuSelection("SELECT FD PRODUCT", items);
    if(selected == -1)
    {
        return;
    }

    int product = selected + 1;
    int months = 3;
    double rate = 5.5;

    if(product == 2)
    {
        months = 6;
        rate = 6.5;
    }
    else if(product == 3)
    {
        months = 12;
        rate = 8.0;
    }
    else if(product == 4)
    {
        months = 24;
        rate = 10.0;
    }

    double amount = readDouble("FD amount: ", 1000.0, MAX_AMOUNT);

    if(amount > a.balance)
    {
        cout << "Insufficient balance." << endl;
        return;
    }

    FixedDeposit fd;
    fd.id = nextFixedDepositId();
    fd.accountNo = a.accountNo;
    fd.customerName = a.name;
    fd.principal = amount;
    fd.annualRate = rate;
    fd.months = months;
    fd.maturityAmount = amount + (amount * rate * months / 1200.0);
    fd.startDate = currentDate();
    fd.maturityDate = dateAfterMonths(months);
    fd.status = "Active";

    a.balance -= amount;
    a.lastUpdated = currentDateTime();
    fixedDeposits.push_back(fd);

    addTransaction(a.accountNo, "FD Debit", amount, fd.id, "Fixed deposit created", a.balance);
    printReceipt(transactions.back());
    addAudit("FD Created", fd.id + " for " + a.accountNo);
    saveAll();

    cout << "Fixed deposit created successfully." << endl;
    cout << "FD ID: " << fd.id << endl;
    cout << "Maturity Amount: Rs. " << formatMoney(fd.maturityAmount) << endl;
    cout << "Maturity Date: " << fd.maturityDate << endl;
}

void listFixedDeposits()
{
    printHeader("FIXED DEPOSIT LIST");
    string filter = readLine("Account number filter (blank for all): ", true);
    int found = 0;

    cout << left
         << setw(10) << "FD ID"
         << setw(12) << "Account"
         << setw(22) << "Customer"
         << setw(10) << "Months"
         << setw(12) << "Status"
         << right << setw(14) << "Principal"
         << setw(14) << "Maturity" << endl;
    printLine('-', 94);

    for(int i = 0; i < (int)fixedDeposits.size(); i++)
    {
        FixedDeposit& fd = fixedDeposits[i];

        if(!filter.empty() && !equalsIgnoreCase(fd.accountNo, filter))
        {
            continue;
        }

        cout << left
             << setw(10) << fd.id
             << setw(12) << fd.accountNo
             << setw(22) << fd.customerName.substr(0, 21)
             << setw(10) << fd.months
             << setw(12) << fd.status
             << right << setw(14) << formatMoney(fd.principal)
             << setw(14) << formatMoney(fd.maturityAmount) << endl;
        found++;
    }

    if(found == 0)
    {
        cout << "No fixed deposits found." << endl;
    }
}

void closeFixedDeposit()
{
    printHeader("CLOSE FIXED DEPOSIT");
    string fdId = readLine("FD ID: ", false);
    int fdIndex = findFixedDepositIndex(fdId);

    if(fdIndex == -1)
    {
        cout << "Fixed deposit not found." << endl;
        return;
    }

    FixedDeposit& fd = fixedDeposits[fdIndex];

    if(fd.status != "Active")
    {
        cout << "FD is already " << fd.status << "." << endl;
        return;
    }

    int accountIndex = findAccountIndex(fd.accountNo);

    if(accountIndex == -1)
    {
        cout << "Linked account not found." << endl;
        return;
    }

    Account& a = accounts[accountIndex];
    cout << "Principal: Rs. " << formatMoney(fd.principal) << endl;
    cout << "Maturity : Rs. " << formatMoney(fd.maturityAmount) << endl;

    if(!askYesNo("Credit maturity amount and close FD?"))
    {
        return;
    }

    a.balance += fd.maturityAmount;
    a.lastUpdated = currentDateTime();
    fd.status = "Closed";

    addTransaction(a.accountNo, "FD Maturity", fd.maturityAmount, fd.id, "Fixed deposit closed", a.balance);
    printReceipt(transactions.back());
    addAudit("FD Closed", fd.id);
    saveAll();

    cout << "FD closed. New account balance: Rs. " << formatMoney(a.balance) << endl;
}

string chooseLoanType(double& rate)
{
    vector<string> items;
    items.push_back("1. Personal Loan      - 11.00%");
    items.push_back("2. Home Loan          - 8.50%");
    items.push_back("3. Car Loan           - 9.75%");
    items.push_back("4. Education Loan     - 7.50%");
    items.push_back("5. Business Loan      - 12.00%");
    items.push_back("6. Agricultural Loan  - 6.00%");

    int selected = interactiveMenuSelection("SELECT LOAN TYPE", items);
    int choice = (selected == -1 ? 1 : selected + 1);

    if(choice == 1)
    {
        rate = 11.0;
        return "Personal Loan";
    }
    if(choice == 2)
    {
        rate = 8.5;
        return "Home Loan";
    }
    if(choice == 3)
    {
        rate = 9.75;
        return "Car Loan";
    }
    if(choice == 4)
    {
        rate = 7.5;
        return "Education Loan";
    }
    if(choice == 5)
    {
        rate = 12.0;
        return "Business Loan";
    }

    rate = 6.0;
    return "Agricultural Loan";
}

void loanMenu()
{
    while(true)
    {
        vector<string> items;
        items.push_back("1. Loan Calculator");
        items.push_back("2. Apply for Loan");
        items.push_back("3. Approve / Reject Loan");
        items.push_back("4. Disburse Approved Loan");
        items.push_back("5. View Loans");
        items.push_back("6. Repay Loan");
        items.push_back("7. Mark Loan Defaulted");
        items.push_back("0. Back");

        int selected = interactiveMenuSelection("LOAN MANAGEMENT", items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1) loanCalculator();
        else if(choice == 2) applyLoan();
        else if(choice == 3) approveRejectLoan();
        else if(choice == 4) disburseApprovedLoan();
        else if(choice == 5) viewLoans();
        else if(choice == 6) repayLoan();
        else if(choice == 7) markLoanDefaulted();

        pauseScreen();
    }
}

void loanCalculator()
{
    printHeader("LOAN CALCULATOR");
    double rate;
    string type = chooseLoanType(rate);
    double amount = readDouble("Loan amount: ", 1000.0, MAX_AMOUNT);
    int months = readInt("Duration in months: ", 1, 360);
    double emi = calculateEMI(amount, rate, months);

    cout << endl;
    cout << "Loan Type           : " << type << endl;
    cout << "Annual Rate         : " << formatMoney(rate) << "%" << endl;
    cout << "Monthly Installment : Rs. " << formatMoney(emi) << endl;
    cout << "Total Payable       : Rs. " << formatMoney(emi * months) << endl;
    cout << "Total Interest      : Rs. " << formatMoney((emi * months) - amount) << endl;
}

void applyLoan()
{
    printHeader("APPLY FOR LOAN");
    string accountNo = readLine("Account number: ", false);
    int accountIndex = findAccountIndex(accountNo);

    if(accountIndex == -1)
    {
        cout << "Account not found." << endl;
        return;
    }

    Account& a = accounts[accountIndex];

    if(!requireActiveAccount(a))
    {
        return;
    }

    if(a.kycStatus != "Verified")
    {
        cout << "Loan cannot be applied until customer KYC is verified." << endl;
        addAudit("Loan Apply Blocked", a.accountNo + " KYC " + a.kycStatus);
        return;
    }

    if(a.riskRating == "High" && !managerAuthorization("High-risk loan application for " + a.accountNo))
    {
        return;
    }

    double rate;
    string type = chooseLoanType(rate);
    double amount = readDouble("Loan amount: ", 1000.0, MAX_AMOUNT);
    int months = readInt("Duration in months: ", 1, 360);
    double emi = calculateEMI(amount, rate, months);

    if(a.annualIncome > 0.0)
    {
        double monthlyIncome = a.annualIncome / 12.0;

        if(emi > monthlyIncome * 0.50)
        {
            cout << "Warning: EMI is above 50% of declared monthly income." << endl;
            cout << "Monthly income: Rs. " << formatMoney(monthlyIncome) << endl;
            cout << "EMI           : Rs. " << formatMoney(emi) << endl;

            if(!managerAuthorization("Debt burden override for loan on " + a.accountNo))
            {
                return;
            }
        }
    }

    Loan l;
    l.id = nextLoanId();
    l.accountNo = a.accountNo;
    l.customerName = a.name;
    l.type = type;
    l.amount = amount;
    l.annualRate = rate;
    l.months = months;
    l.emi = emi;
    l.outstanding = amount;
    l.status = "Pending";
    l.purpose = readLine("Loan purpose: ", false);
    l.collateral = readLine("Collateral details (optional): ", true);
    l.appliedDate = currentDateTime();
    l.approvedDate = "";
    l.approvedBy = "";

    loans.push_back(l);
    addAudit("Loan Applied", l.id + " for " + a.accountNo);
    saveAll();

    cout << "Loan application submitted." << endl;
    cout << "Loan ID: " << l.id << endl;
    cout << "Estimated EMI: Rs. " << formatMoney(l.emi) << endl;
}

void printLoanHeader()
{
    cout << left
         << setw(9) << "Loan"
         << setw(12) << "Account"
         << setw(20) << "Customer"
         << setw(18) << "Type"
         << setw(10) << "Status"
         << right << setw(13) << "Amount"
         << setw(13) << "Outstand"
         << setw(11) << "EMI" << endl;
    printLine('-', 106);
}

void printLoanRow(const Loan& l)
{
    cout << left
         << setw(9) << l.id
         << setw(12) << l.accountNo
         << setw(20) << l.customerName.substr(0, 19)
         << setw(18) << l.type.substr(0, 17)
         << setw(10) << l.status
         << right << setw(13) << formatMoney(l.amount)
         << setw(13) << formatMoney(l.outstanding)
         << setw(11) << formatMoney(l.emi) << endl;
}

void approveRejectLoan()
{
    printHeader("APPROVE / REJECT LOAN");

    if(loans.empty())
    {
        cout << "No loan applications available." << endl;
        return;
    }

    printLoanHeader();
    for(int i = 0; i < (int)loans.size(); i++)
    {
        if(loans[i].status == "Pending")
        {
            printLoanRow(loans[i]);
        }
    }

    string loanId = readLine("Loan ID: ", false);
    int loanIndex = findLoanIndex(loanId);

    if(loanIndex == -1)
    {
        cout << "Loan not found." << endl;
        return;
    }

    Loan& l = loans[loanIndex];

    if(l.status != "Pending")
    {
        cout << "Only pending loans can be approved/rejected." << endl;
        return;
    }

    int accountIndex = findAccountIndex(l.accountNo);

    if(accountIndex == -1)
    {
        cout << "Linked account not found." << endl;
        return;
    }

    Account& a = accounts[accountIndex];

    if(a.kycStatus != "Verified")
    {
        cout << "Loan cannot be approved because KYC is " << a.kycStatus << "." << endl;
        addAudit("Loan Approval Blocked", l.id + " KYC " + a.kycStatus);
        return;
    }

    if(a.riskRating == "High" && l.collateral.empty())
    {
        cout << "High-risk loan requires collateral details before approval." << endl;
        addAudit("Loan Approval Blocked", l.id + " missing collateral");
        return;
    }

    vector<string> items;
    items.push_back("1. Approve");
    items.push_back("2. Reject");
    int selected = interactiveMenuSelection("LOAN APPROVAL DECISION", items);
    int choice = (selected == -1 ? 2 : selected + 1);

    if(choice == 1)
    {
        l.status = "Approved";
        l.approvedDate = currentDateTime();
        l.approvedBy = currentUsername;
        addAudit("Loan Approved", l.id);
        cout << "Loan approved. Use Disburse Approved Loan to credit customer account." << endl;
    }
    else
    {
        l.status = "Rejected";
        l.approvedDate = currentDateTime();
        l.approvedBy = currentUsername;
        addAudit("Loan Rejected", l.id);
        cout << "Loan rejected." << endl;
    }

    saveAll();
}

void disburseApprovedLoan()
{
    printHeader("DISBURSE APPROVED LOAN");
    string loanId = readLine("Loan ID: ", false);
    int loanIndex = findLoanIndex(loanId);

    if(loanIndex == -1)
    {
        cout << "Loan not found." << endl;
        return;
    }

    Loan& l = loans[loanIndex];

    if(l.status != "Approved")
    {
        cout << "Only Approved loans can be disbursed. Current status: " << l.status << endl;
        return;
    }

    if(!managerAuthorization("Loan disbursement " + l.id))
    {
        return;
    }

    int accountIndex = findAccountIndex(l.accountNo);

    if(accountIndex == -1)
    {
        cout << "Linked account not found." << endl;
        return;
    }

    Account& a = accounts[accountIndex];

    if(!requireActiveAccount(a))
    {
        return;
    }

    a.balance += l.amount;
    a.lastUpdated = currentDateTime();
    l.status = "Active";

    addTransaction(a.accountNo, "Loan Disbursement", l.amount, l.id, "Approved loan disbursed", a.balance);
    printReceipt(transactions.back());
    addAudit("Loan Disbursed", l.id + " Rs. " + formatMoney(l.amount));
    saveAll();

    cout << "Loan disbursed and account credited." << endl;
    cout << "New account balance: Rs. " << formatMoney(a.balance) << endl;
}

void viewLoans()
{
    printHeader("LOAN LIST");
    string filter = readLine("Account/status filter (blank for all): ", true);
    int found = 0;

    printLoanHeader();

    for(int i = 0; i < (int)loans.size(); i++)
    {
        Loan& l = loans[i];

        if(!filter.empty() &&
           !containsIgnoreCase(l.accountNo, filter) &&
           !containsIgnoreCase(l.status, filter) &&
           !containsIgnoreCase(l.customerName, filter) &&
           !containsIgnoreCase(l.type, filter))
        {
            continue;
        }

        printLoanRow(l);
        found++;
    }

    if(found == 0)
    {
        cout << "No loans found." << endl;
    }
}

void markLoanDefaulted()
{
    printHeader("MARK LOAN DEFAULTED");
    string loanId = readLine("Loan ID: ", false);
    int loanIndex = findLoanIndex(loanId);

    if(loanIndex == -1)
    {
        cout << "Loan not found." << endl;
        return;
    }

    Loan& l = loans[loanIndex];

    if(l.status != "Active")
    {
        cout << "Only Active loans can be marked Defaulted. Current status: " << l.status << endl;
        return;
    }

    if(!managerAuthorization("Mark loan defaulted " + l.id))
    {
        return;
    }

    string reason = readLine("Default reason: ", false);
    l.status = "Defaulted";
    addAudit("Loan Defaulted", l.id + " | " + reason);
    saveAll();

    cout << "Loan marked as Defaulted." << endl;
}

void repayLoan()
{
    printHeader("REPAY LOAN");
    string loanId = readLine("Loan ID: ", false);
    int loanIndex = findLoanIndex(loanId);

    if(loanIndex == -1)
    {
        cout << "Loan not found." << endl;
        return;
    }

    Loan& l = loans[loanIndex];

    if(l.status != "Active")
    {
        cout << "Loan is not active. Current status: " << l.status << endl;
        return;
    }

    int accountIndex = findAccountIndex(l.accountNo);

    if(accountIndex == -1)
    {
        cout << "Linked account not found." << endl;
        return;
    }

    Account& a = accounts[accountIndex];

    cout << "Customer: " << l.customerName << endl;
    cout << "Outstanding: Rs. " << formatMoney(l.outstanding) << endl;
    cout << "Suggested EMI: Rs. " << formatMoney(l.emi) << endl;
    cout << "Account Balance: Rs. " << formatMoney(a.balance) << endl;

    double amount = readDouble("Payment amount: ", 1.0, l.outstanding);

    if(amount > a.balance)
    {
        cout << "Insufficient account balance." << endl;
        return;
    }

    a.balance -= amount;
    l.outstanding -= amount;

    if(l.outstanding <= 0.01)
    {
        l.outstanding = 0.0;
        l.status = "Paid";
    }

    a.lastUpdated = currentDateTime();
    addTransaction(a.accountNo, "Loan Payment", amount, l.id, "Loan repayment", a.balance);
    printReceipt(transactions.back());
    addAudit("Loan Payment", l.id + " Rs. " + formatMoney(amount));
    saveAll();

    cout << "Payment received. Remaining outstanding: Rs. " << formatMoney(l.outstanding) << endl;
}

void employeeMenu()
{
    while(true)
    {
        vector<string> items;
        items.push_back("1. Add Employee");
        items.push_back("2. View Employees");
        items.push_back("3. Search Employee");
        items.push_back("4. Update Employee");
        items.push_back("5. Terminate Employee");
        items.push_back("6. Payroll Report");
        items.push_back("0. Back");

        int selected = interactiveMenuSelection("EMPLOYEE MANAGEMENT", items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1) addEmployee();
        else if(choice == 2) viewEmployees();
        else if(choice == 3) searchEmployee();
        else if(choice == 4) updateEmployee();
        else if(choice == 5) terminateEmployee();
        else if(choice == 6) payrollReport();

        pauseScreen();
    }
}

void addEmployee()
{
    printHeader("ADD EMPLOYEE");
    Employee e;
    e.id = nextEmployeeId();
    e.name = readLine("Employee name: ", false);
    e.fatherName = readLine("Father name: ", false);
    e.cnic = readCNIC();
    e.dob = readDate();
    e.age = readInt("Age: ", 18, 80);
    e.gender = readLine("Gender: ", false);
    e.department = readLine("Department: ", false);
    e.designation = readLine("Designation: ", false);
    e.salary = readDouble("Salary: ", 0.0, MAX_AMOUNT);
    e.joiningDate = currentDate();
    e.phone = readMobile();
    e.email = readEmail();
    e.address = readLine("Address: ", false);
    e.status = "Active";
    e.leavesTaken = 0;
    e.totalLeaves = readInt("Allowed annual leaves: ", 0, 365);
    e.attendance = readDouble("Attendance percentage: ", 0.0, 100.0);
    e.emergencyContact = readLine("Emergency contact: ", false);
    e.bloodGroup = readLine("Blood group: ", true);
    e.qualification = readLine("Qualification: ", false);

    employees.push_back(e);
    addAudit("Employee Added", e.id + " - " + e.name);
    saveAll();

    cout << "Employee added successfully. ID: " << e.id << endl;
}

void printEmployeeHeader()
{
    cout << left
         << setw(10) << "ID"
         << setw(22) << "Name"
         << setw(18) << "Department"
         << setw(20) << "Designation"
         << setw(12) << "Status"
         << right << setw(12) << "Salary" << endl;
    printLine('-', 94);
}

void printEmployeeRow(const Employee& e)
{
    cout << left
         << setw(10) << e.id
         << setw(22) << e.name.substr(0, 21)
         << setw(18) << e.department.substr(0, 17)
         << setw(20) << e.designation.substr(0, 19)
         << setw(12) << e.status
         << right << setw(12) << formatMoney(e.salary) << endl;
}

void viewEmployees()
{
    printHeader("EMPLOYEE LIST");

    if(employees.empty())
    {
        cout << "No employees found." << endl;
        return;
    }

    printEmployeeHeader();

    for(int i = 0; i < (int)employees.size(); i++)
    {
        printEmployeeRow(employees[i]);
    }
}

void searchEmployee()
{
    printHeader("SEARCH EMPLOYEE");
    string query = readLine("Search by ID, name, CNIC, department, designation: ", false);
    int found = 0;

    printEmployeeHeader();

    for(int i = 0; i < (int)employees.size(); i++)
    {
        Employee& e = employees[i];

        if(containsIgnoreCase(e.id, query) ||
           containsIgnoreCase(e.name, query) ||
           containsIgnoreCase(e.cnic, query) ||
           containsIgnoreCase(e.department, query) ||
           containsIgnoreCase(e.designation, query))
        {
            printEmployeeRow(e);
            found++;
        }
    }

    if(found == 0)
    {
        cout << "No employee found." << endl;
    }
}

void updateEmployee()
{
    printHeader("UPDATE EMPLOYEE");
    string id = readLine("Employee ID: ", false);
    int index = findEmployeeIndex(id);

    if(index == -1)
    {
        cout << "Employee not found." << endl;
        return;
    }

    Employee& e = employees[index];
    printEmployeeRow(e);

    vector<string> items;
    items.push_back("1. Phone");
    items.push_back("2. Email");
    items.push_back("3. Address");
    items.push_back("4. Designation / Salary");
    items.push_back("5. Attendance / Leaves");
    items.push_back("6. Status");

    int selected = interactiveMenuSelection("UPDATE EMPLOYEE", items);
    int choice = (selected == -1 ? 0 : selected + 1);

    if(choice == 0)
    {
        e.phone = readMobile();
    }
    else if(choice == 2)
    {
        e.email = readEmail();
    }
    else if(choice == 3)
    {
        e.address = readLine("Address: ", false);
    }
    else if(choice == 4)
    {
        e.designation = readLine("Designation: ", false);
        e.salary = readDouble("Salary: ", 0.0, MAX_AMOUNT);
    }
    else if(choice == 5)
    {
        e.attendance = readDouble("Attendance percentage: ", 0.0, 100.0);
        e.leavesTaken = readInt("Leaves taken: ", 0, 365);
        e.totalLeaves = readInt("Total leaves: ", 0, 365);
    }
    else if(choice == 6)
    {
        vector<string> statusItems;
        statusItems.push_back("1. Active");
        statusItems.push_back("2. On Leave");
        statusItems.push_back("3. Suspended");

        int selectedStatus = interactiveMenuSelection("UPDATE EMPLOYEE STATUS", statusItems);
        if(selectedStatus == -1)
        {
            return;
        }

        if(selectedStatus == 0) e.status = "Active";
        else if(selectedStatus == 1) e.status = "On Leave";
        else e.status = "Suspended";
    }

    addAudit("Employee Updated", e.id);
    saveAll();
    cout << "Employee updated successfully." << endl;
}

void terminateEmployee()
{
    printHeader("TERMINATE EMPLOYEE");
    string id = readLine("Employee ID: ", false);
    int index = findEmployeeIndex(id);

    if(index == -1)
    {
        cout << "Employee not found." << endl;
        return;
    }

    Employee& e = employees[index];
    printEmployeeRow(e);

    if(!askYesNo("Are you sure you want to terminate this employee?"))
    {
        return;
    }

    e.status = "Terminated";
    addAudit("Employee Terminated", e.id);
    saveAll();

    cout << "Employee terminated." << endl;
}

void payrollReport()
{
    printHeader("PAYROLL REPORT");
    double activePayroll = 0.0;
    double totalPayroll = 0.0;
    int activeCount = 0;

    printEmployeeHeader();

    for(int i = 0; i < (int)employees.size(); i++)
    {
        printEmployeeRow(employees[i]);
        totalPayroll += employees[i].salary;

        if(employees[i].status == "Active")
        {
            activePayroll += employees[i].salary;
            activeCount++;
        }
    }

    printLine('-', 80);
    cout << "Active employees : " << activeCount << endl;
    cout << "Monthly payroll  : Rs. " << formatMoney(activePayroll) << endl;
    cout << "Annual payroll   : Rs. " << formatMoney(activePayroll * 12.0) << endl;
    cout << "Total payroll all statuses: Rs. " << formatMoney(totalPayroll) << endl;
}

double totalAccountBalances()
{
    double total = 0.0;

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        if(accounts[i].status != "Closed")
        {
            total += accounts[i].balance;
        }
    }

    return total;
}

double totalLoanOutstanding()
{
    double total = 0.0;

    for(int i = 0; i < (int)loans.size(); i++)
    {
        if(loans[i].status == "Active")
        {
            total += loans[i].outstanding;
        }
    }

    return total;
}

double totalFixedDepositsActive()
{
    double total = 0.0;

    for(int i = 0; i < (int)fixedDeposits.size(); i++)
    {
        if(fixedDeposits[i].status == "Active")
        {
            total += fixedDeposits[i].principal;
        }
    }

    return total;
}

int countAccountsByStatus(const string& status)
{
    int count = 0;

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        if(accounts[i].status == status)
        {
            count++;
        }
    }

    return count;
}

void reportsMenu()
{
    while(true)
    {
        vector<string> items;
        items.push_back("1. Branch-wise Report");
        items.push_back("2. Financial Statement");
        items.push_back("3. Profit & Loss Statement");
        items.push_back("4. Tax Report");
        items.push_back("5. Audit Report");
        items.push_back("6. Compliance & Risk Report");
        items.push_back("7. End-of-Day Processing");
        items.push_back("8. Operational Exception Report");
        items.push_back("9. Branch Performance Report");
        items.push_back("10. Export Report");
        items.push_back("0. Back");

        int selected = interactiveMenuSelection("REPORTS MENU", items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1) branchWiseReport();
        else if(choice == 2) financialStatement();
        else if(choice == 3) profitLossStatement();
        else if(choice == 4) taxReport();
        else if(choice == 5) auditReport();
        else if(choice == 6) complianceReport();
        else if(choice == 7) endOfDayProcessing();
        else if(choice == 8) operationalExceptionReport();
        else if(choice == 9) branchPerformanceReport();
        else if(choice == 10) exportDataToFile();

        pauseScreen();
    }
}

void branchWiseReport()
{
    printHeader("BRANCH-WISE REPORT");

    cout << left
         << setw(8) << "Code"
         << setw(28) << "Branch"
         << setw(16) << "City"
         << right << setw(10) << "Accounts"
         << setw(16) << "Deposits"
         << setw(16) << "Loans" << endl;
    printLine('-', 94);

    for(int i = 0; i < (int)branches.size(); i++)
    {
        int accountCount = 0;
        double deposits = 0.0;
        double branchLoans = 0.0;

        for(int j = 0; j < (int)accounts.size(); j++)
        {
            if(accounts[j].branchCode == branches[i].code && accounts[j].status != "Closed")
            {
                accountCount++;
                deposits += accounts[j].balance;
            }
        }

        for(int j = 0; j < (int)loans.size(); j++)
        {
            int accountIndex = findAccountIndex(loans[j].accountNo);

            if(accountIndex != -1 && accounts[accountIndex].branchCode == branches[i].code && loans[j].status == "Active")
            {
                branchLoans += loans[j].outstanding;
            }
        }

        if(accountCount > 0 || branchLoans > 0)
        {
            cout << left
                 << setw(8) << branches[i].code
                 << setw(28) << branches[i].name.substr(0, 27)
                 << setw(16) << branches[i].city
                 << right << setw(10) << accountCount
                 << setw(16) << formatMoney(deposits)
                 << setw(16) << formatMoney(branchLoans) << endl;
        }
    }
}

void financialStatement()
{
    printHeader("FINANCIAL STATEMENT");
    double deposits = totalAccountBalances();
    double loansOutstanding = totalLoanOutstanding();
    double fdTotal = totalFixedDepositsActive();
    double estimatedLoanIncome = loansOutstanding * 0.10;
    double estimatedFdExpense = fdTotal * 0.07;
    double netPosition = deposits + estimatedLoanIncome - estimatedFdExpense;

    cout << "Total customer deposits     : Rs. " << formatMoney(deposits) << endl;
    cout << "Active fixed deposits       : Rs. " << formatMoney(fdTotal) << endl;
    cout << "Active loan outstanding     : Rs. " << formatMoney(loansOutstanding) << endl;
    cout << "Estimated loan income       : Rs. " << formatMoney(estimatedLoanIncome) << endl;
    cout << "Estimated FD interest cost  : Rs. " << formatMoney(estimatedFdExpense) << endl;
    cout << "Estimated net position      : Rs. " << formatMoney(netPosition) << endl;
}

void profitLossStatement()
{
    printHeader("PROFIT & LOSS STATEMENT");
    double loanIncome = totalLoanOutstanding() * 0.10;
    double serviceCharges = transactions.size() * 25.0;
    double fdExpense = totalFixedDepositsActive() * 0.07;
    double payroll = 0.0;

    for(int i = 0; i < (int)employees.size(); i++)
    {
        if(employees[i].status == "Active")
        {
            payroll += employees[i].salary;
        }
    }

    double monthlyPayroll = payroll;
    double income = loanIncome + serviceCharges;
    double expense = fdExpense + monthlyPayroll;
    double profit = income - expense;

    cout << "Income" << endl;
    cout << "  Loan income estimate      : Rs. " << formatMoney(loanIncome) << endl;
    cout << "  Service charges estimate  : Rs. " << formatMoney(serviceCharges) << endl;
    cout << "  Total income              : Rs. " << formatMoney(income) << endl;
    cout << endl;
    cout << "Expenses" << endl;
    cout << "  FD interest estimate      : Rs. " << formatMoney(fdExpense) << endl;
    cout << "  Monthly payroll           : Rs. " << formatMoney(monthlyPayroll) << endl;
    cout << "  Total expenses            : Rs. " << formatMoney(expense) << endl;
    cout << endl;
    cout << "Estimated profit/loss       : Rs. " << formatMoney(profit) << endl;
}

void taxReport()
{
    printHeader("TAX REPORT");
    double income = totalLoanOutstanding() * 0.10 + transactions.size() * 25.0;
    double taxRate = 0.29;
    double tax = income * taxRate;

    cout << "Taxable income estimate : Rs. " << formatMoney(income) << endl;
    cout << "Corporate tax rate      : " << formatMoney(taxRate * 100.0) << "%" << endl;
    cout << "Estimated tax payable   : Rs. " << formatMoney(tax) << endl;
}

void complianceReport()
{
    printHeader("COMPLIANCE & RISK REPORT");
    int pendingKyc = 0;
    int highRisk = 0;
    int pepCustomers = 0;
    int blockedAccounts = 0;
    int dormantAccounts = 0;
    int frozenAccounts = 0;
    int pendingApprovals = 0;
    int highValueTransactions = 0;
    double highValueAmount = 0.0;

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        if(accounts[i].kycStatus != "Verified" && accounts[i].status != "Closed")
        {
            pendingKyc++;
        }

        if(accounts[i].riskRating == "High" && accounts[i].status != "Closed")
        {
            highRisk++;
        }

        if(accounts[i].pepStatus == "Yes" && accounts[i].status != "Closed")
        {
            pepCustomers++;
        }

        if(accounts[i].status == "Blocked")
        {
            blockedAccounts++;
        }
        if(accounts[i].status == "Dormant")
        {
            dormantAccounts++;
        }
        if(accounts[i].status == "Frozen")
        {
            frozenAccounts++;
        }
    }

    for(int i = 0; i < (int)approvalRequests.size(); i++)
    {
        if(approvalRequests[i].status == "Pending")
        {
            pendingApprovals++;
        }
    }

    for(int i = 0; i < (int)transactions.size(); i++)
    {
        if(transactions[i].amount >= HIGH_VALUE_TRANSACTION_LIMIT)
        {
            highValueTransactions++;
            highValueAmount += transactions[i].amount;
        }
    }

    cout << "Pending / incomplete KYC accounts : " << pendingKyc << endl;
    cout << "High risk active customers        : " << highRisk << endl;
    cout << "PEP customers                     : " << pepCustomers << endl;
    cout << "Blocked accounts                  : " << blockedAccounts << endl;
    cout << "Dormant accounts                  : " << dormantAccounts << endl;
    cout << "Frozen accounts                   : " << frozenAccounts << endl;
    cout << "Pending maker-checker approvals   : " << pendingApprovals << endl;
    cout << "High value transactions           : " << highValueTransactions << endl;
    cout << "High value total amount           : Rs. " << formatMoney(highValueAmount) << endl;

    cout << endl << "Accounts Needing Compliance Attention" << endl;
    printLine('-', 100);
    cout << left
         << setw(12) << "Account"
         << setw(22) << "Customer"
         << setw(12) << "KYC"
         << setw(10) << "Risk"
         << setw(8) << "PEP"
         << setw(12) << "Status"
         << right << setw(14) << "Balance" << endl;
    printLine('-', 100);

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        Account& a = accounts[i];

        if((a.kycStatus != "Verified" || a.riskRating == "High" || a.pepStatus == "Yes" || a.status == "Blocked") &&
           a.status != "Closed")
        {
            cout << left
                 << setw(12) << a.accountNo
                 << setw(22) << a.name.substr(0, 21)
                 << setw(12) << a.kycStatus
                 << setw(10) << a.riskRating
                 << setw(8) << a.pepStatus
                 << setw(12) << a.status
                 << right << setw(14) << formatMoney(a.balance) << endl;
        }
    }
}

void operationalExceptionReport()
{
    printHeader("OPERATIONAL EXCEPTION REPORT");

    int pendingKyc = 0;
    int highRisk = 0;
    int pendingApprovals = 0;
    int lowCashBranches = 0;
    int frozenAccounts = 0;
    int blockedAccounts = 0;

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        if(accounts[i].status != "Closed" && accounts[i].kycStatus != "Verified")
        {
            pendingKyc++;
        }

        if(accounts[i].status != "Closed" && accounts[i].riskRating == "High")
        {
            highRisk++;
        }

        if(accounts[i].status == "Frozen")
        {
            frozenAccounts++;
        }

        if(accounts[i].status == "Blocked")
        {
            blockedAccounts++;
        }
    }

    for(int i = 0; i < (int)approvalRequests.size(); i++)
    {
        if(approvalRequests[i].status == "Pending")
        {
            pendingApprovals++;
        }
    }

    for(int i = 0; i < (int)branches.size(); i++)
    {
        if(branches[i].cashBalance < branches[i].targetDeposits * 0.10)
        {
            lowCashBranches++;
        }
    }

    cout << "Pending KYC accounts          : " << pendingKyc << endl;
    cout << "High-risk accounts           : " << highRisk << endl;
    cout << "Pending approvals            : " << pendingApprovals << endl;
    cout << "Frozen accounts              : " << frozenAccounts << endl;
    cout << "Blocked accounts             : " << blockedAccounts << endl;
    cout << "Branches below cash threshold: " << lowCashBranches << endl;

    cout << endl << "Branches Requiring Cash Follow-Up" << endl;
    printLine('-', 90);
    cout << left << setw(8) << "Code" << setw(24) << "Branch" << right << setw(16) << "Cash" << setw(16) << "Target" << endl;
    printLine('-', 90);

    for(int i = 0; i < (int)branches.size(); i++)
    {
        if(branches[i].cashBalance < branches[i].targetDeposits * 0.10)
        {
            cout << left << setw(8) << branches[i].code << setw(24) << branches[i].name.substr(0, 23)
                 << right << setw(16) << formatMoney(branches[i].cashBalance)
                 << setw(16) << formatMoney(branches[i].targetDeposits * 0.10) << endl;
        }
    }
}

void branchPerformanceReport()
{
    printHeader("BRANCH PERFORMANCE REPORT");

    cout << left
         << setw(8) << "Code"
         << setw(24) << "Branch"
         << right << setw(10) << "Accts"
         << setw(14) << "Deposits"
         << setw(14) << "Loans"
         << setw(12) << "Overdue" << endl;
    printLine('-', 90);

    for(int i = 0; i < (int)branches.size(); i++)
    {
        int accountCount = 0;
        double deposits = 0.0;
        double loansOutstanding = 0.0;
        int overdueLoans = 0;

        for(int j = 0; j < (int)accounts.size(); j++)
        {
            if(accounts[j].branchCode == branches[i].code && accounts[j].status != "Closed")
            {
                accountCount++;
                deposits += accounts[j].balance;
            }
        }

        for(int j = 0; j < (int)loans.size(); j++)
        {
            int accountIndex = findAccountIndex(loans[j].accountNo);
            if(accountIndex != -1 && accounts[accountIndex].branchCode == branches[i].code)
            {
                loansOutstanding += loans[j].outstanding;
                if(loans[j].status == "Defaulted")
                {
                    overdueLoans++;
                }
            }
        }

        cout << left
             << setw(8) << branches[i].code
             << setw(24) << branches[i].name.substr(0, 23)
             << right << setw(10) << accountCount
             << setw(14) << formatMoney(deposits)
             << setw(14) << formatMoney(loansOutstanding)
             << setw(12) << overdueLoans << endl;
    }
}

bool endOfDayAlreadyRunToday()
{
    string today = currentDate();

    for(int i = 0; i < (int)auditLogs.size(); i++)
    {
        if(auditLogs[i].date == today && auditLogs[i].action == "End Of Day Processing")
        {
            return true;
        }
    }

    return false;
}

void endOfDayProcessing()
{
    printHeader("END OF DAY PROCESSING");

    if(endOfDayAlreadyRunToday())
    {
        cout << "End-of-day processing has already run today." << endl;
        if(!askYesNo("Run again anyway?"))
        {
            return;
        }
    }

    if(!managerAuthorization("End-of-day batch posting"))
    {
        return;
    }

    int interestCount = 0;
    int feeCount = 0;
    double interestTotal = 0.0;
    double feeTotal = 0.0;

    for(int i = 0; i < (int)accounts.size(); i++)
    {
        Account& a = accounts[i];

        if(a.status != "Active")
        {
            continue;
        }

        if(a.accountType == "Savings" && a.balance > 0.0)
        {
            double interest = a.balance * DAILY_SAVINGS_INTEREST_RATE;

            if(interest >= 0.01)
            {
                a.balance += interest;
                a.lastUpdated = currentDateTime();
                addTransaction(a.accountNo, "Daily Interest", interest, "", "End-of-day savings interest", a.balance);
                interestTotal += interest;
                interestCount++;
            }
        }
        else if((a.accountType == "Current" || a.accountType == "Business") && a.balance >= DAILY_CURRENT_ACCOUNT_FEE)
        {
            a.balance -= DAILY_CURRENT_ACCOUNT_FEE;
            a.lastUpdated = currentDateTime();
            addTransaction(a.accountNo, "Maintenance Fee", DAILY_CURRENT_ACCOUNT_FEE, "", "Daily current/business account fee", a.balance);
            feeTotal += DAILY_CURRENT_ACCOUNT_FEE;
            feeCount++;
        }
    }

    addAudit("End Of Day Processing",
             "Interest posted " + intToString(interestCount) + " accounts Rs. " + formatMoney(interestTotal) +
             ", fees charged " + intToString(feeCount) + " accounts Rs. " + formatMoney(feeTotal));
    saveAll();

    cout << "End-of-day completed." << endl;
    cout << "Interest postings : " << interestCount << " | Rs. " << formatMoney(interestTotal) << endl;
    cout << "Fee postings      : " << feeCount << " | Rs. " << formatMoney(feeTotal) << endl;
}

void auditReport()
{
    printHeader("AUDIT LOGS");

    if(auditLogs.empty())
    {
        cout << "No audit logs available." << endl;
        return;
    }

    cout << left
         << setw(10) << "Log ID"
         << setw(12) << "Date"
         << setw(10) << "Time"
         << setw(14) << "User"
         << setw(24) << "Action"
         << "Details" << endl;
    printLine('-', 110);

    int start = (int)auditLogs.size() - 100;
    if(start < 0)
    {
        start = 0;
    }

    for(int i = start; i < (int)auditLogs.size(); i++)
    {
        cout << left
             << setw(10) << auditLogs[i].id
             << setw(12) << auditLogs[i].date
             << setw(10) << auditLogs[i].time
             << setw(14) << auditLogs[i].username.substr(0, 13)
             << setw(24) << auditLogs[i].action.substr(0, 23)
             << auditLogs[i].details << endl;
    }
}

void exportDataToFile()
{
    printHeader("EXPORT REPORT");
    ensureFolders();
    string fileName = exportPath("bank_report_" + timestampForFile() + ".txt");
    ofstream file(fileName.c_str());

    if(!file)
    {
        cout << "Unable to create export file." << endl;
        return;
    }

    file << "NEXUS BANKING CORE REPORT" << endl;
    file << "Generated: " << currentDateTime() << endl;
    file << string(80, '=') << endl << endl;

    file << "SUMMARY" << endl;
    file << "Total Accounts: " << accounts.size() << endl;
    file << "Active Accounts: " << countAccountsByStatus("Active") << endl;
    file << "Blocked Accounts: " << countAccountsByStatus("Blocked") << endl;
    file << "Closed Accounts: " << countAccountsByStatus("Closed") << endl;
    file << "Total Deposits: Rs. " << formatMoney(totalAccountBalances()) << endl;
    file << "Active Loan Outstanding: Rs. " << formatMoney(totalLoanOutstanding()) << endl;
    file << "Active Fixed Deposits: Rs. " << formatMoney(totalFixedDepositsActive()) << endl;
    file << "Pending KYC Accounts: ";
    int pendingKyc = 0;
    int highRisk = 0;
    for(int i = 0; i < (int)accounts.size(); i++)
    {
        if(accounts[i].kycStatus != "Verified" && accounts[i].status != "Closed") pendingKyc++;
        if(accounts[i].riskRating == "High" && accounts[i].status != "Closed") highRisk++;
    }
    file << pendingKyc << endl;
    file << "High Risk Accounts: " << highRisk << endl;
    file << endl;

    file << "ACCOUNTS" << endl;
    file << string(80, '-') << endl;
    for(int i = 0; i < (int)accounts.size(); i++)
    {
        file << accounts[i].accountNo << " | "
             << accounts[i].customerId << " | "
             << accounts[i].name << " | "
             << accounts[i].accountType << " | "
             << accounts[i].branchCode << " | "
             << "KYC " << accounts[i].kycStatus << " | "
             << "Risk " << accounts[i].riskRating << " | "
             << accounts[i].status << " | Rs. "
             << formatMoney(accounts[i].balance) << endl;
    }

    file << endl << "LOANS" << endl;
    file << string(80, '-') << endl;
    for(int i = 0; i < (int)loans.size(); i++)
    {
        file << loans[i].id << " | "
             << loans[i].accountNo << " | "
             << loans[i].customerName << " | "
             << loans[i].type << " | "
             << loans[i].status << " | Outstanding Rs. "
             << formatMoney(loans[i].outstanding) << endl;
    }

    file << endl << "FIXED DEPOSITS" << endl;
    file << string(80, '-') << endl;
    for(int i = 0; i < (int)fixedDeposits.size(); i++)
    {
        file << fixedDeposits[i].id << " | "
             << fixedDeposits[i].accountNo << " | "
             << fixedDeposits[i].customerName << " | "
             << fixedDeposits[i].status << " | Rs. "
             << formatMoney(fixedDeposits[i].principal) << endl;
    }

    file << endl << "EMPLOYEES" << endl;
    file << string(80, '-') << endl;
    for(int i = 0; i < (int)employees.size(); i++)
    {
        file << employees[i].id << " | "
             << employees[i].name << " | "
             << employees[i].department << " | "
             << employees[i].designation << " | "
             << employees[i].status << endl;
    }

    file.close();
    addAudit("Report Exported", fileName);
    saveAll();

    cout << "Report exported successfully: " << fileName << endl;
}

void addUser()
{
    printHeader("ADD USER");
    string username = readLine("Username: ", false);

    if(findUserIndex(username) != -1)
    {
        cout << "Username already exists." << endl;
        return;
    }

    string password = readLine("Password: ", false);

    if(!isPasswordStrong(password))
    {
        cout << "Password must be at least 8 characters and include one uppercase letter and one digit." << endl;
        return;
    }

    User u;
    u.username = username;
    u.department = readInt("Department (1 Head Office, 2 Branch, 3 HR, 4 Finance, 5 Loans, 6 IT): ", 1, 6);
    u.role = readInt("Role number for selected department: ", 1, 5);
    u.designation = roleName(u.department, u.role);
    u.fullName = readLine("Full name: ", false);
    u.employeeId = readLine("Employee ID: ", false);
    u.dob = readDate();
    u.cnic = readCNIC();
    u.branchCode = readLine("Branch code: ", false);
    u.phone = readMobile();
    u.email = readEmail();
    u.passwordSalt = generateRandomSalt(16);
    u.passwordHash = makeUserPasswordHash(u, password);
    u.passwordHistory = u.passwordHash;
    u.employeePinHash = "";
    u.status = "Active";
    u.lastLogin = "";

    users.push_back(u);
    addAudit("User Added", u.username);
    saveAll();

    cout << "User added successfully." << endl;
}

void listUsers()
{
    printHeader("USER LIST");
    cout << left
         << setw(16) << "Username"
         << setw(26) << "Name"
         << setw(24) << "Department"
         << setw(24) << "Role"
         << setw(12) << "Status" << endl;
    printLine('-', 102);

    for(int i = 0; i < (int)users.size(); i++)
    {
        cout << left
             << setw(16) << users[i].username
             << setw(26) << users[i].fullName.substr(0, 25)
             << setw(24) << departmentName(users[i].department).substr(0, 23)
             << setw(24) << roleName(users[i].department, users[i].role).substr(0, 23)
             << setw(12) << users[i].status << endl;
    }
}

void resetUserPassword()
{
    printHeader("RESET USER PASSWORD");
    string username = readLine("Username: ", false);
    int index = findUserIndex(username);

    if(index == -1)
    {
        cout << "User not found." << endl;
        return;
    }

    string password = readLine("New password: ", false);

    if(!isPasswordStrong(password))
    {
        cout << "Password must be at least 8 characters and include one uppercase letter and one digit." << endl;
        return;
    }

    string newHash = makeUserPasswordHash(users[index], password);

    if(passwordInHistory(users[index], newHash))
    {
        cout << "Password recently used. Please choose a different password." << endl;
        return;
    }

    users[index].passwordHash = newHash;
    users[index].passwordHistory = appendPasswordHistory(users[index], newHash);
    users[index].failedAttempts = 0;
    users[index].locked = 0;
    addAudit("Password Reset", username);
    saveAll();

    cout << "Password reset successfully." << endl;
}

void changePassword(const string& username)
{
    printHeader("CHANGE PASSWORD");
    int index = findUserIndex(username);

    if(index == -1)
    {
        cout << "User not found." << endl;
        return;
    }

    string current = readLine("Current password: ", false);

    if(!passwordMatchesUser(users[index], current))
    {
        cout << "Current password is incorrect." << endl;
        return;
    }

    string password = readLine("New password: ", false);

    if(!isPasswordStrong(password))
    {
        cout << "Password must be at least 8 characters and include one uppercase letter and one digit." << endl;
        return;
    }

    string newHash = makeUserPasswordHash(users[index], password);

    if(passwordInHistory(users[index], newHash))
    {
        cout << "Password recently used. Please choose a different password." << endl;
        return;
    }

    users[index].passwordHash = newHash;
    users[index].passwordHistory = appendPasswordHistory(users[index], newHash);
    addAudit("Own Password Changed", username);
    saveAll();

    cout << "Password changed successfully." << endl;
}

void activateDeactivateUser()
{
    printHeader("ACTIVATE / DEACTIVATE USER");
    string username = readLine("Username: ", false);
    int index = findUserIndex(username);

    if(index == -1)
    {
        cout << "User not found." << endl;
        return;
    }

    if(equalsIgnoreCase(username, currentUsername))
    {
        cout << "You cannot deactivate your own logged-in account." << endl;
        return;
    }

    if(users[index].status == "Active")
    {
        users[index].status = "Inactive";
    }
    else
    {
        users[index].status = "Active";
    }

    addAudit("User Status Changed", username + " -> " + users[index].status);
    saveAll();

    cout << "User status changed to " << users[index].status << "." << endl;
}

void userManagementMenu()
{
    while(true)
    {
        vector<string> items;
        items.push_back("1. Add User");
        items.push_back("2. List Users");
        items.push_back("3. Reset User Password");
        items.push_back("4. Activate / Deactivate User");
        items.push_back("0. Back");

        int selected = interactiveMenuSelection("USER MANAGEMENT", items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1) addUser();
        else if(choice == 2) listUsers();
        else if(choice == 3) resetUserPassword();
        else if(choice == 4) activateDeactivateUser();

        pauseScreen();
    }
}

void copyFileSimple(const string& source, const string& destination)
{
    ifstream in(source.c_str(), ios::binary);
    ofstream out(destination.c_str(), ios::binary);
    char ch;

    while(in.get(ch))
    {
        out.put(ch);
    }
}

void databaseBackup()
{
    printHeader("DATABASE BACKUP");
    ensureFolders();
    string stamp = timestampForFile();

    copyFileSimple(dataPath("users.txt"), backupPath("users_" + stamp + ".txt"));
    copyFileSimple(dataPath("accounts.txt"), backupPath("accounts_" + stamp + ".txt"));
    copyFileSimple(dataPath("transactions.txt"), backupPath("transactions_" + stamp + ".txt"));
    copyFileSimple(dataPath("approvals.txt"), backupPath("approvals_" + stamp + ".txt"));
    copyFileSimple(dataPath("loans.txt"), backupPath("loans_" + stamp + ".txt"));
    copyFileSimple(dataPath("fixed_deposits.txt"), backupPath("fixed_deposits_" + stamp + ".txt"));
    copyFileSimple(dataPath("employees.txt"), backupPath("employees_" + stamp + ".txt"));
    copyFileSimple(dataPath("audit_logs.txt"), backupPath("audit_logs_" + stamp + ".txt"));

    addAudit("Database Backup", stamp);
    saveAll();

    cout << "Backup completed in backups folder." << endl;
}

void branchCashManagement(const User& user)
{
    printHeader("BRANCH CASH MANAGEMENT");

    Branch selectedBranch;
    int branchIndex = -1;

    if(user.department == 2 && user.role <= 2 && !user.branchCode.empty())
    {
        branchIndex = findBranchIndexByCode(user.branchCode);
        if(branchIndex != -1)
        {
            selectedBranch = branches[branchIndex];
        }
    }

    if(branchIndex == -1)
    {
        selectedBranch = chooseBranch();
        branchIndex = findBranchIndexByCode(selectedBranch.code);
    }

    if(branchIndex == -1)
    {
        cout << "Branch not found." << endl;
        return;
    }

    Branch& branch = branches[branchIndex];

    while(true)
    {
        printHeader("BRANCH CASH MANAGEMENT");
        cout << "Branch        : " << branch.code << " - " << branch.name << endl;
        cout << "Current Cash  : Rs. " << formatMoney(branch.cashBalance) << endl;
        cout << "Status        : " << (branch.isActive ? "Active" : "Inactive") << endl;
        printLine('-', 70);

        vector<string> items;
        items.push_back("1. Add Cash");
        items.push_back("2. Set Cash Balance");
        items.push_back("0. Back");

        int selected = interactiveMenuSelection("BRANCH CASH MANAGEMENT | " + branch.code, items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;

        double amount = readDouble((choice == 1 ? "Amount to add: " : "New cash balance: "), 0.0, MAX_AMOUNT);

        if(choice == 1)
        {
            branch.cashBalance += amount;
            addAudit("Branch Cash Top-Up", branch.code + " Rs. " + formatMoney(amount));
        }
        else if(choice == 2)
        {
            branch.cashBalance = amount;
            addAudit("Branch Cash Set", branch.code + " Rs. " + formatMoney(amount));
        }

        saveAll();
        cout << "Branch cash updated successfully." << endl;
        cout << "New balance: Rs. " << formatMoney(branch.cashBalance) << endl;
        pauseScreen();
    }
}

void cashReconciliationMenu(const User& user)
{
    printHeader("CASH RECONCILIATION");

    Branch selectedBranch;
    int branchIndex = -1;

    if(user.department == 2 && !user.branchCode.empty())
    {
        branchIndex = findBranchIndexByCode(user.branchCode);
        if(branchIndex != -1)
        {
            selectedBranch = branches[branchIndex];
        }
    }

    if(branchIndex == -1)
    {
        selectedBranch = chooseBranch();
        branchIndex = findBranchIndexByCode(selectedBranch.code);
    }

    if(branchIndex == -1)
    {
        cout << "Branch not found." << endl;
        return;
    }

    Branch& branch = branches[branchIndex];
    printHeader("CASH RECONCILIATION");
    cout << "Branch        : " << branch.code << " - " << branch.name << endl;
    cout << "System Cash   : Rs. " << formatMoney(branch.cashBalance) << endl;
    printLine('-', 70);

    double physicalCash = readDouble("Physical cash counted: ", 0.0, MAX_AMOUNT);
    double previousCash = branch.cashBalance;
    double variance = physicalCash - previousCash;

    cout << "Variance      : Rs. " << formatMoney(variance) << endl;
    if(fabs(variance) > 0.0)
    {
        cout << "Variance requires follow-up investigation." << endl;
    }
    else
    {
        cout << "Cash balance reconciles perfectly." << endl;
    }

    if(askYesNo("Update system branch cash to the counted amount?"))
    {
        branch.cashBalance = physicalCash;
        saveAll();
        cout << "Branch cash updated to the reconciled count." << endl;
    }

    addAudit("Cash Reconciliation", branch.code + " counted=" + formatMoney(physicalCash) + " system=" + formatMoney(previousCash));
    saveAll();
    pauseScreen();
}

void viewBranchCashLedger(const User& user)
{
    printHeader("BRANCH CASH LEDGER");

    Branch selectedBranch;
    int branchIndex = -1;

    if(user.department == 2 && !user.branchCode.empty())
    {
        branchIndex = findBranchIndexByCode(user.branchCode);
        if(branchIndex != -1)
        {
            selectedBranch = branches[branchIndex];
        }
    }

    if(branchIndex == -1)
    {
        selectedBranch = chooseBranch();
        branchIndex = findBranchIndexByCode(selectedBranch.code);
    }

    if(branchIndex == -1)
    {
        cout << "Branch not found." << endl;
        return;
    }

    Branch& branch = branches[branchIndex];
    cout << "Branch        : " << branch.code << " - " << branch.name << endl;
    cout << "Current Cash  : Rs. " << formatMoney(branch.cashBalance) << endl;
    printLine('-', 110);
    cout << left << setw(12) << "Date" << setw(10) << "Time" << setw(14) << "User" << setw(18) << "Action" << "Details" << endl;
    printLine('-', 110);

    int shown = 0;
    for(int i = (int)auditLogs.size() - 1; i >= 0; i--)
    {
        AuditLog& log = auditLogs[i];
        string details = log.details;
        if((containsIgnoreCase(log.action, "Branch Cash") || containsIgnoreCase(log.action, "Cash Reconciliation")) &&
           containsIgnoreCase(details, branch.code))
        {
            cout << left << setw(12) << log.date << setw(10) << log.time << setw(14) << log.username.substr(0, 13) << setw(18) << log.action.substr(0, 17) << details << endl;
            shown++;
        }
    }

    if(shown == 0)
    {
        cout << "No branch cash activity found." << endl;
    }

    pauseScreen();
}

void chequeClearanceMenu()
{
    while(true)
    {
        printHeader("CHEQUE CLEARANCE MANAGEMENT");
        vector<string> items;
        items.push_back("1. Register Cheque");
        items.push_back("2. View Pending Cheques");
        items.push_back("3. Mark Cheque Cleared");
        items.push_back("4. Mark Cheque Bounced");
        items.push_back("0. Back");

        int selected = interactiveMenuSelection("CHEQUE CLEARANCE", items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1)
        {
            ChequeClearance c;
            c.id = "CHQ" + timestampForFile();
            c.accountNo = readLine("Account number: ", false);
            c.chequeNo = readLine("Cheque number: ", false);
            c.amount = readDouble("Cheque amount: ", 1.0, MAX_AMOUNT);
            c.bankName = readLine("Bank name: ", false);
            c.issueDate = currentDate();
            c.presentedDate = currentDate();
            c.notes = readLine("Notes (optional): ", true);
            chequeClearances.push_back(c);
            addAudit("Cheque Registered", c.accountNo + " " + c.chequeNo + " Rs. " + formatMoney(c.amount));
            saveAll();
            cout << "Cheque registered successfully." << endl;
        }
        else if(choice == 2)
        {
            cout << left << setw(10) << "ID" << setw(12) << "Account" << setw(12) << "Cheque" << setw(12) << "Amount" << setw(10) << "Status" << "Notes" << endl;
            printLine('-', 90);
            for(int i = 0; i < (int)chequeClearances.size(); i++)
            {
                ChequeClearance& c = chequeClearances[i];
                if(c.status == "Pending")
                {
                    cout << left << setw(10) << c.id << setw(12) << c.accountNo << setw(12) << c.chequeNo << setw(12) << formatMoney(c.amount) << setw(10) << c.status << c.notes << endl;
                }
            }
        }
        else if(choice == 3)
        {
            string chequeId = readLine("Cheque ID: ", false);
            for(int i = 0; i < (int)chequeClearances.size(); i++)
            {
                if(equalsIgnoreCase(chequeClearances[i].id, chequeId))
                {
                    chequeClearances[i].status = "Cleared";
                    chequeClearances[i].presentedDate = currentDate();
                    addAudit("Cheque Cleared", chequeClearances[i].accountNo + " " + chequeClearances[i].chequeNo);
                    saveAll();
                    cout << "Cheque marked as cleared." << endl;
                    break;
                }
            }
        }
        else if(choice == 4)
        {
            string chequeId = readLine("Cheque ID: ", false);
            for(int i = 0; i < (int)chequeClearances.size(); i++)
            {
                if(equalsIgnoreCase(chequeClearances[i].id, chequeId))
                {
                    chequeClearances[i].status = "Bounced";
                    chequeClearances[i].presentedDate = currentDate();
                    addAudit("Cheque Bounced", chequeClearances[i].accountNo + " " + chequeClearances[i].chequeNo);
                    saveAll();
                    cout << "Cheque marked as bounced." << endl;
                    break;
                }
            }
        }

        pauseScreen();
    }
}

void branchCashTransferMenu(const User& user)
{
    printHeader("BRANCH CASH TRANSFER");

    Branch sourceBranch;
    Branch targetBranch;
    int sourceIndex = -1;
    int targetIndex = -1;

    if(user.department == 2 && !user.branchCode.empty())
    {
        sourceIndex = findBranchIndexByCode(user.branchCode);
        if(sourceIndex != -1)
        {
            sourceBranch = branches[sourceIndex];
        }
    }

    if(sourceIndex == -1)
    {
        sourceBranch = chooseBranch();
        sourceIndex = findBranchIndexByCode(sourceBranch.code);
    }

    if(sourceIndex == -1)
    {
        cout << "Source branch not found." << endl;
        return;
    }

    cout << "Source branch: " << sourceBranch.code << " - " << sourceBranch.name << endl;
    targetBranch = chooseBranch();
    targetIndex = findBranchIndexByCode(targetBranch.code);

    if(targetIndex == -1)
    {
        cout << "Target branch not found." << endl;
        return;
    }

    if(equalsIgnoreCase(sourceBranch.code, targetBranch.code))
    {
        cout << "Source and target branch cannot be the same." << endl;
        pauseScreen();
        return;
    }

    double amount = readDouble("Transfer amount: ", 0.0, MAX_AMOUNT);
    if(amount <= 0.0)
    {
        cout << "Transfer amount must be positive." << endl;
        pauseScreen();
        return;
    }

    if(branches[sourceIndex].cashBalance < amount)
    {
        cout << "Source branch cash is insufficient for this transfer." << endl;
        pauseScreen();
        return;
    }

    branches[sourceIndex].cashBalance -= amount;
    branches[targetIndex].cashBalance += amount;
    addAudit("Branch Cash Transfer", sourceBranch.code + "->" + targetBranch.code + " Rs. " + formatMoney(amount));
    saveAll();

    cout << "Cash transfer completed." << endl;
    cout << "Source balance: Rs. " << formatMoney(branches[sourceIndex].cashBalance) << endl;
    cout << "Target balance: Rs. " << formatMoney(branches[targetIndex].cashBalance) << endl;
    pauseScreen();
}

void complianceWatchlistMenu()
{
    printHeader("COMPLIANCE WATCHLIST");

    vector<int> candidates;
    for(int i = 0; i < (int)accounts.size(); i++)
    {
        Account& a = accounts[i];
        if(a.status == "Closed")
        {
            continue;
        }

        if(a.kycStatus != "Verified" || a.riskRating == "High" || a.pepStatus == "Yes" || a.status == "Frozen" || a.status == "Blocked" || a.status == "Dormant")
        {
            candidates.push_back(i);
        }
    }

    if(candidates.empty())
    {
        cout << "No accounts currently require manual compliance review." << endl;
        pauseScreen();
        return;
    }

    cout << left << setw(12) << "Account" << setw(22) << "Customer" << setw(10) << "KYC" << setw(8) << "Risk" << setw(8) << "PEP" << setw(12) << "Status" << "Reason" << endl;
    printLine('-', 100);

    for(int i = 0; i < (int)candidates.size(); i++)
    {
        Account& a = accounts[candidates[i]];
        string reason = (a.riskRating == "High") ? "High risk" : (a.kycStatus != "Verified") ? "KYC pending" : (a.pepStatus == "Yes") ? "PEP" : a.status;
        cout << left << setw(12) << a.accountNo << setw(22) << a.name.substr(0, 21) << setw(10) << a.kycStatus << setw(8) << a.riskRating << setw(8) << a.pepStatus << setw(12) << a.status << reason << endl;
    }

    string accountNo = readLine("Review account number (blank to exit): ", true);
    if(accountNo.empty())
    {
        return;
    }

    int index = findAccountIndex(accountNo);
    if(index == -1)
    {
        cout << "Account not found." << endl;
        pauseScreen();
        return;
    }

    Account& a = accounts[index];
    printAccountDetails(a);

    vector<string> items;
    items.push_back("1. Mark Reviewed");
    items.push_back("2. Escalate to High Risk");
    items.push_back("3. Freeze Account");
    items.push_back("0. Cancel");

    int selected = interactiveMenuSelection("COMPLIANCE REVIEW", items);
    int choice = (selected == -1 ? 0 : selected + 1);

    if(choice == 0)
    {
        return;
    }

    if(choice == 1)
    {
        a.lastKycReview = currentDate();
        a.accountOfficer = currentUsername.empty() ? "system" : currentUsername;
        addAudit("Compliance Review", a.accountNo + " reviewed");
        saveAll();
        cout << "Account marked as reviewed." << endl;
    }
    else if(choice == 2)
    {
        if(!managerAuthorization("Compliance escalation for " + a.accountNo))
        {
            return;
        }

        a.riskRating = "High";
        a.lastKycReview = currentDate();
        a.accountOfficer = currentUsername.empty() ? "system" : currentUsername;
        addAudit("Compliance Escalation", a.accountNo + " escalated to high risk");
        saveAll();
        cout << "Account escalated to high risk." << endl;
    }
    else if(choice == 3)
    {
        if(!managerAuthorization("Compliance freeze for " + a.accountNo))
        {
            return;
        }

        a.status = "Frozen";
        a.freezeReason = readLine("Freeze reason: ", false);
        if(a.freezeReason.empty())
        {
            a.freezeReason = "Compliance Review";
        }
        a.lastKycReview = currentDate();
        a.lastUpdated = currentDateTime();
        addAudit("Compliance Freeze", a.accountNo + " frozen");
        saveAll();
        cout << "Account frozen for compliance review." << endl;
    }

    pauseScreen();
}

void headOfficeMenu(const User& user)
{
    while(true)
    {
        // Check for live sync updates from admin panel
        checkAndSyncChanges();
        
        vector<string> items;
        items.push_back("1. Branch-wise Report");
        items.push_back("2. Financial Statement");
        items.push_back("3. Display All Accounts");
        items.push_back("4. Loan Portfolio");
        items.push_back("5. HR Payroll Report");
        items.push_back("6. Audit Report");
        items.push_back("7. Compliance & Risk Report");
        items.push_back("8. Maker-Checker Approvals");
        items.push_back("9. End-of-Day Processing");
        items.push_back("10. Export Reports");
        items.push_back("11. Branch Cash Management");
        items.push_back("12. Cash Reconciliation");
        items.push_back("13. Branch Cash Ledger");
        items.push_back("14. Cheque Clearance");
        items.push_back("15. Compliance Watchlist");
        items.push_back("16. Operational Exception Report");
        items.push_back("17. Branch Performance Report");
        items.push_back("18. Branch Cash Transfer");
        items.push_back("19. User Management");
        items.push_back("20. Change Password");
        items.push_back("21. System Dashboard");
        items.push_back("0. Logout");

        int selected = interactiveMenuSelection("HEAD OFFICE SYSTEM | " + user.fullName, items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1) branchWiseReport();
        else if(choice == 2) financialStatement();
        else if(choice == 3) displayAllAccounts();
        else if(choice == 4) viewLoans();
        else if(choice == 5) payrollReport();
        else if(choice == 6) auditReport();
        else if(choice == 7) complianceReport();
        else if(choice == 8) approvalQueueMenu();
        else if(choice == 9) endOfDayProcessing();
        else if(choice == 10) exportDataToFile();
        else if(choice == 11) branchCashManagement(user);
        else if(choice == 12) cashReconciliationMenu(user);
        else if(choice == 13) viewBranchCashLedger(user);
        else if(choice == 14) chequeClearanceMenu();
        else if(choice == 15) complianceWatchlistMenu();
        else if(choice == 16) operationalExceptionReport();
        else if(choice == 17) branchPerformanceReport();
        else if(choice == 18) branchCashTransferMenu(user);
        else if(choice == 19) userManagementMenu();
        else if(choice == 20) changePassword(user.username);
        else if(choice == 21) showDashboard();

        pauseScreen();
    }
}

void branchManagementMenu(const User& user)
{
    while(true)
    {
        // Check for live sync updates from admin panel
        checkAndSyncChanges();
        
        printHeader("BRANCH MANAGEMENT SYSTEM");
        cout << "Logged in: " << user.fullName << " | " << roleName(user.department, user.role) << endl;
        printLine('-', 80);

        if(user.role <= 2)
        {
            vector<string> items;
            items.push_back("1.  Create Account");
            items.push_back("2.  Update Account");
            items.push_back("3.  Deposit Money");
            items.push_back("4.  Withdraw Money");
            items.push_back("5.  Transfer Money");
            items.push_back("6.  Check Balance");
            items.push_back("7.  Search Account");
            items.push_back("8.  Display All Accounts");
            items.push_back("9.  Mini Statement");
            items.push_back("10. Request Cheque Book");
            items.push_back("11. Sort Accounts");
            items.push_back("12. Block / Unblock Account");
            items.push_back("13. Close Account");
            items.push_back("14. Fixed Deposits");
            items.push_back("15. Loan Management");
            items.push_back("16. ATM Card Management");
            items.push_back("17. Branch Reports");
            items.push_back("18. Export Data");
            items.push_back("19. Account Statement Export");
            items.push_back("20. Maker-Checker Approvals");
            items.push_back("21. Branch Cash Management");
            items.push_back("22. Cash Reconciliation");
            items.push_back("23. Branch Cash Ledger");
            items.push_back("24. Cheque Clearance");
            items.push_back("25. Branch Cash Transfer");
            items.push_back("26. Change Password");
            items.push_back("27. System Dashboard");
            items.push_back("0.  Logout");

            int selected = interactiveMenuSelection("BRANCH MANAGEMENT SYSTEM | " + user.fullName, items);
            int choice = (selected == -1 ? 0 : selected + 1);

            if(choice == 0) return;
            if(choice == 1) createAccount();
            else if(choice == 2) updateAccount();
            else if(choice == 3) depositMoney();
            else if(choice == 4) withdrawMoney();
            else if(choice == 5) transferMoney();
            else if(choice == 6) checkBalance();
            else if(choice == 7) searchAccount();
            else if(choice == 8) displayAllAccounts();
            else if(choice == 9) miniStatement();
            else if(choice == 10) requestChequeBook();
            else if(choice == 11) sortAccountsMenu();
            else if(choice == 12) blockUnblockAccount();
            else if(choice == 13) closeAccount();
            else if(choice == 14) fixedDepositMenu();
            else if(choice == 15) loanMenu();
            else if(choice == 16) atmCardManagement();
            else if(choice == 17) branchWiseReport();
            else if(choice == 18) exportDataToFile();
            else if(choice == 19) accountStatementExport();
            else if(choice == 20) approvalQueueMenu();
            else if(choice == 21) branchCashManagement(user);
            else if(choice == 22) cashReconciliationMenu(user);
            else if(choice == 23) viewBranchCashLedger(user);
            else if(choice == 24) chequeClearanceMenu();
            else if(choice == 25) branchCashTransferMenu(user);
            else if(choice == 26) changePassword(user.username);
            else if(choice == 27) showDashboard();
        }
        else if(user.role == 3)
        {
            vector<string> items;
            items.push_back("1. Create Account");
            items.push_back("2. Update Account");
            items.push_back("3. Deposit Money");
            items.push_back("4. Withdraw Money");
            items.push_back("5. Transfer Money");
            items.push_back("6. Check Balance");
            items.push_back("7. Search Account");
            items.push_back("8. Mini Statement");
            items.push_back("9. Request Cheque Book");
            items.push_back("10. Fixed Deposits");
            items.push_back("11. Apply Loan");
            items.push_back("12. ATM Card Management");
            items.push_back("13. Account Statement Export");
            items.push_back("14. Change Password");
            items.push_back("15. System Dashboard");
            items.push_back("0. Logout");

            int selected = interactiveMenuSelection("BRANCH MANAGEMENT SYSTEM | " + user.fullName, items);
            int choice = (selected == -1 ? 0 : selected + 1);

            if(choice == 0) return;
            if(choice == 1) createAccount();
            else if(choice == 2) updateAccount();
            else if(choice == 3) depositMoney();
            else if(choice == 4) withdrawMoney();
            else if(choice == 5) transferMoney();
            else if(choice == 6) checkBalance();
            else if(choice == 7) searchAccount();
            else if(choice == 8) miniStatement();
            else if(choice == 9) requestChequeBook();
            else if(choice == 10) fixedDepositMenu();
            else if(choice == 11) applyLoan();
            else if(choice == 12) atmCardManagement();
            else if(choice == 13) accountStatementExport();
            else if(choice == 14) changePassword(user.username);
            else if(choice == 15) showDashboard();
        }
        else
        {
            vector<string> items;
            items.push_back("1. Deposit Money");
            items.push_back("2. Withdraw Money");
            items.push_back("3. Transfer Money");
            items.push_back("4. Check Balance");
            items.push_back("5. Search Account");
            items.push_back("6. Mini Statement");
            items.push_back("7. Account Statement Export");
            if(user.role == 5)
            {
                items.push_back("8. Senior Cash Officer Approval Queue");
                items.push_back("9. Change Password");
                items.push_back("10. System Dashboard");
            }
            else
            {
                items.push_back("8. Change Password");
                items.push_back("9. System Dashboard");
            }
            items.push_back("0. Logout");

            int selected = interactiveMenuSelection("BRANCH MANAGEMENT SYSTEM | " + user.fullName, items);
            int choice = (selected == -1 ? 0 : selected + 1);

            if(choice == 0) return;
            if(choice == 1) depositMoney();
            else if(choice == 2) withdrawMoney();
            else if(choice == 3) transferMoney();
            else if(choice == 4) checkBalance();
            else if(choice == 5) searchAccount();
            else if(choice == 6) miniStatement();
            else if(choice == 7) accountStatementExport();
            else if(choice == 8 && user.role == 5) approvalQueueMenu();
            else if(choice == 8) changePassword(user.username);
            else if(choice == 9 && user.role == 5) changePassword(user.username);
            else if(choice == 9) showDashboard();
            else if(choice == 10 && user.role == 5) showDashboard();
        }

        pauseScreen();
    }
}

void hrMenu(const User& user)
{
    while(true)
    {
        // Check for live sync updates from admin panel
        checkAndSyncChanges();
        
        vector<string> items;
        items.push_back("1. Add Employee");
        items.push_back("2. View Employees");
        items.push_back("3. Search Employee");
        items.push_back("4. Update Employee");
        items.push_back("5. Terminate Employee");
        items.push_back("6. Payroll Report");
        items.push_back("7. Change Password");
        items.push_back("8. System Dashboard");
        items.push_back("0. Logout");

        int selected = interactiveMenuSelection("HUMAN RESOURCES SYSTEM | " + user.fullName, items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1) addEmployee();
        else if(choice == 2) viewEmployees();
        else if(choice == 3) searchEmployee();
        else if(choice == 4) updateEmployee();
        else if(choice == 5) terminateEmployee();
        else if(choice == 6) payrollReport();
        else if(choice == 7) changePassword(user.username);
        else if(choice == 8) showDashboard();

        pauseScreen();
    }
}

void accountsFinanceMenu(const User& user)
{
    while(true)
    {
        // Check for live sync updates from admin panel
        checkAndSyncChanges();
        
        vector<string> items;
        items.push_back("1. Branch-wise Report");
        items.push_back("2. Financial Statement");
        items.push_back("3. Profit & Loss Statement");
        items.push_back("4. Tax Report");
        items.push_back("5. Audit Report");
        items.push_back("6. Compliance & Risk Report");
        items.push_back("7. End-of-Day Processing");
        items.push_back("8. Display All Accounts");
        items.push_back("9. Export Reports");
        items.push_back("10. Change Password");
        items.push_back("11. System Dashboard");
        items.push_back("0. Logout");

        int selected = interactiveMenuSelection("ACCOUNTS & FINANCE SYSTEM | " + user.fullName, items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1) branchWiseReport();
        else if(choice == 2) financialStatement();
        else if(choice == 3) profitLossStatement();
        else if(choice == 4) taxReport();
        else if(choice == 5) auditReport();
        else if(choice == 6) complianceReport();
        else if(choice == 7) endOfDayProcessing();
        else if(choice == 8) displayAllAccounts();
        else if(choice == 9) exportDataToFile();
        else if(choice == 10) changePassword(user.username);
        else if(choice == 11) showDashboard();

        pauseScreen();
    }
}

void loansCreditsMenu(const User& user)
{
    while(true)
    {
        // Check for live sync updates from admin panel
        checkAndSyncChanges();
        
        vector<string> items;
        items.push_back("1. Loan Calculator");
        items.push_back("2. Apply for Loan");
        items.push_back("3. Approve / Reject Loan");
        items.push_back("4. Disburse Approved Loan");
        items.push_back("5. View Loans");
        items.push_back("6. Repay Loan");
        items.push_back("7. Mark Loan Defaulted");
        items.push_back("8. Export Loan Report");
        items.push_back("9. Change Password");
        items.push_back("10. System Dashboard");
        items.push_back("0. Logout");

        int selected = interactiveMenuSelection("LOANS & CREDITS SYSTEM | " + user.fullName, items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1) loanCalculator();
        else if(choice == 2) applyLoan();
        else if(choice == 3)
        {
            if(user.role == 1 || user.role == 2)
            {
                approveRejectLoan();
            }
            else
            {
                cout << "Access denied. Only Chief Loan Officer/Credit Analyst can approve." << endl;
            }
        }
        else if(choice == 4) disburseApprovedLoan();
        else if(choice == 5) viewLoans();
        else if(choice == 6) repayLoan();
        else if(choice == 7) markLoanDefaulted();
        else if(choice == 8) exportDataToFile();
        else if(choice == 9) changePassword(user.username);
        else if(choice == 10) showDashboard();

        pauseScreen();
    }
}

void itDigitalMenu(const User& user)
{
    while(true)
    {
        // Check for live sync updates from admin panel
        checkAndSyncChanges();
        
        vector<string> items;
        items.push_back("1. System Logs / Audit Report");
        items.push_back("2. Database Backup");
        items.push_back("3. ATM Card Management");
        items.push_back("4. User Management");
        items.push_back("5. Transaction Monitoring");
        items.push_back("6. Security Summary");
        items.push_back("7. Compliance & Risk Report");
        items.push_back("8. Maker-Checker Approvals");
        items.push_back("9. End-of-Day Processing");
        items.push_back("10. Export Report");
        items.push_back("11. Change Password");
        items.push_back("12. System Dashboard");
        items.push_back("0. Logout");

        int selected = interactiveMenuSelection("IT & DIGITAL BANKING SYSTEM | " + user.fullName, items);
        int choice = (selected == -1 ? 0 : selected + 1);

        if(choice == 0) return;
        if(choice == 1) auditReport();
        else if(choice == 2) databaseBackup();
        else if(choice == 3) atmCardManagement();
        else if(choice == 4) userManagementMenu();
        else if(choice == 5)
        {
            printHeader("TRANSACTION MONITORING");
            int highValue = 0;
            double highValueTotal = 0.0;

            for(int i = 0; i < (int)transactions.size(); i++)
            {
                if(transactions[i].amount >= HIGH_VALUE_TRANSACTION_LIMIT)
                {
                    highValue++;
                    highValueTotal += transactions[i].amount;
                }
            }

            cout << "Total transactions: " << transactions.size() << endl;
            cout << "High-value transactions: " << highValue << endl;
            cout << "High-value amount total: Rs. " << formatMoney(highValueTotal) << endl;
            cout << "Daily withdrawal limit : Rs. " << formatMoney(DAILY_CASH_WITHDRAWAL_LIMIT) << endl;
            cout << "Daily transfer limit   : Rs. " << formatMoney(DAILY_TRANSFER_LIMIT) << endl;
        }
        else if(choice == 6)
        {
            printHeader("SECURITY SUMMARY");
            cout << "Users: " << users.size() << endl;
            cout << "Audit logs: " << auditLogs.size() << endl;
            cout << "Password storage: hashed for project demonstration." << endl;
            cout << "Database backup folder: " << BACKUP_DIR << endl;
        }
        else if(choice == 7) complianceReport();
        else if(choice == 8) approvalQueueMenu();
        else if(choice == 9) endOfDayProcessing();
        else if(choice == 10) exportDataToFile();
        else if(choice == 11) changePassword(user.username);
        else if(choice == 12) showDashboard();

        pauseScreen();
    }
}

void logLoginAttempt(const string& username, int department, int success)
{
    appendRawLine(dataPath("login_attempts.txt"),
                  currentDateTime() + "|" + username + "|" + departmentName(department) + "|" +
                  (success ? "SUCCESS" : "FAILURE") + "|" + machineName());
}

int loginWithDepartment()
{
    vector<string> items;
    items.push_back("1. Head Office");
    items.push_back("2. Branch Management");
    items.push_back("3. Human Resources");
    items.push_back("4. Accounts & Finance");
    items.push_back("5. Loans & Credits");
    items.push_back("6. IT & Digital Banking");
    items.push_back("0. Exit");

    int selected = interactiveMenuSelection("PREMIUM SECURE DEPARTMENT LOGIN", items);
    return (selected == -1 ? 0 : selected + 1);
}

void forgotPasswordFlow(int department, const string& identifier)
{
    printHeader("FORGOT PASSWORD RECOVERY");
    int index = findUserIndex(identifier);

    if(index == -1)
    {
        index = findUserIndexByEmployeeId(identifier);
    }

    if(index == -1 || users[index].department != department)
    {
        cout << "User not found in selected department." << endl;
        return;
    }

    string dob = readLine("Date of birth (DD-MM-YYYY): ", false);
    string email = readLine("Email address: ", false);
    string cnic = readLine("CNIC No: ", false);
    string branchCode = readLine("Branch code: ", false);

    if(users[index].dob == dob &&
       equalsIgnoreCase(users[index].email, email) &&
       users[index].cnic == cnic &&
       users[index].branchCode == branchCode)
    {
        string newPassword = readLine("New password: ", false);

        if(newPassword.length() < 4)
        {
            cout << "Password should be at least 4 characters." << endl;
            return;
        }

        users[index].passwordHash = makeUserPasswordHash(users[index], newPassword);
        users[index].failedAttempts = 0;
        users[index].locked = 0;
        users[index].status = "Active";
        addAudit("Forgot Password Reset", identifier);
        saveAll();
        cout << "Password reset successful. You can login with the new password." << endl;
    }
    else
    {
        addAudit("Forgot Password Failed", identifier);
        cout << "Recovery details did not match employee record." << endl;
    }
}

bool loginUser(int department, User& loggedInUser)
{
    printHeader("DEPARTMENT LOGIN");
    cout << "Department: " << departmentName(department) << endl;
    if(equalsIgnoreCase(CREDIT_LINE_ENABLED, "true") && !CREDIT_LINE_TEXT.empty())
    {
        cout << CREDIT_LINE_TEXT << endl << endl;
    }
    cout << "Navigation: 0=Back  C=Cancel  M=Main Menu  D=Dashboard  H=Help  Q=Exit" << endl << endl;

    for(int attempt = 1; attempt <= 5; attempt++)
    {
        InputCommandResult idResult = readLineCommand("Username or Employee ID: ", false);
        
        if(idResult.command == CMD_BACK)
        {
            return false;
        }
        
        if(idResult.command == CMD_HOME)
        {
            return false;
        }
        
        if(idResult.command == CMD_QUIT)
        {
            if(confirmQuit())
            {
                gExitRequested = true;
                return false;
            }
            attempt--;
            continue;
        }
        
        string identifier = idResult.value;
        
        InputCommandResult passResult = readLineCommand("Password (0=back, esc=home): ", false);
        
        if(passResult.command == CMD_BACK)
        {
            attempt--;
            continue;
        }
        
        if(passResult.command == CMD_HOME)
        {
            return false;
        }
        
        if(passResult.command == CMD_QUIT)
        {
            if(confirmQuit())
            {
                gExitRequested = true;
                return false;
            }
            attempt--;
            continue;
        }
        
        string password = passResult.value;
        int userIndex = findUserIndex(identifier);

        if(userIndex == -1)
        {
            userIndex = findUserIndexByEmployeeId(identifier);
        }

        if(userIndex != -1 && users[userIndex].department == department && users[userIndex].locked)
        {
            cout << "This employee login is locked because of failed attempts." << endl;
            if(askYesNo("Do you want to use Forgot Password?"))
            {
                forgotPasswordFlow(department, identifier);
            }
            return false;
        }

        if(userIndex != -1 &&
           users[userIndex].department == department &&
           passwordMatchesUser(users[userIndex], password) &&
           users[userIndex].status == "Active")
        {
            users[userIndex].failedAttempts = 0;
            users[userIndex].locked = 0;
            users[userIndex].lastLogin = currentDateTime();
            loggedInUser = users[userIndex];
            currentUsername = users[userIndex].username;
            addAudit("Login", departmentName(department));
            saveAll();
            return true;
        }

        if(userIndex != -1 && users[userIndex].department == department)
        {
            users[userIndex].failedAttempts++;

            if(users[userIndex].failedAttempts >= 5)
            {
                users[userIndex].locked = 1;
                saveAll();
                cout << "Account locked after 5 failed attempts." << endl;
                if(askYesNo("Do you want to use Forgot Password?"))
                {
                    forgotPasswordFlow(department, identifier);
                }
                return false;
            }
        }

        saveAll();
        cout << "Invalid login. Attempts left: " << (5 - attempt) << endl;
    }

    addAudit("Login Failed", departmentName(department));
    return false;
}

void printDefaultLogins()
{
    cout << endl;
    cout << "Employee access credentials are maintained in the official credential PDF." << endl;
    cout << endl;
}

#ifdef NETWORK_MODE

static SOCKET g_networkListenSocket = INVALID_SOCKET;
static HANDLE g_networkThread = NULL;
static bool g_networkRunning = false;

unsigned int __stdcall networkAcceptThread(void* arg)
{
    (void)arg;
    while(g_networkRunning)
    {
        sockaddr_in clientAddr;
        int addrLen = sizeof(clientAddr);
        SOCKET clientSocket = accept(g_networkListenSocket, (sockaddr*)&clientAddr, &addrLen);
        if(clientSocket == INVALID_SOCKET)
        {
            int err = WSAGetLastError();
            if(err == WSAEINTR || err == WSAENOTSOCK)
            {
                break;
            }
            consoleSleep(100);
            continue;
        }

        const char* clientIp = inet_ntoa(clientAddr.sin_addr);
        cout << "[NETWORK] Client connected: " << clientIp << endl;

        const char* welcome = "NEXUS BANKING SERVER: Connection established.\r\n";
        send(clientSocket, welcome, (int)strlen(welcome), 0);
        closesocket(clientSocket);
    }
    return 0;
}

void printNetworkInfo()
{
    cout << endl;
    cout << "============================================" << endl;
    cout << "NETWORK MODE CONFIGURATION" << endl;
    cout << "============================================" << endl;
    cout << "Network Status: ENABLED" << endl;
    cout << "Protocol: " << NETWORK_PROTOCOL << endl;
    cout << "Port: " << NETWORK_PORT << endl;
    
    if(isServerMode)
    {
        cout << "Mode: SERVER (Listening for client connections)" << endl;
        cout << "Role: Data provider for multiple clients" << endl;
    }
    else if(isClientMode)
    {
        cout << "Mode: CLIENT (Connecting to server)" << endl;
        cout << "Role: Remote user accessing server banking system" << endl;
    }
    cout << "============================================" << endl;
    cout << endl;
}

void initializeNetworkServer()
{
    WSADATA wsaData;
    int result = WSAStartup(MAKEWORD(2, 2), &wsaData);
    if(result != 0)
    {
        cout << "Network startup failed: " << result << endl;
        return;
    }

    g_networkListenSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if(g_networkListenSocket == INVALID_SOCKET)
    {
        cout << "Server socket creation failed: " << WSAGetLastError() << endl;
        WSACleanup();
        return;
    }

    sockaddr_in serverAddr;
    memset(&serverAddr, 0, sizeof(serverAddr));
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_addr.s_addr = htonl(INADDR_ANY);
    serverAddr.sin_port = htons(NETWORK_PORT);

    if(bind(g_networkListenSocket, (sockaddr*)&serverAddr, sizeof(serverAddr)) == SOCKET_ERROR)
    {
        cout << "Bind failed: " << WSAGetLastError() << endl;
        closesocket(g_networkListenSocket);
        WSACleanup();
        return;
    }

    if(listen(g_networkListenSocket, SOMAXCONN) == SOCKET_ERROR)
    {
        cout << "Listen failed: " << WSAGetLastError() << endl;
        closesocket(g_networkListenSocket);
        WSACleanup();
        return;
    }

    g_networkRunning = true;
    unsigned int threadId;
    g_networkThread = (HANDLE)_beginthreadex(NULL, 0, networkAcceptThread, NULL, 0, &threadId);

    if(g_networkThread == NULL)
    {
        cout << "Failed to start network accept thread." << endl;
        closesocket(g_networkListenSocket);
        WSACleanup();
        g_networkRunning = false;
        return;
    }

    cout << "Network server listening on port " << NETWORK_PORT << "." << endl;
}

void initializeNetworkClient(const string& serverIP)
{
    WSADATA wsaData;
    int result = WSAStartup(MAKEWORD(2, 2), &wsaData);
    if(result != 0)
    {
        cout << "Network startup failed: " << result << endl;
        return;
    }

    SOCKET clientSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if(clientSocket == INVALID_SOCKET)
    {
        cout << "Client socket creation failed: " << WSAGetLastError() << endl;
        WSACleanup();
        return;
    }

    sockaddr_in serverAddr;
    memset(&serverAddr, 0, sizeof(serverAddr));
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_port = htons(NETWORK_PORT);
    serverAddr.sin_addr.s_addr = inet_addr(serverIP.c_str());

    if(serverAddr.sin_addr.s_addr == INADDR_NONE)
    {
        hostent* host = gethostbyname(serverIP.c_str());
        if(host == NULL)
        {
            cout << "Invalid server IP address or domain could not be resolved: " << serverIP << endl;
            closesocket(clientSocket);
            WSACleanup();
            return;
        }
        serverAddr.sin_addr = *(in_addr*)*host->h_addr_list;
    }

    if(connect(clientSocket, (sockaddr*)&serverAddr, sizeof(serverAddr)) == SOCKET_ERROR)
    {
        cout << "Connection to server failed: " << WSAGetLastError() << endl;
        closesocket(clientSocket);
        WSACleanup();
        return;
    }

    cout << "Connected to remote server at " << serverIP << ":" << NETWORK_PORT << "." << endl;

    const char* handshake = "NEXUS_CLIENT\r\n";
    send(clientSocket, handshake, (int)strlen(handshake), 0);

    char buffer[256] = {0};
    int received = recv(clientSocket, buffer, sizeof(buffer) - 1, 0);
    if(received > 0)
    {
        cout << "Server response: " << buffer << endl;
    }

    closesocket(clientSocket);
    WSACleanup();
}

void showNetworkBanner()
{
    cout << endl;
    cout << "         ╔════════════════════════════════════╗" << endl;
    cout << "         ║ NEXUS BANKING CORE - NETWORK MODE  ║" << endl;
    cout << "         ║ Remote machine support enabled     ║" << endl;
    cout << "         ╚════════════════════════════════════╝" << endl;
    cout << endl;
}

#endif

void showHelpScreen()
{
    clearScreen();
    printHeader("HELP & NAVIGATION");
    cout << "Global navigation commands are available while entering values or making selections." << endl << endl;
    cout << "  0 or back        - Return to previous screen" << endl;
    cout << "  Esc or home or m - Return to main menu / home screen" << endl;
    cout << "  d or dashboard   - Show the operational dashboard" << endl;
    cout << "  h or help or ?   - Show this help screen" << endl;
    cout << "  q or quit        - Exit the application" << endl << endl;
    cout << "Shortcuts also work in interactive menus: use arrows, 1-9, Enter, or command keys." << endl;
    cout << "When a field prompt appears, type the command and press Enter." << endl << endl;
    cout << "Use the dashboard to review system totals and pending work across all departments." << endl;
    pauseScreen();
}

struct RankedBalanceEntry
{
    double balance;
    string label;
};

bool compareRankedBalanceEntry(const RankedBalanceEntry& a, const RankedBalanceEntry& b)
{
    return a.balance > b.balance;
}

void showDashboard()
{
    clearScreen();
    printHeader("SYSTEM DASHBOARD");
    cout << "Date: " << currentDate() << "   Time: " << currentTime() << endl;
    cout << "Current user: " << (currentUsername.empty() ? "Guest" : currentUsername) << endl << endl;

    cout << "Branches available      : " << branches.size() << endl;
    cout << "Employees registered    : " << employees.size() << endl;
    cout << "Users configured        : " << users.size() << endl;
    cout << "Customer accounts       : " << accounts.size() << " (Active: " << countAccountsByStatus("Active") << ")" << endl;
    cout << "Transactions recorded   : " << transactions.size() << endl;
    cout << "Audit log entries       : " << auditLogs.size() << endl;

    double deposits = totalAccountBalances();
    double loansOutstanding = totalLoanOutstanding();
    double fdTotal = totalFixedDepositsActive();

    cout << endl;
    cout << "Total customer deposits : Rs. " << formatMoney(deposits) << endl;
    cout << "Active fixed deposits   : Rs. " << formatMoney(fdTotal) << endl;
    cout << "Active loan outstanding : Rs. " << formatMoney(loansOutstanding) << endl;
    cout << "Estimated loan income   : Rs. " << formatMoney(loansOutstanding * 0.10) << " (approx)" << endl;
    cout << "Emergency lockdown state: " << (emergencyLockdown ? "ENGAGED" : "NORMAL") << endl << endl;

    // Top 5 accounts by balance
    vector<RankedBalanceEntry> ranked;
    for(size_t i = 0; i < accounts.size(); ++i)
    {
        if(accounts[i].status != "Closed")
        {
            RankedBalanceEntry entry;
            entry.balance = accounts[i].balance;
            entry.label = accounts[i].accountNo + " - " + accounts[i].name;
            ranked.push_back(entry);
        }
    }

    sort(ranked.begin(), ranked.end(), compareRankedBalanceEntry);

    cout << "Top accounts by balance:" << endl;
    printLine('-', 90);
    cout << left << setw(6) << "Rank" << setw(18) << "Account" << setw(36) << "Customer" << right << setw(14) << "Balance" << endl;
    printLine('-', 90);

    for(size_t i = 0; i < ranked.size() && i < 5; ++i)
    {
        double bal = ranked[i].balance;
        string acc = ranked[i].label;
        size_t sep = acc.find(" - ");
        string accNo = (sep == string::npos) ? acc : acc.substr(0, sep);
        string accName = (sep == string::npos) ? string("") : acc.substr(sep + 3);

        cout << left << setw(6) << (int)(i + 1)
             << setw(18) << accNo
             << setw(36) << accName
             << right << setw(14) << formatMoney(bal) << endl;
    }
    
    if(askYesNo("Export dashboard to CSV?"))
    {
        exportDashboardCSV();
    }

    pauseScreen();
}

void exportDashboardCSV()
{
    string stamp = timestampForFile();
    string fileName = "dashboard_" + stamp + ".csv";
    vector<string> lines;

    lines.push_back("Metric,Value");
    lines.push_back(string("Branches available,") + intToString((int)branches.size()));
    lines.push_back(string("Employees registered,") + intToString((int)employees.size()));
    lines.push_back(string("Users configured,") + intToString((int)users.size()));
    lines.push_back(string("Customer accounts,total,") + intToString((int)accounts.size()));
    lines.push_back(string("Transactions recorded,") + intToString((int)transactions.size()));
    lines.push_back(string("Audit log entries,") + intToString((int)auditLogs.size()));

    double deposits = totalAccountBalances();
    double loansOutstanding = totalLoanOutstanding();
    double fdTotal = totalFixedDepositsActive();

    lines.push_back(string("Total customer deposits,") + doubleToStorage(deposits));
    lines.push_back(string("Active fixed deposits,") + doubleToStorage(fdTotal));
    lines.push_back(string("Active loan outstanding,") + doubleToStorage(loansOutstanding));

    lines.push_back("");
    lines.push_back("TopAccounts,Account,Customer,Balance");

    vector<RankedBalanceEntry> ranked;
    for(size_t i = 0; i < accounts.size(); ++i)
    {
        if(accounts[i].status != "Closed")
        {
            RankedBalanceEntry entry;
            entry.balance = accounts[i].balance;
            entry.label = accounts[i].accountNo + " - " + accounts[i].name;
            ranked.push_back(entry);
        }
    }

    sort(ranked.begin(), ranked.end(), compareRankedBalanceEntry);

    for(size_t i = 0; i < ranked.size() && i < 10; ++i)
    {
        double bal = ranked[i].balance;
        string acc = ranked[i].label;
        size_t sep = acc.find(" - ");
        string accNo = (sep == string::npos) ? acc : acc.substr(0, sep);
        string accName = (sep == string::npos) ? string("") : acc.substr(sep + 3);

        string line = intToString((int)(i+1)) + "," + accNo + "," + accName + "," + doubleToStorage(bal);
        lines.push_back(line);
    }

    writeAllLines(exportPath(fileName), lines);
    cout << "Dashboard exported to: " << exportPath(fileName) << endl;
}

bool confirmQuit()
{
    clearScreen();
    printHeader("CONFIRM EXIT");
    if(askYesNo("Are you sure you want to exit the application?"))
    {
        gExitRequested = true;
        return true;
    }

    cout << "Quit cancelled. Returning to the current workflow." << endl;
    pauseScreen();
    return false;
}

int main()
{
    loadRuntimeEnvironment();
    registerSignalHandlers();
    ensureRuntimeDirectories();

#ifdef USE_MYSQL
    if(!initDatabaseMode())
    {
        writeStartupDiagnostic("Database initialization failed");
        cout << "MySQL mode is required and the database connection failed. Start MySQL, verify credentials, then run again." << endl;
#ifdef _WIN32
        cout << "Press any key to close..." << endl;
        getch();
#endif
        return 1;
    }
    cout << "Database mode active. Using MySQL backend." << endl;
#endif

    applyRuntimeBranding();
    writeStartupDiagnostic("Application startup: " + APP_NAME + " v" + APP_VERSION + " build=" + APP_BUILD + " edition=" + APP_EDITION);
    writeStartupSummary();
    printStartupBanner();
    loadAll();
    
    // Initialize live sync module - auto-sync changes from admin panel
    initializeLiveSync();

#ifdef _WIN32
    system("title Nexus Banking Core");
    system("color 0B");
#endif

#ifdef NETWORK_MODE
    showNetworkBanner();
    printNetworkInfo();
    
    if(isServerMode)
    {
        initializeNetworkServer();
    }
    else if(isClientMode)
    {
        string serverIP = "";
        const char* envIP = getenv("BANKING_SERVER_IP");
        if(envIP)
        {
            serverIP = envIP;
            initializeNetworkClient(serverIP);
        }
        else
        {
            cout << "Error: Server IP not provided." << endl;
            cout << "Set BANKING_SERVER_IP environment variable or use network_setup.bat" << endl;
            return 1;
        }
    }
#endif

    showSplashScreen();

    while(true)
    {
        clearScreen();
        printStatusBar("", "Home");
        int department = loginWithDepartment();

        if(department == 0)
        {
            break;
        }

        User user;

        if(loginUser(department, user))
        {
            cout << endl;
            cout << "Welcome " << user.fullName << " (" << roleName(user.department, user.role) << ")" << endl;
            
            // Check for live sync changes from admin panel
            checkAndSyncChanges();
            
            pauseScreen();

            if(department == 1) headOfficeMenu(user);
            else if(department == 2) branchManagementMenu(user);
            else if(department == 3) hrMenu(user);
            else if(department == 4) accountsFinanceMenu(user);
            else if(department == 5) loansCreditsMenu(user);
            else if(department == 6) itDigitalMenu(user);

            addAudit("Logout", user.username);
            currentUsername = "";
            saveAll();
        }
        else
        {
            if(gExitRequested)
            {
                break;
            }

            cout << "Login failed." << endl;
            pauseScreen();
        }
    }

    // Stop live sync thread
    stopLiveSync();
    
    saveAll();
    cout << endl << "Data saved. Thank you for using Nexus Banking Core." << endl;
    return 0;
}
