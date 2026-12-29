#!/usr/bin/env python3
"""Extract the notice at the top of a file: its leading `#` comment lines,
without the `#`.

Interface (external-resources processor convention):
  ExtractNotice.py <input> <output.txt> <source-url>
"""

import itertools
import sys


def main():
    input_path, output_path, source_url = sys.argv[1:4]
    with open(input_path, encoding="utf-8") as source:
        comments = itertools.takewhile(lambda line: line.startswith("#"),
                                       source)
        notice = "\n".join(line[1:].strip() for line in comments).strip()
    if not notice:
        sys.exit(f"✗ No notice at the top of {source_url}")
    with open(output_path, "w", encoding="utf-8", newline="\n") as sink:
        sink.write(f"{notice}\n")


if __name__ == "__main__":
    main()
