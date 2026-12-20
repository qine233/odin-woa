#!/bin/bash
# clang-cl wrapper for cross-compiling from POSIX: clang-cl mistakes absolute POSIX
# paths ("/abs/.../foo.c") for "/U" options.  Rewrite existing file arguments as
# relative paths (clang-cl always accepts those).
exec python3 - "$@" <<'PY'
import os, sys
real = "/opt/homebrew/opt/llvm/bin/clang-cl"
args = [os.path.relpath(a, os.getcwd()) if a.startswith("/") and os.path.exists(a) else a
        for a in sys.argv[1:]]
os.execv(real, [real] + args)
PY
