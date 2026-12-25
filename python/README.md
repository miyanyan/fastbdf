# fastbdf

Read and write EDF, EDF+, BDF and BDF+ recordings with NumPy. Each channel
keeps its own sampling rate. Read a short window without loading the entire
recording, or reuse a NumPy buffer for repeated reads.
The package includes type hints for IDE completion, mypy and Pyright.

```sh
python -m pip install fastbdf
```

Python 3.10+ wheels are available for Windows x64, Linux x86-64 and AArch64,
and macOS 13+ on Intel and Apple Silicon. Building from source requires a C++20
compiler and a standard library with chrono formatting support.

## Write a NumPy array

Pass one channel or a matrix with one row per channel. Supply whole records
using the default duration and annotation capacity of `Writer`. The extension
selects EDF+ or BDF+. This example creates or overwrites `samples.edf`.

```python
import fastbdf
import numpy as np

samples = np.array([0.5, 1.0, -0.5, 0.0])
fastbdf.write("samples.edf", samples, sample_rate_hz=4, unit="uV")
```

## Read the first second

Pass a channel index or label. Use `read_physical` for calibrated values in the
channel's original unit and `read_digital` for integer sample codes.

```python
import fastbdf

with fastbdf.Reader("example.bdf") as reader:
    samples = reader.read_physical(0, fastbdf.TimeRange(0, 1))
    print(samples.shape, reader.signals[0].unit)
```

The [quick start](https://github.com/miyanyan/fastbdf#quick-start)
creates `example.bdf` with two sampling rates and a text annotation.

## Anonymize a recording header

`fastbdf.anonymize("samples.edf", "copy.edf")` creates a new copy with
patient and recording identifiers cleared and the start date and time reset
to 2000-01-01 00:00:00 at whole-second precision. Check signal labels and
annotation text separately before sharing. Both are preserved along with the samples.

## Documentation

- [Python guide](https://github.com/miyanyan/fastbdf/blob/main/docs/python-usage.md)
  · [中文指南](https://github.com/miyanyan/fastbdf/blob/main/docs/python-usage.zh-CN.md)
- [C++ library and benchmarks](https://github.com/miyanyan/fastbdf)
- [Release notes](https://github.com/miyanyan/fastbdf/releases)
