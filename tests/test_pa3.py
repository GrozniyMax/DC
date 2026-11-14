#!/usr/bin/env python3
"""Automated checks for the PA3 Lamport-clock banking lab.

Builds the pa3 Docker image (if missing), runs the program for several -p
configurations and parses the print_history table, asserting:

  * exit code 0 and empty stderr;
  * the time range is dense 0..T (no validation errors);
  * the "Total" row is constant and equal to the initial total sum at every
    time step (money conservation -- the whole point of PA3);
  * per column, sum of (balance + pending_in) over processes == Total;
  * pending_in is never negative;
  * each process's final balance matches the expected value for the toy
    bank_robbery(), and the sum of final balances equals the initial sum.

Run from the repo root:  python3 tests/test_pa3.py
Requires Docker (linux/amd64 build, emulated on Apple Silicon).
"""

import re
import subprocess
import sys

IMAGE = "pa3"
PLATFORM = "linux/amd64"

# bank_robbery() in starter/bank_robbery.c:
#   for i in 1..max_id-1: transfer(i, i+1, i)
#   if max_id > 1:        transfer(max_id, 1, 1)
def expected_final(balances):
    """balances[1..x] initial; returns expected final balance per process 1..x."""
    x = len(balances) - 1
    final = [0] * (x + 1)
    for k in range(1, x + 1):
        fin = balances[k]
        fin += (k - 1) if k >= 2 else 1   # incoming: (k-1 -> k), or (x -> 1) for k==1
        fin -= k if k <= x - 1 else 1     # outgoing: (k -> k+1), or (x -> 1) for k==x
        final[k] = fin
    return final


def parse_history(out):
    """Extract times, per-process (balances, pendings) and the Total row."""
    lines = out.splitlines()
    start = next((i for i, ln in enumerate(lines)
                  if "Full balance history" in ln), None)
    if start is None:
        return None

    # print_history omits the "($pending)" column entirely when every pending
    # value is zero (e.g. a single process with no transfers), so cells are
    # either "bal (pend)" or just "bal".
    has_pending = "($pending)" in lines[start]
    cell_re = (re.compile(r"\s*([-]?\d+)\s*\(\s*([-]?\d+)\s*\)")
               if has_pending else re.compile(r"\s*([-]?\d+)\s*"))

    times = []
    procs = {}
    total = None
    for ln in lines[start:]:
        if ln.lstrip().startswith("Proc"):
            times = [int(p) for p in ln.split("|")[1:] if p.strip()]
        elif ln.lstrip().startswith("Total"):
            total = [int(p) for p in ln.split("|")[1:] if p.strip()]
        else:
            m = re.match(r"\s*(\d+)\s*\|", ln)
            if m:
                pid = int(m.group(1))
                balances, pendings = [], []
                for cell in ln.split("|")[1:]:
                    if not cell.strip():
                        continue
                    cm = cell_re.match(cell)
                    if not cm:
                        return None
                    balances.append(int(cm.group(1)))
                    pendings.append(int(cm.group(2)) if has_pending else 0)
                procs[pid] = (balances, pendings)
    if not times or not procs or total is None:
        return None
    return {"times": times, "procs": procs, "total": total}


def run_case(processes, balances):
    """Run one -p configuration and return a list of failure messages."""
    errors = []
    init_sum = sum(balances)
    cmd = ["docker", "run", "--rm", "--platform", PLATFORM, IMAGE,
           "-p", str(processes)] + [str(b) for b in balances]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    out, err, rc = proc.stdout, proc.stderr, proc.returncode

    if rc != 0:
        errors.append(f"exit code {rc} != 0")
    if err.strip():
        errors.append(f"stderr not empty: {err.strip()[:200]!r}")

    h = parse_history(out)
    if h is None:
        errors.append("could not parse print_history table")
        return errors

    times, procs, total = h["times"], h["procs"], h["total"]

    # Dense time range 0..T.
    if times != list(range(len(times))):
        errors.append(f"time range not dense 0..T: {times}")
    T = len(times) - 1

    # Every process present, with the same number of columns.
    if sorted(procs) != list(range(1, processes + 1)):
        errors.append(f"process rows {sorted(procs)} != 1..{processes}")
    if any(len(b) != len(times) or len(p) != len(times)
           for b, p in procs.values()):
        errors.append("process row width != number of time columns")

    # Total row: length, constancy, equality to the initial sum.
    if len(total) != len(times):
        errors.append(f"Total row width {len(total)} != {len(times)}")
    if any(v != init_sum for v in total):
        errors.append(f"Total not constant/=={init_sum}: {total}")

    # Per-column conservation and non-negative pending.
    for t in range(len(times)):
        col = sum(procs[p][0][t] + procs[p][1][t] for p in procs)
        if col != total[t]:
            errors.append(f"column {t}: sum(balance+pending)={col} != Total={total[t]}")
    if any(pend < 0 for b, pend in procs.values() for pend in pend):
        errors.append("negative pending_in found")

    # Expected final balances from the toy bank_robbery.
    exp = expected_final([0] + balances)
    for pid in range(1, processes + 1):
        got = procs[pid][0][T]
        if got != exp[pid]:
            errors.append(f"proc {pid}: final balance {got} != expected {exp[pid]}")

    return errors


def ensure_image():
    chk = subprocess.run(["docker", "image", "inspect", IMAGE],
                         capture_output=True)
    if chk.returncode != 0:
        print(f"[build] image {IMAGE!r} missing, building...")
        subprocess.run(["docker", "build", "--platform", PLATFORM,
                        "-t", IMAGE, "."], check=True)


def main():
    ensure_image()
    cases = [
        (1, [50]),
        (2, [100, 5]),
        (3, [10, 20, 30]),
        (4, [7, 11, 13, 17]),
        (10, [1, 2, 3, 4, 5, 6, 7, 8, 9, 10]),
    ]
    all_ok = True
    for processes, balances in cases:
        errors = run_case(processes, balances)
        if errors:
            all_ok = False
            print(f"[FAIL] -p {processes} {balances}")
            for e in errors:
                print(f"       - {e}")
        else:
            print(f"[PASS] -p {processes} {balances}")
    if not all_ok:
        print("\nSome checks FAILED.")
        sys.exit(1)
    print("\nAll checks passed.")


if __name__ == "__main__":
    main()