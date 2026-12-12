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

## Read the first second

Pass a channel index or label. Use `read_physical` for calibrated values in the
channel's original unit and `read_digital` for integer sample codes.

```python
import fastbdf

with fastbdf.Reader("example.bdf") as reader:
    (samples,) = reader.read_physical_window([0], start_s=0, stop_s=1)
    print(samples.shape, reader.signals[0].unit)
```

The [runnable example](https://github.com/miyanyan/fastbdf/blob/main/examples/quickstart.py)
creates `example.bdf` with two sampling rates and a text event.

- [Python guide](https://github.com/miyanyan/fastbdf/blob/main/docs/python-usage.md)
  · [中文指南](https://github.com/miyanyan/fastbdf/blob/main/docs/python-usage.zh-CN.md)
- [C++ library and benchmarks](https://github.com/miyanyan/fastbdf)
- [Release notes](https://github.com/miyanyan/fastbdf/releases)
