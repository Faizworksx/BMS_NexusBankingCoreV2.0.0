$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $root

function Step {
    param([string]$Name)
    Write-Host ""
    Write-Host "== $Name =="
}

function Fail {
    param([string]$Message)
    throw $Message
}

function Read-DotEnv {
    $values = @{}
    $path = Join-Path $root ".env"
    if (!(Test-Path $path)) { return $values }
    foreach ($line in Get-Content -Path $path) {
        $trimmed = $line.Trim()
        if (!$trimmed -or $trimmed.StartsWith("#") -or !$trimmed.Contains("=")) { continue }
        $parts = $trimmed.Split("=", 2)
        $values[$parts[0].Trim()] = $parts[1].Trim().Trim('"').Trim("'")
    }
    return $values
}

$envValues = Read-DotEnv

Step "Configuration"
if (!(Test-Path ".env")) { Fail ".env file is missing." }
foreach ($key in @("APP_ENV", "BMS_STORAGE", "FLASK_SECRET_KEY", "BMS_APP_SECRET", "MYSQL_HOST", "MYSQL_USER", "MYSQL_PASS", "MYSQL_DB")) {
    if (!$envValues.ContainsKey($key) -or [string]::IsNullOrWhiteSpace($envValues[$key])) {
        Fail "$key is missing in .env"
    }
}
if ($envValues["APP_ENV"] -ne "production") { Fail "APP_ENV must be production." }
if ($envValues["BMS_STORAGE"] -ne "mysql") { Fail "BMS_STORAGE must be mysql." }
if ($envValues["BMS_INITIAL_ADMIN_PASSWORD"] -eq "admin1234") { Fail "Default admin password is not allowed." }
Write-Host "Configuration OK"

Step "Python Environment"
if (!(Test-Path ".venv\Scripts\python.exe")) { Fail ".venv Python is missing." }
& .\.venv\Scripts\python.exe -m py_compile admin_panel\app.py admin_panel\mysql_storage.py admin_panel\branch_routes.py admin_panel\branches_module.py admin_panel\scripts\workflow_test.py admin_panel\scripts\feature_regression_test.py
if ($LASTEXITCODE -ne 0) { Fail "Python compile failed." }
Write-Host "Python compile OK"

Step "Admin Unit Tests"
& .\.venv\Scripts\python.exe -m unittest discover -s admin_panel\tests -v
if ($LASTEXITCODE -ne 0) { Fail "Admin unit tests failed." }

Step "Feature Regression"
& .\.venv\Scripts\python.exe admin_panel\scripts\feature_regression_test.py
if ($LASTEXITCODE -ne 0) { Fail "Feature regression failed." }

Step "Workflow Test"
& .\.venv\Scripts\python.exe admin_panel\scripts\workflow_test.py
if ($LASTEXITCODE -ne 0) { Fail "Workflow test failed." }

Step "C++ Build"
& cmd.exe /c build_cpp.bat
if ($LASTEXITCODE -ne 0) { Fail "C++ build failed." }
if (!(Test-Path "nexus_banking_core.exe")) { Fail "nexus_banking_core.exe was not created." }

Step "C++ MySQL Startup"
$cppSmoke = @"
import os, subprocess, time
root = os.getcwd()
for line in open(os.path.join(root, '.env'), encoding='utf-8', errors='ignore'):
    line = line.strip()
    if line and not line.startswith('#') and '=' in line:
        k, v = line.split('=', 1)
        os.environ.setdefault(k.strip(), v.strip().strip('"').strip("'"))
proc = subprocess.Popen([os.path.join(root, 'nexus_banking_core.exe')], cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
time.sleep(8)
if proc.poll() is None:
    proc.terminate()
    try:
        out, _ = proc.communicate(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, _ = proc.communicate(timeout=5)
else:
    out, _ = proc.communicate(timeout=5)
print(out[:2000])
if 'MySQL connection successful' not in out or 'Database mode active' not in out:
    raise SystemExit(1)
"@
$cppSmoke | & .\.venv\Scripts\python.exe -
if ($LASTEXITCODE -ne 0) { Fail "C++ startup smoke failed." }

Step "Admin Panel Waitress Startup"
$waitressSmoke = @"
import os, subprocess, sys, time, urllib.request
root = os.getcwd()
proc = subprocess.Popen([sys.executable, '-m', 'waitress', '--listen=127.0.0.1:5055', 'admin_panel.app:app'], cwd=root, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
try:
    ok = False
    last = ''
    for _ in range(40):
        time.sleep(0.5)
        try:
            with urllib.request.urlopen('http://127.0.0.1:5055/health', timeout=1) as resp:
                body = resp.read(300).decode('utf-8', 'replace')
                print(resp.status, body)
                ok = resp.status == 200 and 'ready' in body and 'mysql_enabled' in body
                break
        except Exception as exc:
            last = repr(exc)
            if proc.poll() is not None:
                raise SystemExit(proc.stderr.read())
    if not ok:
        raise SystemExit('Waitress health check failed: ' + last)
finally:
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
"@
$waitressSmoke | & .\.venv\Scripts\python.exe -
if ($LASTEXITCODE -ne 0) { Fail "Waitress startup smoke failed." }

Step "Result"
Write-Host "PRODUCTION CHECK PASSED"
