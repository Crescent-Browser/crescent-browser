#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""Physical footprint of one process and its descendants, with tools/benchmark_browser.py's readers.

  python3 memory.py <root pid>      prints JSON: total and per process type, in MiB, plus load average and memory pressure
"""
import json
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import benchmark_browser as bench  # noqa: E402


def main(argv):
    root = int(argv[1])
    host = bench.MacHost()
    table = bench.parse_ps(host.ps())
    by_type, total, unreadable, processes = {}, 0, 0, 0
    for pid in bench.tree_of(table, root):
        usage = host.rusage(pid)
        if 'error' in usage:
            unreadable += 1
            continue
        kind = bench.classify(table[pid][2], pid == root)
        mib = usage['phys_footprint'] / 1024 / 1024
        peak = usage['lifetime_max_phys_footprint'] / 1024 / 1024
        entry = by_type.setdefault(kind, {'processes': 0, 'footprint_mib': 0.0, 'lifetime_max_mib': 0.0})
        entry['processes'] += 1
        entry['footprint_mib'] = round(entry['footprint_mib'] + mib, 2)
        entry['lifetime_max_mib'] = round(entry['lifetime_max_mib'] + peak, 2)
        total += mib
        processes += 1
    state = bench.memory_from_sysctl(bench.parse_sysctl(host.run(bench.MEMORY_SYSCTLS)))
    print(json.dumps({'footprint_mib': round(total, 1), 'processes': processes, 'unreadable': unreadable, 'by_type': by_type,
                      'load_average': [round(x, 2) for x in os.getloadavg()], 'machine': state}))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
