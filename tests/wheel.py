"""Check the installed wheel's API, type stubs and runtime dependencies."""

import ast
import subprocess
import sys
import tempfile
from pathlib import Path

import fastbdf
import numpy as np


def check_stubs():
    stub = Path(fastbdf.__file__).parent / "fastbdf-stubs" / "__init__.pyi"
    tree = ast.parse(stub.read_text(encoding="utf-8"))
    classes = {
        node.name: node
        for node in tree.body
        if isinstance(node, ast.ClassDef) and not node.name.startswith("_")
    }
    exports = {name for name in vars(fastbdf) if not name.startswith("_")}
    assert classes.keys() == exports, classes.keys() ^ exports

    for name, cls in classes.items():
        # Enum members use assignments, named tuple fields use annotations,
        # and nanobind properties appear as methods in the stub.
        members = set()
        for node in cls.body:
            if isinstance(node, ast.FunctionDef):
                members.add(node.name)
            elif isinstance(node, ast.AnnAssign):
                members.add(node.target.id)
            elif isinstance(node, ast.Assign):
                members.add(node.targets[0].id)
        runtime = vars(getattr(fastbdf, name))
        difference = {
            key for key in members ^ runtime.keys() if not key.startswith("_")
        }
        assert not difference, (name, difference)


def check_runtime():
    extension = fastbdf.__file__
    if sys.platform == "win32":
        import pefile

        with pefile.PE(extension) as image:
            libraries = {
                entry.dll.decode().lower() for entry in image.DIRECTORY_ENTRY_IMPORT
            }
        unexpected = {
            lib
            for lib in libraries
            if lib
            not in {
                "kernel32.dll",
                "python3.dll",
                f"python3{sys.version_info.minor}.dll",
            }
            and not lib.startswith("api-ms-win-crt-")
        }
        assert not unexpected, unexpected
    elif sys.platform == "linux":
        linked = subprocess.check_output(["readelf", "-d", extension], text=True)
        assert all(
            name not in linked for name in ("libstdc++", "libc++", "libgcc_s")
        ), linked
    elif sys.platform == "darwin":
        linked = subprocess.check_output(["otool", "-L", extension], text=True)
        assert "libc++" not in linked, linked


def check_recording(path):
    start = 1_704_067_199_999_999_999
    info = fastbdf.RecordingInfo(
        [fastbdf.Signal.bdf_status(4)], format=fastbdf.Format.bdf_plus, start=start
    )
    samples = np.array([0, 1, 65535, -(1 << 23)], dtype=np.int32)
    with fastbdf.Writer(path, info) as writer:
        writer.write_signals([samples])
        writer.add_event(0.5, "trigger")
    with fastbdf.Reader(path) as reader:
        np.testing.assert_array_equal(reader.read_digital("Status"), samples)
        assert reader.header.start_ns == start
        assert reader.events == [(0.5, None, "trigger")]


if __name__ == "__main__":
    check_stubs()
    check_runtime()
    with tempfile.TemporaryDirectory() as directory:
        check_recording(Path(directory) / "status.bdf")
