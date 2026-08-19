import os
from typing import Dict, List


def validate_runtime_config(env: Dict[str, str] | None = None) -> List[str]:
    config = env or os.environ
    issues: List[str] = []

    app_env = (config.get('APP_ENV') or config.get('FLASK_ENV') or 'development').lower()
    if app_env == 'production':
        if not (config.get('FLASK_SECRET_KEY') or '').strip():
            issues.append('FLASK_SECRET_KEY is required in production.')
        if not (config.get('BMS_APP_SECRET') or '').strip():
            issues.append('BMS_APP_SECRET is required in production.')

    if not (config.get('BMS_STORAGE') or '').strip():
        issues.append('BMS_STORAGE must be configured.')

    return issues


def get_runtime_config(env: Dict[str, str] | None = None) -> Dict[str, str]:
    config = env or os.environ
    return {
        'APP_ENV': (config.get('APP_ENV') or config.get('FLASK_ENV') or 'development').lower(),
        'BMS_STORAGE': (config.get('BMS_STORAGE') or 'mysql').lower(),
        'FLASK_SECRET_KEY': config.get('FLASK_SECRET_KEY', ''),
        'BMS_APP_SECRET': config.get('BMS_APP_SECRET', ''),
    }
