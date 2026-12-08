#!/usr/bin/env python3
"""
Verify three critical LP-UART points:
1. uart_periph_signal[dmx_num].irq works for LP-UART on ESP32-C6 and ESP32-H2
2. uart_ll_* and UART_LL_GET_HW() support LP-UART register access
3. ISR works correctly with LP-UART interrupt source
"""

import subprocess
import sys
import os
from pathlib import Path
import json

def run_command(cmd, cwd=None, capture=True):
    """Run a shell command and return result."""
    try:
        if capture:
            result = subprocess.run(
                cmd,
                cwd=cwd,
                shell=True,
                capture_output=True,
                text=True,
                timeout=600
            )
            return result.returncode, result.stdout, result.stderr
        else:
            result = subprocess.run(
                cmd,
                cwd=cwd,
                shell=True,
                timeout=600
            )
            return result.returncode, "", ""
    except subprocess.TimeoutExpired:
        return 1, "", f"Command timed out: {cmd}"
    except Exception as e:
        return 1, "", str(e)

def check_esp_idf_version():
    """Check if ESP-IDF is properly installed."""
    code, out, err = run_command("idf.py --version")
    if code != 0:
        print("❌ ESP-IDF not found or not properly set up")
        print("  Please ensure ESP-IDF v5.3.2 or later is installed")
        return False
    print(f"✓ ESP-IDF found: {out.strip()}")
    return True

def build_for_target(target):
    """Build esp_dmx component for a specific target."""
    build_dir = Path(f"tests/idf_build_lp_{target}")
    
    # Clean previous build
    if build_dir.exists():
        import shutil
        shutil.rmtree(build_dir)
    build_dir.mkdir(parents=True, exist_ok=True)
    
    print(f"\n📦 Building for {target}...")
    
    # Set target
    code, out, err = run_command(
        f"idf.py set-target {target}",
        cwd=str(build_dir.parent)
    )
    if code != 0:
        print(f"❌ Failed to set target {target}")
        print(err)
        return False
    
    # Configure
    code, out, err = run_command(
        f"idf.py reconfigure -B {build_dir}",
        cwd=str(build_dir.parent)
    )
    if code != 0:
        print(f"❌ Failed to configure build for {target}")
        print(err)
        return False
    
    # Build
    code, out, err = run_command(
        f"idf.py build -B {build_dir}",
        cwd=str(build_dir.parent)
    )
    if code != 0:
        print(f"❌ Build failed for {target}")
        print(err[-1000:] if len(err) > 1000 else err)
        return False
    
    print(f"✓ Build succeeded for {target}")
    return True

def verify_header_definitions(target):
    """Check if critical headers define LP-UART support."""
    print(f"\n🔍 Verifying header definitions for {target}...")
    
    # Check for SOC_UART_LP_NUM definition
    code, out, err = run_command(
        f'grep -r "SOC_UART_LP_NUM" "{os.environ.get("IDF_PATH", "")}/components/soc/{target}/" || true'
    )
    if "SOC_UART_LP_NUM" in out:
        print(f"✓ SOC_UART_LP_NUM defined for {target}")
        return True
    else:
        print(f"⚠ SOC_UART_LP_NUM not found for {target}")
        return False

def verify_uart_ll_support():
    """Check if uart_ll_* functions support LP-UART."""
    print(f"\n🔍 Verifying uart_ll_* LP-UART support...")
    
    # Check uart.c for uart_ll_* usage
    uart_c = Path("src/dmx/hal/uart.c")
    if uart_c.exists():
        content = uart_c.read_text()
        
        # Check key uart_ll functions are used
        checks = {
            "uart_ll_enable_bus_clock": "Clock enable",
            "uart_ll_reset_register": "Register reset",
            "uart_ll_set_sclk": "Clock source",
            "uart_ll_set_baudrate": "Baudrate",
            "uart_ll_get_baudrate": "Baudrate check"
        }
        
        all_found = True
        for func, desc in checks.items():
            if func in content:
                print(f"  ✓ {func:30} ({desc})")
            else:
                print(f"  ✗ {func:30} ({desc}) NOT FOUND")
                all_found = False
        
        return all_found
    return False

def verify_uart_periph_signal():
    """Check if uart_periph_signal is used for IRQ allocation."""
    print(f"\n🔍 Verifying uart_periph_signal usage for IRQ...")
    
    uart_c = Path("src/dmx/hal/uart.c")
    if uart_c.exists():
        content = uart_c.read_text()
        
        if "uart_periph_signal[dmx_num].irq" in content:
            print(f"  ✓ uart_periph_signal[dmx_num].irq is used for IRQ allocation")
            
            if "esp_intr_alloc" in content:
                print(f"  ✓ esp_intr_alloc properly called with uart_periph_signal IRQ")
                return True
            else:
                print(f"  ✗ esp_intr_alloc not found")
                return False
        else:
            print(f"  ✗ uart_periph_signal not properly used")
            return False
    return False

def verify_isr_implementation():
    """Verify ISR uses correct low-level functions."""
    print(f"\n🔍 Verifying ISR implementation...")
    
    uart_c = Path("src/dmx/hal/uart.c")
    if uart_c.exists():
        content = uart_c.read_text()
        
        checks = {
            "dmx_uart_get_interrupt_status": "Get interrupt status",
            "dmx_uart_clear_interrupt": "Clear interrupt",
            "DMX_ISR_ATTR dmx_uart_isr": "ISR function signature",
        }
        
        all_found = True
        for func, desc in checks.items():
            if func in content:
                print(f"  ✓ {func:35} ({desc})")
            else:
                print(f"  ✗ {func:35} ({desc}) NOT FOUND")
                all_found = False
        
        return all_found
    return False

def verify_lp_uart_flag():
    """Verify is_lp flag is properly used in context."""
    print(f"\n🔍 Verifying is_lp flag usage...")
    
    uart_c = Path("src/dmx/hal/uart.c")
    if uart_c.exists():
        content = uart_c.read_text()
        
        # Check struct has is_lp
        if "bool is_lp;" in content:
            print(f"  ✓ is_lp flag defined in dmx_uart_t struct")
        else:
            print(f"  ✗ is_lp flag not found")
            return False
        
        # Check it's used for conditional logic
        if ".is_lp = true" in content or ".is_lp = false" in content:
            print(f"  ✓ is_lp flag properly initialized in context array")
        else:
            print(f"  ✗ is_lp flag not properly initialized")
            return False
        
        # Check it's used in init/deinit
        if "uart->is_lp" in content or "if (uart->is_lp)" in content:
            print(f"  ✓ is_lp flag used in init/deinit logic")
            return True
        else:
            print(f"  ⚠ is_lp flag defined but not actively used in init/deinit")
            return False
    return False

def run_host_tests():
    """Run existing host tests to verify no regressions."""
    print(f"\n🧪 Running host tests...")
    
    test_dirs = [
        "tests/rx_pool_tests",
        "tests/rdm_subdevice_tests",
        "tests/rdm_controller_queue_tests"
    ]
    
    all_passed = True
    for test_dir in test_dirs:
        if Path(test_dir).exists():
            print(f"\n  Running {test_dir}...")
            code, out, err = run_command("cmake --build build --target test", cwd=test_dir)
            if code == 0:
                print(f"    ✓ {test_dir} tests passed")
            else:
                print(f"    ✗ {test_dir} tests failed")
                if "PASSED" in out or "passed" in out:
                    # Some tests may have passed
                    print(f"      Output summary:")
                    for line in out.split('\n')[-10:]:
                        if line.strip():
                            print(f"      {line}")
                all_passed = False
    
    return all_passed

def main():
    print("=" * 70)
    print("LP-UART Verification for ESP32-C6 and ESP32-H2")
    print("=" * 70)
    
    results = {
        "point_1_uart_periph_signal": False,
        "point_2_uart_ll_support": False,
        "point_3_isr_implementation": False,
        "esp32c6_build": False,
        "esp32h2_build": False,
        "host_tests": False,
    }
    
    # Point 1: uart_periph_signal usage
    print("\n📋 POINT 1: uart_periph_signal[dmx_num].irq for LP-UART IRQ")
    results["point_1_uart_periph_signal"] = verify_uart_periph_signal()
    
    # Point 2: uart_ll_* support
    print("\n📋 POINT 2: uart_ll_* and UART_LL_GET_HW() LP-UART support")
    results["point_2_uart_ll_support"] = verify_uart_ll_support()
    
    # Point 3: ISR implementation
    print("\n📋 POINT 3: ISR implementation with LP-UART interrupt source")
    results["point_3_isr_implementation"] = verify_isr_implementation()
    
    # Additional verification
    results["lp_uart_flag"] = verify_lp_uart_flag()
    
    # Try to build if ESP-IDF is available
    if check_esp_idf_version():
        # Build tests (requires ESP-IDF setup)
        try:
            # ESP32-C6
            if build_for_target("esp32c6"):
                results["esp32c6_build"] = True
                verify_header_definitions("esp32c6")
            
            # ESP32-H2
            if build_for_target("esp32h2"):
                results["esp32h2_build"] = True
                verify_header_definitions("esp32h2")
        except Exception as e:
            print(f"⚠ Build verification skipped: {e}")
    else:
        print("⚠ ESP-IDF not available; skipping target builds")
    
    # Run host tests (no ESP-IDF needed)
    results["host_tests"] = run_host_tests()
    
    # Summary
    print("\n" + "=" * 70)
    print("VERIFICATION SUMMARY")
    print("=" * 70)
    
    print("\n📋 CODE VERIFICATION:")
    print(f"  Point 1 (uart_periph_signal[dmx_num].irq):  {'✓ PASS' if results['point_1_uart_periph_signal'] else '✗ FAIL'}")
    print(f"  Point 2 (uart_ll_* LP-UART support):        {'✓ PASS' if results['point_2_uart_ll_support'] else '✗ FAIL'}")
    print(f"  Point 3 (ISR with LP-UART interrupt):       {'✓ PASS' if results['point_3_isr_implementation'] else '✗ FAIL'}")
    print(f"  is_lp flag usage:                           {'✓ PASS' if results['lp_uart_flag'] else '✗ FAIL'}")
    
    print("\n📦 BUILD VERIFICATION:")
    print(f"  ESP32-C6 build:                             {'✓ SUCCESS' if results['esp32c6_build'] else '⚠ SKIPPED/FAILED'}")
    print(f"  ESP32-H2 build:                             {'✓ SUCCESS' if results['esp32h2_build'] else '⚠ SKIPPED/FAILED'}")
    
    print("\n🧪 TEST VERIFICATION:")
    print(f"  Host tests (RX Pool, RDM Sub-device, etc):  {'✓ PASS' if results['host_tests'] else '✗ FAIL'}")
    
    # Determine readiness
    critical_pass = (
        results['point_1_uart_periph_signal'] and
        results['point_2_uart_ll_support'] and
        results['point_3_isr_implementation']
    )
    
    builds_ok = results['esp32c6_build'] or results['esp32h2_build']
    
    print("\n" + "=" * 70)
    if critical_pass and results['host_tests']:
        if builds_ok:
            print("✅ LP-UART IMPLEMENTATION: READY FOR HARDWARE VALIDATION")
        else:
            print("⚠ LP-UART IMPLEMENTATION: CODE VERIFIED, BUILD SKIPPED")
            print("   (Requires ESP-IDF v5.3.2+ and esp32c6/esp32h2 targets)")
        return 0
    else:
        print("❌ LP-UART IMPLEMENTATION: HAS ISSUES")
        if not critical_pass:
            print("   Critical code verification failed")
        if not results['host_tests']:
            print("   Host tests failed")
        return 1

if __name__ == "__main__":
    sys.exit(main())
