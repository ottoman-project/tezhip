#!/usr/bin/env python3
"""Copies headers with their enums declared unsigned, for Tezhip's Windows bindings.

C enums are signed on Windows and, without negative values, unsigned on macOS, so bindings made
from one header would type VkFormat or D3D11_USAGE differently for each and Tezhip's sources could
suit only one. Both are 32 bits and passed alike, so only the declared type changes: every enum
without a negative value (VkResult has some) gets `: unsigned int`, which Clang takes in C.

  tools/unsigned_enums.py OUT ROOT [ROOT...]     each ROOT's headers, at the same paths under OUT
"""
import re
import sys
from pathlib import Path

ENUM = re.compile(r"\benum(\s+\w+)?\s*\{([^}]*)\}")


def unsigned(text):
    def fix(match):
        body = re.sub(r"/\*.*?\*/|//[^\n]*", "", match[2], flags=re.S)
        if re.search(r"=\s*\(?\s*-", body):
            return match[0]
        return f"enum{match[1] or ''} : unsigned int {{{match[2]}}}"
    return ENUM.sub(fix, text)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    out = Path(sys.argv[1])
    for root in map(Path, sys.argv[2:]):
        for header in sorted(root.rglob("*.h")):
            target = out / header.relative_to(root)
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(unsigned(header.read_text()))


if __name__ == "__main__":
    main()
