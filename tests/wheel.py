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
    ast.parse(stub.read_text(encoding="utf-8"), filename=str(stub))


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
        [],
        format=fastbdf.Format.bdf_plus,
        start=start,
    )
    info.add_signal(fastbdf.Signal.bdf_status(sample_rate_hz=4))
    samples = np.array([0, 1, 65535, -(1 << 23)], dtype=np.int32)
    with fastbdf.Writer(path, info) as writer:
        assert type(writer.info) is fastbdf.RecordingInfo
        assert writer.info.signals[0].samples_per_record == 4
        assert info.signals[0].samples_per_record == 0
        writer.write_digital([samples])
        writer.add_annotation(fastbdf.Annotation(onset_s=0.5, text="trigger"))
    with fastbdf.Reader(path) as reader:
        assert type(reader.header) is fastbdf.RecordingInfo
        assert type(reader.header.signals[0]) is fastbdf.Signal
        np.testing.assert_array_equal(
            reader.read_digital(fastbdf.BDF_STATUS_LABEL), samples
        )
        assert reader.sample_time(0, 1).seconds == 0.25
        assert reader.sample_index_at_or_after(0, 250_000_000) == 1
        assert reader.header.start_ns == start
        (annotation,) = reader.annotations
    assert type(annotation) is fastbdf.Annotation
    assert annotation.onset_ns == 500_000_000
    assert annotation.text_bytes == b"trigger"
    assert annotation == fastbdf.Annotation(onset_ns=500_000_000, text=b"trigger")


if __name__ == "__main__":
    check_stubs()
    check_runtime()
    with tempfile.TemporaryDirectory() as directory:
        check_recording(Path(directory) / "status.bdf")
        path = Path(directory) / "quick.edf"
        fastbdf.write(
            path,
            np.arange(4, dtype=np.int16),
            sample_rate_hz=4,
            annotations=[(0, "start")],
        )
        with fastbdf.Reader(path) as reader:
            assert reader.sample_rate("Ch1") == 4
            assert reader.annotations == [fastbdf.Annotation(onset_s=0, text="start")]
