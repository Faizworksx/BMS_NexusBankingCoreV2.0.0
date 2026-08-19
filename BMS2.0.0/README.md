# Nexus Banking Core

Production-ready local/LAN Bank Management System with:

- C++ console banking application
- Flask admin panel
- MySQL persistence
- Automated production validation
- MySQL backup tooling

## Run The Software

From the project root:

```bat
start.bat
```

Options:

- `1` Banking app only
- `2` Admin panel only
- `3` Banking app and admin panel
- `4` Admin panel for LAN access

Admin panel URL:

```text
http://127.0.0.1:5000/login
```

## Production Checklist

Before launch, run:

```bat
BACKUP_MYSQL_DATABASE.bat
RUN_PRODUCTION_CHECK.bat
```

The production check validates:

- Python syntax
- Admin panel unit tests
- Feature regression tests
- MySQL workflow tests
- C++ rebuild
- C++ MySQL startup
- Waitress admin-panel startup

## MySQL Setup

If setting up on a new laptop/server:

```bat
APPLY_MYSQL_SETUP.bat
```

Enter the actual MySQL root password when prompted.

## Build

```bat
build_cpp.bat
```

Output:

```text
nexus_banking_core.exe
```

## Important Files

- `src/main.cpp` - main C++ banking app source
- `nexus_banking_core.exe` - compiled banking app
- `admin_panel/app.py` - admin panel application
- `SETUP_MYSQL_DATABASE.sql` - canonical MySQL schema
- `mysql_migration/complete_txt_import.sql` - migrated legacy import data
- `.env` - local production configuration
- `.env.example` - configuration template
- `RUN_PRODUCTION_CHECK.bat` - final readiness test
- `BACKUP_MYSQL_DATABASE.bat` - MySQL backup
- `start.bat` - main launcher

## Production Notes

This project is ready for local/LAN production use after `RUN_PRODUCTION_CHECK.bat` passes.

For public internet deployment, add HTTPS/reverse proxy, firewall rules, scheduled backups, and rotate production secrets/passwords after first login.
