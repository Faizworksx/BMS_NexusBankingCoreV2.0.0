# Nexus Banking Core - Roman Urdu Guide

Yeh project ab MySQL-based production setup ke liye clean hai.

## Software Kaise Chalana Hai

Project folder open karo:

```bat
C:\Users\faizp\OneDrive\Documents\BMS
```

Phir run karo:

```bat
start.bat
```

Options:

- `1` Banking software only
- `2` Admin panel only
- `3` Dono saath
- `4` LAN access admin panel

Admin panel browser URL:

```text
http://127.0.0.1:5000/login
```

## Production Se Pehle

Pehle backup lo:

```bat
BACKUP_MYSQL_DATABASE.bat
```

Phir final test run karo:

```bat
RUN_PRODUCTION_CHECK.bat
```

Agar production check pass ho jaye, software launch ke liye ready hai.

## MySQL Setup

Naye laptop/server par setup ke liye:

```bat
APPLY_MYSQL_SETUP.bat
```

Prompt aaye to apna actual MySQL root password enter karo.

## Rebuild Karna Ho

```bat
build_cpp.bat
```

Output file:

```text
nexus_banking_core.exe
```

## Important Files

| Kaam | File |
|---|---|
| Main launcher | `start.bat` |
| Banking app | `nexus_banking_core.exe` |
| Admin panel | `admin_panel\app.py` |
| MySQL setup | `APPLY_MYSQL_SETUP.bat` |
| Final testing | `RUN_PRODUCTION_CHECK.bat` |
| MySQL backup | `BACKUP_MYSQL_DATABASE.bat` |
| C++ source | `src\main.cpp` |
| MySQL schema | `SETUP_MYSQL_DATABASE.sql` |

## Note

Local/LAN production ke liye project ready hai. Public internet par deploy karna ho to HTTPS/reverse proxy, firewall, scheduled backups, aur password/secret rotation zaroor karo.
