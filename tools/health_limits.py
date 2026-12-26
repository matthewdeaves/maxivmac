#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Part of maxivmac (GPL v2, see LICENSE).
"""Function limits: complexity 15, length 80 lines.

    health_limits.py lizard.csv limits-file

Every function over a limit must be listed in the limits file with its numbers
and the reason.  The list can only shrink: a new or grown function fails, and so
does a line that is higher than the code now needs (lower or delete it).
"""

import csv
import sys

MAX_CCN = 15
MAX_LENGTH = 80


def over_limit(path):
    """{(file, function): (ccn, length)} of the functions over a limit."""
    found = {}
    with open(path, newline="", encoding="utf-8") as f:
        for row in csv.reader(f):
            ccn, length, name, source = int(row[1]), int(row[4]), row[7], row[6]
            if ccn > MAX_CCN or length > MAX_LENGTH:
                old = found.get((source, name), (0, 0))
                found[source, name] = (max(ccn, old[0]), max(length, old[1]))
    return found


def listed(path):
    """The same mapping from the limits file: `file function ccn length # reason`."""
    entries = {}
    with open(path, encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            data, _, reason = line.partition(" # ")
            if line.startswith("#") or not data.strip():
                continue
            fields = data.split()
            if len(fields) != 4 or not reason.strip():
                sys.exit(f"{path}:{number}: want `file function ccn length # reason`")
            entries[fields[0], fields[1]] = (int(fields[2]), int(fields[3]))
    return entries


def main():
    now, allowed = over_limit(sys.argv[1]), listed(sys.argv[2])
    failures = []
    for key, (ccn, length) in sorted(now.items()):
        where = f"{key[0]} {key[1]}"
        if key not in allowed:
            failures.append(f"over the limit: {where} {ccn} {length}")
        elif ccn > allowed[key][0] or length > allowed[key][1]:
            failures.append(f"grown: {where} {ccn} {length} (listed {allowed[key]})")
    for key, numbers in sorted(allowed.items()):
        ccn, length = now.get(key, (0, 0))
        if ccn < numbers[0] or length < numbers[1]:
            what = f"lower it to {ccn} {length}" if key in now else "delete the line"
            failures.append(f"stale: {key[0]} {key[1]}: {what}")
    for failure in failures:
        print(failure)
    print(f"limits: {len(now)} functions over {MAX_CCN}/{MAX_LENGTH}, {len(failures)} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
