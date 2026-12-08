"""Pass project sources to clice, including headers outside the build graph."""
from pathlib import Path
import subprocess
import sys

sources = sorted(
    path for directory in ("src", "include", "tests")
    for path in Path(directory).rglob("*")
    if path.suffix in {".cpp", ".cc", ".cxx", ".h", ".hpp", ".hh", ".hxx"} and path.is_file()
)
status = 0
for offset in range(0, len(sources), 64):
    result = subprocess.run(
        ["clice", "format", "--workspace", ".", "--configuration", "format",
         *sys.argv[1:], *sources[offset:offset + 64]],
    )
    if result.returncode:
        status = result.returncode
sys.exit(status)
