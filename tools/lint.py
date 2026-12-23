#!/usr/bin/env python3
"""Checks src/ with stricter compiler warnings and clang-tidy. Fails if either finds anything.

Usage: tools/lint.py [.cpp files in src/]    With no files, it checks all of them.
The full output is in build-lint/gcc.txt and build-lint/clang-tidy.txt.
Needs mingw-w64, cmake, ninja and clang-tidy 19 or later. Set CLANG_TIDY to use another clang-tidy.
"""
import collections
import json
import os
import re
import shlex
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build-lint"
TIDY = os.environ.get("CLANG_TIDY", "clang-tidy")
FINDING = re.compile(r"^(.+?:\d+:\d+): (?:warning|error|fatal error): (.*?)(?: \[([^\[\]]+)\])?$", re.M)


def run(args, cwd=ROOT):
    r = subprocess.run(args, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    return r.returncode, r.stdout, r.stderr


def compile_strictly(command):
    # Not through ninja, which shows no warnings for files that are up to date.
    args = shlex.split(command["command"])
    args[args.index("-o") + 1] = os.devnull
    code, _, err = run(args + ["-Werror"], command["directory"])
    return code, err


def tidy(command):
    # The config file is named because clang-tidy otherwise ignores its header rules and skips our headers.
    code, out, err = run([TIDY, "--quiet", "--config-file=" + str(ROOT / ".clang-tidy"), "-p", str(BUILD), command["file"]])
    # If it failed without a finding, say why.
    return code, out if out.strip() or not code else err


def main():
    try:
        version = re.search(r"version (\d+)", run([TIDY, "--version"])[1])
    except FileNotFoundError:
        sys.exit(f"{TIDY} not found")
    if not version or int(version[1]) < 19:
        sys.exit(f"{TIDY} is too old: this needs version 19 or later")

    code, out, err = run(["cmake", "-G", "Ninja", "-S", str(ROOT), "-B", str(BUILD),
                          "-DCMAKE_TOOLCHAIN_FILE=" + str(ROOT / "cmake/mingw-i686.cmake"),
                          "-DCMAKE_BUILD_TYPE=Release", "-DBSR_LINT=ON", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"])
    if code:
        sys.exit(out + err)
    commands = {Path(c["file"]).resolve(): c for c in json.loads((BUILD / "compile_commands.json").read_text())}
    files = [Path(f).resolve() for f in sys.argv[1:]] or sorted((ROOT / "src").rglob("*.cpp"))
    unknown = [str(f) for f in files if f not in commands]
    if unknown:
        sys.exit("not a .cpp file of the mod: " + ", ".join(unknown))

    failed = False
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for name, check in ("gcc", compile_strictly), ("clang-tidy", tidy):
            results = list(pool.map(check, [commands[f] for f in files]))
            text = "".join(output for _, output in results)
            (BUILD / f"{name}.txt").write_text(text)
            # A finding in a header repeats for every file that includes it, so count each once.
            found = set(FINDING.findall(text))
            print(f"{name}: {len(found)} findings, see build-lint/{name}.txt")
            for rule, n in collections.Counter(rule for _, _, rule in found).most_common():
                rule = rule.replace(",-warnings-as-errors", "").replace("-Werror=", "-W")
                print(f"  {n:5} {rule or 'other'}")
            failed |= any(code for code, _ in results)
    sys.exit(failed)


if __name__ == "__main__":
    main()
