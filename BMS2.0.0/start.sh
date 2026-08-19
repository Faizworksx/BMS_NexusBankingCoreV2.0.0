#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT_DIR"

MODE="${1:-all}"

start_banking_app() {
  echo "Starting Nexus Banking Core..."

  if [[ -x "$ROOT_DIR/nexus_banking_core.exe" ]]; then
    "$ROOT_DIR/nexus_banking_core.exe"
    return 0
  fi

  if [[ -f "$ROOT_DIR/src/main.cpp" ]]; then
    if command -v g++ >/dev/null 2>&1; then
      echo "Building banking app..."
      g++ -std=c++11 -O2 "$ROOT_DIR/src/main.cpp" -o "$ROOT_DIR/nexus_banking_core.exe"
      echo "Starting banking app..."
      "$ROOT_DIR/nexus_banking_core.exe"
      return 0
    fi
  fi

  echo "No compiled banking app found and g++ is not available."
  echo "Please build it first or install MinGW/GCC."
  exit 1
}

start_admin_panel() {
  echo "Starting admin panel..."

  if [[ -f "$ROOT_DIR/admin_panel/app.py" ]]; then
    if [[ -x "$ROOT_DIR/.venv/Scripts/python.exe" ]]; then
      "$ROOT_DIR/.venv/Scripts/python.exe" "$ROOT_DIR/admin_panel/app.py"
    elif [[ -x "$ROOT_DIR/.venv/bin/python" ]]; then
      "$ROOT_DIR/.venv/bin/python" "$ROOT_DIR/admin_panel/app.py"
    elif command -v python >/dev/null 2>&1; then
      python "$ROOT_DIR/admin_panel/app.py"
    else
      echo "Python was not found. Install Python to run the admin panel."
      exit 1
    fi
  else
    echo "Admin panel files were not found."
    exit 1
  fi
}

case "$MODE" in
  app)
    start_banking_app
    ;;
  admin)
    start_admin_panel
    ;;
  all)
    echo "Use separate terminals for the app and admin panel."
    echo "Run 'bash start.sh app' and 'bash start.sh admin'."
    ;;
  *)
    echo "Usage: bash start.sh [app|admin|all]"
    exit 1
    ;;
esac
