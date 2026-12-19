# <img src="docs/assets/fastbdf.svg" width="60" height="60" alt=""> <img src="docs/assets/fastbdf-wordmark.svg" width="223" height="60" alt="fastbdf">

**用 C++20 和 NumPy 读写 EDF、BDF 生理信号。** 按通道和时间窗读取长记录，保留各通道的采样率、标定信息和事件时间。

[![PyPI](https://img.shields.io/pypi/v/fastbdf?label=PyPI)](https://pypi.org/project/fastbdf/)
[![Python versions](https://img.shields.io/badge/Python-3.10%2B-405fff)](https://pypi.org/project/fastbdf/#files)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-405fff)](docs/cpp-usage.md)
[![Interop CI](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml/badge.svg?branch=main)](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml)
[![Wheels](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml/badge.svg?event=push)](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml)
[![License](https://img.shields.io/badge/license-Apache--2.0-405fff)](LICENSE)

[English](README.md) · **简体中文** · [Python 指南](docs/python-usage.zh-CN.md) · [C++ 指南](docs/cpp-usage.md) · [基准测试](#基准测试) · [更新日志](CHANGELOG.md)

<p align="center">
  <a href="https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&amp;dataset=sleep-edf&amp;platform=linux">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="docs/assets/benchmark-sleep-edf-dark.png">
      <img src="docs/assets/benchmark-sleep-edf-light.png" width="860" alt="读完 22 小时 5 分钟的 7 通道 Sleep-EDF 记录，fastbdf C++ 用时 12.29 毫秒，Python 用时 12.33 毫秒，EDFlib 用时 88.20 毫秒。Linux（WSL2）热缓存下测量 9 次，取中位数。">
    </picture>
  </a>
  <br>
  <em>全量读取 48.3 MB 的 Sleep-EDF 文件，保留 1 Hz 和 100 Hz 两种采样率。Windows 11 上，C++ 用时 26.07 毫秒，Python 用时 25.78 毫秒。</em>
  <br>
  <a href="https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&amp;dataset=sleep-edf&amp;platform=linux"><strong>切换平台，查看各库实测结果 ↗</strong></a>
</p>

- **保留各通道的采样率。** 同一秒的时间窗可以返回 256 个脑电样本和 1 个温度样本，各自保留原始单位。支持按标签或索引选择通道。
- **复用输出内存。** 直接读入 NumPy 数组或已有的 C++ 缓冲区。可以按文件偏移读取，也可以对已录完的文件建立内存映射，反复读取短片段。
- **记录事件与触发码。** EDF+/BDF+ 注释可保存 UTF-8 标签和可选持续时间。BioSemi Status 通道可保存与采样点对齐的触发码。
- **预览长记录。** 从 [8 小时的 BDF](docs/benchmark-2026-12-13.md#recording-length-and-memory) 读取 64 个通道的前 10 秒，中位耗时 **0.74 ms**（Python，热缓存）。

## 安装

**Python 3.10+** · PyPI 提供 Windows x64、Linux x86-64 和 AArch64，以及 macOS 13+（Intel 和 Apple Silicon）的预编译 wheel。

```sh
python -m pip install fastbdf
```

**C++20** · 将 `include/` 加入头文件搜索路径，或把 fastbdf 放到 `external/fastbdf` 后链接 CMake 目标。标准库需支持 C++20 chrono 格式化，CMake 接入需要 3.25 或更高版本。

```cmake
add_subdirectory(external/fastbdf EXCLUDE_FROM_ALL)
target_link_libraries(my_application PRIVATE fastbdf::fastbdf)
```

<details>
<summary>安装并使用 CMake 包</summary>

在 fastbdf 源码目录执行以下命令，安装头文件和 CMake 包配置。

```sh
cmake -S . -B build/package -DCMAKE_INSTALL_PREFIX=build/install
cmake --install build/package
```

配置应用时，将 `CMAKE_PREFIX_PATH` 设为 `build/install` 的绝对路径，再链接同一个目标。

```cmake
find_package(fastbdf CONFIG REQUIRED)
target_link_libraries(my_application PRIVATE fastbdf::fastbdf)
```

</details>

## 快速开始

从现有文件中读取两个通道的前 10 秒。将文件名和通道名换成实际值。

```python
import fastbdf

with fastbdf.Reader("recording.bdf") as reader:
    fp1, fp2 = reader.read_physical_window(
        ["Fp1", "Fp2"], start_s=0, stop_s=10, as_list=True
    )
```

创建一秒钟的 BDF+ 录制，写入两种采样率的波形和一条文本事件。两个示例都会在当前目录创建或覆盖 `example.bdf`。

<details>
<summary>Python · 创建并读回 BDF+ 文件</summary>

```python
import fastbdf
import numpy as np

signals = [
    fastbdf.Signal("EEG", sample_rate_hz=4, unit="uV"),
    fastbdf.Signal("Temp", sample_rate_hz=1, unit="C"),
]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
with fastbdf.Writer("example.bdf", info) as writer:
    writer.write_signals(
        [np.array([-200, 0, 200, 400], np.int32), np.array([20], np.int16)]
    )
    writer.add_event(0.25, "stimulus")

with fastbdf.Reader("example.bdf") as reader:
    eeg, temp = reader.read_physical_window(["EEG", "Temp"], start_s=0, stop_s=1, as_list=True)
    event = reader.events[0]
    print(f"{eeg.size} EEG samples, {temp.size} temperature sample, {event.text}")
    assert (eeg.size, temp.size) == (4, 1)
    assert event.text == "stimulus"
```

`read_digital` 返回整数数字码，`read_physical` 返回标定后的物理值。安装包自带类型提示，支持 IDE 补全、mypy 和 Pyright。例如，`read_physical("EEG", dtype=np.float32)` 的返回类型会推断为 `NDArray[np.float32]`。

关键字参数 `mapped` 决定本次打开文件后的读取方式。

| Python 调用 | 文件访问方式 |
| --- | --- |
| `Reader(path)` 或 `Reader(path, mapped=False)` | 每次都按文件偏移读取，连续短读也使用同一方式。 |
| `Reader(path, mapped=True)` | 在打开时建立只读内存映射，适合反复读取已录完文件中的短片段。请在 Reader 关闭前保持文件内容和长度不变。 |

[Python 与 NumPy 指南](docs/python-usage.zh-CN.md)

</details>

<details>
<summary>C++ · 创建并读回 BDF+ 文件</summary>

```cpp
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

#include <fastbdf/fastbdf.hpp>

int main()
{
    using namespace std::chrono_literals;
    fastbdf::RecordingInfo info{.format = fastbdf::Format::bdf_plus};
    info.record_duration = 1s;
    info.add_signal({.label = "Fp1", .unit = "uV", .samples_per_record = 4});
    info.add_signal({.label = "Temp", .unit = "C", .samples_per_record = 1});

    auto writer = fastbdf::Writer::create("example.bdf", info);
    writer.write_record(std::array<std::int32_t, 5>{-200, 0, 200, 400, 20});
    writer.add_annotation({250ms, std::nullopt, "stimulus"});
    writer.finish();

    fastbdf::Reader reader("example.bdf");
    auto ids = reader.select_unique({"Fp1", "Temp"});
    std::vector<std::vector<double>> rows;
    reader.read_physical_into(ids, {0s, 1s}, rows);
    return rows[0].size() == 4 && rows[1].size() == 1 ? 0 : 1;
}
```

C++ 按时间窗读取时，调用方须提供输出缓冲区。`read_physical_into` 的每行元素为 `float` 或 `double`，`read_digital_into` 的每行元素为 `std::int32_t`。传入空 vector 时，Reader 会按请求顺序为每个通道调整行长。连续读取各行长度相同的窗口时，复用同一个 vector 就能省去样本缓冲区的重复分配和清零。已有存储也可以按通道组织为可写 span，再以 `std::span` 传入，每行长度须等于该通道在窗口内的样本数。

当各通道在窗口内的样本数相同，可向 `read_physical_into` 直接传入 `fastbdf::MatrixView<double>::row_major(buffer, channels, samples)`。按采样点交错存储时用 `column_major`，有填充或需要写入子矩阵时用 `strided(buffer, channels, samples, fastbdf::MatrixStrides{.channel = row_pitch, .sample = 1})`。两个步长均以元素为单位。各通道样本数不同时使用逐通道输出。

在 C++ 中，第三个构造参数默认为 `fastbdf::FileAccess::positional`。要映射已录完的文件，使用 `fastbdf::Reader reader(path, fastbdf::AnnotationMode::lazy, fastbdf::FileAccess::mapped);`。写入时调用 `finish()` 回填记录数和事件。

</details>

## 基准测试

**交互式图表** · [Linux（WSL2）](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&platform=linux) · [Windows 11](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&platform=windows)

切换平台可查看同一项测试的结果，也可以切换基准库，比较内存映射、预分配和不同写入策略的效果。Linux 测了含 BioSig 在内的 7 种接口，Windows 测了其中除 BioSig 外的 6 种。

每种格式生成 6 份时长不同的文件，曲线上的每个点表示整文件读取或写入的中位耗时。下表列出 Linux 上 10 分钟文件的结果（毫秒），包含打开与关闭文件。每项在热缓存下测量 7 次，使用 Ryzen 7 9700X 和 Ubuntu 24.04（WSL2）。各库均使用相同的 [glibc 内存分配设置](benchmarks/comparison/README.md#output-allocation-on-linux)。

| 格式 | 操作 | fastbdf C++ | fastbdf Python | EDFlib |
| --- | --- | ---: | ---: | ---: |
| BDF | 全量读取 | 17.65 | 16.71 | 124.59 |
| BDF | 写入 | 30.06 | 29.25 | 61.37 |
| EDF | 全量读取 | 13.87 | 13.44 | 98.12 |
| EDF | 写入 | 26.60 | 25.48 | 46.35 |

**真实记录读取**　fastbdf C++ 和 Python 各测默认与内存映射两种方式，对比 EDFlib、pyEDFlib、edfio、MNE 和 BioSig。[Sleep-EDF](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&dataset=sleep-edf) 覆盖 22 小时 5 分钟的混合采样率信号，[BioSemi](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&dataset=biosemi) 时长 5 分 28 秒，包含 65 个 1024 Hz 通道。柱状图按库对比全量读取、前 10 秒和打开文件的中位耗时，以及随机读取的 P95 延迟。写入对比统一使用合成 EDF 和 BDF 文件。

[测试方法与复现](benchmarks/comparison/README.md) · [Linux 测试结果](docs/results/2026-12-13/table-zh.md) · [Windows 测试结果](docs/results/2026-12-13/windows/table-zh.md)

## 格式支持

| 格式 | 读取 | 写入 |
|---|---|---|
| EDF（16 位）、BDF（24 位） | 数字码及标定后的物理值 | 整数数字码或物理值 |
| 连续 EDF+、BDF+ | 波形、UTF-8 事件及可选时长 | 波形和事件 |
| 不连续 EDF+、BDF+ | 按时间窗读取并跳过采集中断 | 仅输出连续记录 |

## 跨库互操作

| 第三方库 | 测试覆盖的文件交换场景 |
|---|---|
| edfio、pyEDFlib | 双向读写 EDF、BDF、EDF+C、BDF+C，核对数字码、物理标定和 Plus 事件。 |
| EDFlib（C） | 双向交换连续 Plus 文件；也能读取 fastbdf 写出的经典 EDF 和 BDF。 |
| MNE-Python | 能读取 fastbdf 的波形和事件。fastbdf 也能读取 MNE 通过 edfio 导出的 EDF+。 |
| BioSig | 能读取 fastbdf 写出的四种连续格式，混合采样率通道按原始采样点核对。 |

## 文档

- [Python API 与示例](docs/python-usage.zh-CN.md) · [C++ API 指南](docs/cpp-usage.md)
- [跨库互操作与功能对照](docs/library-comparison.md) · [EDFlib 接口覆盖](docs/edflib-1.27.md)
- [读取与翻页](docs/reader-performance.md) · [写入与批大小](docs/writer-performance.md)
- [参与开发与运行测试（英文）](CONTRIBUTING.md) · [许可证](LICENSE)
