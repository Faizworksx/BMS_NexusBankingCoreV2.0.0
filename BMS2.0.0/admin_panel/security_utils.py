import hashlib
import os
import re
from typing import Optional


def _normalize_password(password: str) -> str:
    return password or ''


def hash_password(password: str) -> str:
    normalized = _normalize_password(password)
    salt = os.getenv('BMS_PASSWORD_SALT', 'nexus-bms-default-salt').encode('utf-8')
    digest = hashlib.pbkdf2_hmac('sha256', normalized.encode('utf-8'), salt, 200_000)
    return digest.hex()


def verify_password(stored_hash: str, password: str) -> bool:
    if not stored_hash:
        return False
    return hash_password(password) == stored_hash


def is_password_strong_enough(password: str) -> bool:
    if not password or len(password) < 12:
        return False
    if not re.search(r'[A-Z]', password):
        return False
    if not re.search(r'[a-z]', password):
        return False
    if not re.search(r'\d', password):
        return False
    if not re.search(r'[^A-Za-z0-9]', password):
        return False
    return True


def validate_password(password: str) -> tuple[bool, Optional[str]]:
    if not is_password_strong_enough(password):
        return False, 'Password must be at least 12 characters and include uppercase, lowercase, a number, and a symbol.'
    return True, None
