param(
    [string]$MysqlExe = "C:\Program Files\MySQL\MySQL Server 8.0\bin\mysql.exe",
    [string]$HostName = "localhost",
    [int]$Port = 3306,
    [string]$Database = "nexus_bms",
    [string]$AppUser = "nexus_app",
    [string]$AppPassword = "NexusStrongPass123!"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$schema = Join-Path $root "SETUP_MYSQL_DATABASE.sql"
$import = Join-Path $root "mysql_migration\complete_txt_import.sql"

if (!(Test-Path $MysqlExe)) {
    throw "mysql.exe not found at $MysqlExe"
}
if (!(Test-Path $schema)) {
    throw "Schema file not found: $schema"
}
if (!(Test-Path $import)) {
    throw "Import file not found: $import"
}

$secure = Read-Host "Enter MySQL root password" -AsSecureString
$ptr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
try {
    $rootPassword = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($ptr)
}
finally {
    [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($ptr)
}

$bootstrap = Join-Path $env:TEMP "bms_mysql_bootstrap.sql"
@"
CREATE DATABASE IF NOT EXISTS $Database CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;
CREATE USER IF NOT EXISTS '$AppUser'@'localhost' IDENTIFIED WITH mysql_native_password BY '$AppPassword';
ALTER USER '$AppUser'@'localhost' IDENTIFIED WITH mysql_native_password BY '$AppPassword';
GRANT SELECT, INSERT, UPDATE, DELETE ON $Database.* TO '$AppUser'@'localhost';
FLUSH PRIVILEGES;
"@ | Set-Content -Path $bootstrap -Encoding UTF8

function Invoke-MysqlFile {
    param(
        [string]$Path,
        [switch]$UseDatabase
    )

    if ($UseDatabase) {
        Get-Content -Path $Path -Raw | & $MysqlExe -h $HostName -P $Port -u root "-p$rootPassword" $Database
    }
    else {
        Get-Content -Path $Path -Raw | & $MysqlExe -h $HostName -P $Port -u root "-p$rootPassword"
    }

    if ($LASTEXITCODE -ne 0) {
        throw "mysql.exe failed while running $Path"
    }
}

Write-Host "Creating database/user..."
Invoke-MysqlFile -Path $bootstrap

Write-Host "Applying schema..."
Invoke-MysqlFile -Path $schema

Write-Host "Importing migrated TXT data..."
Invoke-MysqlFile -Path $import -UseDatabase

Write-Host "Verifying app user..."
& $MysqlExe -h $HostName -P $Port -u $AppUser "-p$AppPassword" -D $Database -e "SELECT DATABASE() AS db, USER() AS user; SELECT COUNT(*) AS branches FROM branches; SELECT COUNT(*) AS users FROM users; SELECT COUNT(*) AS employees FROM employees;"
if ($LASTEXITCODE -ne 0) { throw "App-user verification failed." }

Write-Host "MySQL setup completed successfully."
