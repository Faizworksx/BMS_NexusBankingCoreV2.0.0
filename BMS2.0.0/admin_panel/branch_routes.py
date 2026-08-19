# admin_panel/branch_routes.py
# Flask routes for branch and employee assignment management

from functools import wraps

from flask import Blueprint, request, jsonify, session
try:
    from .branches_module import (
        get_all_branches, get_branches_by_city, get_next_branch_code,
        add_branch, delete_branch,
        get_all_employee_assignments, get_employee_assignment,
        assign_employee_to_branch, remove_employee_assignment
    )
except ImportError:  # pragma: no cover - direct script execution
    from branches_module import (
        get_all_branches, get_branches_by_city, get_next_branch_code,
        add_branch, delete_branch,
        get_all_employee_assignments, get_employee_assignment,
        assign_employee_to_branch, remove_employee_assignment
    )

branch_bp = Blueprint('branches', __name__, url_prefix='/api')


def api_login_required(f):
    @wraps(f)
    def wrapper(*args, **kwargs):
        if not session.get('admin_user') and not session.get('user'):
            return jsonify({'success': False, 'error': 'Authentication required'}), 401
        return f(*args, **kwargs)
    return wrapper

# ==================== BRANCH ROUTES ====================

@branch_bp.route('/branches/all', methods=['GET'])
@api_login_required
def get_branches():
    """Get all branches"""
    try:
        branches = get_all_branches()
        return jsonify({'success': True, 'branches': branches})
    except Exception as e:
        return jsonify({'success': False, 'error': str(e)}), 500

@branch_bp.route('/branches/city/<city>', methods=['GET'])
@api_login_required
def get_city_branches(city):
    """Get branches in specific city"""
    try:
        branches = get_branches_by_city(city)
        return jsonify({'success': True, 'branches': branches})
    except Exception as e:
        return jsonify({'success': False, 'error': str(e)}), 500

@branch_bp.route('/branches/next-code', methods=['GET'])
@api_login_required
def next_code():
    """Get next available branch code"""
    try:
        code = get_next_branch_code()
        return jsonify({'success': True, 'nextCode': code})
    except Exception as e:
        return jsonify({'success': False, 'error': str(e)}), 500

@branch_bp.route('/branches/add', methods=['POST'])
@api_login_required
def add_new_branch():
    """Add new branch"""
    try:
        data = request.get_json()
        result = add_branch(data)
        
        if result['success']:
            return jsonify(result)
        else:
            return jsonify(result), 400
    except Exception as e:
        return jsonify({'success': False, 'error': str(e)}), 500

@branch_bp.route('/branches/<code>', methods=['DELETE'])
@api_login_required
def delete_branch_route(code):
    """Delete branch"""
    try:
        result = delete_branch(code)
        
        if result['success']:
            return jsonify(result)
        else:
            return jsonify(result), 400
    except Exception as e:
        return jsonify({'success': False, 'error': str(e)}), 500

# ==================== EMPLOYEE ASSIGNMENT ROUTES ====================

@branch_bp.route('/employee_branch_assignments', methods=['GET'])
@api_login_required
def get_assignments():
    """Get all employee assignments"""
    try:
        assignments = get_all_employee_assignments()
        return jsonify({'success': True, 'assignments': assignments})
    except Exception as e:
        return jsonify({'success': False, 'error': str(e)}), 500

@branch_bp.route('/employee_branch_assignments/<employee_id>', methods=['GET'])
@api_login_required
def get_employee_branch(employee_id):
    """Get specific employee's branch assignment"""
    try:
        assignment = get_employee_assignment(employee_id)
        
        if assignment:
            return jsonify({'success': True, 'assignment': assignment})
        else:
            return jsonify({'success': False, 'assignment': None})
    except Exception as e:
        return jsonify({'success': False, 'error': str(e)}), 500

@branch_bp.route('/assign_employee_branch', methods=['POST'])
@api_login_required
def assign_employee():
    """Assign employee to branch"""
    try:
        data = request.get_json()
        result = assign_employee_to_branch(data)
        
        if result['success']:
            return jsonify(result)
        else:
            return jsonify(result), 400
    except Exception as e:
        return jsonify({'success': False, 'error': str(e)}), 500

@branch_bp.route('/employee_branch_assignments/<employee_id>', methods=['DELETE'])
@api_login_required
def remove_assignment(employee_id):
    """Remove employee assignment"""
    try:
        result = remove_employee_assignment(employee_id)
        
        if result['success']:
            return jsonify(result)
        else:
            return jsonify(result), 400
    except Exception as e:
        return jsonify({'success': False, 'error': str(e)}), 500

# ==================== EMPLOYEE INFO FOR HEADER ====================

@branch_bp.route('/employee_info/<employee_id>', methods=['GET'])
@api_login_required
def get_employee_info(employee_id):
    """Get employee info including branch assignment for header display"""
    try:
        assignment = get_employee_assignment(employee_id)
        
        if assignment:
            return jsonify({
                'success': True,
                'employeeId': employee_id,
                'city': assignment['city'],
                'branchCode': assignment['branchCode'],
                'branchName': assignment['branchName']
            })
        else:
            return jsonify({
                'success': False,
                'message': 'No branch assignment found'
            })
    except Exception as e:
        return jsonify({'success': False, 'error': str(e)}), 500
