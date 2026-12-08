#!/usr/bin/env python3
"""
Validate C syntax of modified files using clang.
This script attempts to parse C files and report syntax errors.
"""

import subprocess
import sys
from pathlib import Path

def check_clang():
    """Check if clang is available."""
    try:
        subprocess.run(['clang', '--version'], capture_output=True, check=True)
        return True
    except (subprocess.CalledProcessError, FileNotFoundError):
        return False

def validate_file(filepath):
    """Validate a single C file using clang."""
    try:
        result = subprocess.run(
            ['clang', '-fsyntax-only', '-xc', str(filepath)],
            capture_output=True,
            text=True,
            timeout=10
        )
        if result.returncode != 0:
            print(f"FAILED: {filepath}")
            print(result.stderr)
            return False
        else:
            print(f"OK: {filepath}")
            return True
    except subprocess.TimeoutExpired:
        print(f"TIMEOUT: {filepath}")
        return False
    except Exception as e:
        print(f"ERROR: {filepath}: {e}")
        return False

def main():
    # Modified files to validate
    files_to_check = [
        "src/dmx/hal/uart.c",
        "src/rdm/driver.c",
        "src/rdm/responder.c",
    ]
    
    # Header files referenced
    files_to_check.extend([
        "src/dmx/include/service.h",
    ])
    
    repo_root = Path(__file__).parent
    
    if not check_clang():
        print("WARNING: clang not available, performing basic Python AST check instead")
        # Simple check: try to parse the files as text and look for obvious issues
        all_ok = True
        for file in files_to_check:
            filepath = repo_root / file
            if not filepath.exists():
                print(f"FILE NOT FOUND: {filepath}")
                all_ok = False
                continue
            
            try:
                with open(filepath, 'r') as f:
                    content = f.read()
                    # Basic checks
                    if content.count('(') != content.count(')'):
                        print(f"FAILED: {filepath} - parenthesis mismatch")
                        all_ok = False
                    elif content.count('{') != content.count('}'):
                        print(f"FAILED: {filepath} - brace mismatch")
                        all_ok = False
                    else:
                        print(f"OK (basic check): {filepath}")
            except Exception as e:
                print(f"ERROR: {filepath}: {e}")
                all_ok = False
        
        return 0 if all_ok else 1
    
    # Use clang for validation
    all_ok = True
    for file in files_to_check:
        filepath = repo_root / file
        if not filepath.exists():
            print(f"FILE NOT FOUND: {filepath}")
            all_ok = False
        elif not validate_file(filepath):
            all_ok = False
    
    return 0 if all_ok else 1

if __name__ == '__main__':
    sys.exit(main())
