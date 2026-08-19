param(
    [string]$MysqlDumpExe = "C:\Program Files\MySQL\MySQL Server 8.0\bin\mysqldump.exe",
    [string]$HostName = "localhost",
    [int]$Port = 3306,
    [string]$Database = "nexus_bms",
    [string]$User = "nexus_app",
    [string]$Password = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$envFile = Join-Path $root ".env"

function Read-DotEnvValue {
    param([string]$Key)
    if (!(Test-Path $envFile)) { return $null }
    foreach ($line in Get-Content -Path $envFile) {
        $trimmed = $line.Trim()
        if (!$trimmed -or $trimmed.StartsWith("#") -or !$trimmed.Contains("=")) { continue }
        $parts = $trimmed.Split("=", 2)
        if ($parts[0].Trim() -eq $Key) {
            return $parts[1].Trim().Trim('"').Trim("'")
        }
    }
    return $null
}

if (!$Password) { $Password = Read-DotEnvValue "MYSQL_PASS" }
if (!$Password) { $Password = Read-DotEnvValue "DB_PASSWORD" }
if (Read-DotEnvValue "MYSQL_HOST") { $HostName = Read-DotEnvValue "MYSQL_HOST" }
if (Read-DotEnvValue "MYSQL_PORT") { $Port = [int](Read-DotEnvValue "MYSQL_PORT") }
if (Read-DotEnvValue "MYSQL_DB") { $Database = Read-DotEnvValue "MYSQL_DB" }
if (Read-DotEnvValue "MYSQL_USER") { $User = Read-DotEnvValue "MYSQL_USER" }

if (!(Test-Path $MysqlDumpExe)) {
    throw "mysqldump.exe not found at $MysqlDumpExe"
}
if (!$Password) {
    $secure = Read-Host "Enter MySQL password for $User" -AsSecureString
    $ptr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
    try {
        $Password = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($ptr)
    }
    finally {
        [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($ptr)
    }
}

$backupDir = Join-Path $root "backups"
New-Item -ItemType Directory -Force -Path $backupDir | Out-Null
$timestamp = Get-Date -Format "yyyyMMdd_HHmmss"
$backupFile = Join-Path $backupDir "$Database`_$timestamp.sql"

Write-Host "Creating backup: $backupFile"
& $MysqlDumpExe -h $HostName -P $Port -u $User "-p$Password" --single-transaction --no-tablespaces --routines --triggers --databases $Database --result-file="$backupFile"
if ($LASTEXITCODE -ne 0) {
    throw "mysqldump.exe failed."
}

if (!(Test-Path $backupFile) -or ((Get-Item $backupFile).Length -le 0)) {
    throw "Backup file was not created or is empty."
}

Write-Host "Backup created successfully:"
Write-Host $backupFile
