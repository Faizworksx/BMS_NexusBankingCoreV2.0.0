# admin_panel/branches_module.py
# Branch and Employee Assignment Management Module

from datetime import datetime

try:
    from .mysql_storage import get_storage, mysql_enabled, normalize_branch_code
except ImportError:
    try:
        from mysql_storage import get_storage, mysql_enabled, normalize_branch_code
    except ImportError:
        get_storage = None
        mysql_enabled = lambda: False
        normalize_branch_code = lambda value: str(value or '').strip()

if not mysql_enabled():
    raise RuntimeError('MySQL storage is required for branch management. Set BMS_STORAGE=mysql and configure DB access.')

# ==================== BRANCH MANAGEMENT ====================

BRANCH_FIELDS = ['code', 'name', 'city', 'manager', 'address', 'phone', 'email', 'openingHours', 'status', 'created_date']
ASSIGNMENT_FIELDS = ['employeeId', 'employeeName', 'city', 'branchCode', 'branchName', 'assignedDate', 'description', 'status']


def require_db():
    if not get_storage or not mysql_enabled():
        raise RuntimeError('MySQL storage is required for branch management. Set BMS_STORAGE=mysql and configure DB access.')

    db = get_storage()
    if db is None:
        raise RuntimeError('MySQL storage is unavailable. Check that the database driver and environment variables are configured.')

    return db


def escape_field(value):
    output = ''
    for ch in str(value or ''):
        if ch == '\\':
            output += '\\\\'
        elif ch == '|':
            output += '\\p'
        elif ch in ('\n', '\r'):
            output += '\\n'
        else:
            output += ch
    return output


def split_fields(row):
    fields = []
    current = ''
    escaped = False
    for ch in row:
        if escaped:
            if ch == 'p':
                current += '|'
            elif ch == 'n':
                current += '\n'
            elif ch == '\\':
                current += '\\'
            else:
                current += ch
            escaped = False
        elif ch == '\\':
            escaped = True
        elif ch == '|':
            fields.append(current)
            current = ''
        else:
            current += ch
    if escaped:
        current += '\\'
    fields.append(current)
    return fields


def row_from_dict(record, fields):
    return '|'.join(escape_field(record.get(field, '')) for field in fields)


def is_header(line, fields):
    return split_fields(line.strip())[:len(fields)] == fields

def get_all_branches():
    """Return all branches from the MySQL backend."""
    return require_db().load_branches()


def get_branches_by_city(city):
    """Get all branches in a city."""
    all_branches = get_all_branches()
    return [b for b in all_branches if b['city'] == city]

def get_next_branch_code():
    """Generate next branch code"""
    branches = get_all_branches()
    
    if not branches:
        return '001'
    
    # Extract numbers from codes
    codes = [b['code'] for b in branches]
    max_num = 0
    
    for code in codes:
        try:
            normalized = code[4:] if code.startswith('BRN-') else code
            if normalized.isdigit():
                num = int(normalized)
                if num > max_num:
                    max_num = num
        except:
            pass
    
    next_num = max_num + 1
    return f'{next_num:03d}'

def add_branch(branch_data):
    """Add new branch"""
    db = require_db()
    code = normalize_branch_code(branch_data.get('code'))
    existing = get_all_branches()
    if any(b.get('code') == code for b in existing):
        return {'success': False, 'error': 'Branch code already exists'}

    branch = {
        'code': code,
        'name': branch_data['name'],
        'city': branch_data['city'],
        'manager': branch_data.get('manager', ''),
        'address': branch_data['address'],
        'phone': branch_data.get('phone', ''),
        'email': branch_data.get('email', ''),
        'openingHours': branch_data.get('openingHours', '9:00 AM - 5:00 PM'),
        'status': branch_data.get('status', 'Active'),
        'created_date': datetime.now().strftime('%Y-%m-%d %H:%M:%S')
    }

    try:
        db.save_branches([branch])
        return {'success': True, 'message': 'Branch added successfully'}
    except Exception as e:
        return {'success': False, 'error': str(e)}

def delete_branch(code):
    """Delete branch"""
    db = require_db()
    normalized = normalize_branch_code(code)
    if not any(b.get('code') == normalized for b in get_all_branches()):
        return {'success': False, 'error': 'Branch not found'}

    try:
        db.delete_branch(normalized)
        return {'success': True, 'message': 'Branch deleted successfully'}
    except Exception as e:
        return {'success': False, 'error': str(e)}

# ==================== EMPLOYEE ASSIGNMENT ====================

def get_all_employee_assignments():
    """Get all employee branch assignments"""
    return require_db().load_assignments()

def get_employee_assignment(employee_id):
    """Get assignment for specific employee"""
    assignments = get_all_employee_assignments()
    
    for a in assignments:
        if a['employeeId'] == employee_id and a['status'] == 'Active':
            return a
    
    return None

def assign_employee_to_branch(assignment_data):
    """Assign employee to branch"""
    db = require_db()
    branch_code = normalize_branch_code(assignment_data.get('branchCode'))
    branch_name = ''
    for branch in get_all_branches():
        if branch.get('code') == branch_code:
            branch_name = branch.get('name', '')
            break
    try:
        db.assign_employee({
            'employeeId': assignment_data['employeeId'],
            'employeeName': assignment_data.get('employeeName', 'Employee'),
            'city': assignment_data['city'],
            'branchCode': branch_code,
            'branchName': branch_name,
            'assignedDate': assignment_data['assignmentDate'],
            'description': assignment_data.get('description', ''),
        })
        return {'success': True, 'message': 'Employee assigned successfully'}
    except Exception as e:
        return {'success': False, 'error': str(e)}

def remove_employee_assignment(employee_id):
    """Remove/deactivate employee assignment"""
    try:
        require_db().remove_assignment(employee_id)
        return {'success': True, 'message': 'Assignment removed'}
    except Exception as e:
        return {'success': False, 'error': str(e)}
