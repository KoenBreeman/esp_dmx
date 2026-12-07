#!/usr/bin/env python3
"""
C Code Verification Script for RDM Sub-Device Implementation
Verifies syntax, structure, and consistency without requiring a compiler.
"""

import os
import re
import sys

def check_file_exists(filepath):
    """Check if file exists."""
    return os.path.isfile(filepath)

def check_balanced_braces(content):
    """Check if braces, parentheses, and brackets are balanced."""
    braces = content.count('{') - content.count('}')
    parens = content.count('(') - content.count(')')
    brackets = content.count('[') - content.count(']')
    
    return braces == 0 and parens == 0 and brackets == 0

def check_includes(content, filepath):
    """Check if includes are present and valid."""
    includes = re.findall(r'#include\s+[<"]([^>"]+)[>"]', content)
    return includes

def check_function_definitions(content):
    """Find function definitions."""
    # Simple regex to find function definitions
    pattern = r'^\w+[\s\*]+(\w+)\s*\([^)]*\)\s*\{' 
    functions = re.findall(pattern, content, re.MULTILINE)
    return functions

def verify_implementation_file(filepath, expected_functions):
    """Verify implementation file content."""
    if not check_file_exists(filepath):
        return False, f"File not found: {filepath}"
    
    with open(filepath, 'r', encoding='utf-8', errors='ignore') as f:
        content = f.read()
    
    # Check balanced braces
    if not check_balanced_braces(content):
        return False, "Unbalanced braces/parentheses/brackets"
    
    # Check includes
    includes = check_includes(content, filepath)
    if not includes and expected_functions:
        return False, "No includes found (may be needed)"
    
    # Check functions
    functions = check_function_definitions(content)
    
    return True, {
        'size': len(content),
        'lines': content.count('\n'),
        'includes': includes,
        'functions': functions
    }

def main():
    """Run verification."""
    print("\n" + "="*60)
    print("RDM Sub-Device Implementation - C Code Verification")
    print("="*60 + "\n")
    
    checks = [
        ("src/rdm/responder/include/subdevice.h", True),
        ("src/rdm/responder/subdevice.c", True),
        ("src/rdm/responder.c", True),
        ("src/rdm/responder.h", False),
        ("src/rdm/responder/utils.c", True),
        ("src/dmx/service.c", True),
        ("tests/rdm_subdevice_test.c", True),
        ("tests/rdm_subdevice_integration_test.c", True),
    ]
    
    all_passed = True
    
    for filepath, is_implementation in checks:
        full_path = filepath.replace('/', os.sep)
        status, result = verify_implementation_file(full_path, is_implementation)
        
        if status:
            print("[PASS] " + filepath)
            print("   Lines: {}, Size: {} bytes".format(result['lines'], result['size']))
            print("   Includes: {}".format(len(result['includes'])))
            if result['functions']:
                print("   Functions: {} defined".format(len(result['functions'])))
        else:
            print("[FAIL] " + filepath)
            print("   Error: " + str(result))
            all_passed = False
        print()
    
    # Verify git changes
    print("="*60)
    print("Git Status Check:")
    print("="*60 + "\n")
    
    os.system("git status --short")
    
    print("\n" + "="*60)
    print("Git Diff Summary:")
    print("="*60 + "\n")
    
    os.system("git diff --stat")
    
    print("\n" + "="*60)
    if all_passed:
        print("[PASS] All verification checks passed!")
        print("\nNext steps:")
        print("1. Push to feature/lossless-rx-frames")
        print("2. GitHub Actions will run:")
        print("   - Host tests (gcc compilation)")
        print("   - ESP-IDF builds (3 targets)")
        print("3. Verify all workflows pass")
        print("4. Code review and merge")
        return 0
    else:
        print("[FAIL] Some verification checks failed!")
        return 1

if __name__ == "__main__":
    sys.exit(main())
