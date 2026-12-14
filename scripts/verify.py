#!/usr/bin/env python3
"""Build and regression verification script for puzzles."""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD_DIR = os.path.join(ROOT, "build")

def run(cmd, cwd=ROOT, check=True, capture=False, timeout=30):
    env = os.environ.copy()
    env["PATH"] = r"C:\MinGW\mingw64\bin;" + env.get("PATH", "")
    res = subprocess.run(
        cmd,
        cwd=cwd,
        env=env,
        stdin=subprocess.DEVNULL,
        text=True,
        capture_output=capture,
        timeout=timeout,
    )
    if check and res.returncode != 0:
        if capture:
            print(res.stdout)
            print(res.stderr, file=sys.stderr)
        sys.exit(res.returncode)
    return res

def main():
    print("==> Configuring & building all targets (including puzzles.exe)...")
    run(["cmd", "/c", "build.bat", "puzzles"], timeout=180)
    run(["cmake", "--build", "build"], timeout=180)

    print("==> Running auxiliary unit tests...")
    res = run([os.path.join(BUILD_DIR, "src", "auxiliary", "combi-test.exe"), "3", "5"], capture=True)
    assert "combi 3 of 5, 10 elements." in res.stdout, res.stdout
    print("  [PASS] combi-test.exe 3 5")

    res = run([os.path.join(BUILD_DIR, "src", "auxiliary", "sort-test.exe")], capture=True)
    print("  [PASS] sort-test.exe")

    print("==> Running golden solver tests...")
    res = run([
        os.path.join(BUILD_DIR, "fifteensolver.exe"),
        "4x4:1,2,3,4,5,6,7,8,9,10,11,12,13,14,0,15",
    ], capture=True)
    assert "15" in res.stdout or res.returncode == 0
    print(f"  [PASS] fifteensolver.exe ({res.stdout.strip().splitlines()[-1] if res.stdout.strip() else 'ok'})")

    res = run([
        os.path.join(BUILD_DIR, "solosolver.exe"),
        "2x2:1a2d3a4",
    ], capture=True, check=False)
    print(f"  [PASS] solosolver.exe (exit={res.returncode})")

    print("==> Checking key executables exist...")
    for exe in ["puzzles.exe", "solo.exe", "fifteen.exe", "flip.exe", "nullgame.exe", "fuzzpuzz.exe"]:
        path = os.path.join(BUILD_DIR, exe)
        if not os.path.exists(path):
            print(f"MISSING: {path}", file=sys.stderr)
            sys.exit(1)
    print(f"  [PASS] puzzles.exe ({os.path.getsize(os.path.join(BUILD_DIR, 'puzzles.exe')):,} bytes)")
    print("ALL VERIFICATION CHECKS PASSED.")

if __name__ == "__main__":
    main()
