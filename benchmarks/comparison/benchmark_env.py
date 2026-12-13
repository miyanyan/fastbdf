"""Process settings shared by the synthetic and public benchmark drivers."""

import os
import sys

# Set before glibc initializes. Keep the policy local to benchmark children.
ALLOCATOR = (
    {
        "MALLOC_MMAP_THRESHOLD_": str(128 * 1024**2),
        "MALLOC_TRIM_THRESHOLD_": str(512 * 1024**2),
    }
    if sys.platform == "linux"
    else {}
)


def benchmark_env():
    return {**os.environ, **ALLOCATOR}


def native_engines(context):
    return ["fastbdf C++", "EDFlib"] + (["BioSig"] if "BioSig" in context else [])


def engine_pattern(name):
    return name.replace("+", "[+]")
